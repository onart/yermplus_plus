#ifndef YR_SHARED_PTR_H_
#define YR_SHARED_PTR_H_

#include <atomic>
#include <type_traits>
#include "yr_shared.h"

namespace yr {

    namespace detail {
        template<class U, bool MT> class SharedPtrOf;
    }

    /// Shared 의 포인터 경우(std::shared_ptr<U> 에 해당). 카운터와 U 를 한 블록에 같이 할당하므로
    /// makeShared / makeSharedMT 로만 만듭니다. 약한 참조·사용자 삭제자·배열은 없습니다.
    ///
    /// SharedPtrMT: 카운터가 원자적입니다. 여러 스레드가 같은 대상을 복사·해제해도 됩니다.
    /// SharedPtr:   카운터가 원자적이지 않습니다. 한 대상의 소유자들은 한 스레드 안에서만 복사·해제해야 합니다.
    template<class U> using SharedPtr = detail::SharedPtrOf<U, false>;
    template<class U> using SharedPtrMT = detail::SharedPtrOf<U, true>;

    template<class U, class... Args> SharedPtr<U> makeShared(Args&&... args);
    template<class U, class... Args> SharedPtrMT<U> makeSharedMT(Args&&... args);

    namespace detail {
        template<class U, bool MT>
        class SharedPtrOf : public Shared<SharedPtrOf<U, MT>, void*> {
            struct Block {
                std::conditional_t<MT, std::atomic<uint32_t>, uint32_t> refs{ 1 };
                U value;
                template<class... Args> explicit Block(Args&&... args) : value(std::forward<Args>(args)...) {}
            };
            using Base = Shared<SharedPtrOf, void*>;
            friend Base;
            template<class V, class... Args> friend SharedPtr<V> yr::makeShared(Args&&... args);
            template<class V, class... Args> friend SharedPtrMT<V> yr::makeSharedMT(Args&&... args);
        public:
            static constexpr void* NONE = nullptr;

            SharedPtrOf() = default;
            U* get() const { return Base::get() ? &block()->value : nullptr; }
            U* operator->() const { return get(); }
            U& operator*() const { return *get(); }
        private:
            explicit SharedPtrOf(Block* b) : Base(b) {}
            Block* block() const { return static_cast<Block*>(Base::get()); }
            uint32_t retain() {
                if constexpr (MT) { return block()->refs.fetch_add(1, std::memory_order_relaxed) + 1; }
                else { return ++block()->refs; }
            }
            uint32_t drop() {
                if constexpr (MT) { return block()->refs.fetch_sub(1, std::memory_order_acq_rel) - 1; }
                else { return --block()->refs; }
            }
            uint32_t count() const {
                if constexpr (MT) { return block()->refs.load(std::memory_order_relaxed); }
                else { return block()->refs; }
            }
            void destroy() { delete block(); }
        };
    }

    template<class U, class... Args>
    SharedPtr<U> makeShared(Args&&... args) {
        return SharedPtr<U>(new typename SharedPtr<U>::Block(std::forward<Args>(args)...));
    }

    template<class U, class... Args>
    SharedPtrMT<U> makeSharedMT(Args&&... args) {
        return SharedPtrMT<U>(new typename SharedPtrMT<U>::Block(std::forward<Args>(args)...));
    }
}

#endif // YR_SHARED_PTR_H_
