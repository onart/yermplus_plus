#include "yr_ogg_stream.h"
#include "../core/yr_log.h"
#include "../platform/yr_file.h"

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include "../core/yr_algorithm.h"
#include <cstring>
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_array.h"

namespace yr::detail {

    namespace {
        constexpr size_t READ_CHUNK = 16 * 1024;
        constexpr ma_uint32 OUT_CHANNELS = 2;
        /// 이보다 멀리(원본 샘플) 건너뛸 때만 페이지 단위로 넘깁니다. 가까우면 풀어서 버리는 편이 쌉니다.
        constexpr uint64_t PAGE_SKIP_MIN = 16384;
        /// 페이지로 넘길 때 목표보다 이만큼 앞에서 멈춥니다. 재동기화 뒤 겹침용으로 버려지는 첫 패킷(최대 블록 8192 의 절반)을 덮습니다.
        constexpr uint64_t PAGE_SKIP_MARGIN = 4096;

        /// 파일 끝 쪽의 마지막 ogg 페이지에서 granule 위치(= 전체 샘플 수)를 읽습니다. 못 찾으면 0.
        uint64_t lastGranule(AssetStream& file) {
            const int64_t size = file.size();
            const int64_t tail = yr::min<int64_t>(size, 64 * 1024);
            Array<uint8_t> buf(static_cast<size_t>(tail));
            if (tail < 27 || !file.seek(size - tail) || file.read(buf.data(), buf.size()) != buf.size()) { return 0; }
            for (size_t i = buf.size() - 27 + 1; i-- > 0;) {
                if (std::memcmp(buf.data() + i, "OggS", 4) != 0 || buf[i + 4] != 0) { continue; }
                uint64_t g = 0;
                for (int b = 7; b >= 0; --b) { g = (g << 8) | buf[i + 6 + b]; }
                if (g != ~uint64_t(0)) { return g; }
            }
            return 0;
        }
    }

    struct OggStream::Impl {
        String path;
        bool packed = false;
        AssetType packType{};
        uint32_t outRate = 0;
        uint32_t srcRate = 0;
        AssetStream file;
        stb_vorbis* vorbis = nullptr;
        Array<uint8_t> in;         // 아직 vorbis 에 넘기지 않은 파일 바이트 [inBegin, inEnd)
        size_t inBegin = 0, inEnd = 0;
        Array<float> decoded;      // 원본 채널 인터리브, 변환기에 아직 안 넘긴 [decodedOffset, decodedFrames)
        uint64_t decodedOffset = 0, decodedFrames = 0;
        // 원본 샘플 위치. chunkStart 는 decoded[0] 의 위치, srcNext 는 다음에 풀릴 샘플의 위치.
        // 페이지 단위로 넘긴 직후에는 모르다가(positionKnown = false) stb 가 알려 주면 다시 맞춥니다.
        uint64_t chunkStart = 0, srcNext = 0;
        bool positionKnown = true;
        uint64_t outPosition = 0;
        uint32_t channels = 0;
        ma_data_converter converter{};
        bool converterInitialized = false;
        bool ended = false;

        ~Impl() {
            if (converterInitialized) { ma_data_converter_uninit(&converter, nullptr); }
            if (vorbis) { stb_vorbis_close(vorbis); }
        }

        /// 파일에서 더 읽어 in 에 붙입니다. 파일 끝이면 false.
        bool readMore() {
            if (inBegin > 0) {
                std::memmove(in.data(), in.data() + inBegin, inEnd - inBegin);
                inEnd -= inBegin;
                inBegin = 0;
            }
            if (in.size() - inEnd < READ_CHUNK) { in.resize(inEnd + READ_CHUNK); }
            const size_t got = file.read(in.data() + inEnd, in.size() - inEnd);
            inEnd += got;
            return got > 0;
        }

        /// in 에 [inBegin, inBegin + n) 이 다 들어오게 합니다. 파일이 모자라면 false.
        bool ensure(size_t n) {
            while (inEnd - inBegin < n) {
                if (!readMore()) { return false; }
            }
            return true;
        }

        /// 다음에 vorbis 에 넘길 바이트의 파일 위치.
        int64_t readPosition() const {
            return file.tell() - int64_t(inEnd - inBegin);
        }

        /// 읽기 위치를 파일의 pos 로 옮기고 버퍼를 비웁니다.
        bool seekTo(int64_t pos) {
            inBegin = inEnd = 0;
            return file.seek(pos);
        }

        /// 읽기 위치를 n 바이트 앞으로. 버퍼를 넘는 몫은 파일에서 바로 건너뜁니다.
        bool advance(uint64_t n) {
            const uint64_t buffered = inEnd - inBegin;
            if (n <= buffered) {
                inBegin += size_t(n);
                return true;
            }
            return seekTo(readPosition() + int64_t(n));
        }

