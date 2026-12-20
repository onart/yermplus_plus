#ifndef YR_TRANSFORM_H_
#define YR_TRANSFORM_H_

// 계층 변환(씬 그래프 노드). 옛 YERMplus 의 Transform<Affine coverage> 를 방향으로 삼았습니다.
//
//   커버리지  Affine 비트(TRANSLATE·ROTATE·SCALE·UNIFORM_SCALE)의 조합 11종이 아핀 자유도의 닫힌 분해이고,
//             조합마다 저장하는 멤버가 다릅니다. 없는 성분은 항등(위치 0·회전 없음·스케일 1)으로 읽힙니다.
//   차원      Transform<D, C> 의 D(2 또는 3). 2D 와 3D 는 한 트리에 섞지 않습니다(부모·자식은 같은 D 만 받음).
//             2D 회전은 단위 복소수(complex)이고 x 축을 y 축 쪽으로 돌리는 쪽이 양수입니다(화면에서 반시계인지는 투영의 y 방향이 정함).
//   부모      부모의 커버리지는 자식의 것에 들어 있어야 합니다(isFeasibleParent). 균일 스케일 부모 밑의 비균일 스케일 자식은 됩니다.
//   전단      회전 + 비균일 스케일 조합(ROTATE_SCALE·AFFINE)만 계층으로 겹치면 전단이 생깁니다. 이 둘은
//             - 전역을 행렬(3D cmat4, 2D cmat3)로 듭니다. 합성이 행렬 곱으로 닫혀 있어서입니다. 전역 회전·스케일은 없습니다.
//             - 지역을 T·R·H·S(위치·회전·전단·스케일, decompose·TRHS·decompose2D·TRHS2D 의 꼴)로 듭니다. 그래서 재부모화의 전역 보존이 정확합니다.
//   갱신      pull. 지역을 바꾸면 dirty 가 아래로 퍼지고(이미 dirty 면 멈춤), 전역을 물을 때 계산합니다.
//             읽기만 해도 전역 캐시를 쓰므로 캐시는 mutable 입니다. **tick 스레드 전용**입니다.
//   실패      재부모화·전역 setter 는 bool 을 돌려줍니다. 역산이 정의되지 않으면(스케일 0 등) false 이고 아무것도 바꾸지 않습니다.
//
// 소멸하면 부모의 자식 배열에서 빠지고, 자식들은 루트가 되며 전역을 보존합니다(같이 죽이는 건 쓰는 쪽 일).
// 말단(TransformTap) 자식은 지역이 없어 보존할 수 없으므로 부모 없음(항등)이 되고 dirty 가 켜집니다.
// 먼저 소멸하는 쪽이 양방향 링크를 모두 지우므로, 어떤 순서로 소멸해도 이미 죽은 노드를 만지지 않습니다.
// 그래서 엔티티 없이(스택·힙) 써도 되고, 컴포넌트로 쓸 때는 Manager<…, Reap::MarkOnly> 입니다. 부모·자식을 주소로 잇기 때문에
// 원소를 옮기지 않는 정책만 되고(복사·이동을 지웠으므로 다른 정책은 Manager 의 static_assert 에 걸림), Mark 계열은 뗄 때 값을 소멸시킵니다.
//
//     using Node = Transform3D<Affine::AFFINE>;
//     auto t = e.addComponent<Node, NEVER, 0, Reap::MarkOnly>();
//     parent->addChild(&*t);

#include "../math/yr_math.h"

#include <cstdint>

namespace yr {

    /// Transform 이 갖는 자유도. 이 11개 값 밖의 조합(예: SCALE | UNIFORM_SCALE)은 Transform 의 static_assert 에 걸립니다.
    enum class Affine : uint8_t {
        TRANSLATE = 1,
        ROTATE = 2,
        SCALE = 4,
        UNIFORM_SCALE = 8,
        TRANSLATE_ROTATE = TRANSLATE | ROTATE,
        TRANSLATE_SCALE = TRANSLATE | SCALE,
        TRANSLATE_UNIFORM_SCALE = TRANSLATE | UNIFORM_SCALE,
        ROTATE_SCALE = ROTATE | SCALE,
        ROTATE_UNIFORM_SCALE = ROTATE | UNIFORM_SCALE,
        AFFINE = TRANSLATE | ROTATE | SCALE,
        UNIFORM_SCALE_AFFINE = TRANSLATE | ROTATE | UNIFORM_SCALE,
    };

