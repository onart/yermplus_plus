#ifndef YR_SCRIPTING_H_
#define YR_SCRIPTING_H_

// 굽는 스크립트(spec-37 JIc)의 런타임 도움. 생성 C++(tools/yr_scripting 이 만드는 <원본>.yrs.cpp)만 씁니다.
//
//   yr::scripting::deref(x).m      스크립트의 C++ 값 멤버·메서드 접근 x.m 을 굽는 꼴. 스크립트는 그 값이 값인지 포인터인지 부품 핸들인지 모르므로
//                                  (C++ 값은 그대로 넘김 — 스텁에 데이터 멤버가 없음) 값은 그대로, 날 포인터는 *p, operator-> 를 가진 것
//                                  (Manager<T>::Pointer·SharedPtr 등)은 *x.operator->() 로 참조를 돌려줍니다. 빈 포인터·빈 핸들은 막지 않습니다(C++ 와 같은 수준).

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
}

#endif // YR_SCRIPTING_H_
