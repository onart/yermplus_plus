#ifndef YR_SCENE_H_
#define YR_SCENE_H_

// 렌더 씬: 그릴 것의 목록과 그 월드 경계. 엔티티 수명·로드와는 무관한 렌더용 보기입니다.
//
//   소속    push. 렌더 항목(RenderItem3D)을 윗단이 씬에 등록(add)하고, 항목이 소멸하면 등록된 모든 씬에서 빠집니다.
//           씬이 먼저 소멸하면 남은 항목의 등록을 지웁니다. 한 항목을 씬 여럿에 등록할 수 있습니다(씬마다 한 번).
//   값      pull. 씬은 항목의 출처(source)에서 Transform 의 전역 행렬을 당겨 월드 경계를 만듭니다.
//   출처    항목·씬의 템플릿 인자(Source)로 고릅니다. 한 씬의 항목은 출처 타입이 모두 같습니다.
//             TransformTap<3>       말단(16B). 어떤 커버리지의 Transform 에도 붙고, 부모가 소멸하면 항등이 됩니다. 기본.
//             TransformRef<3, C>    커버리지를 C 하나로 약속한 쪽(8B). 계층에 끼지 않고(부모의 자식 칸·dirty 전파 없음)
//                                   당길 때 커버리지 분기도 없습니다. 가리키는 Transform 은 가리키는 동안 살아 있어야 합니다.
//           보기(컬링·공급)는 출처와 무관한 기반 Scene3DBase·RenderItem3DBase 만 봅니다.
//   움직임 구분 항목의 성질입니다(SceneMotion, 씬마다 다르지 않음). 윗단이 정하고 엔진은 추측하지 않습니다. 기본 DYNAMIC.
//             STATIC   첫 씬 갱신에서 한 번 당기고 다시 보지 않습니다. 등록 뒤 움직이면 계약 위반(디버그에서 알림).
//             DYNAMIC  매 씬 갱신마다 당겨 비교 없이 다시 씁니다.
//             SEMI     매 씬 갱신마다 당겨 그 씬이 직전에 쓴 행렬과 비교하고, 다를 때만 다시 씁니다.
//           등록된 동안에는 구분을 바꿀 수 없습니다(모든 씬에서 빼고 바꾼 뒤 다시 등록).
//           STATIC·SEMI 는 행렬만 보므로, 등록 뒤 지역 경계 값을 바꾸면 행렬이 바뀔 때까지 반영되지 않습니다(바로 반영하려면 빼고 다시 등록).
//           씬은 말단의 dirty 로 변경을 판정하지 않습니다(씬 여럿에 등록해도 서로 방해하지 않음). STATIC 검사(디버그)는
//           말단이면 dirty 를 읽기만 하고, TransformRef 면 매 갱신 당겨 첫 당김 때의 행렬과 비교합니다.
//   경계    씬마다 종류 하나를 고릅니다(SceneBounds). 항목도 지역 경계를 종류 하나로 들고, 종류가 같은 씬에만 등록됩니다.
//           등록된 동안에는 경계 종류를 바꿀 수 없습니다(같은 종류 안에서 값 바꾸기는 됨).
//   시간    씬 갱신은 PRIORITY_SCENE(수거 뒤·렌더 앞)의 Updatee 입니다. 이번 프레임에 죽은 항목은 수거 때 이미 빠져 있습니다.
//           새로 등록한 항목은 다음 씬 갱신부터 경계 목록(bounds)에 들어갑니다.
//   스레드  전부 tick 스레드에서. 경계 목록은 다음 씬 갱신 전까지 읽기 전용이라, 그 사이에는 다른 스레드가 읽어도 됩니다.
//   세트 3  씬은 움직임 구분마다 물체 데이터(SceneInstanceData) 칸을 든 동적 UBO 와 그것 하나만 묶은 세트를 듭니다(instanceSet).
//           구획의 i 번 항목이 칸 i 입니다(그리기의 dynamicIndices). 셰이더는 세트 SCENE_INSTANCE_SET 에 동적 UBO 하나만 선언하고
//           블록 꼴을 SceneInstanceData 와 맞춥니다(std140). 다른 세트 구성이 달라도 같은 세트를 묶을 수 있습니다.
//             STATIC   고정 버퍼(링 없음). 등록·해제가 있던 씬 갱신에서 통째로 새로 만듭니다(세트 핸들이 바뀜).
//             DYNAMIC  갱신 가능 버퍼. 매 씬 갱신마다 모든 칸을 올립니다.
//             SEMI     갱신 가능 버퍼. 다시 쓴 칸(행렬·사용자 값이 바뀜, 구멍 메우기로 옮겨짐)만 올립니다.
//           DYNAMIC·SEMI 는 칸이 모자라면 두 배로 새로 만들고(세트 핸들이 바뀜) 모든 칸을 다시 올립니다. 처음 크기는 reserve 로.
//           그래서 세트는 그릴 때마다 씬에서 다시 읽습니다. 디바이스가 없거나 생성이 실패하면 세트는 빈 핸들이고 경계·목록은 그대로
//           돌며, 다음 씬 갱신에서 다시 시도합니다(원인은 Graphics::lastResult, 디바이스가 있는데 실패하면 디버그에서 알림).

