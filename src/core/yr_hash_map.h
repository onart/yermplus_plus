#ifndef YR_HASH_MAP_H_
#define YR_HASH_MAP_H_

// 해시 표(spec-24 SD 3+5, std::unordered_map·unordered_set 대신).
//
//   HashMap<K, V, H = Hash<K>>   열쇠 → 값. 원소는 Pair<K, V>(열쇠를 고치지 마십시오 — 다시 배치할 때 옮기려고 const 가 아님).
//   HashSet<K, H = Hash<K>>      열쇠만.
//   DeepCopyHashMap·DeepCopyHashSet  = …, Own::DEEP_COPY: 복사 생성·대입이 깊은 복사. 기본은 unique(이동만, clone()).
//
// 꼴: 열린 주소(선형 탐사), 용량은 2 의 거듭제곱, 칸마다 1 바이트 꼬리표(0~127 = 해시 위 7 비트, 0x80 빈 칸, 0xFE 지운 칸)와
// 32 비트 해시를 따로 둡니다. 찾기는 꼬리표 → 해시 → 열쇠 순으로 거르고(이 헤더, 인라인), 할당·다시 배치·넣을 칸 고르기는
// yr_hash_map.cpp 의 비템플릿 핵심이 바이트로 합니다(저장된 해시로 다시 배치하므로 해시 함수를 다시 부르지 않음).
// 채움은 (원소 + 지운 칸) ≤ 용량 × 7/8. 원소 자리는 다시 배치될 때 바뀝니다(자리 고정이 필요하면 값을 UniquePtr 로).
// 돌기 차례는 정해지지 않습니다. 돌면서 지우기는 it = erase(it) — 지워도 다른 원소는 옮겨지지 않습니다.
//
// 찾기는 열쇠와 다른 타입으로도 됩니다(H 와 == 가 그 타입을 받으면): HashMap<String, X> 를 StringView 로 찾아도 할당이 없습니다.
// 기본 해시 Hash<K>: 정수·열거·포인터는 splitmix64 마무리 섞기, String·StringView 는 StringHash. 그 밖의 타입은 Hash<T> 를 특수화하거나 H 로.

#include <cstddef>
#include <cstdint>

#include "yr_array.h"
#include "yr_pair.h"
#include "yr_string.h"
#include "yr_deep_copy.h"
#include "yr_tmp.h"

namespace yr {

    namespace detail {
        /// splitmix64 마무리 섞기(정수 열쇠의 비트를 고루 퍼뜨림 — 꼬리표가 위 7 비트를 씀).
        inline size_t hashMix(uint64_t x) noexcept {
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            return size_t(x ^ (x >> 31));
        }
    }

    /// 기본 해시. 열거는 여기서, 정수·포인터·String 계열은 아래 특수화. 그 밖의 타입은 특수화하거나 HashMap 의 H 로.
    template<class T>
    struct Hash {
        size_t operator()(T v) const noexcept {
            static_assert(__is_enum(T), "Hash<T>: 이 타입의 해시를 특수화하거나 HashMap 의 H 로 넘기십시오");
            return detail::hashMix(uint64_t(v));
        }
    };
    template<class T>
    struct Hash<T*> {
        size_t operator()(const T* p) const noexcept { return detail::hashMix(uint64_t(reinterpret_cast<uintptr_t>(p))); }
    };
#define YR_HASH_INTEGER(T)     template<> struct Hash<T> { size_t operator()(T v) const noexcept { return detail::hashMix(uint64_t(v)); } };
    YR_HASH_INTEGER(bool)
    YR_HASH_INTEGER(char)
    YR_HASH_INTEGER(signed char)
    YR_HASH_INTEGER(unsigned char)
    YR_HASH_INTEGER(char16_t)
    YR_HASH_INTEGER(char32_t)
    YR_HASH_INTEGER(wchar_t)
    YR_HASH_INTEGER(short)
    YR_HASH_INTEGER(unsigned short)
    YR_HASH_INTEGER(int)
    YR_HASH_INTEGER(unsigned int)
    YR_HASH_INTEGER(long)
    YR_HASH_INTEGER(unsigned long)
    YR_HASH_INTEGER(long long)
    YR_HASH_INTEGER(unsigned long long)
#undef YR_HASH_INTEGER
    template<> struct Hash<String> : StringHash {};
    template<> struct Hash<DeepCopyString> : StringHash {};
    template<> struct Hash<StringView> : StringHash {};

