#ifndef YR_SHARED_PTR_H_
#define YR_SHARED_PTR_H_

#include <atomic>
#include <cstddef>
#include <new>
#include <type_traits>
#include "yr_shared.h"
#include "yr_log.h"

namespace yr {

    namespace detail {
        template<class U, bool MT, bool WEAK> class SharedPtrOf;
        template<class U, bool MT> class WeakPtrOf;
    }

    /// Shared 의 포인터 경우(std::shared_ptr<U> 에 해당). 카운터와 U 를 한 블록에 같이 할당하므로
    /// makeShared / makeSharedMT 로만 만듭니다. 사용자 삭제자·배열은 없습니다.
    ///
    /// SharedPtrMT: 카운터가 원자적입니다. 여러 스레드가 같은 대상을 복사·해제해도 됩니다.
    /// SharedPtr:   카운터가 원자적이지 않습니다. 한 대상의 소유자들은 한 스레드 안에서만 복사·해제해야 합니다.
    /// WEAK = true 일 때만 WeakPtr / WeakPtrMT 를 만들 수 있고, 블록에 앵커 칸(포인터 하나)이 붙습니다.
    /// 기본(false)은 약한 참조 비용이 전혀 없습니다.
    ///
    /// 배치(spec-20): 핸들 타입 U 가 정합니다. 겉 인터페이스는 셋 다 같습니다.
    ///   1. 인라인 블록 — 비다형 U 의 기본. 핸들은 블록 포인터 하나, 값이 블록 안에 있고 get 은 덧셈 하나. 캐스트 없음.
    ///   2. 머리 헤더 판 — 다형 U, 또는 SharedPtrCastable<U> 를 특수화한 비다형 U. 핸들은 U* 하나, 카운터·앵커·지우개를 든
    ///      SharedHeader 가 완전 객체 바로 앞에 있습니다. get 은 든 포인터 그대로, 마지막 놓기만 지우개 간접 한 번.
    ///      변환하는 기반 포인터 주소 == 완전 객체 주소인 사슬(단일 비가상 상속, 다형성이 뿌리부터)에서만 캐스트합니다.
    ///   3. 포인터 든 블록 판 — SharedPtrBlockLayout<U> 를 특수화한 U. 핸들은 블록 포인터 + 변환된 U* 두 낱말이라
    ///      다중 상속 둘째 이후 기반·가상 상속도 캐스트합니다. get 은 든 U* 그대로.
    /// 업캐스트는 암시적 변환(SharedPtr<D> → SharedPtr<B>, 두 쪽 배치가 같아야 함), 다운캐스트는 sharedDowncast<D>(다형만).
    /// 판 2 에서 주소가 어긋나는 캐스트(컴파일 때 못 잡는 다중·가상 상속)는 알리고 빈 핸들입니다. 다른 판으로 몰래 바꾸지 않습니다.
    template<class U, bool WEAK = false> using SharedPtr = detail::SharedPtrOf<U, false, WEAK>;
    template<class U, bool WEAK = false> using SharedPtrMT = detail::SharedPtrOf<U, true, WEAK>;

    /// SharedPtr<U, true> / SharedPtrMT<U, true> 의 약한 참조. 대상 블록과 앵커를 나눠 갖고, 대상이 죽으면
    /// 앵커가 비워집니다(구 저장소 Updatee** 와 같은 이중 포인터, 앵커 수명은 Shared 로). 앵커는 첫 약한 참조를
    /// 만들 때 생깁니다. 블록 메모리는 마지막 강한 참조가 놓일 때 바로 돌려줍니다.
    /// 포인터 든 블록 판의 약한 참조는 변환된 U* 도 함께 듭니다(두 낱말).
    template<class U> using WeakPtr = detail::WeakPtrOf<U, false>;
    template<class U> using WeakPtrMT = detail::WeakPtrOf<U, true>;

