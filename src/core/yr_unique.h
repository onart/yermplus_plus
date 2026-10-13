#ifndef YR_UNIQUE_H_
#define YR_UNIQUE_H_

#include <type_traits>
#include <utility>

namespace yr {

    namespace detail {
        template<class D, class = void> struct Releasable : std::false_type {};
        template<class D> struct Releasable<D, std::void_t<decltype(D::RELEASABLE)>> : std::bool_constant<D::RELEASABLE> {};
    }

    /// std::unique_ptr 처럼 이동만 되는 소유자. 들고 있는 것은 포인터가 아니라 임의 값 T(티켓, 정수 핸들 등)이고,
    /// 해제 동작은 Derived 가 정합니다(CRTP 정적 다형성, 가상 함수 없음).
    ///
    /// Derived 가 갖출 것:
    ///   static constexpr T NONE;   빈 상태 값. T 는 == 로 비교할 수 있어야 합니다.
    ///   void disposeValue();       비어 있지 않을 때만 불립니다. get() 으로 값을 읽어 해제합니다.
    ///                              감추려면 private 으로 두고 기반을 friend 로 지정합니다.
    /// 선택:
    ///   static constexpr bool RELEASABLE = true;   release() 를 엽니다. 없으면 release() 는 컴파일 오류입니다.
    ///
    ///     struct GLBuffer : Unique<GLBuffer, GLuint> {
    ///         using Unique::Unique;
    ///         static constexpr GLuint NONE = 0;
    ///         void disposeValue() { glDeleteBuffers(1, &get()); }
    ///     };
    ///
    /// Derived 에 멤버를 더 두면(예: 소유 컨테이너 포인터) 이 클래스는 그 멤버를 모르므로, 이동 생성·대입을
    /// Derived 가 직접 써서 기반 이동을 부른 뒤 자기 멤버를 옮겨야 합니다. 대입은 기반이 먼저 옛 값을 해제하므로
    /// 그동안 Derived 의 옛 멤버가 그대로 남아 있어야 합니다(기반 대입을 먼저 부를 것).
    ///
    /// 소멸할 때 disposeValue() 는 이 클래스의 소멸자에서 불립니다. 그때는 Derived 의 소멸자가 이미 끝났으므로,
    /// disposeValue() 가 읽는 Derived 멤버는 소멸자에서 할 일이 없는 것(포인터·정수 등)이어야 합니다.
    template<class Derived, class T>
    class Unique {
    public:
        Unique() : value(Derived::NONE) {}
        explicit Unique(T v) : value(std::move(v)) {}
        Unique(const Unique&) = delete;
        Unique& operator=(const Unique&) = delete;
        Unique(Unique&& o) noexcept : value(std::exchange(o.value, Derived::NONE)) {}
        Unique& operator=(Unique&& o) noexcept {
            if (this != &o) {
                reset();
                value = std::exchange(o.value, Derived::NONE);
            }
            return *this;
        }
        ~Unique() { reset(); }

        /// 해제하고 비웁니다.
        void reset() {
            if (!(value == Derived::NONE)) {
                static_cast<Derived*>(this)->disposeValue();
                value = Derived::NONE;
            }
        }
        /// 해제하지 않고 소유만 놓습니다. Derived 가 RELEASABLE 을 켠 경우에만 쓸 수 있습니다.
        T release() {
            static_assert(detail::Releasable<Derived>::value, "release() 를 쓰려면 Derived 에 static constexpr bool RELEASABLE = true; 가 필요합니다");
            return std::exchange(value, Derived::NONE);
        }
        const T& get() const { return value; }
        explicit operator bool() const { return !(value == Derived::NONE); }
    private:
        T value;
    };
}

#endif // YR_UNIQUE_H_
