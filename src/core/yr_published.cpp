#include "yr_published.h"

#include <atomic>
#include <new>

namespace yr::detail {

    struct PublishedCore::Link {
        void* value;
        Link* older;
    };

    PublishedCore::PublishedCore(void (*destroy)(void*)) noexcept : destroy_(destroy) {
        static_assert(sizeof(std::atomic<void*>) <= sizeof(current_), "PublishedCore: 저장소가 std::atomic<void*> 보다 작습니다");
        static_assert(alignof(std::atomic<void*>) <= 8, "PublishedCore: 정렬이 8 보다 큽니다");
        static_assert(std::atomic<void*>::is_always_lock_free, "PublishedCore: 원자 포인터가 무잠금이 아닙니다");
        new (current_) std::atomic<void*>(nullptr);
    }

    PublishedCore::~PublishedCore() {
        reset();
        std::launder(reinterpret_cast<std::atomic<void*>*>(current_))->~atomic();
    }

    void* PublishedCore::load() const noexcept {
        return std::launder(reinterpret_cast<const std::atomic<void*>*>(current_))->load(std::memory_order_acquire);
    }

    // 사슬에 먼저 두고 내보냄. release — 읽는 쪽의 acquire 가 새 판을 만든 쓰기를 봄.
    void PublishedCore::publish(void* next) noexcept {
        chain_ = new Link{ next, chain_ };
        std::launder(reinterpret_cast<std::atomic<void*>*>(current_))->store(next, std::memory_order_release);
    }

    void PublishedCore::reset() noexcept {
        std::launder(reinterpret_cast<std::atomic<void*>*>(current_))->store(nullptr, std::memory_order_relaxed);
        Link* l = chain_;
        chain_ = nullptr;
        while (l) {
            Link* older = l->older;
            destroy_(l->value);
            delete l;
            l = older;
        }
    }

}
