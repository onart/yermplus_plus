#include "yr_ogg_stream.h"
#include "../core/yr_log.h"
#include "../platform/yr_file.h"

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include <algorithm>
#include <cstring>
#include <vector>

namespace yr::detail {

    namespace {
        constexpr size_t READ_CHUNK = 16 * 1024;
        constexpr ma_uint32 OUT_CHANNELS = 2;

        /// 파일 끝 쪽의 마지막 ogg 페이지에서 granule 위치(= 전체 샘플 수)를 읽습니다. 못 찾으면 0.
        uint64_t lastGranule(AssetStream& file) {
            const int64_t size = file.size();
            const int64_t tail = std::min<int64_t>(size, 64 * 1024);
            std::vector<uint8_t> buf(static_cast<size_t>(tail));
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
        AssetStream file;
        stb_vorbis* vorbis = nullptr;
        std::vector<uint8_t> in;         // 아직 vorbis 에 넘기지 않은 파일 바이트 [inBegin, inEnd)
        size_t inBegin = 0, inEnd = 0;
        std::vector<float> decoded;      // 원본 채널 인터리브, 변환기에 아직 안 넘긴 [decodedOffset, decodedFrames)
        uint64_t decodedOffset = 0, decodedFrames = 0;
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
                    return true;
                }
                // 소비만 하고 출력이 없는 경우(첫 패킷 등)는 계속, 아무것도 못 했으면 더 읽음
                if (used == 0 && !readMore()) { return false; }
            }
        }
    };

    OggStream::OggStream() = default;
    OggStream::~OggStream() = default;

    bool OggStream::probe(const char* assetPath, Info* info) {
        OggStream s;
        if (!s.open(assetPath, 48000)) { return false; }
        info->channels = s.impl->channels;
        info->sampleRate = stb_vorbis_get_info(s.impl->vorbis).sample_rate;
        info->frames = lastGranule(s.impl->file);
        return true;
    }

    bool OggStream::open(const char* assetPath, uint32_t outRate) {
        auto p = std::make_unique<Impl>();
        p->file = AssetStream::open(assetPath);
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
        return total;
    }

    bool OggStream::ended() const {
        return !impl || impl->ended;
    }
}
