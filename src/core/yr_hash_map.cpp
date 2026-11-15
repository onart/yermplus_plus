#include "yr_hash_map.h"

#include <cstdlib>
#include <cstring>

#include "yr_log.h"

namespace yr::detail {

    namespace {
        /// 한 덩이: [꼬리표 capacity][해시 capacity × 4][원소 capacity × elementSize] (원소는 elementAlign 에 맞춤).
        size_t slotsOffset(uint32_t capacity, size_t elementAlign) noexcept {
            const size_t raw = size_t(capacity) + size_t(capacity) * 4;
            const size_t a = elementAlign < 8 ? 8 : elementAlign;
            return (raw + a - 1) / a * a;
        }

        void allocate(HashCore* c, uint32_t capacity, size_t elementSize, size_t elementAlign) {
            const size_t off = slotsOffset(capacity, elementAlign);
            const size_t bytes = off + size_t(capacity) * elementSize;
            // malloc 은 max_align_t(16) 에 맞춤 — 그보다 큰 정렬의 원소는 받지 않음
            if (elementAlign > 16) {
                YR_DEBUG_ALERT("[hash] element alignment above 16 is not supported", elementAlign);
                std::abort();
            }
            unsigned char* p = static_cast<unsigned char*>(std::malloc(bytes));
            if (!p) {
                YR_DEBUG_ALERT("[hash] allocation failed", bytes);
                std::abort();
            }
            std::memset(p, HASH_EMPTY, capacity);
            c->ctrl = p;
            c->hashes = reinterpret_cast<uint32_t*>(p + capacity);
            c->slots = p + off;
            c->capacity = capacity;
            c->size = 0;
            c->deleted = 0;
        }

        uint32_t claimIn(HashCore* c, uint32_t hash) noexcept {
            const uint32_t mask = c->capacity - 1;
            for (uint32_t i = hash & mask;; i = (i + 1) & mask) {
                const uint8_t t = c->ctrl[i];
                if (t == HASH_EMPTY || t == HASH_DELETED) {
                    if (t == HASH_DELETED) { --c->deleted; }
                    c->ctrl[i] = uint8_t(hash >> 25);
                    c->hashes[i] = hash;
                    ++c->size;
                    return i;
                }
            }
        }
    }

    void hashReserve(HashCore* c, size_t elementSize, size_t elementAlign, size_t n, ArrayRelocate relocate) {
        // 채움 한도: (원소 + 지운 칸) ≤ 용량 × 7/8
        if (c->capacity && (n + c->deleted) * 8 <= size_t(c->capacity) * 7) { return; }
        size_t cap = c->capacity ? c->capacity : 8;
        while (n * 8 > cap * 7) { cap *= 2; }
        if (cap > 0x80000000u) {
            YR_DEBUG_ALERT("[hash] capacity exceeds 2^31", n);
            std::abort();
        }
        HashCore old = *c;
        allocate(c, uint32_t(cap), elementSize, elementAlign);
        for (uint32_t i = 0; i < old.capacity; ++i) {
            if (old.ctrl[i] >= HASH_EMPTY) { continue; }
            const uint32_t j = claimIn(c, old.hashes[i]);
            void* dst = c->slots + size_t(j) * elementSize;
            void* src = old.slots + size_t(i) * elementSize;
            if (relocate) { relocate(dst, src, 1); }
            else { std::memcpy(dst, src, elementSize); }
        }
        std::free(old.ctrl);
    }

    uint32_t hashClaim(HashCore* c, uint32_t hash) noexcept { return claimIn(c, hash); }

    void hashRelease(HashCore* c, uint32_t i) noexcept {
        // 다음 칸이 비었으면 이 칸도 빈 칸으로(탐사 사슬이 여기서 끝나도 됨), 아니면 지운 칸 표시
        const uint32_t next = (i + 1) & (c->capacity - 1);
        if (c->ctrl[next] == HASH_EMPTY) { c->ctrl[i] = HASH_EMPTY; }
        else {
            c->ctrl[i] = HASH_DELETED;
            ++c->deleted;
        }
        --c->size;
    }

    void hashFree(HashCore* c) noexcept {
        std::free(c->ctrl);
        *c = HashCore{};
    }

    void hashClear(HashCore* c) noexcept {
        if (c->capacity) { std::memset(c->ctrl, HASH_EMPTY, c->capacity); }
        c->size = 0;
        c->deleted = 0;
    }

    uint32_t hashNextFull(const HashCore* c, uint32_t i) noexcept {
        while (i < c->capacity && c->ctrl[i] >= HASH_EMPTY) { ++i; }
        return i;
    }

}