    /// 비다형 T 의 캐스트를 엽니다: 특수화(: std::true_type)하면 T 는 머리 헤더 판이 되어 업캐스트만 됩니다(다운캐스트는 다형만).
    /// 상속으로 내려가지 않으므로 사슬의 각 클래스가 특수화합니다.
    template<class T> struct SharedPtrCastable : std::false_type {};
    /// T 를 포인터 든 블록 판으로: 특수화(: std::true_type)합니다. 불완전 타입도 특수화만 보이면 됩니다.
    /// 상속으로 내려가지 않으므로 서로 바꿀 사슬의 각 클래스가 특수화합니다(어기면 변환 자리 static_assert).
    template<class T> struct SharedPtrBlockLayout : std::false_type {};

    template<class U, bool WEAK = false, class... Args> SharedPtr<U, WEAK> makeShared(Args&&... args);
    template<class U, bool WEAK = false, class... Args> SharedPtrMT<U, WEAK> makeSharedMT(Args&&... args);

    /// 다운캐스트: b 가 가리키는 것이 D 이면 같은 대상의 SharedPtr<D>, 아니면(또는 b 가 비면) 빈 핸들. dynamic_cast 한 번.
    /// B 는 다형이어야 하고 D 와 배치가 같아야 합니다. 머리 헤더 판에서 D 주소가 완전 객체 주소와 다르면 알리고 빈 핸들.
    template<class D, class B, bool MT, bool WEAK> detail::SharedPtrOf<D, MT, WEAK> sharedDowncast(const detail::SharedPtrOf<B, MT, WEAK>& b);

    namespace detail {
        // MT 앵커: 대상 블록 주소와 그 블록의 강한 카운터 주소. 대상이 죽으면 target 이 비워집니다.
        // 대상 블록은 세 판 모두 "카운터가 있는 곳"(인라인 Block, SharedHeader, SharedOuterBlock)입니다.
        struct AnchorMT {
            std::atomic<uint32_t> refs;
            std::atomic<bool> busy;             // lockAnchor 와 detachAnchor 를 서로 배제
            std::atomic<void*> target;
            std::atomic<uint32_t>* strong;
            AnchorMT(void* t, std::atomic<uint32_t>* s) : refs(1), busy(false), target(t), strong(s) {}
        };

        // 대상 블록의 앵커 칸에서 앵커를 얻고(없으면 만듦) 호출자 몫 1 을 올려 돌려줍니다.
        // 호출자는 대상의 강한 참조를 들고 있어야 합니다.
        AnchorMT* acquireAnchor(std::atomic<AnchorMT*>& slot, void* target, std::atomic<uint32_t>* strong);
        // 대상이 살아 있으면 강한 카운터를 올리고 대상 주소를, 아니면 nullptr.
        void* lockAnchor(AnchorMT* a);
        // 대상이 죽을 때: target 을 비우고 대상 블록 몫을 내립니다.
        void detachAnchor(AnchorMT* a);

        class AnchorRefMT : public Shared<AnchorRefMT, AnchorMT*> {
            using Base = Shared<AnchorRefMT, AnchorMT*>;
            friend Base;
        public:
            static constexpr AnchorMT* NONE = nullptr;
            using Base::Base;
        private:
            uint32_t retainOwner() { return get()->refs.fetch_add(1, std::memory_order_relaxed) + 1; }
            uint32_t dropOwner() { return get()->refs.fetch_sub(1, std::memory_order_acq_rel) - 1; }
            uint32_t countOwners() const { return get()->refs.load(std::memory_order_relaxed); }
            void disposeValue() { delete get(); }
        };

        // 블록의 앵커 칸. WEAK 가 아니면 비어 있는 기반이라 크기가 0 입니다.
        template<bool MT, bool WEAK> struct AnchorSlot {};
        template<> struct AnchorSlot<false, true> { WeakAnchor<void*> anchor; };
        template<> struct AnchorSlot<true, true> { std::atomic<AnchorMT*> anchor{ nullptr }; };

