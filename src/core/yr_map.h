#ifndef YR_MAP_H_
#define YR_MAP_H_

// 순서 있는 표(spec-24 SD 3+5, std::map·set·multimap 대신). 열쇠는 < 로 견줍니다.
//
//   Map<K, V, MapLink L = NONE>       열쇠 → 값(열쇠 하나에 값 하나). 원소는 Pair<const K, V>.
//   Set<K, MapLink L = NONE>          열쇠만.
//   MultiMap<K, V, MapLink L = NONE>  같은 열쇠 여럿(넣은 차례대로 뒤에 붙음).
//   DeepCopyMap·DeepCopySet·DeepCopyMultiMap  = …, Own::DEEP_COPY: 복사 생성·대입이 깊은 복사. 기본은 unique(이동만, clone()).
//
// 꼴: 레드블랙 트리. 연결·회전·색 맞춤·뒤/앞 찾기는 yr_map.cpp 의 비템플릿 핵심이 하고, 템플릿은 열쇠 비교와 원소 만들기·부수기만 합니다.
// 노드는 표마다 가진 풀에서 덩이째 받습니다(덩이는 8 개부터 ×2, 빈 노드는 빈 목록) — 값마다 할당이 없고 원소 자리는 끝까지 그대로입니다.
// 크기를 아는 자리는 reserve(n): 노드 n 개를 덩이 하나로 잡고 풀을 고정합니다(넘는 노드는 하나씩 할당·해제 — 정렬·찾기는 그대로).
// MapLink::LIST 면 노드에 앞·뒤 포인터를 더해 순서대로 잇습니다(노드당 16 B): 돌기 한 걸음이 늘 O(1)
// (NONE 은 부모를 타고 올라가 최악 O(log n)). 처음·끝은 둘 다 O(1).
// 찾기는 열쇠와 다른 타입으로도 됩니다(< 가 양쪽으로 되면): Map<String, X> 를 StringView 로 찾아도 할당이 없습니다.

#include <cstddef>
#include <cstdint>

#include "yr_array.h"
#include "yr_pair.h"
#include "yr_deep_copy.h"
#include "yr_tmp.h"

namespace yr {

    /// 순서 표의 노드 연결: NONE 은 트리만, LIST 는 트리 + 양방향 연결 리스트.
    enum class MapLink : uint8_t { NONE, LIST };

    namespace detail {
        struct RbNode {
            RbNode* parent;
            RbNode* left;
            RbNode* right;
            uint32_t red;
            /// 풀 밖에서 하나씩 할당한 노드(고정 풀이 넘쳤을 때) — 돌려줄 때 free. 포인터 셋 + red 뒤의 덧댐 자리라 크기는 그대로.
            uint32_t heap;
        };
        struct RbLinkedNode : RbNode {
            RbNode* prev;
            RbNode* next;
        };
        struct RbTree {
            RbNode* root = nullptr;
            RbNode* first = nullptr;
            RbNode* last = nullptr;
            uint32_t size = 0;
        };
        /// n 을 parent 의 왼쪽(left)·오른쪽 아이로 붙이고 균형을 맞춥니다(parent 가 nullptr 이면 뿌리). linked 면 연결 리스트에도 끼움.
        void rbInsert(RbTree* t, RbNode* n, RbNode* parent, bool left, bool linked) noexcept;
        /// n 을 떼고 균형을 맞춥니다(노드 자체는 부르는 쪽이 돌려줌).
        void rbErase(RbTree* t, RbNode* n, bool linked) noexcept;
        RbNode* rbNext(const RbNode* n) noexcept;
        RbNode* rbPrev(const RbNode* n) noexcept;

