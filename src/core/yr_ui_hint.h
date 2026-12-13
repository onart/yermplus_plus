#ifndef YR_UI_HINT_H_
#define YR_UI_HINT_H_

// 칸을 편집하는 UI 의 힌트(spec-17 축 4, spec-11 Q2). 장 등록표의 칸 기술(StageRegistry::field 등)과 Debug Parameter(M)가 같이 씁니다.
// 꼬리표는 타입 템플릿 인자이고 설정은 함수 인자 값입니다(C++17 이라 클래스 비타입 템플릿 인자를 쓰지 않음).
//
//   StageRegistry::field<&Spin::speed, UiSlider>("speed", { 0, 10, 0.1f });   // 슬라이더 최소·최대·단계
//   StageRegistry::field<&Lamp::tint, UiColor>("tint", {});                    // 색(선형 RGBA vec4)
//
// 꼬리표와 값 타입의 짝(UiHintFits)이 맞지 않으면 컴파일 오류입니다.
//   UiSlider·UiInput   수: int32_t·uint32_t·float (UiInput 은 vec2·vec3·vec4 도 — 칸마다 입력칸)
//   UiCheck            bool
//   UiDropdown         열거형(이름은 enumNames 표 — magic_enum 안 씀)
//   UiText             String
//   UiTrigger          트리거(M 의 버튼). 장 칸 형식에는 없어 장 칸에 쓰면 컴파일 오류
//   UiColor            vec4(선형 RGBA, 표시는 sRGB)
//   UiAngle            float(라디안 저장, 표시·입력은 도 — spec-53 J2D-3). Debug Parameter 에는 아직 없음
// 힌트가 없으면(DEFAULT) 편집기가 형식별 기본을 씁니다(숫자 입력칸·체크·벡터 칸 여럿·쿼터니언은 오일러·문자열 입력칸·enum 드롭다운 등).
// 힌트는 게임 빌드에도 늘 남습니다(칸마다 작은 구조체 하나 — 사용자 2026-11-13).

#include <cstdint>
#include <type_traits>

#include "../math/yr_math.h"
#include "yr_string.h"

namespace yr {

    /// 힌트 종류(런타임 값).
    enum class UiHintKind : uint8_t {
        /// 힌트 없음: 형식별 기본 편집기.
        DEFAULT,
        SLIDER,
        INPUT,
        CHECK,
        DROPDOWN,
        TEXT,
        TRIGGER,
        COLOR,
        ANGLE,
    };

    /// 칸 기술에 붙는 힌트 값. min·max·step 은 SLIDER 만 씁니다.
    struct UiHint {
        UiHintKind kind = UiHintKind::DEFAULT;
        float min = 0;
        float max = 0;
        float step = 0;
    };

    // ---- 꼬리표 ----
    /// 숫자 슬라이더. step 0 이면 끊김 없음.
    struct UiSlider {
        float min = 0;
        float max = 1;
        float step = 0;
        static constexpr UiHintKind KIND = UiHintKind::SLIDER;
    };
    /// 숫자 입력칸(끌어 바꾸는 숫자 칸).
    struct UiInput {
        static constexpr UiHintKind KIND = UiHintKind::INPUT;
    };
    /// 불 체크.
    struct UiCheck {
        static constexpr UiHintKind KIND = UiHintKind::CHECK;
    };
    /// 열거형 드롭다운.
    struct UiDropdown {
        static constexpr UiHintKind KIND = UiHintKind::DROPDOWN;
    };
    /// 문자열 입력칸.
    struct UiText {
        static constexpr UiHintKind KIND = UiHintKind::TEXT;
    };
    /// 트리거 버튼(M 전용).
    struct UiTrigger {
        static constexpr UiHintKind KIND = UiHintKind::TRIGGER;
    };
    /// 색(선형 RGBA vec4).
    struct UiColor {
        static constexpr UiHintKind KIND = UiHintKind::COLOR;
    };

    /// 각도(float 라디안, 편집기는 도로 보임).
    struct UiAngle {
        static constexpr UiHintKind KIND = UiHintKind::ANGLE;
    };

    /// 범위를 든 값(spec-11 M1 — 슬라이더의 최소·최대·단계는 꼬리표가 아니라 값 타입이 듭니다). Debug Parameter 의 UiSlider 는
    /// Ranged<int32_t·uint32_t·float> 에만 맞습니다(장 칸의 UiSlider 짝 규칙은 위 UiHintFits 그대로). step 0 이면 끊김 없음.
    template<class T> struct Ranged {
        T min, max, val, step;
    };

    /// 트리거의 값 타입 자리(M 이 정함). 장 칸 형식에는 없습니다.
    struct UiTriggerValue {};

    /// 꼬리표 H 를 값 타입 U 에 쓸 수 있는지.
    template<class H, class U> struct UiHintFits {
        static constexpr bool value = false;
    };
    template<class U> struct UiHintFits<UiSlider, U> {
        static constexpr bool value = std::is_same_v<U, int32_t> || std::is_same_v<U, uint32_t> || std::is_same_v<U, float>;
    };
    template<class U> struct UiHintFits<UiInput, U> {
        static constexpr bool value = std::is_same_v<U, int32_t> || std::is_same_v<U, uint32_t> || std::is_same_v<U, float> ||
                                      std::is_same_v<U, vec2> || std::is_same_v<U, vec3> || std::is_same_v<U, vec4>;
    };
    template<class U> struct UiHintFits<UiCheck, U> {
        static constexpr bool value = std::is_same_v<U, bool>;
    };
    template<class U> struct UiHintFits<UiDropdown, U> {
        static constexpr bool value = std::is_enum_v<U>;
    };
    template<class U> struct UiHintFits<UiText, U> {
        static constexpr bool value = std::is_same_v<U, String>;
    };
    template<class U> struct UiHintFits<UiTrigger, U> {
        static constexpr bool value = std::is_same_v<U, UiTriggerValue>;
    };
    template<class U> struct UiHintFits<UiColor, U> {
        static constexpr bool value = std::is_same_v<U, vec4>;
    };
    template<class U> struct UiHintFits<UiAngle, U> {
        static constexpr bool value = std::is_same_v<U, float>;
    };

    /// 꼬리표 → 런타임 값.
    template<class H> constexpr UiHint uiHintOf(const H&) { return UiHint{ H::KIND, 0, 0, 0 }; }
    constexpr UiHint uiHintOf(const UiSlider& s) { return UiHint{ UiHintKind::SLIDER, s.min, s.max, s.step }; }
}

#endif // YR_UI_HINT_H_
