#ifndef YR_ADPCM_H_
#define YR_ADPCM_H_

// IMA ADPCM. 오디오 내부 전용(SoundStorage::ADPCM 보유)입니다. 파일 형식(WAV)과는 무관한 우리만의 블록 배치입니다.
//
// 블록 하나 = ADPCM_BLOCK_FRAMES 프레임. 채널마다 [머리글 4바이트][니블 BLOCK_FRAMES/2 바이트] 가 차례로 놓입니다.
//   머리글: 블록 첫 샘플 직전의 예측값(int16, 리틀 엔디언), 스텝 인덱스(uint8), 예비(0)
//   니블:   샘플 i 는 바이트 i/2 의 아래(짝수)·위(홀수) 4비트
// 블록마다 상태를 다시 적으므로 블록 단위로 어디서든 풀 수 있고 오차가 블록을 넘어 쌓이지 않습니다.
// 마지막 블록의 남는 자리는 무음으로 채웁니다.

#include <cstddef>
#include <cstdint>
#include "../core/yr_array.h"

namespace yr::detail {

    constexpr uint32_t ADPCM_BLOCK_FRAMES = 1024;

    /// 채널 하나의 디코드 상태. 블록 머리글에 적히는 값이자, 블록 중간에서 이어 풀 때 들고 있는 값입니다.
    struct AdpcmState {
        int32_t predictor = 0;
        int32_t index = 0;
    };

    constexpr size_t adpcmBlockBytes(uint32_t channels) {
        return size_t(channels) * (4 + ADPCM_BLOCK_FRAMES / 2);
    }

    /// 인터리브 float PCM(frames × channels, [-1, 1]) 을 블록들로 압축합니다.
    Array<uint8_t> adpcmEncode(const float* pcm, uint64_t frames, uint32_t channels);

    /// PCM → ADPCM 손실. 원본은 [-1, 1] 로 자른 값 기준이고, 채운 꼬리는 세지 않습니다.
    struct AdpcmLoss {
        double mse = 0.0;     ///< 샘플(프레임 × 채널)당 평균 제곱 오차, float 배율
        double snrDb = 0.0;   ///< 10·log10(신호 제곱합 / 오차 제곱합). 오차가 0 이면 무한대
    };

    /// adpcmEncode 와 같은 인코딩을 돌려 손실만 잽니다(출력은 만들지 않음).
    AdpcmLoss adpcmMeasureLoss(const float* pcm, uint64_t frames, uint32_t channels);

    /// 블록의 [from, from + count) 프레임을 스테레오 인터리브 float(count × 2) 로 풉니다. channels 는 1 또는 2, 모노는 양쪽에 같은 값.
    /// ADPCM 은 앞 샘플의 상태를 이어받아야 풀리므로, from 이 0 이면 머리글에서 상태를 읽고 아니면 states 를 이어받습니다.
    /// 끝나면 states(channels 개)를 갱신합니다. 즉 한 블록은 0 부터 차례로 나눠 풀어야 합니다. from + count ≤ ADPCM_BLOCK_FRAMES.
    void adpcmDecodeStereo(const uint8_t* block, uint32_t channels, uint32_t from, uint32_t count, AdpcmState* states, float* out);

    /// 블록 머리글에서 시작해 to 프레임 직전까지 상태만 굴려 states 에 둡니다(출력 없음).
    /// 블록 중간으로 뛰어든 뒤 adpcmDecodeStereo(from = to) 로 이어 풀 수 있게 합니다. to < ADPCM_BLOCK_FRAMES.
    void adpcmSeek(const uint8_t* block, uint32_t channels, uint32_t to, AdpcmState* states);
}

#endif // YR_ADPCM_H_
