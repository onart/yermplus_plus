#include "yr_ticket_vector.h"

namespace yr {

    uint32_t TicketIndex::acquire(uint32_t grow) {
        if (freeIndices.empty()) {
            const uint32_t first = slots;
            slots += grow;
            bits.resize((static_cast<size_t>(slots) + 63) >> 6, 0);
            // 큰 번호부터 쌓아 작은 번호부터 나가게 합니다.
            for (uint32_t i = slots; i-- > first; ) { freeIndices.push_back(i); }
        }
        const uint32_t i = freeIndices.back();
        freeIndices.pop_back();
        bits[i >> 6] |= uint64_t(1) << (i & 63);
        ++live;
        return i;
    }

    void TicketIndex::erase(uint32_t index) {
        bits[index >> 6] &= ~(uint64_t(1) << (index & 63));
        --live;
        // 파괴가 끝난 뒤에 번호를 돌려줍니다. 원소 소멸자 안에서 등록이 일어나도 파괴 중인 칸을 받지 않도록.
        destroyFn(destroyCtx, index);
        freeIndices.push_back(index);
    }
}
