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
    ///   uint32_t retainOwner();    카운터를 올리고 올린 뒤 값을 돌려줍니다. 복사 때 **복사 원본 쪽에서** 불립니다.
    ///   uint32_t dropOwner();      카운터를 내리고 내린 뒤 값을 돌려줍니다. 0 이면 이어서 disposeValue() 가 불립니다.
    ///   uint32_t countOwners() const; 지금 카운터 값(useCount 용).
    ///   void disposeValue();       마지막 소유자가 놓을 때 불립니다.
    ///   셋 다 비어 있지 않을 때만 불립니다. 감추려면 private 으로 두고 기반을 friend 로 지정합니다.
    /// 선택:
    ///   static constexpr bool RELEASABLE = true;   release() 를 엽니다.
    ///
    /// explicit Shared(T) 는 카운터를 건드리지 않습니다. 새 값은 만드는 쪽이 카운터를 1 로 맞춰서 넘깁니다.
    ///
    /// 여러 스레드가 같은 값을 복사·해제하면 retainOwner/dropOwner 가 원자적이어야 합니다. 같은 Shared 객체 하나를 여러 스레드가
    /// 동시에 고치는 것은 std::shared_ptr 처럼 안전하지 않습니다.
    ///
    /// Derived 에 멤버를 더 두는 경우와 소멸 순서의 제약은 Unique 와 같습니다(복사 생성·대입도 Derived 가 직접 씀).
    template<class Derived, class T>
    class Shared {
    public:
        Shared() : value(Derived::NONE) {}
        explicit Shared(T v) : value(std::move(v)) {}
        // 생성 중에는 this 의 Derived 부분이 아직 없으므로 원본 o 에서 retainOwner 합니다.
        Shared(const Shared& o) : value(o.value) { if (o) { o.derivedMut().retainOwner(); } }
        Shared& operator=(const Shared& o) {
            if (this != &o) {
                if (o) { o.derivedMut().retainOwner(); }  // 같은 값을 가리켜도 먼저 올리므로 0 을 거치지 않습니다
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
                if (derivedMut().dropOwner() == 0) { derivedMut().disposeValue(); }
                value = Derived::NONE;
            }
        }
        /// 카운터를 내리지 않고 소유만 놓습니다. Derived 가 RELEASABLE 을 켠 경우에만 쓸 수 있습니다.
        T release() {
            static_assert(detail::Releasable<Derived>::value, "release() 를 쓰려면 Derived 에 static constexpr bool RELEASABLE = true; 가 필요합니다");
            return std::exchange(value, Derived::NONE);
        }
        uint32_t useCount() const { return *this ? static_cast<const Derived*>(this)->countOwners() : 0; }
        const T& get() const { return value; }
        explicit operator bool() const { return !(value == Derived::NONE); }
    protected:
        /// 카운터를 건드리지 않고 값을 꺼내 비웁니다. 소유를 다른 Derived 로 옮길 때(SharedPtr 의 변환 이동 등) Derived 가 씁니다.
        T takeValue() { return std::exchange(value, Derived::NONE); }
    private:
        Derived& derivedMut() const { return const_cast<Derived&>(static_cast<const Derived&>(*this)); }
        T value;
    };

    /// 약한 참조. 따로 카운터를 두지 않고, 대상과 함께 나눠 갖는 '칸'(Cell, Shared 형)을 하나 들고 있습니다.
    /// 대상은 죽을 때 칸 안의 자기 주소를 비웁니다. 칸 자체의 수명은 Cell 의 카운터가 맡으므로
    /// 복사·이동·해제는 Cell 이 처리합니다.
    ///
    /// Derived 가 갖출 것(둘 다 칸이 비어 있지 않을 때만 불립니다):
    ///   bool alive() const;        대상이 아직 살아 있는지.
    ///   Strong lockTarget() const; 대상이 살아 있으면 강한 참조를 하나 더 만들어 돌려주고, 아니면 빈 Strong.
    ///                              여러 스레드에서 쓴다면 '살아 있는지 보고 올리기'가 대상의 죽음과 경합하지 않아야 합니다.
    namespace detail {
        template<class T> struct WeakAnchorNode {
            uint32_t refs;
            T target;
        };
    }

    /// Weak 의 Cell 로 쓰는 비원자 기본 앵커. 대상 값 T 하나와 카운터를 따로 할당해 나눠 갖습니다.
    /// 대상 쪽이 앵커 하나를 들고 있다가, 죽을 때 clear() 로 값을 T{} 로 바꿉니다(T{} = 죽음).
    /// 약한 참조들은 앵커를 복사해 들고 alive()/target() 을 봅니다. 한 스레드 안에서만 씁니다.
    template<class T>
    class WeakAnchor : public Shared<WeakAnchor<T>, detail::WeakAnchorNode<T>*> {
        using Node = detail::WeakAnchorNode<T>;
        using Base = Shared<WeakAnchor, Node*>;
        friend Base;
    public:
        static constexpr Node* NONE = nullptr;

        WeakAnchor() = default;
        static WeakAnchor make(T target) { return WeakAnchor(new Node{ 1, std::move(target) }); }
        /// 아래 셋은 앵커가 비어 있지 않을 때만 부릅니다.
        const T& target() const { return this->get()->target; }
        bool alive() const { return !(this->get()->target == T{}); }
        void clear() const { this->get()->target = T{}; }
    private:
        explicit WeakAnchor(Node* n) : Base(n) {}
        uint32_t retainOwner() { return ++this->get()->refs; }
        uint32_t dropOwner() { return --this->get()->refs; }
        uint32_t countOwners() const { return this->get()->refs; }
        void disposeValue() { delete this->get(); }
    };

    template<class Derived, class Cell>
    class Weak {
    public:
        Weak() = default;
        explicit Weak(Cell c) : cell(std::move(c)) {}

        /// 칸을 놓습니다. 대상에는 영향이 없습니다.
        void reset() { cell.reset(); }
        bool expired() const { return !cell || !derived().alive(); }
        /// 대상이 살아 있으면 강한 참조를, 아니면 빈 강한 참조를 돌려줍니다.
        auto lock() const {
            using Strong = decltype(derived().lockTarget());
            return cell ? derived().lockTarget() : Strong{};
        }
    protected:
        const Cell& getCell() const { return cell; }
    private:
        const Derived& derived() const { return static_cast<const Derived&>(*this); }
        Cell cell;
    };
}

#endif // YR_SHARED_H_