#include "../core/yr_gfx_resource.h"
#include "../core/yr_transform.h"
#include "../core/yr_update.h"
#include "../core/yr_update_priority.h"
#include "../math/yr_volume.h"

#include <cstdint>
#include <type_traits>
#include <vector>

namespace yr {

    class Scene3DBase;
    template<class Source> class Scene3D;

    /// 등록 구분. 위 머리말의 "등록 구분".
    enum class SceneMotion : uint8_t {
        STATIC,
        DYNAMIC,
        SEMI,
    };
    /// 등록 구분 수(구획 수).
    constexpr uint32_t SCENE_MOTION_COUNT = 3;

    /// 씬이 컬링에 쓰는 월드 경계의 종류.
    enum class SceneBounds : uint8_t {
        /// 지역 AABB 를 행렬로 감싼 AABB(bound(AABB, m)).
        AABB,
        /// 지역 구를 행렬로 감싼 구(bound(Sphere, m)).
        SPHERE,
    };

    /// 세트 3 칸 하나(128B). 셰이더의 동적 UBO 블록과 std140 으로 같은 꼴입니다.
    struct alignas(16) SceneInstanceData {
        /// 지역 → 월드(말단이 당긴 부모의 전역 행렬).
        cmat4 model;
        /// 법선 행렬: model 왼쪽 위 3×3 의 역전치(열 우선, 열마다 채움 1칸 — std140 mat3). 특이하면 0.
        cmat3 normal;
        /// 항목의 사용자 값(RenderItem3D::setUserData).
        vec4 user;
    };
    static_assert(sizeof(SceneInstanceData) == 128, "SceneInstanceData 는 128B");
    /// 빌트인 규약에서 물체 데이터가 들어가는 세트 번호.
    constexpr uint32_t SCENE_INSTANCE_SET = 3;

    /// 커버리지를 C 하나로 약속한 쪽의 출처. Transform<D, C> 를 가리키기만 합니다(포인터 하나). 말단(TransformTap)과 달리
    /// 계층에 끼지 않아 부모의 자식 칸을 쓰지 않고 dirty 전파도 닿지 않으며, 당길 때 커버리지 분기가 없습니다.
    /// 가리키는 Transform 은 가리키는 동안 살아 있어야 합니다(소멸 전에 detach). 감지하지 않습니다. tick 스레드 전용.
    template<int D, Affine C>
    class TransformRef {
        static_assert(D == 2 || D == 3, "차원은 2 또는 3 입니다");
    public:
        using Mat = typename detail::TransformSpace<D>::Mat;

        /// 가리키는 것 없음(항등).
        TransformRef() = default;
        TransformRef(const TransformRef&) = delete;
        TransformRef& operator=(const TransformRef&) = delete;

        void attachTo(Transform<D, C>* p) noexcept { parent = p; }
        void detach() noexcept { parent = nullptr; }
        bool hasParent() const noexcept { return parent != nullptr; }
        /// 가리키는 Transform 의 전역 행렬(3D cmat4, 2D cmat3). 없으면 단위행렬.
        Mat getGlobalTransform() const { return parent ? parent->getGlobalTransform() : Mat(); }

    private:
        Transform<D, C>* parent = nullptr;
    };

    namespace detail {
        /// 씬 출처로 쓸 수 있는 타입(D 차원의 TransformTap·TransformRef).
        template<class S, int D> struct IsSceneSource : std::false_type {};
        template<int D> struct IsSceneSource<TransformTap<D>, D> : std::true_type {};
        template<int D, Affine C> struct IsSceneSource<TransformRef<D, C>, D> : std::true_type {};

        /// 16바이트 정렬 float 배열. 용량은 늘 4 의 배수이고 크기 밖의 칸은 0 이라, 묶음 컬링 커널(cullAABBs 등)에 그대로 넘깁니다.
        class AlignedFloatArray {
        public:
            AlignedFloatArray() = default;
            ~AlignedFloatArray();
            AlignedFloatArray(const AlignedFloatArray&) = delete;
            AlignedFloatArray& operator=(const AlignedFloatArray&) = delete;