        /// 노드 풀(표마다 하나). 덩이는 움직이지 않음.
        ///   자라는 꼴(기본): 덩이는 노드 8 개부터 ×2(4096 에서 멈춤).
        ///   고정 꼴(reserve 뒤): 새 덩이를 만들지 않고, 풀을 넘는 노드는 하나씩 malloc·free(노드의 heap 표시).
        struct NodePool {
            void* chunks = nullptr;
            void* freeList = nullptr;
            unsigned char* bump = nullptr;
            uint32_t bumpLeft = 0;
            uint32_t nextCount = 8;
            /// 덩이들에 든 노드 자리 수.
            uint32_t pooled = 0;
            uint32_t fixed = 0;
        };
        /// 노드 하나. 풀 밖에서 하나씩 할당했으면 *heap = true.
        void* poolAlloc(NodePool* p, size_t nodeSize, bool* heap);
        void poolFree(NodePool* p, void* node, bool heap) noexcept;
        /// 풀을 노드 n 개로 맞추고(모자라면 남은 수만큼 덩이 하나) 고정 꼴로.
        void poolReserve(NodePool* p, size_t nodeSize, size_t n);
        /// 덩이는 두고 모든 자리를 빈 자리로(고정 꼴의 clear).
        void poolReuse(NodePool* p, size_t nodeSize) noexcept;
        void poolRelease(NodePool* p) noexcept;

        template<bool LINKED> struct RbHeader { using Type = RbNode; };
        template<> struct RbHeader<true> { using Type = RbLinkedNode; };

        struct MapPairKey {
            template<class P> static const auto& get(const P& p) noexcept { return p.first; }
        };
        struct MapSelfKey {
            template<class K> static const K& get(const K& k) noexcept { return k; }
        };

        /// Map·Set·MultiMap 의 몸통. E 는 원소, KeyOf 는 원소의 열쇠.
        template<class Self, class E, class KeyOf, bool LINKED, bool MULTI>
        class OrderedTree {
        protected:
            struct Node : RbHeader<LINKED>::Type {
                E value;
            };
            static_assert(alignof(Node) <= 16, "Map 노드 정렬은 16 이하여야 합니다(덩이는 malloc 의 16 바이트 정렬)");
        public:
            class Iterator {
            public:
                explicit Iterator(RbNode* n = nullptr) noexcept : n_(n) {}
                E& operator*() const noexcept { return static_cast<Node*>(n_)->value; }
                E* operator->() const noexcept { return &static_cast<Node*>(n_)->value; }
                Iterator& operator++() noexcept {
                    if constexpr (LINKED) { n_ = static_cast<RbLinkedNode*>(n_)->next; }
                    else { n_ = rbNext(n_); }
                    return *this;
                }
                bool operator==(const Iterator& o) const noexcept { return n_ == o.n_; }
                bool operator!=(const Iterator& o) const noexcept { return n_ != o.n_; }
                RbNode* node() const noexcept { return n_; }
            private:
                RbNode* n_;
            };

            OrderedTree() noexcept = default;
            OrderedTree(const OrderedTree&) = delete;
            OrderedTree& operator=(const OrderedTree&) = delete;
            OrderedTree(OrderedTree&& o) noexcept : t_(o.t_), pool_(o.pool_) {
                o.t_ = RbTree{};
                o.pool_ = NodePool{};
            }
            OrderedTree& operator=(OrderedTree&& o) noexcept {
                if (this != &o) {
                    clear();
                    poolRelease(&pool_);
                    t_ = o.t_;
                    pool_ = o.pool_;
                    o.t_ = RbTree{};
                    o.pool_ = NodePool{};
                }
                return *this;
            }
            ~OrderedTree() {
                clear();
                poolRelease(&pool_);
            }

            size_t size() const noexcept { return t_.size; }
            bool empty() const noexcept { return t_.size == 0; }
            Iterator begin() const noexcept { return Iterator(t_.first); }
            Iterator end() const noexcept { return Iterator(nullptr); }
            /// 가장 작은·큰 원소(비었으면 nullptr).
            E* first() const noexcept { return t_.first ? &static_cast<Node*>(t_.first)->value : nullptr; }
            E* last() const noexcept { return t_.last ? &static_cast<Node*>(t_.last)->value : nullptr; }