        enum class SharedLayout : uint8_t { INLINE, HEADER, OUTER };
        // 포인터 든 블록 판(SharedPtrBlockLayout 특수화)이면 U 를 보지 않음(불완전해도 됨). 아니면 U 가 완전해야 합니다(is_polymorphic) — 함수 몸 안에서만 봅니다.
        template<class U, bool OUTER = SharedPtrBlockLayout<U>::value> struct SharedLayoutOf {
            static constexpr SharedLayout value = (std::is_polymorphic_v<U> || SharedPtrCastable<U>::value) ? SharedLayout::HEADER : SharedLayout::INLINE;
        };
        template<class U> struct SharedLayoutOf<U, true> { static constexpr SharedLayout value = SharedLayout::OUTER; };
        template<class U> constexpr SharedLayout sharedLayoutOf = SharedLayoutOf<U>::value;

        // 머리 헤더 판: 완전 객체 바로 앞에 하나. destroy 는 실제 타입으로 값을 지우고 할당을 돌려줍니다(makeShared 가 채움).
        template<bool MT, bool WEAK> struct SharedHeader : AnchorSlot<MT, WEAK> {
            std::conditional_t<MT, std::atomic<uint32_t>, uint32_t> refs{ 1 };
            void (*destroy)(SharedHeader*) = nullptr;
        };
        // 포인터 든 블록 판: 값과 한 번에 할당해 값 바로 앞에 둡니다(꼴은 SharedHeader 와 같고, 핸들이 U* 를 따로 듦).
        template<bool MT, bool WEAK> struct SharedOuterBlock : AnchorSlot<MT, WEAK> {
            std::conditional_t<MT, std::atomic<uint32_t>, uint32_t> refs{ 1 };
            void (*destroy)(SharedOuterBlock*) = nullptr;
        };

        // 포인터 든 블록 판 핸들의 둘째 낱말. 다른 판에서는 빈 기반(크기 0).
        template<class U, bool OUTER> struct SharedOuterPtr {};
        template<class U> struct SharedOuterPtr<U, true> { U* ptr = nullptr; };

        struct SharedMakeTag {};

        template<class U, bool MT, bool WEAK>
        class SharedPtrOf : public SharedOuterPtr<U, SharedPtrBlockLayout<U>::value>, public Shared<SharedPtrOf<U, MT, WEAK>, void*> {
            static constexpr bool OUTER = SharedPtrBlockLayout<U>::value;
            using Counter = std::conditional_t<MT, std::atomic<uint32_t>, uint32_t>;
            struct Block : AnchorSlot<MT, WEAK> {
                Counter refs{ 1 };
                U value;
                template<class... Args> explicit Block(Args&&... args) : value(std::forward<Args>(args)...) {}
            };
            // 판(is_polymorphic)은 U 가 완전해야 알 수 있으므로, 쓰일 때만 만들어지는 안쪽 클래스에 둡니다
            // (U 가 불완전한 자리에서도 SharedPtr<U> 를 멤버로 둘 수 있음). 핸들 크기는 OUTER 만으로 정해집니다.
            struct Kind {
                static constexpr SharedLayout LAYOUT = sharedLayoutOf<U>;
                using Place = std::conditional_t<LAYOUT == SharedLayout::INLINE, Block,
                    std::conditional_t<LAYOUT == SharedLayout::HEADER, SharedHeader<MT, WEAK>, SharedOuterBlock<MT, WEAK>>>;
            };
            using Base = Shared<SharedPtrOf, void*>;
            friend Base;
            template<class, bool, bool> friend class SharedPtrOf;
            template<class, bool> friend class WeakPtrOf;
            template<class V, bool W, class... Args> friend SharedPtr<V, W> yr::makeShared(Args&&... args);
            template<class V, bool W, class... Args> friend SharedPtrMT<V, W> yr::makeSharedMT(Args&&... args);
            template<class D, class B, bool M, bool W> friend SharedPtrOf<D, M, W> yr::sharedDowncast(const SharedPtrOf<B, M, W>& b);
        public:
            static constexpr void* NONE = nullptr;

