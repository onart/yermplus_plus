#include "yr_audio.h"
#include "yr_adpcm.h"
#include "yr_ogg_stream.h"
#include "../core/yr_app.h"
#include "../core/yr_log.h"
#include "../core/yr_mutex.h"
#include "../core/yr_system.h"
#include "../core/yr_time.h"
#include "../platform/yr_file.h"
#include "../platform/yr_gui_internal.h"   // signalWindowEvents, androidStopped

#if defined(YR_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#endif

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include "../core/yr_algorithm.h"
#include <atomic>
#include <cstring>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"

namespace yr {

    namespace detail {
        /// 음원. storage 에 따라 해당 칸만 찹니다. PCM·ADPCM 은 그래프 샘플레이트로 바꿔 둔 것입니다.
        struct SoundData {
            SoundStorage storage = SoundStorage::PCM;
            uint64_t frameCount = 0;
            Array<float> pcm;       // PCM: 스테레오 f32 인터리브
            Array<uint8_t> adpcm;   // ADPCM: yr_adpcm.h 의 블록들
            uint32_t adpcmChannels = 0;   // ADPCM: 1 또는 2
            String path;             // STREAM: 재생마다 여는 asset
            bool packed = false;          // STREAM: path 가 붙인 팩의 (packType, path) 인가(아니면 낱개 파일)
            AssetType packType{};
        };
    }

    namespace {
        constexpr ma_uint32 CHANNELS = 2;

        // ---------------------------------------------------------------- 서브믹스 노드
        // 입력 1, 출력 1 인 통과 노드. 붙은 음성들은 miniaudio 가 입력 버스에서 미리 섞어 주고,
        // 볼륨은 출력 버스 볼륨으로 겁니다.
        struct Submix {
            ma_node_base base;   // 반드시 첫 멤버(ma_node API 가 이 주소로 다룸)
        };

        void submixProcess(ma_node*, const float**, ma_uint32*, float**, ma_uint32*) {}

        ma_node_vtable submixVtable = { submixProcess, nullptr, 1, 1, MA_NODE_FLAG_PASSTHROUGH };

        // ---------------------------------------------------------------- 스트리밍 링 버퍼
        // 단일 생산자(채우는 쪽, 지금은 메인 스레드)·단일 소비자(오디오 스레드). 위치는 계속 늘어나는 프레임 수이고
        // 칸은 위치 % capacity. 채우는 쪽은 written 을, 읽는 쪽은 readPos 를 release 로 내놓습니다.
        // 원본이 끝나면 채우는 쪽이 마지막 written 을 내놓은 뒤 eof 를 세웁니다(반복이 남았으면 처음부터 다시 열고 세우지 않음).
        //
        // virtual 동안 읽는 쪽은 버퍼에 있던 것을 소리 없이 넘기고, 모자란 시간은 debt 에 쌓습니다. 채우는 쪽은 그동안 아무것도
        // 하지 않고, virtual 이 풀리면 debt 를 가져가 원본을 그만큼 건너뛴 뒤 채웁니다. debt 는 버퍼가 빈 뒤에만 쌓이므로
        // 버퍼 안의 것과 겹치지 않습니다. 이 규약은 채우는 쪽과 setVirtual 이 같은 스레드라는 전제입니다(전용 스레드로 옮기면 다시 볼 것).
        //
        // 채우는 함수(fillStream)는 스레드를 가리지 않으므로 나중에 전용 스레드로 옮길 수 있습니다.
        struct StreamRing {
            detail::OggStream source;      // 채우는 쪽 전용
            uint64_t length = 0;           // 그래프 레이트 길이(반복할 때 감는 기준), 모르면 0
            Array<float> frames;     // capacity × 스테레오
            uint64_t capacity = 0;
            std::atomic<uint64_t> written{ 0 };
            std::atomic<uint64_t> readPos{ 0 };
            std::atomic<uint64_t> debt{ 0 };
            uint32_t repeatsLeft = 0;      // 채우는 쪽 전용. PlayOptions::FOREVER 면 무한
            std::atomic<bool> eof{ false };
            std::atomic<bool> virtualOn{ false };
        };

        /// 반복을 하나 씁니다. 남은 게 없으면 false.
        bool takeRepeat(uint32_t* repeatsLeft) {
            if (*repeatsLeft == 0) { return false; }
            if (*repeatsLeft != PlayOptions::FOREVER) { --*repeatsLeft; }
            return true;
        }

        /// 원본을 출력 기준 frames 만큼 건너뜁니다. 끝을 넘으면 남은 반복으로 감고, 반복이 모자라면 끝까지 건너뜁니다.
        void skipSource(StreamRing& r, uint64_t frames) {
            const uint64_t target = r.source.position() + frames;
            if (r.length > 0 && target >= r.length && r.repeatsLeft > 0) {
                const uint64_t wraps = target / r.length;
                if (r.repeatsLeft == PlayOptions::FOREVER || wraps <= r.repeatsLeft) {
                    if (r.repeatsLeft != PlayOptions::FOREVER) { r.repeatsLeft -= uint32_t(wraps); }
                    if (!r.source.restart()) { return; }   // 실패하면 ended 로 남아 아래 채우기에서 eof
                    r.source.skip(target % r.length);
                    return;
                }
                r.repeatsLeft = 0;
            }
            r.source.skip(frames);
        }

        void fillStream(StreamRing& r) {
            if (r.virtualOn.load(std::memory_order_relaxed) || r.eof.load(std::memory_order_relaxed)) { return; }
            if (const uint64_t debt = r.debt.exchange(0, std::memory_order_acquire)) { skipSource(r, debt); }
            uint64_t w = r.written.load(std::memory_order_relaxed);
            uint64_t space = r.capacity - (w - r.readPos.load(std::memory_order_acquire));
            bool restarted = false;   // 다시 열었는데 바로 또 끝나면(빈 파일) 끝냄
            while (space > 0) {
                const uint64_t slot = w % r.capacity;
                const uint64_t part = yr::min(space, r.capacity - slot);   // 끝에서 감기 전까지
                const uint64_t n = r.source.read(r.frames.data() + slot * CHANNELS, part);
                w += n;
                space -= n;
                r.written.store(w, std::memory_order_release);
                if (n > 0) { restarted = false; }
                if (r.source.ended()) {
                    if (!restarted && takeRepeat(&r.repeatsLeft) && r.source.restart()) {
                        restarted = true;
                        continue;
                    }
                    r.eof.store(true, std::memory_order_release);
                    return;
                }
                if (n < part) { return; }   // 변환기가 진전 없이 멈춤. 다음 차례에 다시
            }
        }