            const float* data() const noexcept { return p; }
            float& operator[](uint32_t i) noexcept { return p[i]; }
            float operator[](uint32_t i) const noexcept { return p[i]; }
            void push(float v);
            /// 마지막 칸을 i 로 옮기고 크기를 하나 줄입니다(비운 칸은 0).
            void swapRemove(uint32_t i);
            void clear();

        private:
            float* p = nullptr;
            uint32_t size = 0;
            uint32_t capacity = 0;
        };
    }

    /// 렌더 항목의 출처와 무관한 부분(지역 경계·구분·사용자 값·등록 기록). 직접 만들지 않고 RenderItem3D<Source> 로 만듭니다.
    /// 복사·이동하지 않습니다(씬이 주소를 들고, 말단은 Transform 계층의 노드라 주소가 고정되어야 함).
    /// 엔티티 컴포넌트로 쓰려면 윗단 컴포넌트가 멤버로 들고, 그 Manager 는 MarkOnly 정책이어야 합니다.
    /// 소멸하면 등록된 모든 씬에서 빠집니다.
    class RenderItem3DBase {
        friend class Scene3DBase;
        template<class> friend class Scene3D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        RenderItem3DBase(const RenderItem3DBase&) = delete;
        RenderItem3DBase& operator=(const RenderItem3DBase&) = delete;

        /// 지역 경계를 AABB 로 정합니다. 등록된 동안 종류가 바뀌거나(지금 구) 빈 AABB 면 알린 뒤 false(그대로 둠).
        bool setLocalAABB(const AABB3D& b);
        /// 지역 경계를 구로 정합니다. 등록된 동안 종류가 바뀌면(지금 AABB) 알린 뒤 false(그대로 둠).
        bool setLocalSphere(const Sphere& s);
        SceneBounds getLocalBoundsKind() const noexcept { return boundsKind; }
        /// 종류가 다르면 알린 뒤 빈 AABB·기본 구를 돌려줍니다.
        AABB3D getLocalAABB() const;
        Sphere getLocalSphere() const;

        /// 움직임 구분을 정합니다. 등록된 동안에는 알린 뒤 false(그대로 둠).
        bool setMotion(SceneMotion m);
        SceneMotion getMotion() const noexcept { return motion; }

        /// 세트 3 칸의 사용자 값(SceneInstanceData::user). 기본 0. 등록된 동안에도 바꿀 수 있고, DYNAMIC·SEMI 는 다음 씬 갱신에
        /// 반영됩니다. STATIC 은 첫 당김 때의 값으로 남습니다(바꾸려면 빼고 다시 등록).
        void setUserData(const vec4& v) noexcept { userData = v; }
        const vec4& getUserData() const noexcept { return userData; }

    protected:
        /// 지역 경계는 빈 AABB, 구분은 DYNAMIC.
        RenderItem3DBase();
        ~RenderItem3DBase();

    private:
        struct Registration {
            Scene3DBase* scene;
            uint32_t index;        // 씬의 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        alignas(16) float localBounds[8];   // AABB: min(0~3)·max(4~7), 구: 중심(0~3)·반지름(4)
        vec4 userData{ 0, 0, 0, 0 };
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        SceneBounds boundsKind = SceneBounds::AABB;
        SceneMotion motion = SceneMotion::DYNAMIC;
    };

    /// 씬에 등록하는 그릴 것 하나(합친 묶음도 하나). Source 는 머리말의 "출처". 나머지는 RenderItem3DBase.
    template<class Source = TransformTap<3>>
    class RenderItem3D final : public RenderItem3DBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        RenderItem3D() = default;

        /// 행렬을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 항등).
        Source source;
    };

    /// 3D 렌더 씬의 출처와 무관한 부분(구획·경계 목록·세트 3). 직접 만들지 않고 Scene3D<Source> 로 만듭니다. 머리말 참고.
    /// 복사·이동하지 않습니다.
    class Scene3DBase : Updatee {
        friend class RenderItem3DBase;
    public:
        Scene3DBase(const Scene3DBase&) = delete;
        Scene3DBase& operator=(const Scene3DBase&) = delete;

        SceneBounds boundsKind() const noexcept { return boundsType; }

        /// 한 구획의 월드 경계(SoA, 읽기 전용). 마지막 씬 갱신 때의 값이고, 그 뒤 등록한 것은 아직 없습니다.
        /// AABB 씬은 중심 cx·cy·cz 와 반 크기 ex·ey·ez, 구 씬은 중심과 반지름 r 이 있고 나머지는 nullptr 입니다.
        /// 배열은 16바이트 정렬이고 4 의 배수까지 읽을 수 있어 cullAABBs·cullSpheres 에 그대로 넘깁니다.
        /// items[i] 가 i 번 경계의 항목입니다. 등록·해제·씬 갱신이 있으면 무효입니다.
        struct BoundsView {
            const float* cx;
            const float* cy;
            const float* cz;
            const float* ex;
            const float* ey;
            const float* ez;
            const float* r;
            RenderItem3DBase* const* items;
            uint32_t count;
        };
        BoundsView bounds(SceneMotion motion) const;

