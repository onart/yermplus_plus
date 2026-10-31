#include "yr_transform.h"
#include "yr_log.h"

#include <type_traits>

namespace yr {

    // ================================================================ TransformLink·TransformNode

    namespace detail {

        void TransformLink::markDirty() {
            if (dirty) { return; }
            dirty = true;
            if (tap) { return; }
            const TransformNode* n = static_cast<const TransformNode*>(this);
            for (uint32_t i = 0; i < n->childCountValue; ++i) { n->children[i]->markDirty(); }
        }

        void TransformLink::setParent(TransformNode* p) {
            if (parent) { parent->removeChildAt(indexInParent); }
            parent = p;
            if (p) {
                indexInParent = p->childCountValue;
                p->pushChild(this);
            }
        }

        TransformNode::~TransformNode() {
            if (children != inlineChildren) { delete[] children; }
        }

        bool TransformNode::isSelfOrDescendant(const TransformNode* p) const {
            for (; p; p = p->parent) {
                if (p == this) { return true; }
            }
            return false;
        }

        void TransformNode::pushChild(TransformLink* c) {
            if (childCountValue == childCapacity) {
                const uint32_t cap = childCapacity * 2;
                TransformLink** grown = new TransformLink*[cap];
                for (uint32_t i = 0; i < childCountValue; ++i) { grown[i] = children[i]; }
                if (children != inlineChildren) { delete[] children; }
                children = grown;
                childCapacity = cap;
            }
            children[childCountValue++] = c;
        }

        void TransformNode::removeChildAt(uint32_t i) {
            TransformLink* last = children[--childCountValue];
            if (i != childCountValue) {
                children[i] = last;
                last->indexInParent = i;
            }
        }
    }

    // ================================================================ 차원별 연산

    namespace {
        vec3 rotateBy(const quat& r, const vec3& v) { return r.rotate(v); }
        cmat4 makeTRS(const vec3& t, const quat& r, const vec3& s) { return cmat4::TRS(t, r, s); }
        cmat4 makeTRHS(const vec3& t, const quat& r, const vec3& h, const vec3& s) { return cmat4::TRHS(t, r, h, s); }
        bool decomposeMat(const cmat4& m, vec3* t, quat* r, vec3* s, vec3* h) { return decompose(m, t, r, s, h); }
        bool affineInverseOf(const cmat4& m, cmat4* out) { return m.affineInverse(out); }
        vec3 translationOf(const cmat4& m) { return vec3(m.col(3)); }
        cmat4 makeTS(const vec3& t, const vec3& s) {
            cmat4 r = cmat4::scale(s);
            r.at(0, 3) = t.x;
            r.at(1, 3) = t.y;
            r.at(2, 3) = t.z;
            return r;
        }

        vec2 rotateBy(const complex& r, const vec2& v) { return r.rotate(v); }
        cmat3 makeTRS(const vec2& t, const complex& r, const vec2& s) { return cmat3::TRS2D(t, r, s); }
        cmat3 makeTRHS(const vec2& t, const complex& r, float h, const vec2& s) { return cmat3::TRHS2D(t, r, h, s); }
        bool decomposeMat(const cmat3& m, vec2* t, complex* r, vec2* s, float* h) { return decompose2D(m, t, r, s, h); }
        bool affineInverseOf(const cmat3& m, cmat3* out) { return m.affineInverse2D(out); }
        vec2 translationOf(const cmat3& m) { return vec2(m.col(2)); }
        cmat3 makeTS(const vec2& t, const vec2& s) {
            cmat3 r = cmat3::scale2D(s);
            r.at(0, 2) = t.x;
            r.at(1, 2) = t.y;
            return r;
        }

        /// 물렁 포인터(TransformLink·TransformNode)를 실제 타입으로. const 는 따라갑니다.
        template<int D, Affine A, class N>
        auto castNode(N* n) {
            if constexpr (std::is_const_v<N>) { return static_cast<const Transform<D, A>*>(n); }
            else { return static_cast<Transform<D, A>*>(n); }
        }