    namespace detail {
        constexpr uint8_t HASH_EMPTY = 0x80;
        constexpr uint8_t HASH_DELETED = 0xFE;

        /// 해시 표의 바이트 꼴(템플릿이 원소 타입을 씌움). ctrl·hashes·slots 는 한 덩이.
        struct HashCore {
            uint8_t* ctrl = nullptr;
            uint32_t* hashes = nullptr;
            unsigned char* slots = nullptr;
            uint32_t capacity = 0;
            uint32_t size = 0;
            uint32_t deleted = 0;
        };
        /// 원소 n 개가 채움 한도 안에 들도록 용량을 마련합니다(지운 칸이 많으면 같은 용량으로 다시 배치). 원소는 relocate 로 옮김
        /// (nullptr 이면 바이트 복사).
        void hashReserve(HashCore* c, size_t elementSize, size_t elementAlign, size_t n, ArrayRelocate relocate);
        /// hash 의 새 원소가 들어갈 칸을 고르고 꼬리표·해시를 적습니다(자리는 이미 있음). 칸 번호.
        uint32_t hashClaim(HashCore* c, uint32_t hash) noexcept;
        /// 칸 i 를 지운 칸으로(원소 소멸은 부르는 쪽).
        void hashRelease(HashCore* c, uint32_t i) noexcept;
        void hashFree(HashCore* c) noexcept;
        /// 모든 칸을 비움(원소 소멸은 부르는 쪽, 용량은 그대로).
        void hashClear(HashCore* c) noexcept;
        /// i 부터 다음 찬 칸(없으면 capacity).
        uint32_t hashNextFull(const HashCore* c, uint32_t i) noexcept;

        inline uint32_t hashFold(size_t h) noexcept {
            const uint64_t x = uint64_t(h);
            return uint32_t(x ^ (x >> 32));
        }

        /// HashMap·HashSet 의 몸통. E 는 원소(Pair<K, V> 또는 K), KeyOf 는 원소의 열쇠를 꺼냄.
        template<class Self, class E, class K, class H, class KeyOf>
        class HashTable {
        public:
            class Iterator {
            public:
                Iterator(const HashTable* t, uint32_t i) noexcept : t_(t), i_(i) {}
                E& operator*() const noexcept { return const_cast<HashTable*>(t_)->slot(i_); }
                E* operator->() const noexcept { return &const_cast<HashTable*>(t_)->slot(i_); }
                Iterator& operator++() noexcept {
                    i_ = hashNextFull(&t_->c_, i_ + 1);
                    return *this;
                }
                bool operator==(const Iterator& o) const noexcept { return i_ == o.i_; }
                bool operator!=(const Iterator& o) const noexcept { return i_ != o.i_; }
                uint32_t index() const noexcept { return i_; }
            private:
                const HashTable* t_;
                uint32_t i_;
            };

            HashTable() noexcept = default;
            HashTable(const HashTable&) = delete;
            HashTable& operator=(const HashTable&) = delete;
            HashTable(HashTable&& o) noexcept : c_(o.c_) { o.c_ = HashCore{}; }
            HashTable& operator=(HashTable&& o) noexcept {
                if (this != &o) {
                    destroyAll();
                    hashFree(&c_);
                    c_ = o.c_;
                    o.c_ = HashCore{};
                }
                return *this;
            }
            ~HashTable() {
                destroyAll();
                hashFree(&c_);
            }

            size_t size() const noexcept { return c_.size; }
            bool empty() const noexcept { return c_.size == 0; }
            size_t capacity() const noexcept { return c_.capacity; }
            Iterator begin() const noexcept { return Iterator(this, c_.capacity ? hashNextFull(&c_, 0) : 0); }
            Iterator end() const noexcept { return Iterator(this, c_.capacity); }