            /// 노드 n 개를 덩이 하나로 미리 잡고 풀을 그 크기로 고정합니다(그 뒤 넘는 노드는 하나씩 할당·해제, 정렬·찾기는 그대로).
            void reserve(size_t n) { poolReserve(&pool_, sizeof(Node), n); }
            /// 풀에 든 노드 자리 수.
            size_t poolCapacity() const noexcept { return pool_.pooled; }

            /// 원소를 모두 부숩니다. 고정 풀은 덩이를 두고 다시 쓰고, 자라는 풀은 덩이를 돌려줍니다. 풀 밖 노드는 늘 돌려줌.
            void clear() noexcept {
                if (!__is_trivially_copyable(E) || pool_.fixed) {
                    // 차례로 돌며 부숨. 풀 밖 노드는 지나온 노드의 left(다시 안 읽음)로 엮어 두었다가 끝에 돌려줌
                    RbNode* outside = nullptr;
                    for (RbNode* n = t_.first; n;) {
                        RbNode* next = rbNext(n);
                        static_cast<Node*>(n)->value.~E();
                        if (n->heap) {
                            n->left = outside;
                            outside = n;
                        }
                        n = next;
                    }
                    while (outside) {
                        RbNode* l = outside->left;
                        poolFree(&pool_, outside, true);
                        outside = l;
                    }
                }
                if (pool_.fixed) { poolReuse(&pool_, sizeof(Node)); }
                else { poolRelease(&pool_); }
                t_ = RbTree{};
            }
            template<class Q>
            bool contains(const Q& key) const noexcept { return lookup(key) != nullptr; }
            /// 반복자로 찾기(없으면 end(); MultiMap 은 같은 열쇠 중 처음).
            template<class Q>
            Iterator locate(const Q& key) const noexcept { return Iterator(lookup(key)); }
            /// key 이상인 처음.
            template<class Q>
            Iterator lowerBound(const Q& key) const noexcept {
                RbNode* r = nullptr;
                for (RbNode* c = t_.root; c;) {
                    if (KeyOf::get(static_cast<Node*>(c)->value) < key) { c = c->right; }
                    else {
                        r = c;
                        c = c->left;
                    }
                }
                return Iterator(r);
            }
            /// key 보다 큰 처음.
            template<class Q>
            Iterator upperBound(const Q& key) const noexcept {
                RbNode* r = nullptr;
                for (RbNode* c = t_.root; c;) {
                    if (key < KeyOf::get(static_cast<Node*>(c)->value)) {
                        r = c;
                        c = c->left;
                    }
                    else { c = c->right; }
                }
                return Iterator(r);
            }
            /// it 을 지우고 다음 원소를 돌려줍니다.
            Iterator erase(Iterator it) noexcept {
                RbNode* n = it.node();
                RbNode* next = rbNext(n);
                rbErase(&t_, n, LINKED);
                static_cast<Node*>(n)->value.~E();
                poolFree(&pool_, n, n->heap != 0);
                return Iterator(next);
            }
            /// key 인 원소를 모두 지웁니다. 지운 수.
            template<class Q>
            size_t erase(const Q& key) noexcept {
                size_t count = 0;
                for (Iterator it = lowerBound(key); it != end() && !(key < KeyOf::get(*it));) {
                    it = erase(it);
                    ++count;
                }
                return count;
            }
            void swap(OrderedTree& o) noexcept {
                const RbTree t = t_;
                const NodePool p = pool_;
                t_ = o.t_;
                pool_ = o.pool_;
                o.t_ = t;
                o.pool_ = p;
            }