        /// 노드의 실제 타입으로 f 를 부릅니다(물렁 포인터 + 커버리지 → 캐스트). f 는 bool 을 돌려줍니다.
        /// 말단은 Transform 이 아니라 풀 수 없습니다. 말단 자식은 부르는 쪽이 먼저 걸러내고, 부모 자리에는 말단이 올 수 없습니다.
        template<int D, class N, class F>
        bool visit(N* n, F&& f) {
            if (n->isTap()) {
                YR_DEBUG_ALERT("말단(TransformTap)은 Transform 으로 풀 수 없습니다 — 부모 자리에 말단이 왔습니다", int(D));
                return false;
            }
            switch (n->getCoverage()) {
            case Affine::TRANSLATE: return f(castNode<D, Affine::TRANSLATE>(n));
            case Affine::ROTATE: return f(castNode<D, Affine::ROTATE>(n));
            case Affine::SCALE: return f(castNode<D, Affine::SCALE>(n));
            case Affine::UNIFORM_SCALE: return f(castNode<D, Affine::UNIFORM_SCALE>(n));
            case Affine::TRANSLATE_ROTATE: return f(castNode<D, Affine::TRANSLATE_ROTATE>(n));
            case Affine::TRANSLATE_SCALE: return f(castNode<D, Affine::TRANSLATE_SCALE>(n));
            case Affine::TRANSLATE_UNIFORM_SCALE: return f(castNode<D, Affine::TRANSLATE_UNIFORM_SCALE>(n));
            case Affine::ROTATE_SCALE: return f(castNode<D, Affine::ROTATE_SCALE>(n));
            case Affine::ROTATE_UNIFORM_SCALE: return f(castNode<D, Affine::ROTATE_UNIFORM_SCALE>(n));
            case Affine::AFFINE: return f(castNode<D, Affine::AFFINE>(n));
            case Affine::UNIFORM_SCALE_AFFINE: return f(castNode<D, Affine::UNIFORM_SCALE_AFFINE>(n));
            }
            YR_DEBUG_ALERT("알 수 없는 Transform 커버리지", int(n->getCoverage()));
            return false;
        }

        template<class P>
        using NodeType = std::remove_const_t<std::remove_pointer_t<P>>;
    }

    // ================================================================ Transform

    template<int D, Affine C>
    void Transform<D, C>::calcGlobal() const {
        if constexpr (IS_SHEARING) {
            Vec t;
            if constexpr (HAS_POSITION) { t = m.localPosition; }
            const Mat local = makeTRHS(t, m.localRotation, m.localShear, m.localScale);
            if (!parent) { m.globalMatrix = local; return; }
            visit<D>(static_cast<const TransformNode*>(parent), [&](auto* p) {
                if constexpr (isFeasibleParent(NodeType<decltype(p)>::COVERAGE, C)) {
                    m.globalMatrix = p->getGlobalTransform() * local;
                    return true;
                }
                else {
                    YR_DEBUG_ALERT("들어올 수 없는 부모 커버리지", int(p->getCoverage()), int(C));
                    return false;
                }
            });
        }
        else {
            if (!parent) {
                if constexpr (HAS_POSITION) { m.globalPosition = m.localPosition; }
                if constexpr (HAS_ROTATION) { m.globalRotation = m.localRotation; }
                if constexpr (HAS_SCALE) { m.globalScale = m.localScale; }
                return;
            }
            // 부모도 전단 조합이 아닙니다(자식이 부모의 자유도를 모두 가지므로). 그래서
            // 전역 = Tp·Rp·Sp·Tl·Rl·Sl 에서 Sp 가 Rl 과 바뀌고(균일이거나 Rl 이 없음) 분해된 꼴로 닫힙니다.
            visit<D>(static_cast<const TransformNode*>(parent), [&](auto* p) {
                using P = NodeType<decltype(p)>;
                if constexpr (isFeasibleParent(P::COVERAGE, C)) {
                    p->updateGlobal();
                    const auto& pm = p->m;
                    if constexpr (HAS_POSITION) {
                        Vec v = m.localPosition;
                        if constexpr (P::HAS_SCALE) { v = pm.globalScale * v; }
                        if constexpr (P::HAS_ROTATION) { v = rotateBy(pm.globalRotation, v); }
                        if constexpr (P::HAS_POSITION) { v += pm.globalPosition; }
                        m.globalPosition = v;
                    }
                    if constexpr (HAS_ROTATION) {
                        if constexpr (P::HAS_ROTATION) { m.globalRotation = pm.globalRotation * m.localRotation; }
                        else { m.globalRotation = m.localRotation; }
                    }
                    if constexpr (HAS_SCALE) {
                        if constexpr (P::HAS_SCALE) { m.globalScale = pm.globalScale * m.localScale; }
                        else { m.globalScale = m.localScale; }
                    }
                    return true;
                }
                else {
                    YR_DEBUG_ALERT("들어올 수 없는 부모 커버리지", int(P::COVERAGE), int(C));
                    return false;
                }
            });
        }
    }