    /// super 가 sub 의 비트를 모두 갖는가.
    constexpr bool coversAffine(Affine super, Affine sub) { return (uint8_t(super) & uint8_t(sub)) == uint8_t(sub); }
    /// 11종 중 하나인가.
    constexpr bool isValidAffine(Affine a) {
        const uint8_t u = uint8_t(a);
        return u != 0 && u < 16 && (u & 12) != 12;
    }
    /// 계층으로 겹치면 전단이 생길 수 있는 조합(회전 + 비균일 스케일).
    constexpr bool isShearingAffine(Affine a) { return coversAffine(a, Affine::ROTATE) && coversAffine(a, Affine::SCALE); }
    /// parent 커버리지가 child 커버리지의 부모가 될 수 있는가. 자식이 부모의 자유도를 모두 가져야 하고,
    /// 부모의 균일 스케일은 자식의 비균일 스케일로 받아도 됩니다.
    constexpr bool isFeasibleParent(Affine parent, Affine child) {
        if (coversAffine(child, parent)) { return true; }
        if (coversAffine(parent, Affine::UNIFORM_SCALE)) {
            const uint8_t asScale = uint8_t((uint8_t(parent) & ~uint8_t(Affine::UNIFORM_SCALE)) | uint8_t(Affine::SCALE));
            return coversAffine(child, Affine(asScale));
        }
        return false;
    }

    template<int D, Affine C> class Transform;

    namespace detail {
        /// 차원마다 다른 타입 묶음.
        template<int D> struct TransformSpace;
        template<> struct TransformSpace<2> {
            using Vec = vec2;
            using Rot = complex;
            using Shear = float;  // xy 하나. TRHS2D·decompose2D 의 꼴
            using Mat = cmat3;
        };
        template<> struct TransformSpace<3> {
            using Vec = vec3;
            using Rot = quat;
            using Shear = vec3;   // (xy, xz, yz). TRHS·decompose 의 꼴
            using Mat = cmat4;
        };

        /// 커버리지마다 저장하는 멤버. 전역(global*)은 캐시라 mutable 입니다.
        /// 기본값은 위치 0·회전 없음·스케일 1·전단 0(행렬은 단위행렬)입니다.
        template<int D, Affine C> struct TransformMembers;

