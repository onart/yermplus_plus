#ifndef YR_TMP_H_
#define YR_TMP_H_

#include <type_traits>

/// 이름이 f 인 멤버 함수를 "주어진 시그니처로 부를 수 있는가" 를 묻는 트레이트를
/// 호출 지점의 namespace 에 선언합니다.
///
///     namespace yr::tmp { YR_DECLARE_MEM_SIG_CHECKER(update); }
///     ...
///     if constexpr (yr::tmp::has_update_v<T, void(size_t, const Entity&)>) { ... }
///
/// 반환 타입 규칙은 std::is_invocable_r 를 따릅니다. Ret 가 void 면 반환 타입을 보지 않고,
/// 그 외에는 Ret 로 변환 가능해야 합니다.
/// 호출은 lvalue 기준입니다. 컨테이너 원소를 부르는 자리이므로 rvalue 기준일 이유가 없습니다.
/// 오버로드된 멤버도 잡힙니다(주소를 취하지 않고 호출식으로 검사).
#define YR_DECLARE_MEM_SIG_CHECKER(f)                                                  \
    template<class C, class Sig, class = void>                                         \
    struct has_##f : std::false_type {};                                               \
    template<class C, class Ret, class... Args>                                        \
    struct has_##f<C, Ret(Args...),                                                    \
        std::void_t<decltype(std::declval<C&>().f(std::declval<Args>()...))>>          \
        : std::bool_constant<std::is_void_v<Ret> || std::is_convertible_v<             \
              decltype(std::declval<C&>().f(std::declval<Args>()...)), Ret>> {};       \
    template<class C, class Sig>                                                       \
    inline constexpr bool has_##f##_v = has_##f<C, Sig>::value

/// 이름이 f 인 멤버가 "있는가" 만 묻습니다. 시그니처를 보지 않습니다.
/// 주소를 취하므로 오버로드되어 있거나 정적 멤버가 아니면 모호해져 false 가 됩니다.
#define YR_DECLARE_MEM_CHECKER(f)                                                      \
    template<class C, class = void>                                                    \
    struct has_member_##f : std::false_type {};                                        \
    template<class C>                                                                  \
    struct has_member_##f<C, std::void_t<decltype(&C::f)>> : std::true_type {};        \
    template<class C>                                                                  \
    inline constexpr bool has_member_##f##_v = has_member_##f<C>::value

#endif // YR_TMP_H_
