#ifndef YR_PHONEME_H_
#define YR_PHONEME_H_

// 음소 표(spec-67 VW1). 목소리 합성기(yr_speech_synth.h)의 입력 단위입니다.
//
// 자리에 따라 달라지는 소리(홀소리 사이에서 울리는 예사소리, 안 터지는 끝소리, ㄹ 의 두 소리, ㅣ 앞의 ㅅ)는 음소를 따로 둡니다.
// 합성기는 적힌 대로 내고 이웃 소리로 이어 가는 일만 합니다. 어느 것을 쓸지는 글 → 음소(VW2)가 고릅니다.
// 첫소리 ㅇ 은 소리가 없으므로 음소가 아닙니다. ㅔ·ㅐ 는 하나(E), ㅚ·ㅙ·ㅞ 는 W E, ㅟ 는 W I, ㅢ 는 GH I, ㅑ 는 J A 입니다.

#include <cstddef>
#include <cstdint>

#include "../core/yr_array.h"

namespace yr {

    /// 한국어 음소. 뒤에 다른 언어의 음소를 더할 수 있습니다(값을 저장하지 마십시오 — 저장은 IPA 표기로).
    enum class Phoneme : uint8_t {
        PAUSE,                          ///< 쉼 `|`
        // 홀소리
        A, EO, O, U, EU, I, E,          ///< ㅏ a, ㅓ ʌ, ㅗ o, ㅜ u, ㅡ ɯ, ㅣ i, ㅔ·ㅐ e
        // 반홀소리
        J, W, GH,                       ///< ㅑ·ㅕ… 의 앞 j, ㅘ·ㅝ… 의 앞 w, ㅢ 의 앞 ɰ
        // 터짐소리: 예사·된·거센
        P, PP, PH,                      ///< ㅂ p, ㅃ p͈, ㅍ pʰ
        T, TT, TH,                      ///< ㄷ t, ㄸ t͈, ㅌ tʰ
        K, KK, KH,                      ///< ㄱ k, ㄲ k͈, ㅋ kʰ
        C, CC, CH,                      ///< ㅈ tɕ, ㅉ t͈ɕ, ㅊ tɕʰ
        // 홀소리 사이에서 울리는 예사소리
        B, D, G, DJ,                    ///< ㅂ b, ㄷ d, ㄱ ɡ, ㅈ dʑ
        // 안 터지는 끝소리
        P_END, T_END, K_END,            ///< ㅂ p̚, ㄷ t̚, ㄱ k̚
        // 마찰소리
        S, SS, SH, SSH, H, HV,          ///< ㅅ s, ㅆ s͈, ㅣ 앞의 ㅅ ɕ·ㅆ ɕ͈, ㅎ h, 울리는 ㅎ ɦ
        // 콧소리·ㄹ
        M, N, NG,                       ///< ㅁ m, ㄴ n, 받침 ㅇ ŋ
        R, L,                           ///< 튕기는 ㄹ ɾ, 받침 ㄹ l
        COUNT
    };

    /// 음소 하나의 기록. 0 은 모두 「기본대로」입니다.
    struct PhonemeNote {
        Phoneme phoneme = Phoneme::PAUSE;
        /// 길이(밀리초). 0 이면 음소의 기본 길이 ÷ 목소리의 빠르기, 0 보다 크면 그대로(빠르기를 타지 않음).
        /// 터짐소리는 막힘부터 터진 뒤의 숨까지입니다.
        float durationMS = 0.0f;
        /// 목소리의 기본 높이에서 벗어난 반음 수(목소리의 높낮이 폭이 곱해짐). 이웃 음소의 값 사이는 부드럽게 잇습니다.
        float pitch = 0.0f;
        /// 세기(dB, 기본 세기에서 벗어난 값).
        float loudness = 0.0f;
    };

    /// 음소의 IPA 표기(UTF-8). 범위 밖 값은 빈 글.
    const char* phonemeSymbol(Phoneme p);

    /// IPA 글(UTF-8, 위 표의 표기만)을 읽어 out 뒤에 붙입니다. 빈칸과 `.`(음절 경계)은 건너뛰고, ASCII g 는 ɡ 로 봅니다.
    /// 모르는 글자를 만나면 false 이고 errorAt(nullptr 가능)에 그 바이트 자리를 적습니다. 그 앞까지 읽은 것은 out 에 남습니다.
    bool parseIpa(const char* text, Array<PhonemeNote>* out, size_t* errorAt = nullptr);

    namespace detail {
        /// 소리 내는 꼴의 갈래.
        enum class PhonemeKind : uint8_t { PAUSE, VOWEL, GLIDE, STOP, FRICATIVE, BREATH, NASAL, LIQUID };

        /// 잡음의 봉우리 하나. 터짐소리에서 hz 가 0 이면 띠 잡음 대신 숨처럼 입길을 지나는 터짐이고, level 은 숨 세기의 단위입니다(여린입천장소리).
        struct NoiseBand {
            float hz;
            float width;
            float level;   ///< 실효값(홀소리 ㅏ 의 실효값 약 0.1 과 견주는 값)
        };

        /// 음소 하나의 소리 자료. 홀로 섰을 때의 값은 이 표(yr_phoneme.cpp)에, 이웃에 따라 달라지는 값은 yr_speech_synth.cpp 의 start() 에 있습니다.
        struct PhonemeData {
            const char* symbol;
            PhonemeKind kind;
            float durationMS;      ///< 홀소리·콧소리는 전체, 터짐소리는 막힘만
            float formant[3];      ///< 홀소리는 목표, 닿소리는 이어 갈 때 향하는 자리(locus) — 어른 남자 기준 Hz
            float bandwidth[3];
            float coarticulation;  ///< 닿소리: 경계의 F2·F3 가 이웃 홀소리 쪽으로 끌리는 정도(0 = 제자리, 1 = 홀소리 그대로)
            float transitionMS;    ///< 경계에서 홀소리 목표까지 가는 시간
            float voicing;         ///< 소리 나는 동안의 성대 세기(홀소리 1)
            float tilt;            ///< 성대 소리의 어두움(3 kHz 에서 깎이는 dB)
            float noiseMS;         ///< 갈이(터짐) 시간
            float breathMS;        ///< 그 뒤 숨 시간
            float breath;          ///< 그 숨의 세기
            NoiseBand noise[2];
            float onsetOpen;       ///< 이어지는 홀소리 첫머리의 성대 열림 비(된소리는 작고 거센소리는 큼)
            float onsetPitch;      ///< 이어지는 홀소리 첫머리의 높이 차(반음)
        };
        const PhonemeData& phonemeData(Phoneme p);
    }
}

#endif // YR_PHONEME_H_