        template<int D> struct TransformMembers<D, Affine::TRANSLATE> {
            using S = TransformSpace<D>;
            typename S::Vec localPosition;
            mutable typename S::Vec globalPosition;
        };
        template<int D> struct TransformMembers<D, Affine::ROTATE> {
            using S = TransformSpace<D>;
            typename S::Rot localRotation;
            mutable typename S::Rot globalRotation;
        };
        template<int D> struct TransformMembers<D, Affine::SCALE> {
            using S = TransformSpace<D>;
            typename S::Vec localScale{ 1.0f };
            mutable typename S::Vec globalScale{ 1.0f };
        };
        template<int D> struct TransformMembers<D, Affine::UNIFORM_SCALE> {
            float localScale = 1.0f;
            mutable float globalScale = 1.0f;
        };
        template<int D> struct TransformMembers<D, Affine::TRANSLATE_ROTATE> {
            using S = TransformSpace<D>;
            typename S::Rot localRotation;
            mutable typename S::Rot globalRotation;
            typename S::Vec localPosition;
            mutable typename S::Vec globalPosition;
        };
        template<int D> struct TransformMembers<D, Affine::TRANSLATE_SCALE> {
            using S = TransformSpace<D>;
            typename S::Vec localPosition;
            mutable typename S::Vec globalPosition;
            typename S::Vec localScale{ 1.0f };
            mutable typename S::Vec globalScale{ 1.0f };
        };
        template<int D> struct TransformMembers<D, Affine::TRANSLATE_UNIFORM_SCALE> {
            using S = TransformSpace<D>;
            typename S::Vec localPosition;
            mutable typename S::Vec globalPosition;
            float localScale = 1.0f;
            mutable float globalScale = 1.0f;
        };
        template<int D> struct TransformMembers<D, Affine::ROTATE_SCALE> {
            using S = TransformSpace<D>;
            mutable typename S::Mat globalMatrix;
            typename S::Rot localRotation;
            typename S::Vec localScale{ 1.0f };
            typename S::Shear localShear{};
        };
        template<int D> struct TransformMembers<D, Affine::ROTATE_UNIFORM_SCALE> {
            using S = TransformSpace<D>;
            typename S::Rot localRotation;
            mutable typename S::Rot globalRotation;
            float localScale = 1.0f;
            mutable float globalScale = 1.0f;
        };
        template<int D> struct TransformMembers<D, Affine::AFFINE> {
            using S = TransformSpace<D>;
            mutable typename S::Mat globalMatrix;
            typename S::Rot localRotation;
            typename S::Vec localPosition;
            typename S::Vec localScale{ 1.0f };
            typename S::Shear localShear{};
        };
        template<int D> struct TransformMembers<D, Affine::UNIFORM_SCALE_AFFINE> {
            using S = TransformSpace<D>;
            typename S::Rot localRotation;
            mutable typename S::Rot globalRotation;
            typename S::Vec localPosition;
            mutable typename S::Vec globalPosition;
            float localScale = 1.0f;
            mutable float globalScale = 1.0f;
        };

        /// 커버리지가 맞지 않는 멤버를 부르면 그 자리에서 static_assert 가 걸리게 하는 문.
        /// 이런 멤버는 템플릿이라 클래스의 명시적 인스턴스화에 끌려 들어가지 않습니다.
        template<class> constexpr bool gate(bool b) { return b; }

        class TransformNode;

        /// 계층의 링크 부분: 부모 쪽 링크(부모·부모 배열 안 자리)와 dirty. 자식이 될 수 있는 모든 것(Transform·말단)의 기반이고 16B 입니다.
        /// 자식 배열은 TransformNode 가 듭니다. 말단(TransformTap)은 자식을 갖지 않으므로 이것만 상속합니다.
        class TransformLink {
            template<int, Affine> friend class yr::Transform;
            friend class TransformNode;
        public:
            /// 말단이면 의미가 없습니다(AFFINE 으로 둠).
            Affine getCoverage() const { return coverage; }
            /// 말단(TransformTap)인가. 참이면 TransformNode·Transform<D, C> 가 아니므로 캐스트하면 안 됩니다.
            bool isTap() const { return tap; }
            bool hasParent() const { return parent != nullptr; }
            /// 부모 노드(루트면 nullptr). 주소로 견주기만 합니다(조상 찾기 — 2D 물리가 모양의 가장 가까운 조상 몸을 찾을 때).
            const TransformNode* getParentNode() const { return parent; }

            TransformLink(const TransformLink&) = delete;
            TransformLink& operator=(const TransformLink&) = delete;

        protected:
            TransformLink(Affine c, bool isTapNode) : coverage(c), tap(isTapNode) {}
            ~TransformLink() = default;

            /// 자기와 아래를 dirty 로. 이미 dirty 면 멈춥니다(dirty 노드의 자손은 모두 dirty). 말단은 자기만.
            void markDirty();
            /// 부모를 바꿉니다(nullptr 면 루트). 옛 부모의 배열에서 빼고 새 부모의 배열 끝에 넣습니다. 값은 건드리지 않습니다.
            void setParent(TransformNode* p);

            TransformNode* parent = nullptr;
            uint32_t indexInParent = 0;
            const Affine coverage;
            const bool tap;
            mutable bool dirty = true;
        };