        protected:
            template<class Q>
            RbNode* lookup(const Q& key) const noexcept {
                RbNode* r = nullptr;
                for (RbNode* c = t_.root; c;) {
                    const auto& k = KeyOf::get(static_cast<Node*>(c)->value);
                    if (key < k) { c = c->left; }
                    else if (k < key) { c = c->right; }
                    else if constexpr (!MULTI) { return c; }
                    else {
                        r = c;   // 같은 열쇠 중 처음을 찾아 왼쪽으로
                        c = c->left;
                    }
                }
                return r;
            }
            /// key 자리를 찾고, 없으면(MultiMap 은 늘) make(자리) 로 새 원소를 만들어 붙입니다. (노드, 새로 넣었는가).
            template<class Q, class Make>
            Pair<RbNode*, bool> findOrInsert(const Q& key, Make&& make) {
                RbNode* parent = nullptr;
                bool left = false;
                for (RbNode* c = t_.root; c;) {
                    const auto& k = KeyOf::get(static_cast<Node*>(c)->value);
                    parent = c;
                    if (key < k) {
                        left = true;
                        c = c->left;
                    }
                    else if (MULTI || k < key) {
                        left = false;
                        c = c->right;
                    }
                    else { return Pair<RbNode*, bool>{ c, false }; }
                }
                bool heap = false;
                Node* n = static_cast<Node*>(poolAlloc(&pool_, sizeof(Node), &heap));
                n->heap = heap;
                make(&n->value);
                rbInsert(&t_, n, parent, left, LINKED);
                return Pair<RbNode*, bool>{ n, true };
            }
            void cloneInto(Self* r) const {
                // 같은 풀 꼴로, 차례대로 끝에 붙이면 찾기 없이 O(1) + 균형 맞춤
                if (pool_.fixed) { r->reserve(pool_.pooled); }
                for (RbNode* c = t_.first; c; c = rbNext(c)) {
                    bool heap = false;
                    Node* n = static_cast<Node*>(poolAlloc(&r->pool_, sizeof(Node), &heap));
                    n->heap = heap;
                    new (ArrayPlace{}, &n->value) E(cloneOf(static_cast<Node*>(c)->value));
                    rbInsert(&r->t_, n, r->t_.last, false, LINKED);
                }
            }
            static E& valueOf(RbNode* n) noexcept { return static_cast<Node*>(n)->value; }

            RbTree t_;
            NodePool pool_;
        };
    }

    template<class K, class V, MapLink L = MapLink::NONE, Own O = Own::UNIQUE>
    class Map;
    template<class K, class V, MapLink L>
    class Map<K, V, L, Own::UNIQUE> : public detail::OrderedTree<Map<K, V, L, Own::UNIQUE>, Pair<const K, V>, detail::MapPairKey, L == MapLink::LIST, false> {
        using Base = detail::OrderedTree<Map<K, V, L, Own::UNIQUE>, Pair<const K, V>, detail::MapPairKey, L == MapLink::LIST, false>;
        friend Base;
    public:
        using Entry = Pair<const K, V>;
        Map() noexcept = default;
        Map(Map&&) noexcept = default;
        Map& operator=(Map&&) noexcept = default;

        /// 값(없으면 nullptr).
        template<class Q>
        V* find(const Q& key) const noexcept {
            detail::RbNode* n = this->lookup(key);
            return n ? &Base::valueOf(n).second : nullptr;
        }
        /// 없으면 K(key)·V(args…) 로 넣습니다. (값, 새로 넣었는가).
        template<class Q, class... Args>
        Pair<V*, bool> tryEmplace(Q&& key, Args&&... args) {
            const Pair<detail::RbNode*, bool> r = this->findOrInsert(key, [&](Entry* at) {
                new (detail::ArrayPlace{}, at) Entry{ K(static_cast<Q&&>(key)), V(static_cast<Args&&>(args)...) };
            });
            return Pair<V*, bool>{ &Base::valueOf(r.first).second, r.second };
        }
        /// 값(없으면 V() 로 만듦).
        template<class Q>
        V& operator[](Q&& key) { return *tryEmplace(static_cast<Q&&>(key)).first; }
        Map clone() const {
            Map r;
            this->cloneInto(&r);
            return r;
        }
    };

