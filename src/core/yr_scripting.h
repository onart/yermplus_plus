#ifndef YR_SCRIPTING_H_
#define YR_SCRIPTING_H_

// 굽는 스크립트(spec-37 JIc)의 런타임 도움. 생성 C++(tools/yr_scripting 이 만드는 <원본>.yrs.cpp)와 해석 VM(src/script/yr_script_vm_run.cpp)이 씁니다.
//
//   yr::scripting::deref(x).m      스크립트의 C++ 값 멤버·메서드 접근 x.m 을 굽는 꼴. 스크립트는 그 값이 값인지 포인터인지 부품 핸들인지 모르므로
//                                  (C++ 값은 그대로 넘김 — 스텁에 데이터 멤버가 없음) 값은 그대로, 날 포인터는 *p, operator-> 를 가진 것
//                                  (Manager<T>::Pointer·SharedPtr 등)은 *x.operator->() 로 참조를 돌려줍니다. 빈 포인터·빈 핸들은 막지 않습니다(C++ 와 같은 수준).

//
//   언어 정의 정수 의미(spec-51 축 0-1 — C++ 에서 UB·구현 정의인 자리를 Yrs 가 정함, 굽기·해석이 같은 함수):
//     add·sub·mul·neg      2의 보수 감기(부호 있는 넘침도 감김)
//     div·mod              x/0 = 0, x%0 = x, MIN/-1 = MIN, MIN%-1 = 0(0 쪽 자름은 C++ 그대로)
//     shl·shr              시프트 수는 폭 나머지(n & (비트 수 - 1)), 부호 있는 >> 는 산술(부호 늘림)
//     toInt32·toUint32 …   float → 정수: 0 쪽 자름 + 포화, NaN → 0
//     inc·dec·postInc·postDec·addTo·subTo·mulTo·divTo·modTo·shlTo·shrTo   ++·--·복합 대입(왼쪽은 한 번만 셈)
//   생성 코드는 의미가 C++ 와 다를 수 있는 정수 연산·변환에만 이걸 쓰고(float·vec·quat 는 그대로), 최적화되면 비용은 거의 없습니다.

#include <cstdint>
#include <type_traits>

namespace yr::scripting {

    namespace detail {
        template<class T, class = void> struct HasArrow : std::false_type {};
        template<class T> struct HasArrow<T, std::void_t<decltype(std::declval<T&>().operator->())>> : std::true_type {};
    }

    template<class T> constexpr decltype(auto) deref(T&& v) noexcept {
        using U = std::remove_cv_t<std::remove_reference_t<T>>;
        if constexpr (std::is_pointer_v<U>) { return *v; }
        else if constexpr (detail::HasArrow<std::remove_reference_t<T>>::value) { return *v.operator->(); }
        else { return static_cast<T&&>(v); }
    }

    // ---------------------------------------------------------------- 언어 정의 정수 의미
    template<class T> constexpr T add(T a, T b) noexcept {
        using U = std::make_unsigned_t<T>;
        return T(U(U(a) + U(b)));
    }
    template<class T> constexpr T sub(T a, T b) noexcept {
        using U = std::make_unsigned_t<T>;
        return T(U(U(a) - U(b)));
    }
    template<class T> constexpr T mul(T a, T b) noexcept {
        using U = std::make_unsigned_t<T>;
        // uint16_t 같은 좁은 타입은 int 로 올라가 넘칠 수 있어 unsigned 이상으로 곱함
        using W = std::conditional_t<(sizeof(U) < sizeof(unsigned)), unsigned, U>;
        return T(U(W(U(a)) * W(U(b))));
    }
    template<class T> constexpr T neg(T a) noexcept {
        using U = std::make_unsigned_t<T>;
        return T(U(U(0) - U(a)));
    }
    template<class T> constexpr T div(T a, T b) noexcept {
        if (b == 0) { return T(0); }
        if constexpr (std::is_signed_v<T>) {
            if (b == T(-1)) { return neg(a); }
        }
        return T(a / b);
    }
    template<class T> constexpr T mod(T a, T b) noexcept {
        if (b == 0) { return a; }
        if constexpr (std::is_signed_v<T>) {
            if (b == T(-1)) { return T(0); }
        }
        return T(a % b);
    }
    template<class T> constexpr T shl(T a, T n) noexcept {
        using U = std::make_unsigned_t<T>;
        return T(U(U(a) << (U(n) & U(sizeof(T) * 8 - 1))));
    }
    template<class T> constexpr T shr(T a, T n) noexcept {
        using U = std::make_unsigned_t<T>;
        const U k = U(n) & U(sizeof(T) * 8 - 1);
        if constexpr (std::is_signed_v<T>) {
            // 산술: 음수는 ~(~a >> k)(C++20 전에도 구현 정의에 기대지 않음)
            return a < 0 ? T(~(U(~U(a)) >> k)) : T(U(a) >> k);
        }
        else { return T(a >> k); }
    }
    constexpr int32_t toInt32(float f) noexcept {
        if (f != f) { return 0; }
        if (f >= 2147483648.0f) { return INT32_MAX; }
        if (f <= -2147483648.0f) { return INT32_MIN; }
        return int32_t(f);
    }
    constexpr uint32_t toUint32(float f) noexcept {
        if (f != f || f <= 0.0f) { return 0; }
        if (f >= 4294967296.0f) { return UINT32_MAX; }
        return uint32_t(f);
    }
    constexpr int64_t toInt64(float f) noexcept {
        if (f != f) { return 0; }
        if (f >= 9223372036854775808.0f) { return INT64_MAX; }
        if (f <= -9223372036854775808.0f) { return INT64_MIN; }
        return int64_t(f);
    }
    constexpr uint64_t toUint64(float f) noexcept {
        if (f != f || f <= 0.0f) { return 0; }
        if (f >= 18446744073709551616.0f) { return UINT64_MAX; }
        return uint64_t(f);
    }
    template<class T> constexpr T& inc(T& a) noexcept { return a = add(a, T(1)); }
    template<class T> constexpr T& dec(T& a) noexcept { return a = sub(a, T(1)); }
    template<class T> constexpr T postInc(T& a) noexcept {
        const T old = a;
        a = add(a, T(1));
        return old;
    }
    template<class T> constexpr T postDec(T& a) noexcept {
        const T old = a;
        a = sub(a, T(1));
        return old;
    }
    template<class T> constexpr T& addTo(T& a, T b) noexcept { return a = add(a, b); }
    template<class T> constexpr T& subTo(T& a, T b) noexcept { return a = sub(a, b); }
    template<class T> constexpr T& mulTo(T& a, T b) noexcept { return a = mul(a, b); }
    template<class T> constexpr T& divTo(T& a, T b) noexcept { return a = div(a, b); }
    template<class T> constexpr T& modTo(T& a, T b) noexcept { return a = mod(a, b); }
    template<class T> constexpr T& shlTo(T& a, T b) noexcept { return a = shl(a, b); }
    template<class T> constexpr T& shrTo(T& a, T b) noexcept { return a = shr(a, b); }
}

#endif // YR_SCRIPTING_H_