        /// 계층 노드: 링크 + 자식 배열. 차원·커버리지와 무관한 부분이고 구현은 cpp 입니다.
        /// 자식은 부모가 든 배열에 있고, 자식이 그 안의 자기 자리 번호를 듭니다(형제 순서는 의미 없음 — 뺄 때 마지막 것이 빈자리로 옴).
        /// 자식 칸은 링크(TransformLink)라 Transform 과 말단이 섞입니다. 말단은 자식이 될 수만 있고 부모는 될 수 없습니다.
        class TransformNode : public TransformLink {
            template<int, Affine> friend class yr::Transform;
            friend class TransformLink;
        public:
            uint32_t childCount() const { return childCountValue; }

        protected:
            explicit TransformNode(Affine c) : TransformLink(c, false) {}
            /// 자식 배열만 놓습니다. 링크 정리는 Transform 의 소멸자가 먼저 합니다(타입별 역산이 필요해서).
            ~TransformNode();

            /// p 가 이 노드이거나 그 자손인가.
            bool isSelfOrDescendant(const TransformNode* p) const;

            TransformLink** children = inlineChildren;
            uint32_t childCountValue = 0;
            uint32_t childCapacity = INLINE_CHILDREN;

        private:
            static constexpr uint32_t INLINE_CHILDREN = 2;
            void pushChild(TransformLink* c);
            void removeChildAt(uint32_t i);

            TransformLink* inlineChildren[INLINE_CHILDREN] = {};
        };
    }

    /// 계층 변환. D 는 차원(2 또는 3), C 는 커버리지(머리말).
    ///
    /// 읽기는 모든 커버리지에 있고 없는 성분은 항등입니다. 단 전단 조합의 전역 회전·스케일은 의미가 없어 막혀 있습니다.
    /// 쓰기는 그 성분이 있는 커버리지에만 있습니다(없으면 그 자리에서 static_assert).
    template<int D, Affine C>
    class Transform final : public detail::TransformNode {
        static_assert(D == 2 || D == 3, "차원은 2 또는 3 입니다");
        static_assert(isValidAffine(C), "Affine 의 11개 조합 중 하나여야 합니다");
        template<int, Affine> friend class Transform;
        using Space = detail::TransformSpace<D>;

    public:
        using Vec = typename Space::Vec;
        using Rot = typename Space::Rot;
        using Shear = typename Space::Shear;
        using Mat = typename Space::Mat;

        static constexpr Affine COVERAGE = C;
        static constexpr bool HAS_POSITION = coversAffine(C, Affine::TRANSLATE);
        static constexpr bool HAS_ROTATION = coversAffine(C, Affine::ROTATE);
        static constexpr bool HAS_VECTOR_SCALE = coversAffine(C, Affine::SCALE);
        static constexpr bool HAS_UNIFORM_SCALE = coversAffine(C, Affine::UNIFORM_SCALE);
        static constexpr bool HAS_SCALE = HAS_VECTOR_SCALE || HAS_UNIFORM_SCALE;
        static constexpr bool IS_SHEARING = isShearingAffine(C);

        /// 루트, 위치 0·회전 없음·스케일 1·전단 0.
        Transform() : TransformNode(C) {}
        /// 부모에서 빠지고 자식들을 루트로 만듭니다(전역 보존). 전단 조합 자식의 전역이 특이해 분해되지 않으면
        /// 그 자식은 지역을 그대로 둔 채 루트가 됩니다.
        ~Transform();

        // ---- 계층 ------------------------------------------------------------------