        // ---------------------------------------------------------------- 음성 노드
        // 입력 0, 출력 1. 원본을 순서대로 내놓는 쪽(readSource·passSource)과, 재생 위치에서 출력 프레임을 만드는 쪽으로 나뉩니다.
        //
        // 위치(pos + frac/2^32)와 원본을 내놓은 수(fed)는 원본 프레임 단위이고 반복을 펼친 값입니다(반복마다 계속 늘어남).
        // hist 는 fed 바로 앞 4 프레임입니다(건너뛰면 0 으로 비움). 비율 1·소수부 0 이면 원본을 출력에 바로 쓰고,
        // 아니면 위치 앞뒤(pos-1 ~ pos+2)를 resampleBuffer 에 모아 보간합니다. 그래서 보간 중에는 원본을 2 프레임 앞서 내놓습니다.
        // 원본이 끝나면(반복이 남지 않았으면) 그 펼친 위치를 endPos 에 두고 그 뒤는 0 으로 내놓으며, 위치가 endPos 에 닿으면 done 을 세웁니다.
        //
        // STREAM 은 링 버퍼에서 읽습니다. 채워진 게 모자라면(채우는 쪽이 늦음) 모자란 만큼 무음을 내고 위치는 멈춥니다.
        // ADPCM 은 내놓을 곳에 바로 풉니다. 앞 샘플의 상태를 이어받아야 하므로 채널별 상태를 들고 다니며,
        // 블록 첫 프레임에서는 머리글에서 다시 읽습니다. 블록 중간으로 건너뛰면 다음에 풀 때 머리글부터 상태만 굴려 맞춥니다.
        // virtual 동안은 풀지 않고 위치만 흐른 시간(× 비율)만큼 옮기며 원본은 pos-1 까지 건너뜁니다.
        // step·interpolation·virtualOn 외의 오디오 스레드 칸은 붙이기 전에 메인 스레드가 쓰고, 붙은 뒤에는 오디오 스레드만 씁니다.
        // 일시정지는 miniaudio 노드 상태(멈춤이면 처리 함수가 불리지 않아 시간도 멈춤)로 합니다.
        constexpr uint64_t SPEED_ONE = uint64_t(1) << 32;   // step 의 1 배(32.32 고정소수)
        constexpr double MAX_SPEED = 65536.0;               // 넘으면 잘라 냄(위치 계산이 넘치지 않게)
        constexpr uint64_t NO_END = ~uint64_t(0);
        constexpr uint64_t HISTORY = 4;                     // 보간 탭 수(pos-1 ~ pos+2)

        struct VoiceNode {
            ma_node_base base;   // 반드시 첫 멤버
            const detail::SoundData* sound = nullptr;
            // 재생 위치와 원본 진행(위 설명)
            uint64_t pos = 0;
            uint32_t frac = 0;
            uint64_t fed = 0;
            uint64_t endPos = NO_END;
            float hist[HISTORY * CHANNELS] = {};
            // PCM·ADPCM 원본 상태
            uint64_t cursor = 0;            // 원본 안의 다음 프레임
            detail::AdpcmState adpcm[2];
            bool adpcmResync = false;
            uint32_t repeatsLeft = 0;       // PCM·ADPCM 반복(STREAM 은 링의 것을 채우는 쪽이 씀)
            StreamRing* stream = nullptr;   // STREAM 일 때만
            std::atomic<uint64_t> step{ SPEED_ONE };
            std::atomic<Interpolation> interpolation{ Interpolation::LINEAR };
            std::atomic<bool> done{ false };
            std::atomic<bool> virtualOn{ false };
            // 메인 스레드 전용
            SharedPtr<detail::SoundData> hold;
            UniquePtr<StreamRing> streamOwner;
            bool initialized = false;
            bool owned = false;      // Voice 핸들이 쥐고 있음. 끝나도 핸들이 놓을 때까지 다시 쓰지 않음
            bool finished = false;   // 그래프에서 떼고 음원을 놓음(owned 일 때만 이 상태로 머묾)
        };

        /// 비율을 32.32 고정소수로. 호출부가 speed > 0 을 확인합니다.
        uint64_t toStep(float speed) {
            const double s = yr::min(double(speed), MAX_SPEED);
            return yr::max<uint64_t>(1, uint64_t(s * double(SPEED_ONE) + 0.5));
        }

        /// 링 버퍼에서 최대 cap 프레임을 읽고 읽은 수를 돌려줍니다. 원본이 끝났고 다 읽었으면 *ended 를 세웁니다.
        ma_uint32 readStream(StreamRing& r, float* out, ma_uint32 cap, bool* ended) {
            const bool eof = r.eof.load(std::memory_order_acquire);   // written 보다 먼저: eof 를 봤으면 마지막 written 도 보임
            const uint64_t w = r.written.load(std::memory_order_acquire);
            const uint64_t rp = r.readPos.load(std::memory_order_relaxed);
            const ma_uint32 n = static_cast<ma_uint32>(yr::min<uint64_t>(w - rp, cap));
            const uint64_t slot = rp % r.capacity;
            const uint64_t first = yr::min<uint64_t>(n, r.capacity - slot);
            std::memcpy(out, r.frames.data() + slot * CHANNELS, size_t(first) * CHANNELS * sizeof(float));
            std::memcpy(out + first * CHANNELS, r.frames.data(), size_t(n - first) * CHANNELS * sizeof(float));
            r.readPos.store(rp + n, std::memory_order_release);
            *ended = eof && rp + n == w;
            return n;
        }

        /// 링 버퍼에 있는 것을 최대 cap 프레임 소리 없이 넘기고 넘긴 수를 돌려줍니다. 원본이 끝났고 다 넘겼으면 *ended.
        /// withDebt 면(virtual 동안만: 채우는 쪽이 쉬고 있음) 모자란 만큼을 debt 로 쌓습니다.
        uint64_t passStream(StreamRing& r, uint64_t cap, bool withDebt, bool* ended) {
            const bool eof = r.eof.load(std::memory_order_acquire);
            const uint64_t w = r.written.load(std::memory_order_acquire);
            const uint64_t rp = r.readPos.load(std::memory_order_relaxed);
            const uint64_t n = yr::min<uint64_t>(w - rp, cap);
            r.readPos.store(rp + n, std::memory_order_release);
            *ended = eof && rp + n == w;
            if (withDebt && n < cap && !*ended) { r.debt.fetch_add(cap - n, std::memory_order_release); }
            return n;
        }

        /// n 프레임을 out 에 씁니다. n 은 원본에 남은 프레임 이하.
        void readAdpcm(VoiceNode* v, float* out, uint64_t n) {
            const detail::SoundData* s = v->sound;
            const size_t blockBytes = detail::adpcmBlockBytes(s->adpcmChannels);
            while (n > 0) {
                const uint64_t b = v->cursor / detail::ADPCM_BLOCK_FRAMES;
                const uint32_t offset = uint32_t(v->cursor % detail::ADPCM_BLOCK_FRAMES);
                const uint8_t* block = s->adpcm.data() + b * blockBytes;
                if (v->adpcmResync) {
                    if (offset != 0) { detail::adpcmSeek(block, s->adpcmChannels, offset, v->adpcm); }
                    v->adpcmResync = false;
                }
                const uint32_t k = uint32_t(yr::min<uint64_t>(n, detail::ADPCM_BLOCK_FRAMES - offset));
                detail::adpcmDecodeStereo(block, s->adpcmChannels, offset, k, v->adpcm, out);
                out += size_t(k) * CHANNELS;
                v->cursor += k;
                n -= k;
            }
        }

        /// 원본을 순서대로 최대 n 프레임 out 에 내놓고 그 수를 돌려줍니다. 끝을 넘으면 남은 반복으로 감고, 반복이 없으면
        /// endPos 를 세우고 나머지를 0 으로 채웁니다. STREAM 은 링에 있는 만큼만 내놓습니다(끝난 뒤는 0 으로 채움).
        uint64_t readSource(VoiceNode* v, float* out, uint64_t n) {
            const detail::SoundData* s = v->sound;
            uint64_t got = 0;
            if (s->storage == SoundStorage::STREAM) {
                bool ended = false;
                got = readStream(*v->stream, out, ma_uint32(n), &ended);
                if (ended) {
                    if (v->endPos == NO_END) { v->endPos = v->fed + got; }
                    std::memset(out + got * CHANNELS, 0, size_t(n - got) * CHANNELS * sizeof(float));
                    got = n;
                }
                v->fed += got;
                return got;
            }
            while (got < n) {
                if (v->cursor >= s->frameCount) {
                    if (s->frameCount == 0 || !takeRepeat(&v->repeatsLeft)) {
                        if (v->endPos == NO_END) { v->endPos = v->fed + got; }
                        std::memset(out + got * CHANNELS, 0, size_t(n - got) * CHANNELS * sizeof(float));
                        got = n;
                        break;
                    }
                    v->cursor = 0;   // ADPCM 은 0 에서 머리글을 다시 읽음
                    v->adpcmResync = false;
                }
                const uint64_t k = yr::min(n - got, s->frameCount - v->cursor);
                if (s->storage == SoundStorage::ADPCM) {
                    readAdpcm(v, out + got * CHANNELS, k);
                }
                else {
                    std::memcpy(out + got * CHANNELS, s->pcm.data() + v->cursor * CHANNELS, size_t(k) * CHANNELS * sizeof(float));
                    v->cursor += k;
                }
                got += k;
            }
            v->fed += got;
            return got;
        }