        /// vorbis 프레임 하나를 decoded 에 풉니다. 끝이면 false.
        bool decodeMore() {
            for (;;) {
                int ch = 0, samples = 0;
                float** pcm = nullptr;
                const int used = stb_vorbis_decode_frame_pushdata(vorbis, in.data() + inBegin, int(inEnd - inBegin), &ch, &pcm, &samples);
                inBegin += size_t(used);
                if (samples > 0) {
                    decoded.resize(size_t(samples) * channels);
                    for (int i = 0; i < samples; ++i) {
                        for (uint32_t c = 0; c < channels; ++c) { decoded[size_t(i) * channels + c] = pcm[c][i]; }
                    }
                    decodedOffset = 0;
                    decodedFrames = uint64_t(samples);
                    if (!positionKnown) {
                        // stb 는 "다음에 풀릴 샘플의 위치"를 알려 줍니다. 페이지를 지나야 알게 되므로 모르면 다음 프레임에서 다시.
                        const int next = stb_vorbis_get_sample_offset(vorbis);
                        if (next >= 0) {
                            srcNext = uint64_t(next);
                            positionKnown = true;
                        }
                    }
                    else {
                        srcNext += uint64_t(samples);
                    }
                    chunkStart = srcNext - uint64_t(samples);
                    return true;
                }
                // 소비만 하고 출력이 없는 경우(첫 패킷 등)는 계속, 아무것도 못 했으면 더 읽음
                if (used == 0 && !readMore()) { return false; }
            }
        }

        /// granule 이 limit 보다 작은 페이지들을 머리만 읽고 건너뛴 뒤, **마지막으로 건너뛴 페이지의 시작**으로 돌아갑니다.
        /// stb 는 재동기화 때 처음 받은 페이지를 버리고 그 다음 페이지부터 풀기 때문에(첫 패킷은 겹침용으로 한 번 더 버림),
        /// 이렇게 해야 풀기가 그 페이지의 끝(granule < limit)에서 시작해 목표를 넘지 않습니다.
        /// 넘길 페이지가 없으면 읽기 위치를 처음대로 돌려놓고 false(디코더 상태를 건드리지 않음).
        /// 패킷 중간에서 시작할 수 있으므로 먼저 다음 페이지 머리("OggS")를 찾습니다.
        bool skipPagesBefore(uint64_t limit) {
            const int64_t start = readPosition();
            int64_t lastSkipped = -1;
            for (;;) {
                if (!ensure(27)) { break; }
                const uint8_t* b = in.data() + inBegin;
                const size_t avail = inEnd - inBegin;
                size_t at = 0;
                while (at + 4 <= avail && std::memcmp(b + at, "OggS", 4) != 0) { ++at; }
                if (at + 4 > avail) {   // 버퍼 안에 없음: 꼬리 3바이트만 남기고 더 읽음
                    inBegin += avail - 3;
                    if (!readMore()) { break; }
                    continue;
                }
                inBegin += at;
                if (!ensure(27)) { break; }
                const size_t segments = in[inBegin + 26];
                if (!ensure(27 + segments)) { break; }
                const uint8_t* h = in.data() + inBegin;
                uint64_t granule = 0;
                for (int i = 7; i >= 0; --i) { granule = (granule << 8) | h[6 + i]; }
                if (granule != ~uint64_t(0) && granule >= limit) { break; }
                uint64_t body = 0;
                for (size_t i = 0; i < segments; ++i) { body += h[27 + i]; }
                lastSkipped = readPosition();
                if (!advance(27 + segments + body)) { break; }
            }
            seekTo(lastSkipped >= 0 ? lastSkipped : start);
            return lastSkipped >= 0;
        }

        void resetDecoded() {
            decodedOffset = decodedFrames = 0;
        }
    };

    OggStream::OggStream() = default;
    OggStream::~OggStream() = default;

    bool OggStream::probe(const char* assetPath, Info* info, const AssetType* packType) {
        OggStream s;
        if (!s.open(assetPath, 48000, packType)) { return false; }
        info->channels = s.impl->channels;
        info->sampleRate = s.impl->srcRate;
        info->frames = lastGranule(s.impl->file);
        return true;
    }

