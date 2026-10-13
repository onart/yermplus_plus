#ifndef YR_SHARED_PTR_H_
#define YR_SHARED_PTR_H_

#include <atomic>
#include <type_traits>
#include "yr_shared.h"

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
    template<class U, bool WEAK = false> using SharedPtr = detail::SharedPtrOf<U, false, WEAK>;
    template<class U, bool WEAK = false> using SharedPtrMT = detail::SharedPtrOf<U, true, WEAK>;

    /// SharedPtr<U, true> / SharedPtrMT<U, true> 의 약한 참조. 대상 블록과 앵커를 나눠 갖고, 대상이 죽으면
    /// 앵커가 비워집니다(구 저장소 Updatee** 와 같은 이중 포인터, 앵커 수명은 Shared 로). 앵커는 첫 약한 참조를
    /// 만들 때 생깁니다. 블록 메모리는 마지막 강한 참조가 놓일 때 바로 돌려줍니다.
    template<class U> using WeakPtr = detail::WeakPtrOf<U, false>;
    template<class U> using WeakPtrMT = detail::WeakPtrOf<U, true>;

    template<class U, bool WEAK = false, class... Args> SharedPtr<U, WEAK> makeShared(Args&&... args);
    template<class U, bool WEAK = false, class... Args> SharedPtrMT<U, WEAK> makeSharedMT(Args&&... args);

    namespace detail {
        // MT 앵커: 대상 블록 주소와 그 블록의 강한 카운터 주소. 대상이 죽으면 target 이 비워집니다.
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

        template<class U, bool MT, bool WEAK>
        class SharedPtrOf : public Shared<SharedPtrOf<U, MT, WEAK>, void*> {
            using Counter = std::conditional_t<MT, std::atomic<uint32_t>, uint32_t>;
            struct Block : AnchorSlot<MT, WEAK> {
                Counter refs{ 1 };
                U value;
                template<class... Args> explicit Block(Args&&... args) : value(std::forward<Args>(args)...) {}
            };
            using Base = Shared<SharedPtrOf, void*>;
            friend Base;
            friend class WeakPtrOf<U, MT>;
            template<class V, bool W, class... Args> friend SharedPtr<V, W> yr::makeShared(Args&&... args);
            template<class V, bool W, class... Args> friend SharedPtrMT<V, W> yr::makeSharedMT(Args&&... args);
        public:
            static constexpr void* NONE = nullptr;

            SharedPtrOf() = default;
            U* get() const { return Base::get() ? &block()->value : nullptr; }
            U* operator->() const { return get(); }
            U& operator*() const { return *get(); }
        private:
            explicit SharedPtrOf(Block* b) : Base(b) {}
            Block* block() const { return static_cast<Block*>(Base::get()); }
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
                Block* b = block();
                // 강한 카운터가 0 이므로 이제 앵커를 새로 만들 쪽(강한 참조를 든 쪽)이 없습니다.
                if constexpr (WEAK && MT) {
                    if (AnchorMT* a = b->anchor.load(std::memory_order_acquire)) { detachAnchor(a); }
                }
                else if constexpr (WEAK) {
                    if (b->anchor) { b->anchor.clear(); }  // 블록 몫은 아래 delete 에서 앵커 소멸로 내려감
                }
                delete b;
            }
        };

        template<class U, bool MT>
        class WeakPtrOf : public Weak<WeakPtrOf<U, MT>, std::conditional_t<MT, AnchorRefMT, WeakAnchor<void*>>> {
            using Strong = SharedPtrOf<U, MT, true>;
            using Cell = std::conditional_t<MT, AnchorRefMT, WeakAnchor<void*>>;
            using Base = Weak<WeakPtrOf, Cell>;
            friend Base;
        public:
            WeakPtrOf() = default;
            template<bool W>
            WeakPtrOf(const SharedPtrOf<U, MT, W>& s) : Base(anchorOf(s)) {}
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
                if constexpr (MT) {
                    void* t = lockAnchor(this->getCell().get());
                    return t ? Strong(static_cast<typename Strong::Block*>(t)) : Strong();
                }
                else {
                    auto* b = static_cast<typename Strong::Block*>(this->getCell().target());
                    if (!b) { return Strong(); }
                    ++b->refs;
                    return Strong(b);
                }
            }
        };
    }

    template<class U, bool WEAK, class... Args>
    SharedPtr<U, WEAK> makeShared(Args&&... args) {
        return SharedPtr<U, WEAK>(new typename SharedPtr<U, WEAK>::Block(std::forward<Args>(args)...));
    }

    template<class U, bool WEAK, class... Args>
    SharedPtrMT<U, WEAK> makeSharedMT(Args&&... args) {
        return SharedPtrMT<U, WEAK>(new typename SharedPtrMT<U, WEAK>::Block(std::forward<Args>(args)...));
    }
}

#endif // YR_SHARED_PTR_H_
