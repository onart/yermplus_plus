#include "yr_array.h"

#include <cstdlib>
#include <cstring>

#include "yr_log.h"

namespace yr::detail {

    void* arrayGrow(void* data, uint32_t size, uint32_t* capacity, size_t elementSize, size_t needed, bool exact, ArrayRelocate relocate,
                    size_t head) {
        constexpr size_t LIMIT = 0xFFFFFFFFu;
        if (needed > LIMIT) {
            YR_DEBUG_ALERT("[array] element count exceeds uint32_t", needed);
            std::abort();
        }
        size_t cap = needed;
        if (!exact) {
            // 처음 자리 max(4, 16 바이트분), 그 뒤 ×2(한도에서 멈춤)
            const size_t first = elementSize >= 4 ? 4 : 16 / elementSize;
            const size_t doubled = *capacity > LIMIT / 2 ? LIMIT : size_t(*capacity) * 2;
            if (cap < first) { cap = first; }
            if (cap < doubled) { cap = doubled; }
        }
        // 머리가 있으면 할당은 원소 앞 head 바이트부터(돌려주는 것은 원소 자리). 머리는 realloc 이 그대로 옮기고, 옮김 함수 길은 복사.
        unsigned char* block = data ? static_cast<unsigned char*>(data) - head : nullptr;
        unsigned char* p = nullptr;
        if (!relocate) { p = static_cast<unsigned char*>(std::realloc(block, cap * elementSize + head)); }
        else {
            p = static_cast<unsigned char*>(std::malloc(cap * elementSize + head));
            if (p && block && head) { std::memcpy(p, block, head); }
            if (p && size) { relocate(p + head, data, size); }
        }
        if (!p) {
            YR_DEBUG_ALERT("[array] allocation failed", cap * elementSize + head);
            std::abort();
        }
        if (relocate) { std::free(block); }
        if (head && !block) { *reinterpret_cast<uint32_t*>(p) = 1; }   // 새 할당의 참조 수(COW 판)
        *capacity = uint32_t(cap);
        return p + head;
    }

    void arrayFree(void* data, size_t head) {
        if (data) { std::free(static_cast<unsigned char*>(data) - head); }
    }
    void arrayOverflow(size_t needed, size_t capacity) {
        YR_DEBUG_ALERT("[array] fixed capacity exceeded", needed, capacity);
        (void)needed;
        (void)capacity;
    }
    void arrayCopy(void* dst, const void* src, size_t bytes) { std::memcpy(dst, src, bytes); }
    void arrayMove(void* dst, const void* src, size_t bytes) { std::memmove(dst, src, bytes); }
    void arrayZero(void* dst, size_t bytes) { std::memset(dst, 0, bytes); }

}
