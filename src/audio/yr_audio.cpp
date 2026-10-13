#include "yr_audio.h"
#include "yr_adpcm.h"
#include "yr_ogg_stream.h"
#include "../core/yr_log.h"
#include "../platform/yr_file.h"

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {

    namespace detail {
        /// 음원. storage 에 따라 해당 칸만 찹니다. PCM·ADPCM 은 그래프 샘플레이트로 바꿔 둔 것입니다.
        struct SoundData {
            SoundStorage storage = SoundStorage::PCM;
            uint64_t frameCount = 0;
            std::vector<float> pcm;       // PCM: 스테레오 f32 인터리브
            std::vector<uint8_t> adpcm;   // ADPCM: yr_adpcm.h 의 블록들
            uint32_t adpcmChannels = 0;   // ADPCM: 1 또는 2
            std::string path;             // STREAM: 재생마다 여는 asset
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
            std::vector<float> frames;     // capacity × 스테레오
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
                const uint64_t part = std::min(space, r.capacity - slot);   // 끝에서 감기 전까지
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
        // 입력 0, 출력 1. 음원을 커서부터 내보내고, 끝나면(반복이 남지 않았으면) 무음을 내며 done 을 세웁니다.
        // STREAM 은 링 버퍼에서 읽습니다. 채워진 게 모자라면(채우는 쪽이 늦음) 모자란 만큼 무음을 내고 끝내지는 않습니다.
        // ADPCM 은 출력 버퍼에 바로 풉니다. 앞 샘플의 상태를 이어받아야 하므로 채널별 상태를 들고 다니며,
        // 블록 첫 프레임에서는 머리글에서 다시 읽습니다. virtual 로 블록 중간에 떨어지면 다음에 풀 때 머리글부터 상태만 굴려 맞춥니다.
        // virtual 동안은 풀지 않고 커서만 흐른 시간만큼 옮깁니다.
        // sound·cursor·adpcm·repeatsLeft 는 붙이기 전에 메인 스레드가 쓰고, 붙은 뒤에는 오디오 스레드만 씁니다.
        // 일시정지는 miniaudio 노드 상태(멈춤이면 처리 함수가 불리지 않아 시간도 멈춤)로 합니다.
        struct VoiceNode {
            ma_node_base base;   // 반드시 첫 멤버
            const detail::SoundData* sound = nullptr;
            uint64_t cursor = 0;
            detail::AdpcmState adpcm[2];
            bool adpcmResync = false;
            uint32_t repeatsLeft = 0;       // PCM·ADPCM 반복(STREAM 은 링의 것을 채우는 쪽이 씀)
            StreamRing* stream = nullptr;   // STREAM 일 때만
            std::atomic<bool> done{ false };
            std::atomic<bool> virtualOn{ false };
            // 메인 스레드 전용
            SharedPtr<detail::SoundData> hold;
            std::unique_ptr<StreamRing> streamOwner;
            bool initialized = false;
            bool owned = false;      // Voice 핸들이 쥐고 있음. 끝나도 핸들이 놓을 때까지 다시 쓰지 않음
            bool finished = false;   // 그래프에서 떼고 음원을 놓음(owned 일 때만 이 상태로 머묾)
        };

        /// 링 버퍼에서 최대 cap 프레임을 읽고 읽은 수를 돌려줍니다. 원본이 끝났고 다 읽었으면 *ended 를 세웁니다.
        ma_uint32 readStream(StreamRing& r, float* out, ma_uint32 cap, bool* ended) {
            const bool eof = r.eof.load(std::memory_order_acquire);   // written 보다 먼저: eof 를 봤으면 마지막 written 도 보임
            const uint64_t w = r.written.load(std::memory_order_acquire);
            const uint64_t rp = r.readPos.load(std::memory_order_relaxed);
            const ma_uint32 n = static_cast<ma_uint32>(std::min<uint64_t>(w - rp, cap));
            const uint64_t slot = rp % r.capacity;
            const uint64_t first = std::min<uint64_t>(n, r.capacity - slot);
            std::memcpy(out, r.frames.data() + slot * CHANNELS, size_t(first) * CHANNELS * sizeof(float));
            std::memcpy(out + first * CHANNELS, r.frames.data(), size_t(n - first) * CHANNELS * sizeof(float));
            r.readPos.store(rp + n, std::memory_order_release);
            *ended = eof && rp + n == w;
            return n;
        }

        /// virtual 동안: 버퍼에 있던 것은 소리 없이 넘기고 모자란 시간은 debt 로. 원본이 끝났고 다 넘겼으면 *ended.
        void passStream(StreamRing& r, ma_uint32 cap, bool* ended) {
            const bool eof = r.eof.load(std::memory_order_acquire);
            const uint64_t w = r.written.load(std::memory_order_acquire);
            const uint64_t rp = r.readPos.load(std::memory_order_relaxed);
            const uint64_t n = std::min<uint64_t>(w - rp, cap);
            r.readPos.store(rp + n, std::memory_order_release);
            *ended = eof && rp + n == w;
            if (n < cap && !*ended) { r.debt.fetch_add(cap - n, std::memory_order_release); }
        }

        /// n 프레임을 out 에 씁니다. n 은 남은 프레임 이하.
        void readAdpcm(VoiceNode* v, float* out, ma_uint32 n) {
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
                const ma_uint32 k = std::min<ma_uint32>(n, detail::ADPCM_BLOCK_FRAMES - offset);
                detail::adpcmDecodeStereo(block, s->adpcmChannels, offset, k, v->adpcm, out);
                out += size_t(k) * CHANNELS;
                v->cursor += k;
                n -= k;
            }
        }

        void voiceProcess(ma_node* node, const float**, ma_uint32*, float** out, ma_uint32* outCount) {
            VoiceNode* v = reinterpret_cast<VoiceNode*>(node);
            const detail::SoundData* s = v->sound;
            const ma_uint32 cap = *outCount;
            float* o = out[0];

            if (v->virtualOn.load(std::memory_order_acquire)) {
                std::memset(o, 0, size_t(cap) * CHANNELS * sizeof(float));
                if (s->storage == SoundStorage::STREAM) {
                    bool ended = false;
                    passStream(*v->stream, cap, &ended);
                    if (ended) { v->done.store(true, std::memory_order_release); }
                    return;
                }
                v->cursor += cap;
                v->adpcmResync = true;
                while (v->cursor >= s->frameCount) {
                    if (s->frameCount == 0 || !takeRepeat(&v->repeatsLeft)) {
                        v->cursor = s->frameCount;
                        v->done.store(true, std::memory_order_release);
                        break;
                    }
                    v->cursor -= s->frameCount;
                }
                return;
            }

            if (s->storage == SoundStorage::STREAM) {
                bool ended = false;
                const ma_uint32 n = readStream(*v->stream, o, cap, &ended);
                std::memset(o + size_t(n) * CHANNELS, 0, size_t(cap - n) * CHANNELS * sizeof(float));
                if (ended) { v->done.store(true, std::memory_order_release); }
                return;
            }

            ma_uint32 written = 0;
            while (written < cap) {
                const ma_uint32 n = static_cast<ma_uint32>(std::min<uint64_t>(s->frameCount - v->cursor, cap - written));
                if (s->storage == SoundStorage::ADPCM) {
                    readAdpcm(v, o + size_t(written) * CHANNELS, n);
                }
                else {
                    std::memcpy(o + size_t(written) * CHANNELS, s->pcm.data() + v->cursor * CHANNELS, size_t(n) * CHANNELS * sizeof(float));
                    v->cursor += n;
                }
                written += n;
                if (v->cursor < s->frameCount) { continue; }
                if (s->frameCount == 0 || !takeRepeat(&v->repeatsLeft)) { break; }
                v->cursor = 0;   // ADPCM 은 0 에서 머리글을 다시 읽음
            }
            if (written < cap) {
                std::memset(o + size_t(written) * CHANNELS, 0, size_t(cap - written) * CHANNELS * sizeof(float));
                v->done.store(true, std::memory_order_release);
            }
        }

        ma_node_vtable voiceVtable = { voiceProcess, nullptr, 0, 1, 0 };

        // ---------------------------------------------------------------- 상태
        struct AudioState {
            ma_node_graph graph{};
            ma_device device{};
            bool graphInitialized = false;
            bool deviceInitialized = false;
            uint32_t sampleRate = 0;
            uint64_t streamFrames = 0;                        // 스트리밍 링 버퍼 프레임 수
            std::vector<std::unique_ptr<Submix>> submixes;   // 노드 주소가 움직이면 안 되므로 각각 할당
            std::vector<std::unique_ptr<VoiceNode>> voices;
            std::vector<VoiceNode*> busy;                     // 그래프에 붙어 있는 음성
            std::vector<VoiceNode*> idle;                     // 다시 쓸 음성(초기화됐고 떨어져 있음)

            ~AudioState() {
                // 장치부터 멈춰 오디오 스레드가 그래프를 더 읽지 않게 한 뒤 노드를 내립니다.
                if (deviceInitialized) { ma_device_uninit(&device); }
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

        VoiceNode* acquireVoice() {
            if (!state->idle.empty()) {
                VoiceNode* v = state->idle.back();
                state->idle.pop_back();
                return v;
            }
            auto v = std::make_unique<VoiceNode>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &voiceVtable;
            cfg.pOutputChannels = &CHANNELS;
            // 만들 때는 아무 데도 붙지 않습니다. ma_node_init 은 출력 버스를 끝점에 붙이지 않습니다.
            if (ma_node_init(&state->graph, &cfg, nullptr, &v->base) != MA_SUCCESS) {
                LOGWITH("Failed to create voice node");
                return nullptr;
            }
            v->initialized = true;
            state->voices.push_back(std::move(v));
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
            auto it = std::find(busy.begin(), busy.end(), v);
            if (it != busy.end()) {
                *it = busy.back();
                busy.pop_back();
            }
        }
    }

    // ---------------------------------------------------------------- Sound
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
        std::vector<uint8_t> file = readAsset(assetPath);
        if (file.empty()) { return {}; }

        int err = 0;
        stb_vorbis* vorbis = stb_vorbis_open_memory(file.data(), static_cast<int>(file.size()), &err, nullptr);
        if (!vorbis) {
            LOGWITH("Failed to open ogg vorbis:", assetPath, "error", err);
            return {};
        }
        const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
        const uint64_t srcFrames = stb_vorbis_stream_length_in_samples(vorbis);
        std::vector<float> src(size_t(srcFrames) * info.channels);
        uint64_t got = 0;
        while (got < srcFrames) {
            const int n = stb_vorbis_get_samples_float_interleaved(vorbis, info.channels,
                src.data() + got * info.channels, static_cast<int>((srcFrames - got) * info.channels));
            if (n <= 0) { break; }
            got += uint64_t(n);
        }
        stb_vorbis_close(vorbis);
        if (got == 0) {
            LOGWITH("Empty ogg vorbis:", assetPath);
            return {};
        }

        // 그래프 레이트로 한 번에 바꿉니다. PCM 은 스테레오로, ADPCM 은 모노면 모노 그대로(3채널 이상은 스테레오로 내림).
        const ma_uint32 channels = (storage == SoundStorage::ADPCM && info.channels == 1) ? 1 : CHANNELS;
        const ma_uint64 dstFrames = ma_convert_frames(nullptr, 0, ma_format_f32, channels, state->sampleRate,
            src.data(), got, ma_format_f32, ma_uint32(info.channels), ma_uint32(info.sample_rate));
        if (dstFrames == 0) {
            LOGWITH("Failed to convert sound:", assetPath);
            return {};
        }
        std::vector<float> pcm(size_t(dstFrames) * channels);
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
        state->idle.push_back(v);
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

    // ---------------------------------------------------------------- Audio
    bool Audio::init(const AudioConfig& config) {
        if (state) { return true; }
        auto owner = std::make_unique<AudioState>();
        AudioState* s = owner.get();
        s->sampleRate = config.sampleRate;
        s->streamFrames = std::max<uint64_t>(1024, uint64_t(double(config.sampleRate) * config.streamBufferSeconds));

        ma_node_graph_config graphConfig = ma_node_graph_config_init(CHANNELS);
        if (ma_node_graph_init(&graphConfig, nullptr, &s->graph) != MA_SUCCESS) {
            LOGWITH("Failed to create audio node graph");
            return false;
        }
        s->graphInitialized = true;

        ma_node* endpoint = ma_node_graph_get_endpoint(&s->graph);
        for (uint32_t i = 0; i < config.submixCount; ++i) {
            auto m = std::make_unique<Submix>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &submixVtable;
            cfg.pInputChannels = &CHANNELS;
            cfg.pOutputChannels = &CHANNELS;
            if (ma_node_init(&s->graph, &cfg, nullptr, &m->base) != MA_SUCCESS) {
                LOGWITH("Failed to create submix node", i);
                return false;
            }
            s->submixes.push_back(std::move(m));
            ma_node_attach_output_bus(&s->submixes.back()->base, 0, endpoint, 0);
        }

        ma_device_config deviceConfig = ma_device_config_init(ma_device_type_playback);
        deviceConfig.playback.format = ma_format_f32;
        deviceConfig.playback.channels = CHANNELS;
        deviceConfig.sampleRate = config.sampleRate;
        deviceConfig.dataCallback = dataCallback;
        deviceConfig.pUserData = s;
        if (ma_device_init(nullptr, &deviceConfig, &s->device) != MA_SUCCESS) {
            LOGWITH("Failed to open audio device");
            return false;
        }
        s->deviceInitialized = true;
        if (ma_device_start(&s->device) != MA_SUCCESS) {
            LOGWITH("Failed to start audio device");
            return false;
        }

        state = owner.release();
        return true;
    }

    void Audio::collect() {
        if (!state) { return; }
        auto& busy = state->busy;
        for (size_t i = 0; i < busy.size();) {
            VoiceNode* v = busy[i];
            if (!v->done.load(std::memory_order_acquire)) { ++i; continue; }
            retire(v);
            if (v->owned) { v->finished = true; }   // 핸들이 놓을 때까지 남겨 둠
            else { state->idle.push_back(v); }
            busy[i] = busy.back();
            busy.pop_back();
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
        if (!state || !sound) { return {}; }
        ma_node* target = nullptr;
        if (options.submix == MASTER) { target = ma_node_graph_get_endpoint(&state->graph); }
        else if (options.submix < state->submixes.size()) { target = &state->submixes[options.submix]->base; }
        else { return {}; }
        // 스트리밍은 파일을 열고 링 버퍼를 한 번 가득 채운 뒤 붙입니다.
        std::unique_ptr<StreamRing> ring;
        if (sound.data->storage == SoundStorage::STREAM) {
            ring = std::make_unique<StreamRing>();
            if (!ring->source.open(sound.data->path.c_str(), state->sampleRate)) { return {}; }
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
        v->cursor = 0;   // 0 에서 시작하므로 ADPCM 상태는 첫 블록 머리글에서 읽힘
        v->adpcmResync = false;
        v->repeatsLeft = options.repeat;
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
            state->idle.push_back(v);
            return {};
        }
        state->busy.push_back(v);
        return options.fireAndForget ? Voice() : Voice(v);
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
        if (state) { ma_device_set_master_volume(&state->device, volume); }
    }

    float Audio::masterVolume() {
        float v = 0.0f;
        if (state) { ma_device_get_master_volume(&state->device, &v); }
        return v;
    }

    uint32_t Audio::sampleRate() {
        return state ? state->sampleRate : 0;
    }
}