        /// 원본을 target(펼친 위치)까지 풀지 않고 넘깁니다. 이미 지났으면 그대로. 넘기면 hist 는 비웁니다.
        /// STREAM 은 링에 있는 만큼만 넘기고, withDebt(virtual 동안)면 모자란 만큼을 debt 로 넘깁니다.
        void passSource(VoiceNode* v, uint64_t target, bool withDebt) {
            if (v->fed >= target) { return; }
            const uint64_t n = target - v->fed;
            const detail::SoundData* s = v->sound;
            std::memset(v->hist, 0, sizeof(v->hist));
            if (s->storage == SoundStorage::STREAM) {
                bool ended = false;
                const uint64_t passed = passStream(*v->stream, n, withDebt, &ended);
                if (ended && v->endPos == NO_END) { v->endPos = v->fed + passed; }
                v->fed += (withDebt || ended) ? n : passed;
                return;
            }
            v->adpcmResync = true;
            uint64_t c = v->cursor + n;
            while (c >= s->frameCount) {
                if (s->frameCount == 0 || !takeRepeat(&v->repeatsLeft)) {
                    if (v->endPos == NO_END) { v->endPos = v->fed + n - (c - s->frameCount); }
                    c = s->frameCount;
                    break;
                }
                c -= s->frameCount;
            }
            v->cursor = c;
            v->fed = target;
        }

        /// hist 를 (hist 뒤에 frames 를 이은 것)의 마지막 4 프레임으로.
        void pushHistory(VoiceNode* v, const float* frames, uint64_t count) {
            if (count >= HISTORY) {
                std::memcpy(v->hist, frames + (count - HISTORY) * CHANNELS, sizeof(v->hist));
                return;
            }
            std::memmove(v->hist, v->hist + count * CHANNELS, size_t(HISTORY - count) * CHANNELS * sizeof(float));
            std::memcpy(v->hist + (HISTORY - count) * CHANNELS, frames, size_t(count) * CHANNELS * sizeof(float));
        }

        /// 위치를 count 출력 프레임만큼 옮깁니다.
        void advance(VoiceNode* v, uint64_t count, uint64_t step) {
            const uint64_t f = uint64_t(v->frac) + count * (step & 0xffffffffu);
            v->pos += count * (step >> 32) + (f >> 32);
            v->frac = uint32_t(f);
        }

        /// 한 프레임 보간. f 는 pos-1 프레임(4 프레임이 이어짐), t 는 [0, 1).
        template<Interpolation I>
        void interpolateFrame(const float* f, float t, float* out) {
            for (ma_uint32 c = 0; c < CHANNELS; ++c) {
                out[c] = interpolate<I>(f[c], f[CHANNELS + c], f[2 * CHANNELS + c], f[3 * CHANNELS + c], t);
            }
        }

        /// buf(pos-1 프레임부터)에서 m 프레임을 만들어 out 에 씁니다. 위치는 옮기지 않습니다.
        template<Interpolation I>
        void resampleRun(const float* buf, float* out, uint64_t m, uint32_t frac, uint64_t step) {
            constexpr float INV = 1.0f / 4294967296.0f;
            const uint64_t stepInt = step >> 32;
            const uint32_t stepFrac = uint32_t(step);
            uint64_t idx = 0;
            for (uint64_t j = 0; j < m; ++j) {
                interpolateFrame<I>(buf + idx * CHANNELS, float(frac) * INV, out + j * CHANNELS);
                const uint64_t f = uint64_t(frac) + stepFrac;
                idx += stepInt + (f >> 32);
                frac = uint32_t(f);
            }
        }

        // 보간용 모음 버퍼. 오디오 스레드 전용(그래프는 한 스레드에서 돎).
        constexpr uint64_t RESAMPLE_FRAMES = 1024;   // 한 번에 모으는 원본 프레임(탭 여분 제외)
        float resampleBuffer[(RESAMPLE_FRAMES + HISTORY) * CHANNELS];

        /// 비율 1·소수부 0: 원본을 out 에 바로. 쓴 프레임 수를 돌려줍니다(모자라면 링이 비었음).
        uint64_t renderDirect(VoiceNode* v, float* out, uint64_t cap) {
            if (v->fed < v->pos) {
                passSource(v, v->pos, false);
                if (v->fed < v->pos) { return 0; }
            }
            // 보간하다 넘어왔으면 pos ~ fed-1 은 hist 에 있음(최대 3)
            const uint64_t have = yr::min(v->fed - v->pos, cap);
            std::memcpy(out, v->hist + (HISTORY - (v->fed - v->pos)) * CHANNELS, size_t(have) * CHANNELS * sizeof(float));
            const uint64_t got = readSource(v, out + have * CHANNELS, cap - have);
            pushHistory(v, out + have * CHANNELS, got);
            v->pos += have + got;
            return have + got;
        }

        /// 보간해서 out 에 씁니다. 쓴 프레임 수를 돌려줍니다(모자라면 링이 비었음).
        uint64_t renderResampled(VoiceNode* v, float* out, uint64_t cap, uint64_t step, Interpolation interp) {
            // 식은 원본을 건드리기 전에 고릅니다(덩어리 중간에 빠지면 읽은 원본과 위치가 어긋남). 덩어리마다 한 번의 간접 호출.
            void (*run)(const float*, float*, uint64_t, uint32_t, uint64_t) = nullptr;
            switch (interp) {
            case Interpolation::NEAREST: run = resampleRun<Interpolation::NEAREST>; break;
            case Interpolation::LINEAR: run = resampleRun<Interpolation::LINEAR>; break;
            case Interpolation::CUBIC: run = resampleRun<Interpolation::CUBIC>; break;
            default:
                YR_DEBUG_ALERT("unknown interpolation", int(interp));
                return 0;   // 무음, 위치는 그대로
            }
            float* buf = resampleBuffer;
            uint64_t written = 0;
            while (written < cap && v->pos < v->endPos) {
                // 원본을 pos-1 까지 맞추고, 이미 내놓은 pos-1 ~ fed-1 은 hist 에서 가져옵니다.
                if (v->fed + 1 < v->pos) {
                    passSource(v, v->pos - 1, false);
                    if (v->fed + 1 < v->pos) { break; }
                }
                const uint64_t e = v->fed + 1 - v->pos;   // 0 ~ 4
                std::memcpy(buf, v->hist + (HISTORY - e) * CHANNELS, size_t(e) * CHANNELS * sizeof(float));
                // 이번에 만들 수: 마지막 위치가 버퍼(pos-1 ~ pos+RESAMPLE_FRAMES+2) 안에 들게
                uint64_t m = yr::min(cap - written, ((RESAMPLE_FRAMES + 1) * SPEED_ONE - 1 - v->frac) / step + 1);
                const uint64_t lastIdx = (v->frac + (m - 1) * step) >> 32;
                const uint64_t need = lastIdx + HISTORY - e;
                const uint64_t got = readSource(v, buf + e * CHANNELS, need);
                pushHistory(v, buf + e * CHANNELS, got);
                if (got < need) {   // 링이 모자람: 탭이 다 있는 데까지만
                    const uint64_t avail = e + got;
                    m = avail < HISTORY ? 0 : yr::min(m, ((avail - HISTORY + 1) * SPEED_ONE - 1 - v->frac) / step + 1);
                }
                if (v->endPos <= v->pos + lastIdx) {   // 이번에 끝을 알았음: 끝 앞의 위치까지만
                    m = v->endPos <= v->pos ? 0 : yr::min(m, ((v->endPos - v->pos) * SPEED_ONE - 1 - v->frac) / step + 1);
                }
                run(buf, out + written * CHANNELS, m, v->frac, step);
                advance(v, m, step);
                written += m;
                if (got < need || m == 0) { break; }
            }
            return written;
        }