    template<class K, class V, MapLink L = MapLink::NONE, Own O = Own::UNIQUE>
    class MultiMap;
    template<class K, class V, MapLink L>
    class MultiMap<K, V, L, Own::UNIQUE> : public detail::OrderedTree<MultiMap<K, V, L, Own::UNIQUE>, Pair<const K, V>, detail::MapPairKey, L == MapLink::LIST, true> {
        using Base = detail::OrderedTree<MultiMap<K, V, L, Own::UNIQUE>, Pair<const K, V>, detail::MapPairKey, L == MapLink::LIST, true>;
        friend Base;
    public:
        using Entry = Pair<const K, V>;
        MultiMap() noexcept = default;
        MultiMap(MultiMap&&) noexcept = default;
        MultiMap& operator=(MultiMap&&) noexcept = default;

        /// 같은 열쇠가 있어도 그 뒤에 넣습니다. 넣은 값.
        template<class Q, class... Args>
        V& insert(Q&& key, Args&&... args) {
            const Pair<detail::RbNode*, bool> r = this->findOrInsert(key, [&](Entry* at) {
                new (detail::ArrayPlace{}, at) Entry{ K(static_cast<Q&&>(key)), V(static_cast<Args&&>(args)...) };
            });
            return Base::valueOf(r.first).second;
        }
        MultiMap clone() const {
            MultiMap r;
            this->cloneInto(&r);
            return r;
        }
    };

    template<class K, MapLink L = MapLink::NONE, Own O = Own::UNIQUE>
    class Set;
    template<class K, MapLink L>
    class Set<K, L, Own::UNIQUE> : public detail::OrderedTree<Set<K, L, Own::UNIQUE>, K, detail::MapSelfKey, L == MapLink::LIST, false> {
        using Base = detail::OrderedTree<Set<K, L, Own::UNIQUE>, K, detail::MapSelfKey, L == MapLink::LIST, false>;
        friend Base;
    public:
        Set() noexcept = default;
        Set(Set&&) noexcept = default;
        Set& operator=(Set&&) noexcept = default;

        /// 없으면 K(key) 로 넣습니다. 새로 넣었으면 true.
        template<class Q>
        bool insert(Q&& key) {
            return this->findOrInsert(key, [&](K* at) { new (detail::ArrayPlace{}, at) K(static_cast<Q&&>(key)); }).second;
        }
        Set clone() const {
            Set r;
            this->cloneInto(&r);
            return r;
        }
    };

    /// 깊은 복사 판: unique 판에 복사 생성·대입(원소마다 cloneOf)을 더합니다(detail::DeepCopy, yr_deep_copy.h).
    template<class K, class V, MapLink L>
    class Map<K, V, L, Own::DEEP_COPY> : public detail::DeepCopy<Map<K, V, L, Own::UNIQUE>> {
        using Base = detail::DeepCopy<Map<K, V, L, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };
    template<class K, class V, MapLink L>
    class MultiMap<K, V, L, Own::DEEP_COPY> : public detail::DeepCopy<MultiMap<K, V, L, Own::UNIQUE>> {
        using Base = detail::DeepCopy<MultiMap<K, V, L, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };
    template<class K, MapLink L>
    class Set<K, L, Own::DEEP_COPY> : public detail::DeepCopy<Set<K, L, Own::UNIQUE>> {
        using Base = detail::DeepCopy<Set<K, L, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class K, class V, MapLink L = MapLink::NONE>
    using DeepCopyMap = Map<K, V, L, Own::DEEP_COPY>;
    template<class K, class V, MapLink L = MapLink::NONE>
    using DeepCopyMultiMap = MultiMap<K, V, L, Own::DEEP_COPY>;
    template<class K, MapLink L = MapLink::NONE>
    using DeepCopySet = Set<K, L, Own::DEEP_COPY>;

}

#endif