            /// 원소 n 개를 다시 배치 없이 넣을 만큼 마련합니다.
            void reserve(size_t n) { hashReserve(&c_, sizeof(E), alignof(E), n, relocateFn()); }
            void clear() noexcept {
                destroyAll();
                hashClear(&c_);
            }
            template<class Q>
            bool contains(const Q& key) const noexcept { return lookup(key) != NOT_FOUND; }
            /// 반복자로 찾기(없으면 end()).
            template<class Q>
            Iterator locate(const Q& key) const noexcept {
                const uint32_t i = lookup(key);
                return Iterator(this, i == NOT_FOUND ? c_.capacity : i);
            }
            template<class Q>
            bool erase(const Q& key) noexcept {
                const uint32_t i = lookup(key);
                if (i == NOT_FOUND) { return false; }
                slot(i).~E();
                hashRelease(&c_, i);
                return true;
            }
            /// it 을 지우고 다음 원소를 돌려줍니다.
            Iterator erase(Iterator it) noexcept {
                const uint32_t i = it.index();
                slot(i).~E();
                hashRelease(&c_, i);
                return Iterator(this, hashNextFull(&c_, i + 1));
            }
            void swap(HashTable& o) noexcept {
                const HashCore t = c_;
                c_ = o.c_;
                o.c_ = t;
            }

        protected:
            static constexpr uint32_t NOT_FOUND = 0xFFFFFFFFu;

            E& slot(uint32_t i) noexcept { return reinterpret_cast<E*>(c_.slots)[i]; }
            const E& slot(uint32_t i) const noexcept { return reinterpret_cast<const E*>(c_.slots)[i]; }

            static ArrayRelocate relocateFn() noexcept {
                if constexpr (__is_trivially_copyable(E)) { return nullptr; }
                else { return &relocate; }
            }
            static void relocate(void* dst, void* src, size_t n) {
                E* d = static_cast<E*>(dst);
                E* s = static_cast<E*>(src);
                for (size_t i = 0; i < n; ++i) {
                    new (ArrayPlace{}, d + i) E(static_cast<E&&>(s[i]));
                    s[i].~E();
                }
            }
            void destroyAll() noexcept {
                if constexpr (!__is_trivially_copyable(E)) {
                    for (uint32_t i = 0; i < c_.capacity; ++i) {
                        if (c_.ctrl[i] < HASH_EMPTY) { slot(i).~E(); }
                    }
                }
            }
            template<class Q>
            uint32_t lookup(const Q& key) const noexcept {
                if (c_.size == 0) { return NOT_FOUND; }
                const uint32_t h = hashFold(H{}(key));
                const uint8_t tag = uint8_t(h >> 25);
                const uint32_t mask = c_.capacity - 1;
                for (uint32_t i = h & mask;; i = (i + 1) & mask) {
                    const uint8_t t = c_.ctrl[i];
                    if (t == HASH_EMPTY) { return NOT_FOUND; }
                    if (t == tag && c_.hashes[i] == h && KeyOf::get(slot(i)) == key) { return i; }
                }
            }
            /// key 의 칸을 찾고, 없으면 make(자리) 로 새 원소를 만들어 넣습니다. (칸, 새로 넣었는가).
            template<class Q, class Make>
            Pair<uint32_t, bool> findOrInsert(const Q& key, Make&& make) {
                const uint32_t found = lookup(key);
                if (found != NOT_FOUND) { return Pair<uint32_t, bool>{ found, false }; }
                hashReserve(&c_, sizeof(E), alignof(E), size_t(c_.size) + 1, relocateFn());
                const uint32_t i = hashClaim(&c_, hashFold(H{}(key)));
                make(&slot(i));
                return Pair<uint32_t, bool>{ i, true };
            }
            void cloneInto(Self* r) const {
                r->reserve(c_.size);
                for (uint32_t i = 0; i < c_.capacity; ++i) {
                    if (c_.ctrl[i] < HASH_EMPTY) {
                        const uint32_t j = hashClaim(&r->c_, c_.hashes[i]);
                        new (ArrayPlace{}, &r->slot(j)) E(cloneOf(slot(i)));
                    }
                }
            }

            HashCore c_;
        };

