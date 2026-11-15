#include "yr_map.h"

#include <cstdlib>

#include "yr_log.h"

namespace yr::detail {

    // ---------------------------------------------------------------- 레드블랙 트리(빈 잎은 nullptr, 잎은 검정)

    namespace {
        inline bool isRed(const RbNode* n) noexcept { return n && n->red; }

        void rotateLeft(RbTree* t, RbNode* x) noexcept {
            RbNode* y = x->right;
            x->right = y->left;
            if (y->left) { y->left->parent = x; }
            y->parent = x->parent;
            if (!x->parent) { t->root = y; }
            else if (x == x->parent->left) { x->parent->left = y; }
            else { x->parent->right = y; }
            y->left = x;
            x->parent = y;
        }

        void rotateRight(RbTree* t, RbNode* x) noexcept {
            RbNode* y = x->left;
            x->left = y->right;
            if (y->right) { y->right->parent = x; }
            y->parent = x->parent;
            if (!x->parent) { t->root = y; }
            else if (x == x->parent->right) { x->parent->right = y; }
            else { x->parent->left = y; }
            y->right = x;
            x->parent = y;
        }

        RbNode* minimum(RbNode* n) noexcept {
            while (n->left) { n = n->left; }
            return n;
        }
        RbNode* maximum(RbNode* n) noexcept {
            while (n->right) { n = n->right; }
            return n;
        }

        /// u 자리에 v 를 놓음(v 는 nullptr 일 수 있음).
        void transplant(RbTree* t, RbNode* u, RbNode* v) noexcept {
            if (!u->parent) { t->root = v; }
            else if (u == u->parent->left) { u->parent->left = v; }
            else { u->parent->right = v; }
            if (v) { v->parent = u->parent; }
        }
    }

    RbNode* rbNext(const RbNode* n) noexcept {
        if (n->right) { return minimum(n->right); }
        const RbNode* c = n;
        RbNode* p = n->parent;
        while (p && c == p->right) {
            c = p;
            p = p->parent;
        }
        return p;
    }

    RbNode* rbPrev(const RbNode* n) noexcept {
        if (n->left) { return maximum(n->left); }
        const RbNode* c = n;
        RbNode* p = n->parent;
        while (p && c == p->left) {
            c = p;
            p = p->parent;
        }
        return p;
    }

    void rbInsert(RbTree* t, RbNode* n, RbNode* parent, bool left, bool linked) noexcept {
        n->parent = parent;
        n->left = nullptr;
        n->right = nullptr;
        n->red = 1;
        if (!parent) {
            t->root = n;
            t->first = n;
            t->last = n;
        }
        else if (left) {
            parent->left = n;
            if (parent == t->first) { t->first = n; }
        }
        else {
            parent->right = n;
            if (parent == t->last) { t->last = n; }
        }
        if (linked) {
            // 왼쪽 아이면 뒤 이웃이 parent, 오른쪽 아이면 앞 이웃이 parent
            RbLinkedNode* m = static_cast<RbLinkedNode*>(n);
            if (!parent) {
                m->prev = nullptr;
                m->next = nullptr;
            }
            else if (left) {
                RbLinkedNode* after = static_cast<RbLinkedNode*>(parent);
                m->next = after;
                m->prev = after->prev;
                if (after->prev) { static_cast<RbLinkedNode*>(after->prev)->next = n; }
                after->prev = n;
            }
            else {
                RbLinkedNode* before = static_cast<RbLinkedNode*>(parent);
                m->prev = before;
                m->next = before->next;
                if (before->next) { static_cast<RbLinkedNode*>(before->next)->prev = n; }
                before->next = n;
            }
        }
        ++t->size;

        // 균형 맞춤
        RbNode* z = n;
        while (isRed(z->parent)) {
            RbNode* p = z->parent;
            RbNode* g = p->parent;
            if (p == g->left) {
                RbNode* u = g->right;
                if (isRed(u)) {
                    p->red = 0;
                    u->red = 0;
                    g->red = 1;
                    z = g;
                }
                else {
                    if (z == p->right) {
                        z = p;
                        rotateLeft(t, z);
                        p = z->parent;
                    }
                    p->red = 0;
                    g->red = 1;
                    rotateRight(t, g);
                }
            }
            else {
                RbNode* u = g->left;
                if (isRed(u)) {
                    p->red = 0;
                    u->red = 0;
                    g->red = 1;
                    z = g;
                }
                else {
                    if (z == p->left) {
                        z = p;
                        rotateRight(t, z);
                        p = z->parent;
                    }
                    p->red = 0;
                    g->red = 1;
                    rotateLeft(t, g);
                }
            }
        }
        t->root->red = 0;
    }

