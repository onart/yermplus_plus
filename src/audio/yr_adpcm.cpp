#include "yr_adpcm.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace yr::detail {

    namespace {
        constexpr int8_t INDEX_TABLE[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

        constexpr int16_t STEP_TABLE[89] = {
            7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
            50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
            337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
            2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
            15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
        };

        using State = AdpcmState;

        /// 니블 하나를 반영해 상태를 옮깁니다. 인코더와 디코더가 같은 계산을 써야 어긋나지 않습니다.
        /// 차이값은 곱셈꼴((2m+1)·step/8). 고전 시프트 덧셈꼴보다 반올림이 덜하고 ffmpeg 의 IMA WAV 디코더와 같습니다.
        inline void step(State& s, int nibble) {
            const int delta = ((2 * (nibble & 7) + 1) * STEP_TABLE[s.index]) >> 3;
            s.predictor = std::clamp(s.predictor + ((nibble & 8) ? -delta : delta), -32768, 32767);
            s.index = std::clamp(s.index + INDEX_TABLE[nibble], 0, 88);
        }

        int encodeSample(State& s, int sample) {
            int diff = sample - s.predictor;
            int nibble = 0;
            if (diff < 0) { nibble = 8; diff = -diff; }
            int st = STEP_TABLE[s.index];
            if (diff >= st) { nibble |= 4; diff -= st; }
            st >>= 1;
            if (diff >= st) { nibble |= 2; diff -= st; }
            st >>= 1;
            if (diff >= st) { nibble |= 1; }
            step(s, nibble);
            return nibble;
        }

        /// 디코더(1/32768)와 같은 배율. +1.0 은 32767 로 자릅니다.
        int toS16(float f) {
            return std::clamp(static_cast<int>(std::lrint(f * 32768.0f)), -32768, 32767);
        }

        /// 첫 블록의 상태를 첫 샘플과 첫 차이에 맞춰 둡니다. 0 에서 시작하면 스텝이 커질 때까지 앞부분이 뭉개집니다.
        void initialStates(State (&states)[2], const float* pcm, uint64_t frames, uint32_t channels) {
            for (uint32_t c = 0; c < channels && frames > 0; ++c) {
                states[c].predictor = toS16(pcm[c]);
                const int diff = frames > 1 ? std::abs(toS16(pcm[channels + c]) - states[c].predictor) : 0;
                while (states[c].index < 88 && STEP_TABLE[states[c].index] < diff) { ++states[c].index; }
            }
        }
    }

    std::vector<uint8_t> adpcmEncode(const float* pcm, uint64_t frames, uint32_t channels) {
        const uint64_t blocks = (frames + ADPCM_BLOCK_FRAMES - 1) / ADPCM_BLOCK_FRAMES;
        std::vector<uint8_t> out(size_t(blocks) * adpcmBlockBytes(channels), 0);
        State states[2];
        initialStates(states, pcm, frames, channels);
        uint8_t* p = out.data();
        for (uint64_t b = 0; b < blocks; ++b) {
            const uint64_t first = b * ADPCM_BLOCK_FRAMES;
            for (uint32_t c = 0; c < channels; ++c) {
                State& s = states[c];
                const uint16_t pred = static_cast<uint16_t>(static_cast<int16_t>(s.predictor));
                p[0] = uint8_t(pred & 0xFF);
                p[1] = uint8_t(pred >> 8);
                p[2] = uint8_t(s.index);
                p[3] = 0;
                uint8_t* nibbles = p + 4;
                for (uint32_t i = 0; i < ADPCM_BLOCK_FRAMES; ++i) {
                    const uint64_t f = first + i;
                    const int sample = f < frames ? toS16(pcm[f * channels + c]) : 0;
                    const int n = encodeSample(s, sample);
                    nibbles[i >> 1] |= uint8_t((i & 1) ? (n << 4) : n);
                }
                p += 4 + ADPCM_BLOCK_FRAMES / 2;
            }
        }
        return out;
    }

    AdpcmLoss adpcmMeasureLoss(const float* pcm, uint64_t frames, uint32_t channels) {
        // adpcmEncode 와 같은 순서·같은 상태 전이를 밟되 바이트는 쓰지 않습니다. 인코더의 예측값이 곧 디코더 출력이므로
        // 따로 풀지 않고 그 자리에서 오차를 잽니다. 채운 꼬리는 재생되지 않으므로 세지 않습니다.
        constexpr double SCALE = 1.0 / 32768.0;
        State states[2];
        initialStates(states, pcm, frames, channels);
        double err = 0.0, sig = 0.0;
        for (uint64_t first = 0; first < frames; first += ADPCM_BLOCK_FRAMES) {
            const uint64_t end = std::min<uint64_t>(first + ADPCM_BLOCK_FRAMES, frames);
            for (uint32_t c = 0; c < channels; ++c) {
                State& s = states[c];
                for (uint64_t f = first; f < end; ++f) {
                    const float x = std::clamp(pcm[f * channels + c], -1.0f, 1.0f);
                    encodeSample(s, toS16(x));
                    const double d = double(s.predictor) * SCALE - x;
                    err += d * d;
                    sig += double(x) * x;
                }
            }
        }
        AdpcmLoss loss;
        const double n = double(frames) * channels;
        loss.mse = n > 0 ? err / n : 0.0;
        loss.snrDb = err > 0 ? 10.0 * std::log10(sig / err) : INFINITY;
        return loss;
    }

    void adpcmDecodeStereo(const uint8_t* block, uint32_t channels, uint32_t from, uint32_t count, AdpcmState* states, float* out) {
        constexpr float SCALE = 1.0f / 32768.0f;
        for (uint32_t c = 0; c < channels; ++c) {
            const uint8_t* p = block + size_t(c) * (4 + ADPCM_BLOCK_FRAMES / 2);
            State s = states[c];
            if (from == 0) {
                s.predictor = static_cast<int16_t>(uint16_t(p[0]) | uint16_t(p[1]) << 8);
                s.index = std::min<int>(p[2], 88);
            }
            const uint8_t* nibbles = p + 4;
            float* o = out;
            for (uint32_t i = from; i < from + count; ++i, o += 2) {
                const uint8_t byte = nibbles[i >> 1];
                step(s, (i & 1) ? (byte >> 4) : (byte & 0x0F));
                const float v = float(s.predictor) * SCALE;
                if (channels == 1) {
                    o[0] = v;
                    o[1] = v;
                }
                else {
                    o[c] = v;
                }
            }
            states[c] = s;
        }
    }

    void adpcmSeek(const uint8_t* block, uint32_t channels, uint32_t to, AdpcmState* states) {
        for (uint32_t c = 0; c < channels; ++c) {
            const uint8_t* p = block + size_t(c) * (4 + ADPCM_BLOCK_FRAMES / 2);
            State s;
            s.predictor = static_cast<int16_t>(uint16_t(p[0]) | uint16_t(p[1]) << 8);
            s.index = std::min<int>(p[2], 88);
            const uint8_t* nibbles = p + 4;
            for (uint32_t i = 0; i < to; ++i) {
                const uint8_t byte = nibbles[i >> 1];
                step(s, (i & 1) ? (byte >> 4) : (byte & 0x0F));
            }
            states[c] = s;
        }
    }
}