        /// child 를 이 노드의 자식으로 붙입니다. child 의 전역은 보존됩니다(지역을 역산).
        /// 다음이면 false 이고 아무것도 바꾸지 않습니다: 이 노드의 전역이 역이 없음(스케일 0 등),
        /// child 가 전단 조합인데 새 지역이 분해되지 않음(child 전역이 특이), child 가 이 노드 자신이거나 조상(순환).
        /// 이미 이 노드의 자식이면 아무것도 하지 않고 true.
        template<Affine CC>
        bool addChild(Transform<D, CC>* child) {
            static_assert(isFeasibleParent(C, CC), "자식 커버리지가 부모의 자유도를 모두 가져야 합니다");
            return child->reparent(this);
        }
        /// 부모에서 떼어 루트로 만듭니다. 전역은 보존됩니다(지역 = 전역).
        /// 전단 조합에서 전역이 분해되지 않으면(특이) false 이고 아무것도 바꾸지 않습니다. 이미 루트면 true.
        bool makeGlobalRoot() { return reparent(nullptr); }

        // ---- 지역 읽기 --------------------------------------------------------------

        Vec getLocalPosition() const {
            if constexpr (HAS_POSITION) { return m.localPosition; }
            else { return Vec(); }
        }
        Rot getLocalRotation() const {
            if constexpr (HAS_ROTATION) { return m.localRotation; }
            else { return Rot(); }
        }
        Vec getLocalScale() const {
            if constexpr (HAS_VECTOR_SCALE) { return m.localScale; }
            else if constexpr (HAS_UNIFORM_SCALE) { return Vec(m.localScale); }
            else { return Vec(1.0f); }
        }
        /// 전단 조합이 아니면 0.
        Shear getLocalShear() const {
            if constexpr (IS_SHEARING) { return m.localShear; }
            else { return Shear(); }
        }

        // ---- 전역 읽기(pull) -----------------------------------------------------------

        Vec getGlobalPosition() const;
        /// 전단 조합에는 없습니다.
        template<class Gate = void>
        Rot getGlobalRotation() const {
            static_assert(detail::gate<Gate>(!IS_SHEARING), "전단 조합에는 전역 회전이 없습니다 — getGlobalTransform 을 쓰십시오");
            if constexpr (!IS_SHEARING && HAS_ROTATION) { updateGlobal(); return m.globalRotation; }
            else { return Rot(); }
        }
        /// 전단 조합에는 없습니다.
        template<class Gate = void>
        Vec getGlobalScale() const {
            static_assert(detail::gate<Gate>(!IS_SHEARING), "전단 조합에는 전역 스케일이 없습니다 — getGlobalTransform 을 쓰십시오");
            if constexpr (!IS_SHEARING && HAS_VECTOR_SCALE) { updateGlobal(); return m.globalScale; }
            else if constexpr (!IS_SHEARING && HAS_UNIFORM_SCALE) { updateGlobal(); return Vec(m.globalScale); }
            else { return Vec(1.0f); }
        }
        /// 모델 행렬(전역).
        Mat getGlobalTransform() const;

        // ---- 지역 쓰기 --------------------------------------------------------------