    template<int D, Affine C>
    typename Transform<D, C>::Vec Transform<D, C>::getGlobalPosition() const {
        if constexpr (IS_SHEARING && HAS_POSITION) { updateGlobal(); return translationOf(m.globalMatrix); }
        else if constexpr (HAS_POSITION) { updateGlobal(); return m.globalPosition; }
        else { return Vec(); }   // 위치가 없는 노드는 조상에도 위치가 없습니다
    }

    template<int D, Affine C>
    typename Transform<D, C>::Mat Transform<D, C>::getGlobalTransform() const {
        updateGlobal();
        if constexpr (IS_SHEARING) { return m.globalMatrix; }
        else if constexpr (HAS_ROTATION) {
            Vec t;
            Vec s(1.0f);
            if constexpr (HAS_POSITION) { t = m.globalPosition; }
            if constexpr (HAS_SCALE) { s = Vec(m.globalScale); }
            return makeTRS(t, m.globalRotation, s);
        }
        else if constexpr (HAS_SCALE) {
            Vec t;
            if constexpr (HAS_POSITION) { t = m.globalPosition; }
            return makeTS(t, Vec(m.globalScale));
        }
        else { return makeTS(m.globalPosition, Vec(1.0f)); }
    }

    template<int D, Affine C>
    bool Transform<D, C>::decomposedGlobal(Vec* t, Rot* r, Vec* s) const {
        if constexpr (IS_SHEARING) { return false; }
        else {
            updateGlobal();
            if constexpr (HAS_POSITION) { *t = m.globalPosition; } else { *t = Vec(); }
            if constexpr (HAS_ROTATION) { *r = m.globalRotation; } else { *r = Rot(); }
            if constexpr (HAS_SCALE) { *s = Vec(m.globalScale); } else { *s = Vec(1.0f); }
            return true;
        }
    }

    template<int D, Affine C>
    bool Transform<D, C>::parentDecomposedGlobal(Vec* t, Rot* r, Vec* s) const {
        if (!parent) {
            *t = Vec();
            *r = Rot();
            *s = Vec(1.0f);
            return true;
        }
        return visit<D>(static_cast<const TransformNode*>(parent), [&](auto* p) { return p->decomposedGlobal(t, r, s); });
    }

    template<int D, Affine C>
    bool Transform<D, C>::parentPointToLocal(const Vec& g, Vec* out) const {
        if (!parent) { *out = g; return true; }
        return visit<D>(static_cast<const TransformNode*>(parent), [&](auto* p) {
            using P = NodeType<decltype(p)>;
            if constexpr (P::IS_SHEARING) {
                Mat inv;
                if (!affineInverseOf(p->getGlobalTransform(), &inv)) { return false; }
                *out = transformPoint(inv, g);
                return true;
            }
            else {
                Vec pt, ps;
                Rot pr;
                p->decomposedGlobal(&pt, &pr, &ps);
                if (hasZero(ps)) { return false; }
                *out = rotateBy(pr.conjugate(), g - pt) / ps;
                return true;
            }
        });
    }