        /// 한 구획의 세트 3(동적 UBO 하나, 칸 i = bounds 의 i 번). 마지막 씬 갱신 때의 것이고, 없으면(비었음·디바이스 없음·생성 실패) 빈 핸들.
        /// 칸을 늘리거나 STATIC 을 다시 만들면 핸들이 바뀌므로 그릴 때마다 다시 읽습니다.
        const ShaderResourceSet& instanceSet(SceneMotion motion) const { return blocks[static_cast<uint32_t>(motion)].set; }
        /// DYNAMIC·SEMI 구획의 칸을 적어도 count 개로 잡아 둡니다(다음 씬 갱신에서 만듦). 늘리기만 하고 줄이지 않습니다.
        /// STATIC 은 등록 수에 꼭 맞춰 다시 만들므로 무시합니다.
        void reserve(SceneMotion motion, uint32_t count);

    protected:
        explicit Scene3DBase(SceneBounds bounds);
        /// 남은 항목의 등록을 지웁니다(항목은 그대로 삶).
        ~Scene3DBase() override;

        /// Scene3D::add·remove 의 몸통(출처 타입은 Scene3D 가 이미 맞춤).
        bool addItem(RenderItem3DBase* item);
        void removeItem(RenderItem3DBase* item);

        /// 구분 하나의 구획. 번호 i 의 항목·역참조·경계·칸이 같은 자리에 있습니다.
        struct Block {
            std::vector<RenderItem3DBase*> items;
            std::vector<uint32_t> registrationSlot;   // items[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, cz, ex, ey, ez, r;
            std::vector<SceneInstanceData> instances;  // 마지막으로 쓴 칸(GPU 로 올린 것의 CPU 사본). SEMI 는 이것과 비교
            UniformBuffer buffer;
            ShaderResourceSet set;
            uint32_t capacity = 0;                     // buffer 의 칸 수(DYNAMIC·SEMI)
            uint32_t reserved = 0;
            bool stale = false;                        // STATIC: 다시 만들어야 함
            bool alerted = false;                      // 생성 실패 알림을 한 번만
            std::vector<uint32_t> dirtySlots;          // SEMI: 올릴 칸(중복 없음)
            std::vector<uint8_t> slotDirty;
        };
        /// 아직 첫 당김 전인 등록.
        struct Pending {
            std::vector<RenderItem3DBase*> items;
            std::vector<uint32_t> registrationSlot;
        };

        /// 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 항목의 기록 번호를 고칩니다.
        void removeAt(SceneMotion motion, bool pending, uint32_t i);
        /// 항목 기록이 옮겨졌을 때(dropRegistration) 이 씬 쪽 역참조를 고칩니다.
        void setRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 경계와 칸 사본을 씁니다.
        void writeInstance(Block& b, uint32_t i, const RenderItem3DBase& item, const cmat4& m);
        /// SEMI 의 칸 i 를 올릴 목록에 넣습니다.
        static void markSlot(Block& b, uint32_t i);
        /// 구획마다 버퍼·세트를 만들거나 늘리고 바뀐 칸을 올립니다(씬 갱신 끝).
        void upload();

        Block blocks[SCENE_MOTION_COUNT];
        Pending pending;
        SceneBounds boundsType;
    };

    /// 3D 렌더 씬. 출처가 Source 인 항목만 받습니다. 나머지는 Scene3DBase.
    /// 출처 12가지(TransformTap<3>, TransformRef<3, C> 11가지)를 명시적으로 인스턴스화합니다.
    template<class Source = TransformTap<3>>
    class Scene3D final : public Scene3DBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        explicit Scene3D(SceneBounds bounds = SceneBounds::AABB) : Scene3DBase(bounds) {}

        /// 등록합니다. 항목의 움직임 구분에 맞는 구획으로, 다음 씬 갱신에서 첫 당김을 하고 경계 목록에 들어갑니다.
        /// nullptr·이미 이 씬에 있음·지역 경계 종류가 씬과 다름·지역 AABB 가 빔은 알린 뒤 false(등록 안 함).
        bool add(RenderItem3D<Source>* item) { return addItem(item); }
        /// 이 씬에서 뺍니다. 등록되어 있지 않으면 알린 뒤 아무것도 하지 않습니다.
        void remove(RenderItem3D<Source>* item) { removeItem(item); }

    private:
        void update(std::chrono::nanoseconds dt) override;
    };
}

#endif // YR_SCENE_H_
