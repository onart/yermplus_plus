#ifndef YR_SPEECH_SYNTH_H_
#define YR_SPEECH_SYNTH_H_

// 목소리 합성기(spec-67 VW1, 빌드 옵션 YERM_VOICE). 음소 열과 목소리 설정으로 모노 f32 PCM 을 냅니다. 오디오 모듈과 무관합니다.
//
// 층 둘:
//   ① 음소 열 → 시간에 따른 매개값. start() 가 음소마다 공명 주파수·성대 세기·잡음 세기 등의 꺾은점을 채널에 적습니다.
//   ② 매개값 → 파형. render() 가 1 ms 마다 채널을 읽어 필터 계수를 새로 셈하고, 샘플마다 성대 소리·숨·갈이 잡음을 냅니다.
//      성대 소리와 숨은 공명 필터를 줄지어, 갈이는 띠 필터 둘을 나란히 지납니다(Klatt 1980 의 직렬/병렬 꼴).
//
// 1 ms 는 부르는 크기가 아니라 합성기 자신의 샘플 수로 세므로, 몇 프레임씩 끊어 불러도 결과가 비트까지 같습니다.
// 같은 입력·같은 시드는 같은 소리입니다(비트까지 같음은 같은 빌드·같은 기계에서만).

#include <cstdint>

#include "yr_phoneme.h"
#include "../math/yr_random.h"

namespace yr {

    /// 목소리 설정.
    struct VocalProfile {
        float pitchHz = 120.0f;     ///< 기본 높이. 어른 남자 120, 여자 210, 아이 280 쯤
        float pitchRange = 1.0f;    ///< 높낮이 폭: PhonemeNote::pitch 에 곱함(0 이면 한 높이)
        float speed = 1.0f;         ///< 빠르기(클수록 짧음)
        float tractLength = 1.0f;   ///< 성도 길이(어른 남자 1). 짧을수록 공명이 높음 — 여자 0.86, 아이 0.75 쯤
        float breath = 0.1f;        ///< 숨소리 0~1
        float roughness = 0.0f;     ///< 거칢 0~1(주기마다 높이·세기가 흔들림)
        float tremor = 0.0f;        ///< 떨림 0~1(초당 5.5 번 높이가 오르내림)
        uint64_t seed = 0;          ///< 숨·갈이·흔들림의 시드
    };

    class SpeechSynth {
    public:
        /// rate 는 출력 레이트(8000~192000, 밖이면 끝값으로 자름).
        explicit SpeechSynth(uint32_t rate = 48000);

        /// 음소 열을 처음부터 말하기 시작합니다(말하던 것은 버림). notes 는 부르는 동안만 읽습니다. 할당은 여기서만 합니다.
        void start(const PhonemeNote* notes, uint32_t count, const VocalProfile& profile);

        /// 다음 frames 프레임을 out 에 씁니다. 돌려주는 값은 소리가 든 프레임 수이고, 끝난 뒤의 자리는 0 으로 채웁니다.
        /// 할당·잠금·로그가 없습니다.
        uint32_t render(float* out, uint32_t frames);

        /// 다 냈는지.
        bool done() const { return position_ >= length_; }
        /// 지금까지 낸 프레임 수와 전체 프레임 수.
        uint64_t position() const { return position_; }
        uint64_t length() const { return length_; }
        uint32_t rate() const { return rate_; }

    private:
        /// 시간에 따라 바뀌는 매개값 하나씩.
        enum Channel : uint8_t {
            F1, F2, F3, B1, B2, B3, NASAL_ZERO, NASAL_POLE, NASAL_POLE_WIDTH,
            VOICING, BREATH, TILT, OPEN,
            NOISE1_HZ, NOISE1_WIDTH, NOISE1, NOISE2_HZ, NOISE2_WIDTH, NOISE2,
            PITCH, PITCH_ONSET, LOUDNESS,
            CHANNEL_COUNT
        };
        /// 앞 꺾은점에서 이 꺾은점까지 가는 꼴. OUT 은 처음이 빠르고(닿소리가 터진 뒤), IN 은 끝이 빠름(닿소리로 닫힐 때).
        enum class Ease : uint8_t { LINEAR, SMOOTH, OUT, IN };
        struct Key { float ms; float value; Ease ease; };
        /// 2차 필터 하나. y = a·x + b·y1 + c·y2 (영점이면 a·x + b·x1 + c·x2).
        struct Filter { double a = 0, b = 0, c = 0, s1 = 0, s2 = 0; };
        static constexpr uint32_t CASCADE_MAX = 12;

        void addKey(Channel channel, float ms, float value, Ease ease = Ease::LINEAR);
        void stepKey(Channel channel, float ms, float value);
        void setResonator(Filter* f, double hz, double width) const;
        void tick();

        uint32_t rate_;
        uint32_t tickFrames_;
        uint64_t position_ = 0;
        uint64_t length_ = 0;
        VocalProfile profile_;

        Array<Key> keys_[CHANNEL_COUNT];
        uint32_t cursor_[CHANNEL_COUNT] = {};
        float value_[CHANNEL_COUNT] = {};

        Filter cascade_[CASCADE_MAX];
        uint32_t cascadeCount_ = 0;
        Filter nasalPole_, nasalZero_;
        Filter noiseBand_[2];

        // 샘플마다 쓰는 값. 세기는 앞 틱의 값에서 이번 틱의 값까지 곧게 갑니다.
        double phase_ = 0, phaseStep_ = 0, cycleStep_ = 1, cycleLevel_ = 1, open_ = 0.55;
        double tiltFactor_ = 1, tiltState_ = 0;
        double breathFactor_ = 1, breathState_ = 0;
        double noiseState_ = 0, noiseFactor_ = 1;
        Filter voiceNoise_;
        double voiceNoiseLevel_ = 0;
        double voicing_ = 0, voicingStep_ = 0;
        double breath_ = 0, breathStep_ = 0;
        double noise_[2] = {}, noiseStep_[2] = {};
        uint32_t cycle_ = 0;
        Rng breathRng_, noiseRng_, cycleRng_;
        double flutterPhase_[3] = {};
    };
}

#endif // YR_SPEECH_SYNTH_H_