    template<int D, Affine C>
    bool Transform<D, C>::reparent(TransformNode* newParent) {
        if (newParent == parent) { return true; }
        if (newParent && isSelfOrDescendant(newParent)) {
            YR_DEBUG_ALERT("Transform 계층 순환: 자기 자신이나 자손을 부모로 삼을 수 없습니다", int(C));
            return false;
        }
        updateGlobal();

        // 새 지역을 먼저 다 계산하고(실패하면 그대로 빠짐), 그다음 링크와 값을 바꿉니다.
        if constexpr (IS_SHEARING) {
            Mat local = m.globalMatrix;
            if (newParent) {
                const bool ok = visit<D>(static_cast<const TransformNode*>(newParent), [&](auto* p) {
                    Mat inv;
                    if (!affineInverseOf(p->getGlobalTransform(), &inv)) { return false; }
                    local = inv * m.globalMatrix;
                    return true;
                });
                if (!ok) { return false; }
            }
            Vec t, s;
            Rot r;
            Shear h;
            if (!decomposeMat(local, &t, &r, &s, &h)) { return false; }
            setParent(newParent);
            if constexpr (HAS_POSITION) { m.localPosition = t; }   // ROTATE_SCALE 면 t 는 반올림만 남은 0 이라 버립니다
            m.localRotation = r;
            m.localScale = s;
            m.localShear = h;
        }
        else {
            Vec pt, ps;
            Rot pr;
            if (newParent) {
                const bool ok = visit<D>(static_cast<const TransformNode*>(newParent), [&](auto* p) { return p->decomposedGlobal(&pt, &pr, &ps); });
                if (!ok || hasZero(ps)) { return false; }
            }
            else {
                ps = Vec(1.0f);
            }
            const Rot inv = pr.conjugate();
            setParent(newParent);
            if constexpr (HAS_POSITION) { m.localPosition = rotateBy(inv, m.globalPosition - pt) / ps; }
            if constexpr (HAS_ROTATION) { m.localRotation = inv * m.globalRotation; }
            if constexpr (HAS_VECTOR_SCALE) { m.localScale = m.globalScale / ps; }
            else if constexpr (HAS_UNIFORM_SCALE) { m.localScale = m.globalScale / ps.x; }   // 부모 스케일도 균일합니다
        }
        // 전역 캐시는 그대로 맞습니다(보존했으므로). 자손도 그대로입니다.
        return true;
    }

    template<int D, Affine C>
    Transform<D, C>::~Transform() {
        while (childCountValue) {
            TransformLink* c = children[childCountValue - 1];
            if (c->isTap()) {
                // 말단: 지역이 없어 전역을 보존할 수 없으므로 부모 없음(항등)으로 둡니다.
                c->setParent(nullptr);
                c->markDirty();
                continue;
            }
            const bool kept = visit<D>(c, [](auto* t) { return t->reparent(nullptr); });
            if (!kept) {
                // 전역이 특이해 분해되지 않는 전단 조합 자식: 지역을 그대로 둔 채 루트로.
                c->setParent(nullptr);
                c->markDirty();
            }
        }
        setParent(nullptr);
    }

    // 22종. 모든 멤버가 인스턴스화되므로 커버리지마다 빠진 구현이 빌드 때 드러납니다.
    template class Transform<3, Affine::TRANSLATE>;
    template class Transform<3, Affine::ROTATE>;
    template class Transform<3, Affine::SCALE>;
    template class Transform<3, Affine::UNIFORM_SCALE>;
    template class Transform<3, Affine::TRANSLATE_ROTATE>;
    template class Transform<3, Affine::TRANSLATE_SCALE>;
    template class Transform<3, Affine::TRANSLATE_UNIFORM_SCALE>;
    template class Transform<3, Affine::ROTATE_SCALE>;
    template class Transform<3, Affine::ROTATE_UNIFORM_SCALE>;
    template class Transform<3, Affine::AFFINE>;
    template class Transform<3, Affine::UNIFORM_SCALE_AFFINE>;
    template class Transform<2, Affine::TRANSLATE>;
    template class Transform<2, Affine::ROTATE>;
    template class Transform<2, Affine::SCALE>;
    template class Transform<2, Affine::UNIFORM_SCALE>;
    template class Transform<2, Affine::TRANSLATE_ROTATE>;
    template class Transform<2, Affine::TRANSLATE_SCALE>;
    template class Transform<2, Affine::TRANSLATE_UNIFORM_SCALE>;
    template class Transform<2, Affine::ROTATE_SCALE>;
    template class Transform<2, Affine::ROTATE_UNIFORM_SCALE>;
    template class Transform<2, Affine::AFFINE>;
    template class Transform<2, Affine::UNIFORM_SCALE_AFFINE>;

    // ================================================================ TransformTap

    template<int D>
    TransformTap<D>::~TransformTap() {
        setParent(nullptr);
    }

    template<int D>
    void TransformTap<D>::detach() {
        if (!parent) { return; }
        setParent(nullptr);
        markDirty();
    }

    template<int D>
    typename TransformTap<D>::Mat TransformTap<D>::getGlobalTransform() const {
        Mat g;
        if (parent) {
            visit<D>(static_cast<const detail::TransformNode*>(parent), [&](auto* p) {
                g = p->getGlobalTransform();
                return true;
            });
        }
        dirty = false;
        return g;
    }

    template class TransformTap<3>;
    template class TransformTap<2>;
}