            SharedPtrOf() = default;
            /// 업캐스트. V 는 U 를 기반으로 하고 두 쪽 배치가 같아야 합니다(컴파일 때 검사). 값으로 받으므로 왼값은 복사(카운터 +1),
            /// 오른값은 옮김(카운터 그대로). 머리 헤더 판에서 기반 주소가 완전 객체 주소와 다르면 알리고 빈 핸들.
            template<class V, std::enable_if_t<std::conjunction_v<std::negation<std::is_same<U, V>>, std::is_base_of<U, V>>, int> = 0>
            SharedPtrOf(SharedPtrOf<V, MT, WEAK> o) {
                constexpr SharedLayout L = sharedLayoutOf<U>;
                static_assert(L != SharedLayout::INLINE, "비다형 U 의 캐스트는 SharedPtrCastable<U> 특수화로 엽니다(V 도 함께)");
                static_assert(sharedLayoutOf<V> == L, "U 와 V 의 배치가 다릅니다: 포인터 든 블록 판이면 둘 다 SharedPtrBlockLayout 특수화를, "
                                                    "비다형 캐스트면 둘 다 SharedPtrCastable 특수화를");
                static_assert(L != SharedLayout::HEADER || std::is_polymorphic_v<U> == std::is_polymorphic_v<V>,
                              "뿌리가 비다형이고 아래에서 다형이 되는 사슬은 머리 헤더 판으로 못 바꿉니다: U 와 V 에 SharedPtrBlockLayout 특수화를");
                if (!o) { return; }
                V* v = o.get();
                U* u = v;
                if constexpr (L == SharedLayout::HEADER) {
                    if (static_cast<void*>(u) != static_cast<void*>(v)) {
                        YR_DEBUG_ALERT("SharedPtr: 기반 주소가 완전 객체 주소와 다름(다중 상속 둘째 이후 기반·가상 상속) — 포인터 든 블록 판(SharedPtrBlockLayout) 이 필요합니다");
                        return;   // o 가 제 몫을 놓음
                    }
                    *this = SharedPtrOf(static_cast<void*>(u), nullptr);
                }
                else { *this = SharedPtrOf(static_cast<void*>(o.block()), u); }
                (void)o.takeValue();   // 몫은 this 로 옮겨졌음
            }
            U* get() const {
                if constexpr (OUTER) { return Base::get() ? this->ptr : nullptr; }
                else if constexpr (Kind::LAYOUT == SharedLayout::HEADER) { return static_cast<U*>(Base::get()); }
                else { return Base::get() ? &block()->value : nullptr; }
            }
            U* operator->() const { return get(); }
            U& operator*() const { return *get(); }
        private:
            // 카운터를 건드리지 않습니다. stored: 인라인 = Block*, 머리 헤더 = U*(완전 객체 주소), 포인터 든 블록 = 블록. outer 는 포인터 든 블록 판만.
            SharedPtrOf(void* stored, U* outer) : Base(stored) {
                if constexpr (OUTER) { this->ptr = outer; }
                else { (void)outer; }
            }
            // makeShared / makeSharedMT 의 머리 헤더·포인터 든 블록 판 몸: U 는 완전 타입(인라인 판은 makeShared 가 Block 을 바로 만듦).
            template<class... Args> explicit SharedPtrOf(SharedMakeTag, Args&&... args) {
                using Place = typename Kind::Place;
                static_assert(Kind::LAYOUT != SharedLayout::INLINE);
                {
                    // Place 를 값 바로 앞에 둡니다. 값의 정렬이 Place 보다 크면 할당 시작과 Place 사이가 뜹니다.
                    constexpr size_t ALIGN = alignof(U) > alignof(Place) ? alignof(U) : alignof(Place);
                    constexpr size_t OFFSET = (sizeof(Place) + alignof(U) - 1) / alignof(U) * alignof(U);
                    constexpr size_t SIZE = OFFSET + sizeof(U);
                    char* mem;
                    if constexpr (ALIGN > __STDCPP_DEFAULT_NEW_ALIGNMENT__) { mem = static_cast<char*>(::operator new(SIZE, std::align_val_t(ALIGN))); }
                    else { mem = static_cast<char*>(::operator new(SIZE)); }
                    Place* place = new (mem + OFFSET - sizeof(Place)) Place();
                    place->destroy = [](Place* p) {
                        char* at = reinterpret_cast<char*>(p) + sizeof(Place);
                        std::launder(reinterpret_cast<U*>(at))->~U();
                        p->~Place();
                        if constexpr (ALIGN > __STDCPP_DEFAULT_NEW_ALIGNMENT__) { ::operator delete(at - OFFSET, SIZE, std::align_val_t(ALIGN)); }
                        else { ::operator delete(at - OFFSET, SIZE); }
                    };
                    U* value = new (mem + OFFSET) U(std::forward<Args>(args)...);
                    if constexpr (OUTER) { *this = SharedPtrOf(place, value); }
                    else { *this = SharedPtrOf(static_cast<void*>(value), nullptr); }
                }
            }
            auto* block() const {
                using Place = typename Kind::Place;
                if constexpr (Kind::LAYOUT == SharedLayout::HEADER) { return reinterpret_cast<Place*>(static_cast<char*>(Base::get()) - sizeof(Place)); }
                else { return static_cast<Place*>(Base::get()); }
            }
            uint32_t retainOwner() {
                if constexpr (MT) { return block()->refs.fetch_add(1, std::memory_order_relaxed) + 1; }
                else { return ++block()->refs; }
            }
            uint32_t dropOwner() {
                if constexpr (MT) { return block()->refs.fetch_sub(1, std::memory_order_acq_rel) - 1; }
                else { return --block()->refs; }
            }
            uint32_t countOwners() const {
                if constexpr (MT) { return block()->refs.load(std::memory_order_relaxed); }
                else { return block()->refs; }
            }
            void disposeValue() {
                auto* b = block();
                // 강한 카운터가 0 이므로 이제 앵커를 새로 만들 쪽(강한 참조를 든 쪽)이 없습니다.
                if constexpr (WEAK && MT) {
                    if (AnchorMT* a = b->anchor.load(std::memory_order_acquire)) { detachAnchor(a); }
                }
                else if constexpr (WEAK) {
                    if (b->anchor) { b->anchor.clear(); }  // 블록 몫은 아래 지우기에서 앵커 소멸로 내려감
                }
                if constexpr (Kind::LAYOUT == SharedLayout::INLINE) { delete b; }
                else { b->destroy(b); }
            }
        };

