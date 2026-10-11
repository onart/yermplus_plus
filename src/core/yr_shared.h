#ifndef YR_SHARED_H_
#define YR_SHARED_H_

#include <cstdint>
#include "yr_unique.h"

namespace yr {

    /// std::shared_ptr 처럼 복사되는 소유자. Unique 와 같이 임의 값 T 하나만 들고, **카운터는 들지 않습니다.**
    /// 카운터가 어디 있는지(가리키는 대상 안, 컨테이너의 칸 등)와 원자적인지는 Derived 가 정합니다.
    ///
    /// Derived 가 갖출 것:
    ///   static constexpr T NONE;   빈 상태 값. T 는 == 로 비교할 수 있어야 합니다.
    ///   uint32_t retain();         카운터를 올리고 올린 뒤 값을 돌려줍니다. 복사 때 **복사 원본 쪽에서** 불립니다.
    ///   uint32_t drop();           카운터를 내리고 내린 뒤 값을 돌려줍니다. 0 이면 이어서 destroy() 가 불립니다.
    ///   uint32_t count() const;    지금 카운터 값(useCount 용).
    ///   void destroy();            마지막 소유자가 놓을 때 불립니다.
    ///   셋 다 비어 있지 않을 때만 불립니다. 감추려면 private 으로 두고 기반을 friend 로 지정합니다.
    /// 선택:
    ///   static constexpr bool RELEASABLE = true;   release() 를 엽니다.
    ///
    /// explicit Shared(T) 는 카운터를 건드리지 않습니다. 새 값은 만드는 쪽이 카운터를 1 로 맞춰서 넘깁니다.
    ///
    /// 여러 스레드가 같은 값을 복사·해제하면 retain/drop 이 원자적이어야 합니다. 같은 Shared 객체 하나를 여러 스레드가
    /// 동시에 고치는 것은 std::shared_ptr 처럼 안전하지 않습니다.
    ///
    /// Derived 에 멤버를 더 두는 경우와 소멸 순서의 제약은 Unique 와 같습니다(복사 생성·대입도 Derived 가 직접 씀).
    template<class Derived, class T>
    class Shared {
    public:
        Shared() : value(Derived::NONE) {}
        explicit Shared(T v) : value(std::move(v)) {}
        // 생성 중에는 this 의 Derived 부분이 아직 없으므로 원본 o 에서 retain 합니다.
        Shared(const Shared& o) : value(o.value) { if (o) { o.derivedMut().retain(); } }
        Shared& operator=(const Shared& o) {
            if (this != &o) {
                if (o) { o.derivedMut().retain(); }  // 같은 값을 가리켜도 먼저 올리므로 0 을 거치지 않습니다
                reset();
                value = o.value;
            }
            return *this;
        }
        Shared(Shared&& o) noexcept : value(std::exchange(o.value, Derived::NONE)) {}
        Shared& operator=(Shared&& o) noexcept {
            if (this != &o) {
                reset();
                value = std::exchange(o.value, Derived::NONE);
            }
            return *this;
        }
        ~Shared() { reset(); }

        /// 내 몫을 놓고 비웁니다. 마지막이었으면 해제합니다.
        void reset() {
            if (*this) {
                if (derivedMut().drop() == 0) { derivedMut().destroy(); }
                value = Derived::NONE;
            }
        }
        /// 카운터를 내리지 않고 소유만 놓습니다. Derived 가 RELEASABLE 을 켠 경우에만 쓸 수 있습니다.
        T release() {
            static_assert(detail::Releasable<Derived>::value, "release() 를 쓰려면 Derived 에 static constexpr bool RELEASABLE = true; 가 필요합니다");
            return std::exchange(value, Derived::NONE);
        }
        uint32_t useCount() const { return *this ? static_cast<const Derived*>(this)->count() : 0; }
        const T& get() const { return value; }
        explicit operator bool() const { return !(value == Derived::NONE); }
    private:
        Derived& derivedMut() const { return const_cast<Derived&>(static_cast<const Derived&>(*this)); }
        T value;
    };
}

#endif // YR_SHARED_H_