    void rbErase(RbTree* t, RbNode* z, bool linked) noexcept {
        if (t->first == z) { t->first = rbNext(z); }
        if (t->last == z) { t->last = rbPrev(z); }
        if (linked) {
            RbLinkedNode* m = static_cast<RbLinkedNode*>(z);
            if (m->prev) { static_cast<RbLinkedNode*>(m->prev)->next = m->next; }
            if (m->next) { static_cast<RbLinkedNode*>(m->next)->prev = m->prev; }
        }
        --t->size;

        RbNode* y = z;
        uint32_t yRed = y->red;
        RbNode* x = nullptr;
        RbNode* xParent = nullptr;
        if (!z->left) {
            x = z->right;
            xParent = z->parent;
            transplant(t, z, z->right);
        }
        else if (!z->right) {
            x = z->left;
            xParent = z->parent;
            transplant(t, z, z->left);
        }
        else {
            y = minimum(z->right);
            yRed = y->red;
            x = y->right;
            if (y->parent == z) { xParent = y; }
            else {
                xParent = y->parent;
                transplant(t, y, y->right);
                y->right = z->right;
                y->right->parent = y;
            }
            transplant(t, z, y);
            y->left = z->left;
            y->left->parent = y;
            y->red = z->red;
        }
        if (yRed) { return; }

        // 검정이 하나 빠진 x(nullptr 일 수 있음) 쪽을 맞춤
        while (x != t->root && !isRed(x)) {
            if (x == xParent->left) {
                RbNode* w = xParent->right;
                if (isRed(w)) {
                    w->red = 0;
                    xParent->red = 1;
                    rotateLeft(t, xParent);
                    w = xParent->right;
                }
                if (!isRed(w->left) && !isRed(w->right)) {
                    w->red = 1;
                    x = xParent;
                    xParent = x->parent;
                }
                else {
                    if (!isRed(w->right)) {
                        w->left->red = 0;
                        w->red = 1;
                        rotateRight(t, w);
                        w = xParent->right;
                    }
                    w->red = xParent->red;
                    xParent->red = 0;
                    if (w->right) { w->right->red = 0; }
                    rotateLeft(t, xParent);
                    x = t->root;
                    break;
                }
            }
            else {
                RbNode* w = xParent->left;
                if (isRed(w)) {
                    w->red = 0;
                    xParent->red = 1;
                    rotateRight(t, xParent);
                    w = xParent->left;
                }
                if (!isRed(w->right) && !isRed(w->left)) {
                    w->red = 1;
                    x = xParent;
                    xParent = x->parent;
                }
                else {
                    if (!isRed(w->left)) {
                        w->right->red = 0;
                        w->red = 1;
                        rotateLeft(t, w);
                        w = xParent->left;
                    }
                    w->red = xParent->red;
                    xParent->red = 0;
                    if (w->left) { w->left->red = 0; }
                    rotateRight(t, xParent);
                    x = t->root;
                    break;
                }
            }
        }
        if (x) { x->red = 0; }
    }

    // ---------------------------------------------------------------- 노드 풀

    namespace {
        /// 덩이 머리(다음 덩이·노드 수). 노드는 그 뒤 16 바이트 정렬로.
        struct ChunkHead {
            void* next;
            uint32_t count;
            uint32_t pad;
        };

        unsigned char* newChunk(NodePool* p, size_t nodeSize, uint32_t count) {
            unsigned char* c = static_cast<unsigned char*>(std::malloc(sizeof(ChunkHead) + nodeSize * count));
            if (!c) {
                YR_DEBUG_ALERT("[map] allocation failed", nodeSize * count);
                std::abort();
            }
            ChunkHead* h = reinterpret_cast<ChunkHead*>(c);
            h->next = p->chunks;
            h->count = count;
            p->chunks = c;
            p->pooled += count;
            return c + sizeof(ChunkHead);
        }

        /// 지금 덩이의 남은 자리를 빈 목록으로(새 덩이로 넘어가기 전 — 남은 자리를 잃지 않게).
        void spillBump(NodePool* p, size_t nodeSize) noexcept {
            for (; p->bumpLeft; --p->bumpLeft, p->bump += nodeSize) {
                *reinterpret_cast<void**>(p->bump) = p->freeList;
                p->freeList = p->bump;
            }
        }
    }

    void* poolAlloc(NodePool* p, size_t nodeSize, bool* heap) {
        *heap = false;
        if (p->freeList) {
            void* n = p->freeList;
            p->freeList = *static_cast<void**>(n);
            return n;
        }
        if (p->bumpLeft == 0) {
            if (p->fixed) {
                // 고정 풀이 넘침: 하나씩
                void* n = std::malloc(nodeSize);
                if (!n) {
                    YR_DEBUG_ALERT("[map] allocation failed", nodeSize);
                    std::abort();
                }
                *heap = true;
                return n;
            }
            p->bump = newChunk(p, nodeSize, p->nextCount);
            p->bumpLeft = p->nextCount;
            if (p->nextCount < 4096) { p->nextCount *= 2; }
        }
        void* n = p->bump;
        p->bump += nodeSize;
        --p->bumpLeft;
        return n;
    }

    void poolFree(NodePool* p, void* node, bool heap) noexcept {
        if (heap) {
            std::free(node);
            return;
        }
        *static_cast<void**>(node) = p->freeList;
        p->freeList = node;
    }

    void poolReserve(NodePool* p, size_t nodeSize, size_t n) {
        if (n > 0x7FFFFFFFu) {
            YR_DEBUG_ALERT("[map] reserve exceeds 2^31", n);
            std::abort();
        }
        if (n > p->pooled) {
            spillBump(p, nodeSize);
            const uint32_t more = uint32_t(n - p->pooled);
            p->bump = newChunk(p, nodeSize, more);
            p->bumpLeft = more;
        }
        p->fixed = 1;
    }

    void poolReuse(NodePool* p, size_t nodeSize) noexcept {
        // 덩이마다 모든 자리를 빈 목록으로
        p->freeList = nullptr;
        p->bump = nullptr;
        p->bumpLeft = 0;
        for (void* c = p->chunks; c; c = static_cast<ChunkHead*>(c)->next) {
            unsigned char* s = static_cast<unsigned char*>(c) + sizeof(ChunkHead);
            const uint32_t count = static_cast<ChunkHead*>(c)->count;
            for (uint32_t i = 0; i < count; ++i, s += nodeSize) {
                *reinterpret_cast<void**>(s) = p->freeList;
                p->freeList = s;
            }
        }
    }

    void poolRelease(NodePool* p) noexcept {
        for (void* c = p->chunks; c;) {
            void* next = static_cast<ChunkHead*>(c)->next;
            std::free(c);
            c = next;
        }
        *p = NodePool{};
    }

}