        template<class U, bool MT>
        class WeakPtrOf : public SharedOuterPtr<U, SharedPtrBlockLayout<U>::value>,
                          public Weak<WeakPtrOf<U, MT>, std::conditional_t<MT, AnchorRefMT, WeakAnchor<void*>>> {
            static constexpr bool OUTER = SharedPtrBlockLayout<U>::value;
            using Strong = SharedPtrOf<U, MT, true>;
            using Cell = std::conditional_t<MT, AnchorRefMT, WeakAnchor<void*>>;
            using Base = Weak<WeakPtrOf, Cell>;
            friend Base;
        public:
            WeakPtrOf() = default;
            template<bool W>
            WeakPtrOf(const SharedPtrOf<U, MT, W>& s) : Base(anchorOf(s)) {
                if constexpr (OUTER) { this->ptr = s.get(); }
            }
        private:
            template<bool W>
            static Cell anchorOf(const SharedPtrOf<U, MT, W>& s) {
                if constexpr (!W) {
                    static_assert(W, "약한 참조는 WEAK = true 인 SharedPtr<U, true> / SharedPtrMT<U, true> 에서만 만들 수 있습니다");
                    return {};
                }
                else {
                    if (!s) { return {}; }
                    auto* b = s.block();
                    if constexpr (MT) { return AnchorRefMT(acquireAnchor(b->anchor, b, &b->refs)); }
                    else {
                        if (!b->anchor) { b->anchor = WeakAnchor<void*>::make(b); }
                        return b->anchor;
                    }
                }
            }
            bool alive() const {
                if constexpr (MT) { return this->getCell().get()->target.load(std::memory_order_acquire) != nullptr; }
                else { return this->getCell().alive(); }
            }
            Strong lockTarget() const {
                using Place = typename Strong::Kind::Place;
                void* t;
                if constexpr (MT) { t = lockAnchor(this->getCell().get()); }
                else {
                    t = this->getCell().target();
                    if (t) { ++static_cast<Place*>(t)->refs; }
                }
                if (!t) { return Strong(); }
                if constexpr (OUTER) { return Strong(t, this->ptr); }
                else if constexpr (Strong::Kind::LAYOUT == SharedLayout::HEADER) { return Strong(static_cast<char*>(t) + sizeof(Place), nullptr); }
                else { return Strong(t, nullptr); }
            }
        };
    }

