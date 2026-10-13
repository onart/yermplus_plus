#ifndef YR_TICKET_VECTOR_H_
#define YR_TICKET_VECTOR_H_

#include <cstdint>
#include <new>
#include <utility>
#include <vector>
#include "yr_piecewise.h"
#include "yr_system.h"
#include "yr_unique.h"

namespace yr {

    class TicketIndex;

    namespace detail {
        /// UniqueTicket 이 드는 값. 칸은 해지될 때까지 움직이지 않으므로 칸 번호가 곧 티켓입니다.
        /// 세대가 없습니다. 해지할 수 있는 쪽이 UniqueTicket 하나뿐이고 원시 값을 밖으로 내주지 않으므로
        /// 해지된 번호를 든 옛 티켓이 생기지 않습니다.
        struct Ticket {
            TicketIndex* owner = nullptr;
            uint32_t index = 0;
            bool operator==(const Ticket& o) const { return owner == o.owner && index == o.index; }
        };
    }

    /// TicketVector 의 비템플릿 부분. 살아 있는 칸 비트 배열과 빈 번호 스택을 맡고, 원소는 모릅니다.
    /// 원소 파괴는 TicketVector 가 넘긴 함수로 합니다.
    class TicketIndex {
    public:
        using DestroyFn = void (*)(void* ctx, uint32_t index);

        TicketIndex(DestroyFn destroy, void* ctx) : destroyFn(destroy), destroyCtx(ctx) {}
        TicketIndex(const TicketIndex&) = delete;
        TicketIndex& operator=(const TicketIndex&) = delete;

        /// 빈 번호가 없어 다음 acquire 가 칸을 늘리는지.
        bool full() const { return freeIndices.empty(); }
        /// 빈 칸 하나를 살아 있다고 표시하고 번호를 돌려줍니다. 빈 번호가 없으면 grow 칸을 늘리고
        /// 새 번호를 작은 번호부터 나가도록 쌓습니다.
        uint32_t acquire(uint32_t grow);
        /// 칸을 비우고 원소를 파괴합니다. 번호는 스택 맨 위로 가서 다음 acquire 가 가장 먼저 씁니다.
        /// 살아 있는 칸에만 부릅니다(검사하지 않음).
        void erase(uint32_t index);

        uint32_t size() const { return live; }
        /// 순회용. 단어 i 의 비트 k 가 칸 i * 64 + k 입니다.
        size_t wordCount() const { return bits.size(); }
        uint64_t word(size_t i) const { return bits[i]; }
    private:
        std::vector<uint64_t> bits;
        std::vector<uint32_t> freeIndices;
        uint32_t slots = 0;
        uint32_t live = 0;
        DestroyFn destroyFn;
        void* destroyCtx;
    };

    /// TicketVector 에 등록한 원소의 소유자(Unique). 소멸하거나 reset 하면 원소를 지웁니다. 해지는 이것으로만 합니다.
    /// release() 는 닫혀 있고 원시 값도 내주지 않습니다(세대 없이 안전한 근거).
    /// 원소의 TicketVector 보다 먼저 사라져야 합니다(컨테이너는 살아 있는 소유자를 추적하지 않습니다).
    class UniqueTicket : public Unique<UniqueTicket, detail::Ticket> {
        friend Unique;
        template<class T, uint32_t N> friend class TicketVector;
    public:
        static constexpr detail::Ticket NONE{};
        UniqueTicket() = default;
    private:
        using Unique::get;
        explicit UniqueTicket(detail::Ticket t) : Unique(t) {}
        void disposeValue() { get().owner->erase(get().index); }
    };

    /// 칸이 움직이지 않는 자료 벡터 + 유니크 티켓.
    ///
    /// 해지된 칸은 비워 두고 번호를 재사용합니다(압축 없음). 그래서 순회 순서는 칸 순서이고 등록 순서와 다릅니다.
    /// 칸이 모자라면 N 칸씩 늘립니다. 조각 단위로 할당하므로 원소 주소도 해지될 때까지 그대로입니다.
    ///
    /// 순회 중 해지는 안전합니다(지워진 원소는 건너뜀). 순회 중 추가된 원소는 이번 순회에서 보일 수도 안 보일 수도
    /// 있습니다. 콜백이 자기 자신을 해지하면 그 순간 원소가 파괴되므로, 해지한 뒤에는 자기 캡처를 건드리면 안 됩니다.
    template<class T, uint32_t N = 64>
    class TicketVector {
        static_assert(N >= 1, "늘리는 칸 수는 1 이상이어야 합니다");
    public:
        TicketVector() : index(&destroySlot, this) {}
        TicketVector(const TicketVector&) = delete;
        TicketVector& operator=(const TicketVector&) = delete;
        ~TicketVector() { forEachIndex([this](uint32_t i) { slot(i)->~T(); }); }

        template<class... Args>
        UniqueTicket emplace(Args&&... args) {
            if (index.full()) {
                for (uint32_t k = 0; k < N; ++k) { storage.emplace_back(); }
            }
            uint32_t i = index.acquire(N);
            ::new (static_cast<void*>(storage[i].bytes)) T(std::forward<Args>(args)...);
            return UniqueTicket(detail::Ticket{ &index, i });
        }
        /// 티켓의 원소. 비었거나 다른 컨테이너의 티켓이면 nullptr. 티켓이 살아 있으면 칸도 살아 있습니다.
        T* find(const UniqueTicket& t) {
            const detail::Ticket& v = t.get();
            return v.owner == &index ? slot(v.index) : nullptr;
        }

        /// 살아 있는 원소를 칸 순서대로 f(T&) 에 넘깁니다.
        template<class F>
        void forEach(F&& f) { forEachIndex([&](uint32_t i) { f(*slot(i)); }); }
        uint32_t size() const { return index.size(); }
        bool empty() const { return index.size() == 0; }
    private:
        struct alignas(T) Raw { unsigned char bytes[sizeof(T)]; };

        T* slot(uint32_t i) { return std::launder(reinterpret_cast<T*>(storage[i].bytes)); }
        static void destroySlot(void* ctx, uint32_t i) { static_cast<TicketVector*>(ctx)->slot(i)->~T(); }

        // 단어를 매번 다시 읽고 이미 지난 비트를 가립니다. 그래서 순회 중 해지된 원소는 건너뜁니다.
        template<class F>
        void forEachIndex(F&& f) {
            for (size_t w = 0; w < index.wordCount(); ++w) {
                const uint32_t base = static_cast<uint32_t>(w << 6);
                for (uint64_t bits = index.word(w); bits; ) {
                    const int k = countTrailingZeros(bits);
                    f(base + static_cast<uint32_t>(k));
                    bits = k == 63 ? 0 : index.word(w) & (~0ull << (k + 1));
                }
            }
        }

        Piecewise<Raw, N> storage;
        TicketIndex index;
    };
}

#endif // YR_TICKET_VECTOR_H_
