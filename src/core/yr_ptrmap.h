#ifndef YR_PTRMAP_H_
#define YR_PTRMAP_H_

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

namespace yr {

    /// 키가 포인터인 해시 맵. std::unordered_map 을 대신합니다.
    ///
    /// 체이닝은 조회가 "버킷 -> 노드 포인터 -> 키" 라 의존적 로드가 둘이고, 노드가 힙에
    /// 흩어져 캐시 미스도 대개 둘입니다. 여기서는 평평한 배열 하나에 직접 넣고 충돌 시
    /// 옆 칸을 봅니다. 탐사가 연속 메모리라 보통 미스 한 번으로 끝납니다.
    ///
    /// **묘비를 쓰지 않습니다.** 삭제할 때 뒤쪽 원소를 앞으로 당겨 사슬을 메웁니다
    /// (Knuth Algorithm R). 엔티티가 계속 죽는 워크로드라, 묘비가 쌓이면 탐사 사슬이
    /// 영영 짧아지지 않기 때문입니다.
    ///
    /// **해시는 반드시 섞습니다.** 키가 8바이트 정렬 힙 포인터라 하위 3비트가 늘 0이고,
    /// 같은 풀에서 나오면 사실상 등차수열입니다. 항등 해시 + 마스킹이면 표의 1/8만 쓰게
    /// 됩니다. 큰 홀수를 곱해 하위 정보를 상위로 번지게 한 뒤 **상위 비트를** 취합니다.
    ///
    /// 재해싱은 모든 슬롯 주소를 바꿉니다. find() 가 돌려준 포인터는 **다음 insert 까지만**
    /// 유효합니다. 표 안쪽을 가리키는 참조를 오래 들고 있지 마십시오.
    template<class Value>
    class PtrMap {
    public:
        static constexpr size_t MIN_CAPACITY = 16;

        PtrMap() = default;
        PtrMap(const PtrMap&) = delete;
        PtrMap& operator=(const PtrMap&) = delete;

        PtrMap(PtrMap&& o) noexcept : slots(o.slots), mask(o.mask), count(o.count), shift(o.shift) {
            o.slots = nullptr; o.mask = 0; o.count = 0; o.shift = 0;
        }
        PtrMap& operator=(PtrMap&& o) noexcept {
            if (this != &o) {
                release();
                slots = o.slots; mask = o.mask; count = o.count; shift = o.shift;
                o.slots = nullptr; o.mask = 0; o.count = 0; o.shift = 0;
            }
            return *this;
        }
        ~PtrMap() { release(); }

        size_t size() const noexcept { return count; }
        bool empty() const noexcept { return count == 0; }
        size_t capacity() const noexcept { return slots ? mask + 1 : 0; }

        Value* find(const void* key) noexcept {
            if (!slots || !key) { return nullptr; }
            size_t i = slotOf(key);
            for (;;) {
                const void* k = slots[i].key;
                if (k == key) { return slots[i].ptr(); }
                if (!k) { return nullptr; }
                i = (i + 1) & mask;
            }
        }
        const Value* find(const void* key) const noexcept {
            return const_cast<PtrMap*>(this)->find(key);
        }

        /// 이미 있으면 기존 값의 참조를 돌려주고 v 는 버립니다.
        /// inserted 가 널이 아니면 새로 넣었는지를 씁니다.
        Value& insert(const void* key, Value v, bool* inserted = nullptr) {
            if ((count + 1) * 4 > capacity() * 3) { grow(); }
            size_t i = slotOf(key);
            for (;;) {
                const void* k = slots[i].key;
                if (!k) { break; }
                if (k == key) { if (inserted) { *inserted = false; } return *slots[i].ptr(); }
                i = (i + 1) & mask;
            }
            slots[i].key = key;
            ::new (static_cast<void*>(slots[i].buf)) Value(std::move(v));
            ++count;
            if (inserted) { *inserted = true; }
            return *slots[i].ptr();
        }