    bool OggStream::open(const char* assetPath, uint32_t outRate, const AssetType* packType) {
        impl.reset();
        auto p = makeUnique<Impl>();
        p->path = assetPath;
        p->outRate = outRate;
        p->packed = packType != nullptr;
        if (packType) { p->packType = *packType; }
        p->file = packType ? AssetStream::open(*packType, assetPath) : AssetStream::open(assetPath);
        if (!p->file) { return false; }
        // 머리 패킷 셋이 다 들어올 때까지 읽어 가며 엽니다.
        for (;;) {
            if (!p->readMore()) {
                LOGWITH("Failed to open ogg vorbis stream (truncated):", assetPath);
                return false;
            }
            int used = 0, err = 0;
            p->vorbis = stb_vorbis_open_pushdata(p->in.data(), int(p->inEnd), &used, &err, nullptr);
            if (p->vorbis) {
                p->inBegin = size_t(used);
                break;
            }
            if (err != VORBIS_need_more_data) {
                LOGWITH("Failed to open ogg vorbis stream:", assetPath, "error", err);
                return false;
            }
        }
        const stb_vorbis_info info = stb_vorbis_get_info(p->vorbis);
        p->channels = uint32_t(info.channels);
        p->srcRate = uint32_t(info.sample_rate);

        ma_data_converter_config cfg = ma_data_converter_config_init(ma_format_f32, ma_format_f32,
            ma_uint32(info.channels), OUT_CHANNELS, ma_uint32(info.sample_rate), outRate);
        // PCM·ADPCM 을 불러올 때 쓰는 ma_convert_frames 와 같은 필터 차수(그쪽이 MA_DEFAULT_RESAMPLER_LPF_ORDER = 4 로 올림,
        // 구현부 전용 매크로라 값으로 적음). 기본값(1)이면 보유 방식에 따라 소리가 달라집니다.
        cfg.resampling.linear.lpfOrder = 4;
        if (ma_data_converter_init(&cfg, nullptr, &p->converter) != MA_SUCCESS) {
            LOGWITH("Failed to create stream converter:", assetPath);
            return false;
        }
        p->converterInitialized = true;
        impl = std::move(p);
        return true;
    }

    bool OggStream::restart() {
        if (!impl) { return false; }
        const String path = impl->path.clone();
        const uint32_t outRate = impl->outRate;
        const AssetType packType = impl->packType;
        return open(path.cStr(), outRate, impl->packed ? &packType : nullptr);
    }

    uint64_t OggStream::read(float* out, uint64_t frames) {
        if (!impl || impl->ended) { return 0; }
        Impl& p = *impl;
        uint64_t total = 0;
        while (total < frames) {
            if (p.decodedOffset == p.decodedFrames && !p.decodeMore()) {
                p.ended = true;
                break;
            }
            ma_uint64 inFrames = p.decodedFrames - p.decodedOffset;
            ma_uint64 outFrames = frames - total;
            if (ma_data_converter_process_pcm_frames(&p.converter, p.decoded.data() + p.decodedOffset * p.channels, &inFrames,
                    out + total * OUT_CHANNELS, &outFrames) != MA_SUCCESS) {
                p.ended = true;
                break;
            }
            p.decodedOffset += inFrames;
            total += outFrames;
            if (inFrames == 0 && outFrames == 0) { break; }   // 진전이 없으면 다음 호출로
        }
        p.outPosition += total;
        return total;
    }

    void OggStream::skip(uint64_t frames) {
        if (!impl || impl->ended || frames == 0) { return; }
        Impl& p = *impl;
        p.outPosition += frames;
        // 출력 프레임을 원본 샘플로. 변환기의 몇 프레임 지연은 무시합니다(건너뛴 뒤 변환기를 비우므로).
        const uint64_t srcSkip = (frames * p.srcRate + p.outRate / 2) / p.outRate;
        const uint64_t target = p.chunkStart + p.decodedOffset + srcSkip;
        ma_data_converter_reset(&p.converter);
        if (target < p.chunkStart + p.decodedFrames) {
            p.decodedOffset = target - p.chunkStart;
            return;
        }
        p.resetDecoded();
        if (target - p.srcNext > PAGE_SKIP_MIN && p.skipPagesBefore(target - PAGE_SKIP_MARGIN)) {
            stb_vorbis_flush_pushdata(p.vorbis);
            p.positionKnown = false;
        }
        for (;;) {
            if (!p.decodeMore()) {
                p.ended = true;
                return;
            }
            if (!p.positionKnown) { continue; }   // 위치를 알 때까지 버림(목표보다 앞에서 멈췄으므로 지나치지 않음)
            if (p.chunkStart + p.decodedFrames > target) {
                p.decodedOffset = target > p.chunkStart ? target - p.chunkStart : 0;
                return;
            }
        }
    }

    uint64_t OggStream::position() const {
        return impl ? impl->outPosition : 0;
    }

    bool OggStream::ended() const {
        return !impl || impl->ended;
    }
}