        struct HashPairKey {
            template<class P> static const auto& get(const P& p) noexcept { return p.first; }
        };
        struct HashSelfKey {
            template<class K> static const K& get(const K& k) noexcept { return k; }
        };
    }

    template<class K, class V, class H = Hash<K>, Own O = Own::UNIQUE>
    class HashMap;
    template<class K, class H = Hash<K>, Own O = Own::UNIQUE>
    class HashSet;

    template<class K, class V, class H>
    class HashMap<K, V, H, Own::UNIQUE> : public detail::HashTable<HashMap<K, V, H, Own::UNIQUE>, Pair<K, V>, K, H, detail::HashPairKey> {
        using Base = detail::HashTable<HashMap<K, V, H, Own::UNIQUE>, Pair<K, V>, K, H, detail::HashPairKey>;
        friend Base;
    public:
        using Entry = Pair<K, V>;
        HashMap() noexcept = default;
        HashMap(HashMap&&) noexcept = default;
        HashMap& operator=(HashMap&&) noexcept = default;

        /// 값(없으면 nullptr).
        template<class Q>
        V* find(const Q& key) noexcept {
            const uint32_t i = this->lookup(key);
            return i == Base::NOT_FOUND ? nullptr : &this->slot(i).second;
        }
        template<class Q>
        const V* find(const Q& key) const noexcept {
            const uint32_t i = this->lookup(key);
            return i == Base::NOT_FOUND ? nullptr : &this->slot(i).second;
        }
        /// 없으면 K(key)·V(args…) 로 넣습니다. (값, 새로 넣었는가).
        template<class Q, class... Args>
        Pair<V*, bool> tryEmplace(Q&& key, Args&&... args) {
            const Pair<uint32_t, bool> r = this->findOrInsert(key, [&](Entry* at) {
                new (detail::ArrayPlace{}, at) Entry{ K(static_cast<Q&&>(key)), V(static_cast<Args&&>(args)...) };
            });
            return Pair<V*, bool>{ &this->slot(r.first).second, r.second };
        }
        /// 값(없으면 V() 로 만듦).
        template<class Q>
        V& operator[](Q&& key) { return *tryEmplace(static_cast<Q&&>(key)).first; }

        HashMap clone() const {
            HashMap r;
            this->cloneInto(&r);
            return r;
        }
    };

    template<class K, class H>
    class HashSet<K, H, Own::UNIQUE> : public detail::HashTable<HashSet<K, H, Own::UNIQUE>, K, K, H, detail::HashSelfKey> {
        using Base = detail::HashTable<HashSet<K, H, Own::UNIQUE>, K, K, H, detail::HashSelfKey>;
        friend Base;
    public:
        HashSet() noexcept = default;
        HashSet(HashSet&&) noexcept = default;
        HashSet& operator=(HashSet&&) noexcept = default;

        /// 없으면 K(key) 로 넣습니다. 새로 넣었으면 true.
        template<class Q>
        bool insert(Q&& key) {
            return this->findOrInsert(key, [&](K* at) { new (detail::ArrayPlace{}, at) K(static_cast<Q&&>(key)); }).second;
        }
        HashSet clone() const {
            HashSet r;
            this->cloneInto(&r);
            return r;
        }
    };

    /// 깊은 복사 판: unique 판에 복사 생성·대입(원소마다 cloneOf)을 더합니다(detail::DeepCopy, yr_deep_copy.h).
    template<class K, class V, class H>
    class HashMap<K, V, H, Own::DEEP_COPY> : public detail::DeepCopy<HashMap<K, V, H, Own::UNIQUE>> {
        using Base = detail::DeepCopy<HashMap<K, V, H, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };
    template<class K, class H>
    class HashSet<K, H, Own::DEEP_COPY> : public detail::DeepCopy<HashSet<K, H, Own::UNIQUE>> {
        using Base = detail::DeepCopy<HashSet<K, H, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class K, class V, class H = Hash<K>>
    using DeepCopyHashMap = HashMap<K, V, H, Own::DEEP_COPY>;
    template<class K, class H = Hash<K>>
    using DeepCopyHashSet = HashSet<K, H, Own::DEEP_COPY>;

}

#endif