        template<class Gate = void>
        void setLocalPosition(const Vec& p) {
            static_assert(detail::gate<Gate>(HAS_POSITION), "이 커버리지에는 위치가 없습니다");
            if constexpr (HAS_POSITION) { m.localPosition = p; markDirty(); }
        }
        template<class Gate = void>
        void addLocalPosition(const Vec& d) {
            static_assert(detail::gate<Gate>(HAS_POSITION), "이 커버리지에는 위치가 없습니다");
            if constexpr (HAS_POSITION) { m.localPosition += d; markDirty(); }
        }
        /// r 은 단위 회전.
        template<class Gate = void>
        void setLocalRotation(const Rot& r) {
            static_assert(detail::gate<Gate>(HAS_ROTATION), "이 커버리지에는 회전이 없습니다");
            if constexpr (HAS_ROTATION) { m.localRotation = r; markDirty(); }
        }
        /// 지금 지역 회전 뒤에 r 을 더 돌립니다(r × 지금). 프레임마다 쌓는 경로라 정규화합니다.
        template<class Gate = void>
        void addLocalRotation(const Rot& r) {
            static_assert(detail::gate<Gate>(HAS_ROTATION), "이 커버리지에는 회전이 없습니다");
            if constexpr (HAS_ROTATION) { m.localRotation = (r * m.localRotation).normal(); markDirty(); }
        }
        /// 비균일 스케일. 전단 조합에서는 U 의 대각만 바꾸고 전단은 그대로 둡니다.
        template<class Gate = void>
        void setLocalScale(const Vec& s) {
            static_assert(detail::gate<Gate>(HAS_VECTOR_SCALE), "이 커버리지에는 비균일 스케일이 없습니다");
            if constexpr (HAS_VECTOR_SCALE) { m.localScale = s; markDirty(); }
        }
        template<class Gate = void>
        void setLocalUniformScale(float s) {
            static_assert(detail::gate<Gate>(HAS_SCALE), "이 커버리지에는 스케일이 없습니다");
            if constexpr (HAS_VECTOR_SCALE) { m.localScale = Vec(s); markDirty(); }
            else if constexpr (HAS_UNIFORM_SCALE) { m.localScale = s; markDirty(); }
        }
        /// 전단 (3D 는 (xy, xz, yz), 2D 는 xy 하나). 재부모화가 만든 전단을 0 으로 되돌리는 데도 씁니다.
        template<class Gate = void>
        void setLocalShear(const Shear& h) {
            static_assert(detail::gate<Gate>(IS_SHEARING), "전단 조합(ROTATE_SCALE·AFFINE)에만 전단이 있습니다");
            if constexpr (IS_SHEARING) { m.localShear = h; markDirty(); }
        }

        // ---- 전역 쓰기 --------------------------------------------------------------
        // 부모 전역의 역으로 지역을 정합니다. 부모가 특이(스케일 0 등)하면 false 이고 아무것도 바꾸지 않습니다.

        template<class Gate = void>
        bool setGlobalPosition(const Vec& p) {
            static_assert(detail::gate<Gate>(HAS_POSITION), "이 커버리지에는 위치가 없습니다");
            if constexpr (HAS_POSITION) {
                Vec l;
                if (!parentPointToLocal(p, &l)) { return false; }
                m.localPosition = l;
                markDirty();
            }
            return true;
        }
        template<class Gate = void>
        bool addGlobalPosition(const Vec& d) {
            static_assert(detail::gate<Gate>(HAS_POSITION), "이 커버리지에는 위치가 없습니다");
            return setGlobalPosition(getGlobalPosition() + d);
        }
        /// r 은 단위 회전. 전단 조합에는 없습니다. 부모 회전의 역을 곱할 뿐이라 실패하지 않습니다.
        template<class Gate = void>
        bool setGlobalRotation(const Rot& r) {
            static_assert(detail::gate<Gate>(HAS_ROTATION && !IS_SHEARING), "회전이 있고 전단 조합이 아닌 커버리지에만 있습니다");
            if constexpr (HAS_ROTATION && !IS_SHEARING) {
                Vec pt, ps;
                Rot pr;
                if (!parentDecomposedGlobal(&pt, &pr, &ps)) { return false; }
                m.localRotation = pr.conjugate() * r;
                markDirty();
            }
            return true;
        }
        /// 전단 조합에는 없습니다.
        template<class Gate = void>
        bool setGlobalScale(const Vec& s) {
            static_assert(detail::gate<Gate>(HAS_VECTOR_SCALE && !IS_SHEARING), "비균일 스케일이 있고 전단 조합이 아닌 커버리지에만 있습니다");
            if constexpr (HAS_VECTOR_SCALE && !IS_SHEARING) {
                Vec pt, ps;
                Rot pr;
                if (!parentDecomposedGlobal(&pt, &pr, &ps) || hasZero(ps)) { return false; }
                m.localScale = s / ps;
                markDirty();
            }
            return true;
        }
        /// 전단 조합에는 없습니다.
        template<class Gate = void>
        bool setGlobalUniformScale(float s) {
            static_assert(detail::gate<Gate>(HAS_SCALE && !IS_SHEARING), "스케일이 있고 전단 조합이 아닌 커버리지에만 있습니다");
            if constexpr (HAS_VECTOR_SCALE && !IS_SHEARING) { return setGlobalScale(Vec(s)); }
            else if constexpr (HAS_UNIFORM_SCALE) {
                // 균일 스케일 노드의 부모 스케일도 균일합니다(isFeasibleParent).
                Vec pt, ps;
                Rot pr;
                if (!parentDecomposedGlobal(&pt, &pr, &ps) || ps.x == 0.0f) { return false; }
                m.localScale = s / ps.x;
                markDirty();
                return true;
            }
            else { return false; }
        }

