#ifndef YR_TMP_H_
#define YR_TMP_H_

#include <cstdint>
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

namespace yr::tmp {
    /// clone() 멤버(깊은 복사)가 있는가 — unique 타입(String·Array 등)과 Pair. has_clone_v<T, T()>.
    YR_DECLARE_MEM_SIG_CHECKER(clone);
}

namespace yr {
    /// 컨테이너의 소유(spec-24 SD 3+5): UNIQUE 는 이동만(복사는 clone()), DEEP_COPY 는 복사 생성·대입이 깊은 복사.
    /// 모든 컨테이너(Array·HashMap·HashSet·Map·Set·MultiMap·Deque)의 마지막 매개변수이고, DEEP_COPY 판은 UNIQUE 판을 물려받아
    /// 아래 DeepCopy 감싸개로 복사만 더합니다(UNIQUE 판을 받는 자리에 그대로 넘어감). 별칭 DeepCopyArray·DeepCopyHashMap … 이 있습니다.
    enum class Own : uint8_t { UNIQUE, DEEP_COPY };
}

namespace yr::detail {
    /// 깊은 복사 하나(spec-24 SD 3+5 — 컨테이너들의 clone()·DeepCopy 판이 씀): clone() 이 있으면 그것, 없으면 복사 생성.
    template<class T>
    T cloneOf(const T& v) {
        if constexpr (tmp::has_clone_v<T, T()>) { return v.clone(); }
        else { return T(v); }
    }

    /// UNIQUE 판 컨테이너 Base 에 복사 생성·대입(Base::clone())을 더하는 감싸개 — 컨테이너들의 DEEP_COPY 판이 물려받습니다.
    /// Base 의 생성자·대입(초기화 목록 등)은 그대로 쓰고, Base 에서 이동으로 옮겨 올 수 있습니다.
    template<class Base>
    class DeepCopy : public Base {
    public:
        using Base::Base;
        using Base::operator=;
        DeepCopy() noexcept = default;
        DeepCopy(const DeepCopy& o) : Base(o.Base::clone()) {}
        DeepCopy(DeepCopy&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        DeepCopy(Base&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        DeepCopy& operator=(const DeepCopy& o) {
            if (this != &o) { Base::operator=(o.Base::clone()); }
            return *this;
        }
        DeepCopy& operator=(DeepCopy&& o) noexcept {
            Base::operator=(static_cast<Base&&>(o));
            return *this;
        }
        DeepCopy& operator=(Base&& o) noexcept {
            Base::operator=(static_cast<Base&&>(o));
            return *this;
        }
    };
}

#endif // YR_TMP_H_