        void voiceProcess(ma_node* node, const float**, ma_uint32*, float** out, ma_uint32* outCount) {
            VoiceNode* v = reinterpret_cast<VoiceNode*>(node);
            const ma_uint32 cap = *outCount;
            float* o = out[0];
            const uint64_t step = v->step.load(std::memory_order_relaxed);

            // 비율이 1 로 돌아오면 소수부를 버려 바로 쓰는 길로 갑니다(1 프레임 미만 당겨짐).
            if (step == SPEED_ONE) { v->frac = 0; }

            uint64_t written = 0;
            if (v->virtualOn.load(std::memory_order_acquire)) {
                advance(v, cap, step);
                if (v->pos > 0) { passSource(v, v->pos - 1, true); }   // 다시 소리 낼 때 pos-1 부터 읽게
            }
            else if (v->pos < v->endPos) {
                written = step == SPEED_ONE
                    ? renderDirect(v, o, cap)
                    : renderResampled(v, o, cap, step, v->interpolation.load(std::memory_order_relaxed));
            }
            std::memset(o + written * CHANNELS, 0, size_t(cap - written) * CHANNELS * sizeof(float));
            if (v->pos >= v->endPos) { v->done.store(true, std::memory_order_release); }
        }

        ma_node_vtable voiceVtable = { voiceProcess, nullptr, 0, 1, 0 };

        // ---------------------------------------------------------------- PCM 스트림 노드(앱 요청 E2)
        // 입력 0, 출력 1. 응용단이 쓰는 링(그래프 레이트 스테레오 f32)을 그대로 내놓습니다. 단일 생산자(write·flush 의 스레드)·
        // 단일 소비자(오디오 스레드), 위치는 계속 늘어나는 프레임 수이고 칸은 위치 % capacity(위 StreamRing 과 같은 규약).
        // flush 는 생산자가 flushMark 를 그때의 written 으로 올리고, 소비자는 readPos 가 그보다 뒤면 거기로 건너뜁니다.
        // 생산자는 빈 자리를 늘 실제 readPos 로 세므로(flushMark 가 아니라) 소비자가 아직 읽는 칸을 덮지 않습니다 — flush 직후에는
        // 소비자가 한 번 돌 때까지(장치 주기 하나) 자리가 나지 않을 수 있습니다.
        // 변환기(원본 → 그래프 꼴)는 생산자 전용이고 링 안 칸에 바로 써 넣습니다.
        struct PcmNode {
            ma_node_base base;   // 반드시 첫 멤버
            Array<float> frames;   // capacity × 스테레오
            uint64_t capacity = 0;
            std::atomic<uint64_t> written{ 0 };
            std::atomic<uint64_t> readPos{ 0 };
            std::atomic<uint64_t> flushMark{ 0 };   // 재생 위치의 기원이기도 함
            // 생산자 전용
            ma_data_converter converter{};
            uint32_t srcRate = 0;
            uint32_t srcFrameBytes = 0;
            bool nodeInitialized = false;
            bool converterInitialized = false;
        };

        void pcmProcess(ma_node* node, const float**, ma_uint32*, float** out, ma_uint32* outCount) {
            PcmNode* p = reinterpret_cast<PcmNode*>(node);
            const ma_uint32 cap = *outCount;
            float* o = out[0];
            // flushMark 를 written 보다 먼저: 생산자는 written 을 낸 뒤의 값으로 flushMark 를 세우므로 written ≥ flushMark 가 보장됨
            const uint64_t mark = p->flushMark.load(std::memory_order_acquire);
            const uint64_t w = p->written.load(std::memory_order_acquire);
            const uint64_t rp = yr::max(p->readPos.load(std::memory_order_relaxed), mark);
            const uint64_t n = yr::min<uint64_t>(w - rp, cap);
            const uint64_t slot = rp % p->capacity;
            const uint64_t first = yr::min<uint64_t>(n, p->capacity - slot);
            std::memcpy(o, p->frames.data() + slot * CHANNELS, size_t(first) * CHANNELS * sizeof(float));
            std::memcpy(o + first * CHANNELS, p->frames.data(), size_t(n - first) * CHANNELS * sizeof(float));
            std::memset(o + n * CHANNELS, 0, size_t(cap - n) * CHANNELS * sizeof(float));   // 모자라면 무음(위치는 멈춤)
            p->readPos.store(rp + n, std::memory_order_release);
        }

        ma_node_vtable pcmVtable = { pcmProcess, nullptr, 0, 1, 0 };

        /// 노드와 변환기를 내립니다. 그래프에 붙어 있으면 떼고(오디오 스레드가 다 읽을 때까지 기다림) 내립니다.
        void destroyPcmNode(PcmNode* p) {
            if (p->nodeInitialized) {
                ma_node_detach_output_bus(&p->base, 0);
                ma_node_uninit(&p->base, nullptr);
            }
            if (p->converterInitialized) { ma_data_converter_uninit(&p->converter, nullptr); }
        }

        // ---------------------------------------------------------------- 상태
#if defined(YR_PLATFORM_WINDOWS)
        /// 기본 출력 장치가 바뀐 것을 듣습니다(tick 스레드에서 열고 닫음). miniaudio 의 자동 따라가기는 쓰지 않습니다: 알림 콜백 안에서 장치를
        /// 다시 여는데, 그사이 앱이 닫혀 알림을 해지하면 둘이 서로를 끝없이 기다립니다(장치가 바뀌는 순간 닫으면 멈췄음). 여기서는 표시만 하고(detail::audioDeviceChanged)
        /// 여는 것은 Audio::collect 가 합니다.
        class DefaultDeviceListener final : public IMMNotificationClient {
        public:
            void open() {
                comReady = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));   // 이미 다른 꼴로 열렸으면 그대로 씀
                if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) { enumerator = nullptr; }
                if (enumerator && SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(this))) { return; }
                LOGWITH("Failed to listen for audio device changes");
                if (enumerator) { enumerator->Release(); }
                enumerator = nullptr;
            }
            void close() {
                if (enumerator) {
                    enumerator->UnregisterEndpointNotificationCallback(this);   // 부르는 중인 콜백이 끝나기를 기다림
                    enumerator->Release();
                    enumerator = nullptr;
                }
                if (comReady) { CoUninitialize(); }
                comReady = false;
            }

            HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
                if (flow == eRender && role == eConsole) { detail::audioDeviceChanged(); }   // miniaudio 가 여는 것과 같은 역할
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
            // AudioState 의 멤버라 참조 수로 지우지 않음
            ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
            ULONG STDMETHODCALLTYPE Release() override { return 1; }
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
                *out = iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient) ? this : nullptr;
                return *out ? S_OK : E_NOINTERFACE;
            }

        private:
            IMMDeviceEnumerator* enumerator = nullptr;
            bool comReady = false;
        };