    private:
        void updateGlobal() const {
            if (dirty) { calcGlobal(); dirty = false; }
        }
        /// 부모 전역(필요하면 먼저 갱신)과 지역으로 전역 캐시를 채웁니다.
        void calcGlobal() const;
        /// 전역을 보존하며 부모를 바꿉니다(nullptr 면 루트).
        bool reparent(TransformNode* newParent);
        /// 전단 조합이 아니면 전역을 (위치, 회전, 스케일)로 줍니다. 없는 성분은 항등. 전단 조합이면 false.
        bool decomposedGlobal(Vec* t, Rot* r, Vec* s) const;
        /// 부모의 decomposedGlobal. 부모가 없으면 항등으로 true.
        bool parentDecomposedGlobal(Vec* t, Rot* r, Vec* s) const;
        /// 전역 점을 부모 공간으로. 부모가 없으면 그대로. 부모 전역이 역이 없으면 false.
        bool parentPointToLocal(const Vec& g, Vec* out) const;

        static bool hasZero(const Vec& v) {
            if constexpr (D == 3) { return v.x == 0.0f || v.y == 0.0f || v.z == 0.0f; }
            else { return v.x == 0.0f || v.y == 0.0f; }
        }

        detail::TransformMembers<D, C> m;
    };

    /// 계층의 말단. 지역 값·자식이 없고 부모의 전역 행렬만 가져옵니다. 부모가 없으면 항등입니다.
    /// 렌더 컴포넌트·소리·카메라처럼 Transform 의 전역만 필요한 쪽이 붙습니다.
    ///
    /// 어떤 커버리지의 부모에도 붙을 수 있고(행렬만 받으니 자유도 제약이 없음), 부모는 될 수 없습니다.
    /// dirty 는 "마지막으로 가져온 뒤 부모·조상이 바뀌었거나 붙이고 뗐다"입니다. 가져오기만 지웁니다.
    /// 부모가 소멸하면 부모 없음(항등)이 되고 dirty 가 켜집니다. Transform 처럼 tick 스레드 전용입니다.
    template<int D>
    class TransformTap final : public detail::TransformLink {
        static_assert(D == 2 || D == 3, "차원은 2 또는 3 입니다");
        using Space = detail::TransformSpace<D>;

    public:
        using Mat = typename Space::Mat;

        /// 부모 없음(항등), dirty.
        TransformTap() : TransformLink(Affine::AFFINE, true) {}
        /// 부모에서 빠집니다.
        ~TransformTap();

        /// p 의 말단으로 붙습니다. 이미 그 부모면 아무것도 하지 않습니다. 실패하지 않습니다.
        template<Affine C>
        void attachTo(Transform<D, C>* p) {
            if (p == parent) { return; }
            setParent(p);
            markDirty();
        }
        /// 부모에서 떼어 항등으로 둡니다. 이미 부모가 없으면 아무것도 하지 않습니다.
        void detach();
        /// 부모의 전역 행렬(3D cmat4, 2D cmat3). 부모가 없으면 단위행렬. dirty 를 지웁니다.
        Mat getGlobalTransform() const;
        /// dirty 를 지우지 않고 읽습니다.
        bool isDirty() const { return dirty; }
    };

    template<Affine C = Affine::AFFINE> using Transform3D = Transform<3, C>;
    template<Affine C = Affine::AFFINE> using Transform2D = Transform<2, C>;
}

#endif // YR_TRANSFORM_H_
