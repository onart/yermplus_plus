#ifndef YR_BITFLAGS_H_
#define YR_BITFLAGS_H_

#include <type_traits>

namespace yr {

    namespace detail {
        /// enum class(범위 있는 열거형)인지. 열거형이 아니면 underlying_type 을 건드리지 않습니다.
        template<class T, bool = std::is_enum_v<T>>
        struct IsScopedEnum : std::false_type {};
        template<class T>
        struct IsScopedEnum<T, true> : std::bool_constant<!std::is_convertible_v<T, std::underlying_type_t<T>>> {};
    }

    /// enum class 값들의 비트 묶음(spec-14 F). 바탕은 `std::underlying_type_t<E>` 정수 하나이고,
    /// 모든 연산이 constexpr 인 헤더만의 껍데기입니다.
    ///
    /// 목적은 매개변수가 많은 함수에서 인자 칸이 밀려도 컴파일되는 사고를 막는 것입니다. 그래서
    /// 다음 변환은 **컴파일되지 않습니다**.
    /// - 정수 → BitFlags (암묵이든 명시든 만드는 길이 없습니다. 빈 값은 `BitFlags<E>{}`)
    /// - `BitFlags<E1>` ↔ `BitFlags<E2>`, `E2` → `BitFlags<E1>`
    /// - BitFlags → bool·정수 (없음 검사는 `!f.any()`, 백엔드 변환은 `bits()`)
    ///
    /// `E` → `BitFlags<E>` 는 암묵으로 됩니다(값 하나를 묶음 칸에 그대로 넘기는 길).
    ///
    /// 연산: `|`·`&`·`^`·`~` 와 `|=`·`&=`·`^=`. `E op E`·`BitFlags op E`·`E op BitFlags`·
    /// `BitFlags op BitFlags` 모두 `BitFlags<E>` 를 냅니다. 같음은 `==`·`!=`.
    ///
    /// **`~` 는 정의된 비트 바깥까지 뒤집습니다.** 바탕 정수의 모든 비트를 뒤집으므로 열거자에
    /// 없는 비트도 켜집니다. 그래서 `~a` 를 `==`·`any()` 에 바로 쓰지 말고 `&` 로 거른 뒤 씁니다.
    ///
    ///     (~a).any()            // 거의 늘 true — 바깥 비트가 켜져 있음
    ///     (~a & mask) == b      // 이렇게 거른 뒤 견줌
    ///     f &= ~E::X;           // 지우기는 & 로 거르므로 그대로 맞음(clear(E::X) 와 같음)
    ///
    /// 값이 한 비트씩인지는 검사하지 않습니다. `has(e)` 는 e 의 비트가 **모두** 켜져 있는지입니다.
    ///
    /// 켜는 방식: `namespace yr` 의 모든 enum class 에 표식 없이 열립니다(`E op E`·`~E` 연산자가
    /// yr 에 있어 ADL 로 잡힘). 중첩 이름공간의 열거형은 그 이름공간에 using 선언을 두어야
    /// yr 바깥에서도 잡힙니다. 지금은 `yr::ui` 만 이 헤더 끝에 둡니다.
    template<class E>
    class BitFlags {
        static_assert(detail::IsScopedEnum<E>::value, "BitFlags 는 enum class 에만 씁니다");
    public:
        using Bits = std::underlying_type_t<E>;

        constexpr BitFlags() noexcept : v_(0) {}
        constexpr BitFlags(E e) noexcept : v_(static_cast<Bits>(e)) {}

        /// 비트가 하나라도 켜져 있는지. 없음은 `!any()`.
        constexpr bool any() const noexcept { return v_ != 0; }
        /// e 의 비트가 모두 켜져 있는지.
        constexpr bool has(E e) const noexcept { return (v_ & static_cast<Bits>(e)) == static_cast<Bits>(e); }
        /// e 의 비트를 끕니다.
        constexpr void clear(E e) noexcept { v_ = static_cast<Bits>(v_ & static_cast<Bits>(~static_cast<Bits>(e))); }
        /// 바탕 정수(백엔드 변환용).
        constexpr Bits bits() const noexcept { return v_; }

        constexpr BitFlags& operator|=(BitFlags o) noexcept { v_ = static_cast<Bits>(v_ | o.v_); return *this; }
        constexpr BitFlags& operator&=(BitFlags o) noexcept { v_ = static_cast<Bits>(v_ & o.v_); return *this; }
        constexpr BitFlags& operator^=(BitFlags o) noexcept { v_ = static_cast<Bits>(v_ ^ o.v_); return *this; }
        /// 바탕 정수의 모든 비트를 뒤집습니다(정의된 비트 바깥 포함 — 클래스 주석 참고).
        constexpr BitFlags operator~() const noexcept { BitFlags r; r.v_ = static_cast<Bits>(~v_); return r; }

        // 숨은 friend: 인자 하나가 BitFlags<E> 일 때만 ADL 로 잡히고, 다른 쪽은 E 만 변환되어 들어옵니다.
        friend constexpr BitFlags operator|(BitFlags a, BitFlags b) noexcept { a |= b; return a; }
        friend constexpr BitFlags operator&(BitFlags a, BitFlags b) noexcept { a &= b; return a; }
        friend constexpr BitFlags operator^(BitFlags a, BitFlags b) noexcept { a ^= b; return a; }
        friend constexpr bool operator==(BitFlags a, BitFlags b) noexcept { return a.v_ == b.v_; }
        friend constexpr bool operator!=(BitFlags a, BitFlags b) noexcept { return a.v_ != b.v_; }
    private:
        Bits v_;
    };

    // E op E·~E: 열거형의 이름공간(yr)에서 ADL 로 잡힙니다.
    template<class E, std::enable_if_t<detail::IsScopedEnum<E>::value, int> = 0>
    constexpr BitFlags<E> operator|(E a, E b) noexcept { return BitFlags<E>(a) | b; }
    template<class E, std::enable_if_t<detail::IsScopedEnum<E>::value, int> = 0>
    constexpr BitFlags<E> operator&(E a, E b) noexcept { return BitFlags<E>(a) & b; }
    template<class E, std::enable_if_t<detail::IsScopedEnum<E>::value, int> = 0>
    constexpr BitFlags<E> operator^(E a, E b) noexcept { return BitFlags<E>(a) ^ b; }
    template<class E, std::enable_if_t<detail::IsScopedEnum<E>::value, int> = 0>
    constexpr BitFlags<E> operator~(E a) noexcept { return ~BitFlags<E>(a); }

}

namespace yr::ui {
    // 중첩 이름공간 열거형을 yr 바깥에서 쓸 때 ADL 이 yr::ui 만 보므로 여기로 들입니다(spec-14 §3-1).
    using yr::operator|, yr::operator&, yr::operator^, yr::operator~;
}

#endif