        /// 역방향 이동 삭제. 묘비를 남기지 않습니다.
        bool erase(const void* key) noexcept {
            if (!slots || !key) { return false; }
            size_t i = slotOf(key);
            for (;;) {
                const void* k = slots[i].key;
                if (!k) { return false; }
                if (k == key) { break; }
                i = (i + 1) & mask;
            }
            destroyAt(i);
            --count;

            // 빈 자리(i) 뒤를 훑으며 자기 자리 쪽으로 당길 수 있는 것을 끌어옵니다.
            size_t j = i;
            for (;;) {
                j = (j + 1) & mask;
                const void* kj = slots[j].key;
                if (!kj) { break; }
                const size_t disp = (j - slotOf(kj)) & mask;   // j 가 제자리에서 밀린 거리
                const size_t back = (j - i) & mask;            // i 까지 당길 거리
                if (disp < back) { continue; }                 // 당기면 사슬이 끊김
                slots[i].key = kj;
                ::new (static_cast<void*>(slots[i].buf)) Value(std::move(*slots[j].ptr()));
                destroyAt(j);
                i = j;
            }
            return true;
        }

        /// 값을 전부 없애고 표는 남깁니다.
        void clear() noexcept {
            for (size_t i = 0, n = capacity(); i < n; ++i) {
                if (slots[i].key) { destroyAt(i); }
            }
            count = 0;
        }

        /// 표까지 반납합니다.
        void release() noexcept {
            if (!slots) { return; }
            clear();
            delete[] slots;
            slots = nullptr; mask = 0; shift = 0;
        }

        void reserve(size_t n) {
            size_t want = MIN_CAPACITY;
            while (want * 3 < (n + 1) * 4) { want *= 2; }
            if (want > capacity()) { rehash(want); }
        }

        /// f(const void* key, Value&) 를 원소마다 부릅니다. 순서는 정해져 있지 않습니다.
        template<class F>
        void forEach(F&& f) {
            for (size_t i = 0, n = capacity(); i < n; ++i) {
                if (slots[i].key) { f(slots[i].key, *slots[i].ptr()); }
            }
        }

        /// 진단용. 이 키를 찾는 데 본 칸 수. 1 이면 첫 자리에서 바로 나왔다는 뜻입니다.
        size_t probesFor(const void* key) const noexcept {
            if (!slots || !key) { return 0; }
            size_t i = slotOf(key), n = 1;
            for (;;) {
                const void* k = slots[i].key;
                if (k == key || !k) { return n; }
                i = (i + 1) & mask; ++n;
            }
        }

    private:
        struct Slot {
            const void* key;
            alignas(Value) unsigned char buf[sizeof(Value)];
            Value* ptr() noexcept { return reinterpret_cast<Value*>(buf); }
        };

        /// 곱셈-시프트(피보나치). 상위 비트를 취해야 가장 잘 섞인 부분을 씁니다.
        size_t slotOf(const void* p) const noexcept {
            const uint64_t x = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p));
            return static_cast<size_t>((x * 0x9E3779B97F4A7C15ull) >> shift);
        }

        void destroyAt(size_t i) noexcept {
            slots[i].ptr()->~Value();
            slots[i].key = nullptr;
        }

        void grow() { rehash(slots ? (mask + 1) * 2 : MIN_CAPACITY); }

        void rehash(size_t newCap) {
            Slot* old = slots;
            const size_t oldCap = capacity();

            slots = new Slot[newCap];
            for (size_t i = 0; i < newCap; ++i) { slots[i].key = nullptr; }
            mask = newCap - 1;
            shift = 64;
            for (size_t c = newCap; c > 1; c >>= 1) { --shift; }   // shift = 64 - log2(newCap)
            count = 0;

            if (old) {
                for (size_t i = 0; i < oldCap; ++i) {
                    if (old[i].key) {
                        insertFresh(old[i].key, std::move(*old[i].ptr()));
                        old[i].ptr()->~Value();
                    }
                }
                delete[] old;   // Slot 은 trivially destructible
            }
        }

        /// 중복도 성장도 없다고 보고 넣습니다(재해싱 전용).
        void insertFresh(const void* key, Value&& v) {
            size_t i = slotOf(key);
            while (slots[i].key) { i = (i + 1) & mask; }
            slots[i].key = key;
            ::new (static_cast<void*>(slots[i].buf)) Value(std::move(v));
            ++count;
        }

        Slot* slots = nullptr;
        size_t mask = 0;
        size_t count = 0;
        uint32_t shift = 0;   // 64 - log2(capacity)
    };
}

#endif // YR_PTRMAP_H_