    template<class U, bool WEAK, class... Args>
    SharedPtr<U, WEAK> makeShared(Args&&... args) {
        using P = SharedPtr<U, WEAK>;
        if constexpr (P::Kind::LAYOUT == detail::SharedLayout::INLINE) { return P(new typename P::Block(std::forward<Args>(args)...), nullptr); }
        else { return P(detail::SharedMakeTag{}, std::forward<Args>(args)...); }
    }

    template<class U, bool WEAK, class... Args>
    SharedPtrMT<U, WEAK> makeSharedMT(Args&&... args) {
        using P = SharedPtrMT<U, WEAK>;
        if constexpr (P::Kind::LAYOUT == detail::SharedLayout::INLINE) { return P(new typename P::Block(std::forward<Args>(args)...), nullptr); }
        else { return P(detail::SharedMakeTag{}, std::forward<Args>(args)...); }
    }

    template<class D, class B, bool MT, bool WEAK>
    detail::SharedPtrOf<D, MT, WEAK> sharedDowncast(const detail::SharedPtrOf<B, MT, WEAK>& b) {
        using Out = detail::SharedPtrOf<D, MT, WEAK>;
        constexpr detail::SharedLayout L = detail::sharedLayoutOf<B>;
        static_assert(std::is_base_of_v<B, D> && !std::is_same_v<B, D>, "sharedDowncast<D>: D 는 B 에서 파생한 다른 타입이어야 합니다");
        static_assert(std::is_polymorphic_v<B>, "다운캐스트는 다형 타입에서만 됩니다(비다형 SharedPtrCastable 은 업캐스트만)");
        static_assert(detail::sharedLayoutOf<D> == L, "B 와 D 의 배치가 다릅니다: 포인터 든 블록 판이면 둘 다 SharedPtrBlockLayout 특수화를");
        if (!b) { return Out(); }
        D* d = dynamic_cast<D*>(b.get());
        if (!d) { return Out(); }
        if constexpr (L == detail::SharedLayout::HEADER) {
            if (static_cast<void*>(d) != static_cast<void*>(b.get())) {
                YR_DEBUG_ALERT("sharedDowncast: D 주소가 완전 객체 주소와 다름(다중 상속 둘째 이후 기반·가상 상속) — 포인터 든 블록 판(SharedPtrBlockLayout) 이 필요합니다");
                return Out();
            }
        }
        const_cast<detail::SharedPtrOf<B, MT, WEAK>&>(b).retainOwner();
        if constexpr (L == detail::SharedLayout::OUTER) { return Out(static_cast<void*>(b.block()), d); }
        else { return Out(static_cast<void*>(d), nullptr); }
    }
}

#endif // YR_SHARED_PTR_H_
