#include "yr_deque.h"

#include <cstdlib>
#include <cstring>

#include "yr_log.h"

namespace yr::detail {

    void* dequeGrow(void* data, uint32_t head, uint32_t size, uint32_t* capacity, size_t elementSize, size_t needed, ArrayRelocate relocate) {
        size_t cap = *capacity ? size_t(*capacity) : 8;
        while (cap < needed) { cap *= 2; }
        if (cap > 0x80000000u) {
            YR_DEBUG_ALERT("[deque] capacity exceeds 2^31", needed);
            std::abort();
        }
        unsigned char* p = static_cast<unsigned char*>(std::malloc(cap * elementSize));
        if (!p) {
            YR_DEBUG_ALERT("[deque] allocation failed", cap * elementSize);
            std::abort();
        }
        // 링의 두 토막 [head, 끝)·[0, 남은) 을 차례대로 [0, size) 에 폄
        const uint32_t oldCap = *capacity;
        unsigned char* src = static_cast<unsigned char*>(data);
        const uint32_t firstLen = size == 0 ? 0 : (head + size <= oldCap ? size : oldCap - head);
        const uint32_t secondLen = size - firstLen;
        if (firstLen) {
            if (relocate) { relocate(p, src + size_t(head) * elementSize, firstLen); }
            else { std::memcpy(p, src + size_t(head) * elementSize, size_t(firstLen) * elementSize); }
        }
        if (secondLen) {
            if (relocate) { relocate(p + size_t(firstLen) * elementSize, src, secondLen); }
            else { std::memcpy(p + size_t(firstLen) * elementSize, src, size_t(secondLen) * elementSize); }
        }
        std::free(data);
        *capacity = uint32_t(cap);
        return p;
    }

}