#endif

        /// 기본 출력 장치가 바뀌었음 — 다음 Audio::collect 가 다시 엶. 알림 스레드가 세우므로 AudioState 밖에 둠.
        std::atomic<bool> deviceChanged{ false };

        struct AudioState {
            ma_node_graph graph{};
            ma_device device{};
            bool graphInitialized = false;
            bool deviceInitialized = false;
            // 장치 돌리기(앱 요청 E32): deviceWanted 이고 deviceSuspended 가 아닐 때만 돕니다. openPcmStream 이 아무 스레드에서나 오므로 잠금 아래.
            // 장치 스레드(dataCallback)는 이 잠금을 잡지 않습니다(멈춤이 그 콜백이 끝나기를 기다림).
            Mutex deviceLock;
            bool deviceWanted = false;      // 소리를 낸 적 있음(한 번 서면 그대로)
            bool deviceSuspended = false;   // 앱이 안 보임
            bool deviceRunning = false;
            float masterVolume = 1.0f;      // 장치를 다시 열 때 되돌림
#if defined(YR_PLATFORM_WINDOWS)
            TimePoint stoppedReopenAt{};    // 알림 없이 멈춘 장치를 마지막으로 다시 연 때(tick 스레드 전용)
            DefaultDeviceListener listener;
#endif
            bool backgroundPlayback = false;   // tick 스레드 전용
            uint32_t sampleRate = 0;
            uint64_t streamFrames = 0;                        // 스트리밍 링 버퍼 프레임 수
            Array<UniquePtr<Submix>> submixes;   // 노드 주소가 움직이면 안 되므로 각각 할당
            Array<UniquePtr<VoiceNode>> voices;
            Array<VoiceNode*> busy;                     // 그래프에 붙어 있는 음성
            Array<VoiceNode*> idle;                     // 다시 쓸 음성(초기화됐고 떨어져 있음)
            // PCM 스트림은 아무 스레드에서나 열고 놓으므로 잠금 아래 둡니다(앞의 칸들은 메인 스레드 전용).
            Mutex pcmLock;
            Array<UniquePtr<PcmNode>> pcmStreams;

            ~AudioState() {
#if defined(YR_PLATFORM_WINDOWS)
                listener.close();
#endif
                // 장치부터 멈춰 오디오 스레드가 그래프를 더 읽지 않게 한 뒤 노드를 내립니다.
                if (deviceInitialized) { ma_device_uninit(&device); }
                for (auto& p : pcmStreams) { destroyPcmNode(p.get()); }   // 놓지 않은 핸들: 이후 그 핸들은 아무것도 하지 않음
                for (auto& v : voices) { if (v->initialized) { ma_node_uninit(&v->base, nullptr); } }
                for (auto& s : submixes) { ma_node_uninit(&s->base, nullptr); }
                if (graphInitialized) { ma_node_graph_uninit(&graph, nullptr); }
            }
        };

        AudioState* state = nullptr;

        void dataCallback(ma_device* device, void* output, const void*, ma_uint32 frameCount) {
            auto s = static_cast<AudioState*>(device->pUserData);
#if defined(YR_PLATFORM_WEB) && !defined(MA_ENABLE_AUDIO_WORKLETS) && !defined(__EMSCRIPTEN_PTHREADS__)
            // 웹(ScriptProcessorNode)은 이 콜백이 메인 스레드에서 돕니다. 탭이 가려지면 rAF(collect)는 멈추지만 오디오는 계속 돌므로
            // 여기서도 채웁니다. 같은 스레드라 busy 목록을 봐도 안전합니다. AudioWorklet·pthread 로 가면 이 전제가 깨지므로 막아 둠.
            for (VoiceNode* v : s->busy) {
                if (v->stream) { fillStream(*v->stream); }
            }
#endif
            ma_node_graph_read_pcm_frames(&s->graph, output, frameCount, nullptr);
        }

        bool openDevice(AudioState* s) {
            ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
            cfg.playback.format = ma_format_f32;
            cfg.playback.channels = CHANNELS;
            cfg.sampleRate = s->sampleRate;
            cfg.dataCallback = dataCallback;
            cfg.pUserData = s;
            cfg.wasapi.noAutoStreamRouting = MA_TRUE;   // 장치가 바뀌면 reopenDevice(DefaultDeviceListener 머리말)
            s->deviceInitialized = ma_device_init(nullptr, &cfg, &s->device) == MA_SUCCESS;
            if (s->deviceInitialized) { ma_device_set_master_volume(&s->device, s->masterVolume); }
            return s->deviceInitialized;
        }

        /// 장치를 지금 깃발에 맞춰 돌리거나 멈춥니다. deviceLock 을 쥐고 부릅니다.
        void syncDevice(AudioState* s) {
            const bool want = s->deviceWanted && !s->deviceSuspended;
            if (want == s->deviceRunning) { return; }
            if (!want) {
                if (ma_device_stop(&s->device) != MA_SUCCESS) { LOGWITH("Failed to stop audio device"); }
                s->deviceRunning = false;
                return;
            }
            if (s->deviceInitialized && ma_device_start(&s->device) == MA_SUCCESS) {
                s->deviceRunning = true;
                return;
            }
            // 멈춰 있는 동안 출력 장치가 바뀌었으면(이어폰을 뽑는 등) 열어 둔 것이 못 쓰게 될 수 있으므로 새로 엽니다.
            if (s->deviceInitialized) {
                ma_device_uninit(&s->device);
                s->deviceInitialized = false;
            }
            if (openDevice(s) && ma_device_start(&s->device) == MA_SUCCESS) {
                s->deviceRunning = true;
                return;
            }
            LOGWITH("Failed to start audio device");   // 다음 play·openPcmStream 이 다시 시도
        }

        /// 열린 장치를 버리고 지금 기본 장치로 다시 엽니다. 그래프는 그대로라 소리가 이어집니다. 돌던 것이 아니면 다음에 돌릴 때 엽니다.
        /// 새 장치를 못 열면(출력 장치가 하나도 없음) 다음 알림이나 다음 play·openPcmStream 이 다시 시도합니다. deviceLock 을 쥐고 부릅니다.
        void reopenDevice(AudioState* s) {
            const TimePoint begin = TimePoint::now();
            if (s->deviceInitialized) {
                ma_device_uninit(&s->device);
                s->deviceInitialized = false;
            }
            s->deviceRunning = false;
            syncDevice(s);
            if (s->deviceRunning) { LOGWITH("Audio device reopened in", (TimePoint::now() - begin).milliseconds(), "ms"); }
        }

        /// 소리를 붙인 뒤 부릅니다(붙인 것의 첫 프레임부터 나게). 아무 스레드에서나.
        void wantDevice() {
            LockGuard<Mutex> lock(state->deviceLock);
            state->deviceWanted = true;
            syncDevice(state);
        }

        VoiceNode* acquireVoice() {
            if (!state->idle.empty()) {
                VoiceNode* v = state->idle.back();
                state->idle.popBack();
                return v;
            }
            auto v = makeUnique<VoiceNode>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &voiceVtable;
            cfg.pOutputChannels = &CHANNELS;
            // 만들 때는 아무 데도 붙지 않습니다. ma_node_init 은 출력 버스를 끝점에 붙이지 않습니다.
            if (ma_node_init(&state->graph, &cfg, nullptr, &v->base) != MA_SUCCESS) {
                LOGWITH("Failed to create voice node");
                return nullptr;
            }
            v->initialized = true;
            state->voices.pushBack(std::move(v));
            return state->voices.back().get();
        }

        /// 그래프에서 떼고 음원을 놓습니다. 떼기는 오디오 스레드가 이 노드를 다 읽을 때까지 기다리므로 이후 놓아도 안전합니다.
        void retire(VoiceNode* v) {
            ma_node_detach_output_bus(&v->base, 0);
            v->hold.reset();
            v->stream = nullptr;
            v->streamOwner.reset();
        }

        void removeBusy(VoiceNode* v) {
            auto& busy = state->busy;
            auto it = yr::find(busy.begin(), busy.end(), v);
            if (it != busy.end()) {
                *it = busy.back();
                busy.popBack();
            }
        }
    }

    // ---------------------------------------------------------------- Sound
    Sound::Sound() = default;
    Sound::Sound(const Sound&) = default;
    Sound::Sound(Sound&&) noexcept = default;
    Sound& Sound::operator=(const Sound&) = default;
    Sound& Sound::operator=(Sound&&) noexcept = default;
    Sound::~Sound() = default;

    Sound Sound::load(const char* assetPath, SoundStorage storage) {
        if (!state) { return {}; }
        if (storage == SoundStorage::STREAM) {
            // 머리만 확인합니다. 열 수 없는 파일을 재생 때가 아니라 지금 알리기 위함입니다.
            detail::OggStream::Info info;
            if (!detail::OggStream::probe(assetPath, &info)) { return {}; }
            auto data = makeShared<detail::SoundData>();
            data->storage = storage;
            data->frameCount = info.sampleRate ? info.frames * state->sampleRate / info.sampleRate : 0;
            data->path = assetPath;
            Sound s;
            s.data = std::move(data);
            return s;
        }
        Array<uint8_t> file = readAsset(assetPath);
        if (file.empty()) { return {}; }
        Sound s = decode(file.data(), file.size(), storage);
        if (!s) { LOGWITH("Failed to load sound:", assetPath); }
        return s;
    }

    Sound Sound::load(AssetType type, const char* path, SoundStorage storage) {
        if (!state) { return {}; }
        if (storage == SoundStorage::STREAM) {
            // 머리만 확인합니다(낱개 파일 판과 같음). 압축 영역이면 여기서 열기가 실패합니다.
            detail::OggStream::Info info;
            if (!detail::OggStream::probe(path, &info, &type)) { return {}; }
            auto data = makeShared<detail::SoundData>();
            data->storage = storage;
            data->frameCount = info.sampleRate ? info.frames * state->sampleRate / info.sampleRate : 0;
            data->path = path;
            data->packed = true;
            data->packType = type;
            Sound s;
            s.data = std::move(data);
            return s;
        }
        Array<uint8_t> file = readAsset(type, path);
        if (file.empty()) { return {}; }
        Sound s = decode(file.data(), file.size(), storage);
        if (!s) { LOGWITH("Failed to load sound:", uint32_t(type), path); }
        return s;
    }

    Sound Sound::decode(const void* bytes, size_t size, SoundStorage storage) {
        if (!state) { return {}; }
        if (storage == SoundStorage::STREAM || !bytes || size == 0 || size > size_t(INT32_MAX)) {
            LOGWITH("Sound::decode: STREAM or empty/too large data, size", size);
            return {};
        }
        int err = 0;
        stb_vorbis* vorbis = stb_vorbis_open_memory(static_cast<const unsigned char*>(bytes), static_cast<int>(size), &err, nullptr);
        if (!vorbis) {
            LOGWITH("Sound::decode: failed to open ogg vorbis, error", err);
            return {};
        }
        const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
        const uint64_t srcFrames = stb_vorbis_stream_length_in_samples(vorbis);
        Array<float> src(size_t(srcFrames) * info.channels);
        uint64_t got = 0;
        while (got < srcFrames) {
            const int n = stb_vorbis_get_samples_float_interleaved(vorbis, info.channels,
                src.data() + got * info.channels, static_cast<int>((srcFrames - got) * info.channels));
            if (n <= 0) { break; }
            got += uint64_t(n);
        }
        stb_vorbis_close(vorbis);
        if (got == 0) {
            LOGWITH("Sound::decode: empty ogg vorbis");
            return {};
        }

        // 그래프 레이트로 한 번에 바꿉니다. PCM 은 스테레오로, ADPCM 은 모노면 모노 그대로(3채널 이상은 스테레오로 내림).
        const ma_uint32 channels = (storage == SoundStorage::ADPCM && info.channels == 1) ? 1 : CHANNELS;
        const ma_uint64 dstFrames = ma_convert_frames(nullptr, 0, ma_format_f32, channels, state->sampleRate,
            src.data(), got, ma_format_f32, ma_uint32(info.channels), ma_uint32(info.sample_rate));
        if (dstFrames == 0) {
            LOGWITH("Sound::decode: failed to convert sound");
            return {};
        }
        Array<float> pcm(size_t(dstFrames) * channels);
        const ma_uint64 frames = ma_convert_frames(pcm.data(), dstFrames, ma_format_f32, channels, state->sampleRate,
            src.data(), got, ma_format_f32, ma_uint32(info.channels), ma_uint32(info.sample_rate));

        auto data = makeShared<detail::SoundData>();
        data->storage = storage;
        data->frameCount = frames;
        if (storage == SoundStorage::ADPCM) {
            data->adpcm = detail::adpcmEncode(pcm.data(), frames, channels);
            data->adpcmChannels = channels;
        }
        else {
            data->pcm = std::move(pcm);
        }

        Sound s;
        s.data = std::move(data);
        return s;
    }

    uint64_t Sound::frameCount() const {
        return data ? data->frameCount : 0;
    }

    // ---------------------------------------------------------------- Voice
    // 핸들 하나가 노드 하나를 끝까지 독점하므로(놓을 때까지 노드를 다시 쓰지 않음) 세대 번호가 필요 없습니다.
    // 오디오가 내려간 뒤(Audio::free)에는 노드가 이미 없으므로 아무것도 하지 않습니다.
    namespace {
        VoiceNode* nodeOf(void* handle) {
            return state ? static_cast<VoiceNode*>(handle) : nullptr;
        }
    }

    void Voice::disposeValue() {
        VoiceNode* v = nodeOf(get());
        if (!v) { return; }
        if (!v->finished) {
            retire(v);
            removeBusy(v);
        }
        v->owned = false;
        v->finished = false;
        state->idle.pushBack(v);
    }

    void Voice::stop() {
        VoiceNode* v = nodeOf(get());
        if (!v || v->finished) { return; }
        retire(v);
        removeBusy(v);
        v->finished = true;
    }

    bool Voice::isPlaying() const {
        const VoiceNode* v = nodeOf(get());
        return v && !v->finished && !v->done.load(std::memory_order_acquire);
    }

    void Voice::pause() {
        if (VoiceNode* v = nodeOf(get()); v && !v->finished) { ma_node_set_state(&v->base, ma_node_state_stopped); }
    }

    void Voice::resume() {
        if (VoiceNode* v = nodeOf(get()); v && !v->finished) { ma_node_set_state(&v->base, ma_node_state_started); }
    }

    bool Voice::isPaused() const {
        const VoiceNode* v = nodeOf(get());
        return v && !v->finished && ma_node_get_state(&v->base) == ma_node_state_stopped;
    }

    void Voice::setVolume(float volume) {
        if (VoiceNode* v = nodeOf(get())) { ma_node_set_output_bus_volume(&v->base, 0, volume); }
    }

    float Voice::volume() const {
        const VoiceNode* v = nodeOf(get());
        return v ? ma_node_get_output_bus_volume(&v->base, 0) : 0.0f;
    }

    void Voice::setSpeed(float speed, Interpolation interpolation) {
        VoiceNode* v = nodeOf(get());
        if (!v || v->finished || !(speed > 0.0f)) { return; }
        // 둘은 따로 읽히므로 한 처리 단위 동안 새 비율에 옛 보간 식이 섞일 수 있습니다(둘 다 유효한 값이라 무해).
        v->step.store(toStep(speed), std::memory_order_relaxed);
        v->interpolation.store(interpolation, std::memory_order_relaxed);
    }

    void Voice::setVirtual(bool on) {
        VoiceNode* v = nodeOf(get());
        if (!v || v->finished) { return; }
        if (on || !v->stream) {
            if (v->stream) { v->stream->virtualOn.store(on, std::memory_order_relaxed); }
            v->virtualOn.store(on, std::memory_order_release);
            return;
        }
        // 스트림을 풀 때: 채우는 쪽을 먼저 깨워 밀린 시간만큼 건너뛰고 채운 뒤에 소리를 냅니다.
        // 그 사이 오디오 스레드는 아직 virtual 이라 새로 채운 것을 흐른 시간만큼 넘기므로 위치가 어긋나지 않습니다.
        v->stream->virtualOn.store(false, std::memory_order_relaxed);
        fillStream(*v->stream);
        v->virtualOn.store(false, std::memory_order_release);
    }

    bool Voice::isVirtual() const {
        const VoiceNode* v = nodeOf(get());
        return v && v->virtualOn.load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- PcmStream
    // Voice 와 같이 Audio 가 내려간 뒤(state 가 없음)에는 아무것도 하지 않습니다. 노드는 그때 AudioState 가 내렸습니다.
    namespace {
        PcmNode* pcmOf(void* handle) {
            return state ? static_cast<PcmNode*>(handle) : nullptr;
        }
    }

    void PcmStream::disposeValue() {
        PcmNode* p = pcmOf(get());
        if (!p) { return; }
        destroyPcmNode(p);
        LockGuard<Mutex> lock(state->pcmLock);
        auto& list = state->pcmStreams;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].get() != p) { continue; }
            list[i] = std::move(list.back());
            list.popBack();
            break;
        }
    }

    uint32_t PcmStream::write(const void* data, uint32_t frames, uint32_t timeoutMs) {
        PcmNode* p = pcmOf(get());
        if (!p || !data || frames == 0) { return 0; }
        const uint8_t* in = static_cast<const uint8_t*>(data);
        uint64_t inLeft = frames;
        const TimePoint deadline = timeoutMs > 0 ? TimePoint::now() + Duration::ms(timeoutMs) : TimePoint();
        while (inLeft > 0) {
            const uint64_t w = p->written.load(std::memory_order_relaxed);
            const uint64_t space = p->capacity - (w - p->readPos.load(std::memory_order_acquire));
            if (space == 0) {
                if (timeoutMs == 0 || TimePoint::now() >= deadline) { break; }
                sleepFor(Duration::ms(1));
                continue;
            }
            const uint64_t slot = w % p->capacity;
            ma_uint64 inN = inLeft;
            ma_uint64 outN = yr::min(space, p->capacity - slot);   // 끝에서 감기 전까지
            if (ma_data_converter_process_pcm_frames(&p->converter, in, &inN, p->frames.data() + slot * CHANNELS, &outN) != MA_SUCCESS) {
                LOGWITH("PcmStream::write: conversion failed");
                break;
            }
            in += size_t(inN) * p->srcFrameBytes;
            inLeft -= inN;
            p->written.store(w + outN, std::memory_order_release);
            if (inN == 0 && outN == 0) { break; }   // 진전 없음(변환기가 멈춤): 들어간 만큼만
        }
        return uint32_t(frames - inLeft);
    }

    void PcmStream::flush() {
        PcmNode* p = pcmOf(get());
        if (!p) { return; }
        ma_data_converter_reset(&p->converter);   // 리샘플러에 남은 앞 원본도 버림
        p->flushMark.store(p->written.load(std::memory_order_relaxed), std::memory_order_release);
    }

    void PcmStream::pause() {
        if (PcmNode* p = pcmOf(get())) { ma_node_set_state(&p->base, ma_node_state_stopped); }
    }

    void PcmStream::resume() {
        if (PcmNode* p = pcmOf(get())) { ma_node_set_state(&p->base, ma_node_state_started); }
    }

    bool PcmStream::isPaused() const {
        const PcmNode* p = pcmOf(get());
        return p && ma_node_get_state(&p->base) == ma_node_state_stopped;
    }

    void PcmStream::setVolume(float volume) {
        if (PcmNode* p = pcmOf(get())) { ma_node_set_output_bus_volume(&p->base, 0, volume); }
    }

    float PcmStream::volume() const {
        const PcmNode* p = pcmOf(get());
        return p ? ma_node_get_output_bus_volume(&p->base, 0) : 0.0f;
    }

    uint64_t PcmStream::position() const {
        const PcmNode* p = pcmOf(get());
        if (!p) { return 0; }
        const uint64_t mark = p->flushMark.load(std::memory_order_acquire);
        const uint64_t rp = p->readPos.load(std::memory_order_acquire);
        if (rp <= mark) { return 0; }   // flush 뒤 오디오 스레드가 아직 건너뛰지 않음
        return (rp - mark) * p->srcRate / state->sampleRate;
    }

    uint64_t PcmStream::queuedFrames() const {
        const PcmNode* p = pcmOf(get());
        if (!p) { return 0; }
        const uint64_t mark = p->flushMark.load(std::memory_order_acquire);
        const uint64_t w = p->written.load(std::memory_order_acquire);
        const uint64_t rp = yr::max(p->readPos.load(std::memory_order_acquire), mark);
        return w > rp ? w - rp : 0;
    }

    // ---------------------------------------------------------------- Audio
    bool Audio::init(const AudioConfig& config) {
        if (state) { return true; }
        auto owner = makeUnique<AudioState>();
        AudioState* s = owner.get();
        s->sampleRate = config.sampleRate;
        s->streamFrames = yr::max<uint64_t>(1024, uint64_t(double(config.sampleRate) * config.streamBufferSeconds));

        ma_node_graph_config graphConfig = ma_node_graph_config_init(CHANNELS);
        if (ma_node_graph_init(&graphConfig, nullptr, &s->graph) != MA_SUCCESS) {
            LOGWITH("Failed to create audio node graph");
            return false;
        }
        s->graphInitialized = true;

        ma_node* endpoint = ma_node_graph_get_endpoint(&s->graph);
        for (uint32_t i = 0; i < config.submixCount; ++i) {
            auto m = makeUnique<Submix>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &submixVtable;
            cfg.pInputChannels = &CHANNELS;
            cfg.pOutputChannels = &CHANNELS;
            if (ma_node_init(&s->graph, &cfg, nullptr, &m->base) != MA_SUCCESS) {
                LOGWITH("Failed to create submix node", i);
                return false;
            }
            s->submixes.pushBack(std::move(m));
            ma_node_attach_output_bus(&s->submixes.back()->base, 0, endpoint, 0);
        }

        if (!openDevice(s)) {
            LOGWITH("Failed to open audio device");
            return false;
        }
#if defined(YR_PLATFORM_WEB)
        // 웹은 여기서 돌립니다: miniaudio 가 첫 손짓 때 '돌고 있는' 장치만 자동 재생 잠금을 풀고 그 뒤로는 듣지 않습니다.
        if (ma_device_start(&s->device) != MA_SUCCESS) {
            LOGWITH("Failed to start audio device");
            return false;
        }
        s->deviceWanted = true;
        s->deviceRunning = true;
#endif

        deviceChanged.store(false, std::memory_order_relaxed);
#if defined(YR_PLATFORM_WINDOWS)
        s->listener.open();
#endif
        state = owner.release();
        return true;
    }

    void Audio::setBackgroundPlayback(bool on) {
        if (state) { state->backgroundPlayback = on; }   // 반영은 다음 collect
    }

    bool detail::audioDeviceRunning() {
        if (!state) { return false; }
        LockGuard<Mutex> lock(state->deviceLock);
        return state->deviceRunning;
    }

    void detail::suspendAudioDevice(bool suspend) {
        if (!state) { return; }
        LockGuard<Mutex> lock(state->deviceLock);
        if (state->deviceSuspended == suspend) { return; }
        state->deviceSuspended = suspend;
        syncDevice(state);
    }

    void detail::audioDeviceChanged() {
        deviceChanged.store(true, std::memory_order_release);
        wakeNextTick(WakeReason::ENGINE);
        signalWindowEvents();
    }

    void Audio::collect() {
        if (!state) { return; }
        if (deviceChanged.load(std::memory_order_acquire)) {
            LockGuard<Mutex> lock(state->deviceLock);
            deviceChanged.store(false, std::memory_order_relaxed);   // 여는 동안 또 바뀌면 다음 tick 에 한 번 더
            reopenDevice(state);
        }
#if defined(YR_PLATFORM_WINDOWS)
        else {
            // 기본 장치는 그대로인데 스트림이 못 쓰게 됨(출력 형식을 바꾸는 등): 장치 스레드가 스스로 멈춤. 곧바로 또 멈추는 장치에 매 tick 매달리지 않게 1초에 한 번.
            LockGuard<Mutex> lock(state->deviceLock);
            if (state->deviceRunning && ma_device_get_state(&state->device) == ma_device_state_stopped
                && TimePoint::now() - state->stoppedReopenAt > Duration::s(1)) {
                state->stoppedReopenAt = TimePoint::now();
                reopenDevice(state);
            }
        }
#endif
#if defined(YR_PLATFORM_ANDROID)
        detail::suspendAudioDevice(detail::androidStopped() && !state->backgroundPlayback);
#endif
        auto& busy = state->busy;
        for (size_t i = 0; i < busy.size();) {
            VoiceNode* v = busy[i];
            if (!v->done.load(std::memory_order_acquire)) { ++i; continue; }
            retire(v);
            if (v->owned) { v->finished = true; }   // 핸들이 놓을 때까지 남겨 둠
            else { state->idle.pushBack(v); }
            busy[i] = busy.back();
            busy.popBack();
        }
        for (VoiceNode* v : busy) {
            if (v->stream) { fillStream(*v->stream); }
        }
    }

    void Audio::free() {
        delete state;
        state = nullptr;
    }

    Voice Audio::play(const Sound& sound, const PlayOptions& options) {
        if (!state || !sound || !(options.speed > 0.0f)) { return {}; }
        ma_node* target = nullptr;
        if (options.submix == MASTER) { target = ma_node_graph_get_endpoint(&state->graph); }
        else if (options.submix < state->submixes.size()) { target = &state->submixes[options.submix]->base; }
        else { return {}; }
        // 스트리밍은 파일을 열고 링 버퍼를 한 번 가득 채운 뒤 붙입니다.
        UniquePtr<StreamRing> ring;
        if (sound.data->storage == SoundStorage::STREAM) {
            ring = makeUnique<StreamRing>();
            const AssetType packType = sound.data->packType;
            if (!ring->source.open(sound.data->path.cStr(), state->sampleRate, sound.data->packed ? &packType : nullptr)) { return {}; }
            ring->length = sound.data->frameCount;
            ring->repeatsLeft = options.repeat;   // 처음 채우기 전에 정해야 짧은 파일도 반복됨
            ring->capacity = state->streamFrames;
            ring->frames.resize(size_t(ring->capacity) * CHANNELS);
            fillStream(*ring);
        }
        VoiceNode* v = acquireVoice();
        if (!v) { return {}; }
        v->streamOwner = std::move(ring);
        v->stream = v->streamOwner.get();
        v->hold = sound.data;
        v->sound = v->hold.get();
        v->pos = 0;
        v->frac = 0;
        v->fed = 0;
        v->endPos = NO_END;
        std::memset(v->hist, 0, sizeof(v->hist));   // 처음 앞(-1)은 무음
        v->cursor = 0;   // 0 에서 시작하므로 ADPCM 상태는 첫 블록 머리글에서 읽힘
        v->adpcmResync = false;
        v->repeatsLeft = options.repeat;
        v->step.store(toStep(options.speed), std::memory_order_relaxed);
        v->interpolation.store(options.interpolation, std::memory_order_relaxed);
        v->done.store(false, std::memory_order_relaxed);
        v->virtualOn.store(false, std::memory_order_relaxed);
        v->owned = !options.fireAndForget;
        v->finished = false;
        // 다시 쓰는 노드일 수 있으므로 핸들로 바꿨던 것을 되돌립니다. 떼어진 노드라 오디오 스레드가 보지 않습니다.
        ma_node_set_output_bus_volume(&v->base, 0, 1.0f);
        ma_node_set_state(&v->base, ma_node_state_started);
        // 붙이는 순간부터 오디오 스레드가 읽습니다. 위의 쓰기는 붙이기의 원자 연산이 내보냅니다.
        if (ma_node_attach_output_bus(&v->base, 0, target, 0) != MA_SUCCESS) {
            LOGWITH("Failed to attach voice to submix", options.submix);
            retire(v);
            v->owned = false;
            state->idle.pushBack(v);
            return {};
        }
        state->busy.pushBack(v);
        wantDevice();
        return options.fireAndForget ? Voice() : Voice(v);
    }

    PcmStream Audio::openPcmStream(const PcmStreamOptions& options) {
        if (!state || options.sampleRate == 0 || options.channels == 0) { return {}; }
        ma_node* target = nullptr;
        if (options.submix == MASTER) { target = ma_node_graph_get_endpoint(&state->graph); }
        else if (options.submix < state->submixes.size()) { target = &state->submixes[options.submix]->base; }
        else { return {}; }
        const bool s16 = options.format == PcmFormat::S16;
        auto node = makeUnique<PcmNode>();
        PcmNode* p = node.get();
        p->srcRate = options.sampleRate;
        p->srcFrameBytes = options.channels * (s16 ? 2u : 4u);
        p->capacity = options.bufferSeconds > 0.0f
            ? yr::max<uint64_t>(1024, uint64_t(double(state->sampleRate) * options.bufferSeconds))
            : state->streamFrames;
        p->frames.resize(size_t(p->capacity) * CHANNELS);
        const ma_data_converter_config conv = ma_data_converter_config_init(s16 ? ma_format_s16 : ma_format_f32, ma_format_f32,
            options.channels, CHANNELS, options.sampleRate, state->sampleRate);
        if (ma_data_converter_init(&conv, nullptr, &p->converter) != MA_SUCCESS) {
            LOGWITH("openPcmStream: failed to create converter, rate", options.sampleRate, "channels", options.channels);
            return {};
        }
        p->converterInitialized = true;
        ma_node_config cfg = ma_node_config_init();
        cfg.vtable = &pcmVtable;
        cfg.pOutputChannels = &CHANNELS;
        if (ma_node_init(&state->graph, &cfg, nullptr, &p->base) != MA_SUCCESS) {
            LOGWITH("openPcmStream: failed to create node");
            destroyPcmNode(p);
            return {};
        }
        p->nodeInitialized = true;
        // 붙이는 순간부터 오디오 스레드가 읽습니다(빈 링이라 무음). 위의 쓰기는 붙이기의 원자 연산이 내보냅니다.
        if (ma_node_attach_output_bus(&p->base, 0, target, 0) != MA_SUCCESS) {
            LOGWITH("openPcmStream: failed to attach to submix", options.submix);
            destroyPcmNode(p);
            return {};
        }
        {
            LockGuard<Mutex> lock(state->pcmLock);
            state->pcmStreams.pushBack(std::move(node));
        }
        wantDevice();
        return PcmStream(p);
    }

    uint32_t Audio::submixCount() {
        return state ? static_cast<uint32_t>(state->submixes.size()) : 0;
    }

    void Audio::setSubmixVolume(uint32_t submix, float volume) {
        if (!state || submix >= state->submixes.size()) { return; }
        ma_node_set_output_bus_volume(&state->submixes[submix]->base, 0, volume);
    }

    float Audio::submixVolume(uint32_t submix) {
        if (!state || submix >= state->submixes.size()) { return 0.0f; }
        return ma_node_get_output_bus_volume(&state->submixes[submix]->base, 0);
    }

    void Audio::setMasterVolume(float volume) {
        if (!state) { return; }
        LockGuard<Mutex> lock(state->deviceLock);
        state->masterVolume = volume;
        if (state->deviceInitialized) { ma_device_set_master_volume(&state->device, volume); }
    }

    float Audio::masterVolume() {
        if (!state) { return 0.0f; }
        LockGuard<Mutex> lock(state->deviceLock);
        return state->masterVolume;
    }

    uint32_t Audio::sampleRate() {
        return state ? state->sampleRate : 0;
    }
}
