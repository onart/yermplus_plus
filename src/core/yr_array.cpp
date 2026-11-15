#include "yr_array.h"

#include <cstdlib>
#include <cstring>

#include "yr_log.h"

namespace yr::detail {

    void* arrayGrow(void* data, uint32_t size, uint32_t* capacity, size_t elementSize, size_t needed, bool exact, ArrayRelocate relocate) {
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
        void* p = nullptr;
        if (!relocate) { p = std::realloc(data, cap * elementSize); }
        else {
            p = std::malloc(cap * elementSize);
            if (p && size) { relocate(p, data, size); }
        }
        if (!p) {
            YR_DEBUG_ALERT("[array] allocation failed", cap * elementSize);
            std::abort();
        }
        if (relocate) { std::free(data); }
        *capacity = uint32_t(cap);
        return p;
    }

    void arrayFree(void* data) { std::free(data); }
    void arrayOverflow(size_t needed, size_t capacity) {
        YR_DEBUG_ALERT("[array] fixed capacity exceeded", needed, capacity);
        (void)needed;
        (void)capacity;
    }
    void arrayCopy(void* dst, const void* src, size_t bytes) { std::memcpy(dst, src, bytes); }
    void arrayMove(void* dst, const void* src, size_t bytes) { std::memmove(dst, src, bytes); }
    void arrayZero(void* dst, size_t bytes) { std::memset(dst, 0, bytes); }

}
