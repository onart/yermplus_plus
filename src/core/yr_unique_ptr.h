#ifndef YR_UNIQUE_PTR_H_
#define YR_UNIQUE_PTR_H_

// 소유 포인터(spec-24 SD 3+5, std::unique_ptr 대신). <memory> 를 끌어오지 않습니다.
//
//   UniquePtr<U>     new 로 만든 U 하나를 소유하고 delete 로 해제. 이동만(복사 없음).
//   UniquePtr<U[]>   new[] 로 만든 배열을 소유하고 delete[] 로 해제. operator[].
//   makeUnique<U>(…) = UniquePtr<U>(new U(…)), makeUnique<U[]>(n) = UniquePtr<U[]>(new U[n]()).
//
// 파생 → 기반 변환은 이동으로(UniquePtr<D>&& → UniquePtr<B>, 기반 소멸자가 가상이어야 안전). 사용자 삭제자는 없습니다.
// 초기화 규칙(코딩 규칙 1): 만든 것을 UniquePtr 로 잡고 다 성공하면 release().
// 불완전 타입 U 도 들 수 있지만, 해제가 만들어지는 자리(소멸자·reset·대입)에서는 U 가 완전해야 합니다(pimpl 은 소멸자를 cpp 에).

#include <cstddef>
#include <type_traits>
#include "yr_unique.h"

namespace yr {

    /// Unique 의 포인터 경우. new 로 만든 U 하나를 소유하고 delete 로 해제합니다(std::unique_ptr<U> 에 해당).
    template<class U>
    class UniquePtr : public Unique<UniquePtr<U>, U*> {
        using Base = Unique<UniquePtr<U>, U*>;
        friend Base;
    public:
        static constexpr U* NONE = nullptr;
        static constexpr bool RELEASABLE = true;

        using Base::Base;
        UniquePtr() noexcept = default;
        UniquePtr(std::nullptr_t) noexcept {}
        UniquePtr(UniquePtr&&) noexcept = default;
        UniquePtr& operator=(UniquePtr&&) noexcept = default;
        /// 파생 → 기반.
        template<class V, std::enable_if_t<!std::is_same_v<U, V> && std::is_convertible_v<V*, U*>, int> = 0>
        UniquePtr(UniquePtr<V>&& o) noexcept : Base(o.release()) {}
        template<class V, std::enable_if_t<!std::is_same_v<U, V> && std::is_convertible_v<V*, U*>, int> = 0>
        UniquePtr& operator=(UniquePtr<V>&& o) noexcept {
            *this = UniquePtr(o.release());
            return *this;
        }
        UniquePtr& operator=(std::nullptr_t) noexcept {
            this->reset();
            return *this;
        }

        using Base::reset;
        /// 지금 것을 해제하고 p 를 소유합니다.
        void reset(U* p) { *this = UniquePtr(p); }
        void swap(UniquePtr& o) noexcept {
            UniquePtr t(static_cast<UniquePtr&&>(o));
            o = static_cast<UniquePtr&&>(*this);
            *this = static_cast<UniquePtr&&>(t);
        }

        U* operator->() const noexcept { return this->get(); }
        U& operator*() const noexcept { return *this->get(); }
    private:
        void disposeValue() {
            static_assert(sizeof(U) > 0, "UniquePtr: 해제하는 자리에서 U 가 완전 타입이어야 합니다");
            delete this->get();
        }
    };

    /// 배열 판. new[] 로 만든 것을 delete[] 로 해제합니다(std::unique_ptr<U[]> 에 해당).
    template<class U>
    class UniquePtr<U[]> : public Unique<UniquePtr<U[]>, U*> {
        using Base = Unique<UniquePtr<U[]>, U*>;
        friend Base;
    public:
        static constexpr U* NONE = nullptr;
        static constexpr bool RELEASABLE = true;

        using Base::Base;
        UniquePtr() noexcept = default;
        UniquePtr(std::nullptr_t) noexcept {}
        UniquePtr(UniquePtr&&) noexcept = default;
        UniquePtr& operator=(UniquePtr&&) noexcept = default;

        using Base::reset;
        void reset(U* p) { *this = UniquePtr(p); }
        void swap(UniquePtr& o) noexcept {
            UniquePtr t(static_cast<UniquePtr&&>(o));
            o = static_cast<UniquePtr&&>(*this);
            *this = static_cast<UniquePtr&&>(t);
        }

        U& operator[](size_t i) const noexcept { return this->get()[i]; }
    private:
        void disposeValue() {
            static_assert(sizeof(U) > 0, "UniquePtr: 해제하는 자리에서 U 가 완전 타입이어야 합니다");
            delete[] this->get();
        }
    };

    template<class U>
    bool operator==(const UniquePtr<U>& p, std::nullptr_t) noexcept { return !p; }
    template<class U>
    bool operator==(std::nullptr_t, const UniquePtr<U>& p) noexcept { return !p; }
    template<class U>
    bool operator!=(const UniquePtr<U>& p, std::nullptr_t) noexcept { return static_cast<bool>(p); }
    template<class U>
    bool operator!=(std::nullptr_t, const UniquePtr<U>& p) noexcept { return static_cast<bool>(p); }
    template<class U, class V>
    bool operator==(const UniquePtr<U>& a, const UniquePtr<V>& b) noexcept { return a.get() == b.get(); }
    template<class U, class V>
    bool operator!=(const UniquePtr<U>& a, const UniquePtr<V>& b) noexcept { return a.get() != b.get(); }

    /// UniquePtr<U>(new U(args…)).
    template<class U, class... Args, std::enable_if_t<!std::is_array_v<U>, int> = 0>
    UniquePtr<U> makeUnique(Args&&... args) { return UniquePtr<U>(new U(static_cast<Args&&>(args)...)); }
    /// 배열 n 개(값 초기화 — std::make_unique<U[]>(n) 과 같음).
    template<class A, std::enable_if_t<std::is_array_v<A> && std::extent_v<A> == 0, int> = 0>
    UniquePtr<A> makeUnique(size_t n) { return UniquePtr<A>(new std::remove_extent_t<A>[n]()); }
}

#endif // YR_UNIQUE_PTR_H_
