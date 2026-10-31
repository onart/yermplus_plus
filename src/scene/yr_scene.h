#ifndef YR_SCENE_H_
#define YR_SCENE_H_

// 렌더 씬: 그릴 것의 목록과 그 월드 경계. 엔티티 수명·로드와는 무관한 렌더용 보기입니다.
//
//   소속    push. 렌더 항목(RenderItem3D)을 윗단이 씬에 등록(add)하고, 항목이 소멸하면 등록된 모든 씬에서 빠집니다.
//           씬이 먼저 소멸하면 남은 항목의 등록을 지웁니다. 한 항목을 씬 여럿에 등록할 수 있습니다(씬마다 한 번).
//   값      pull. 씬은 항목의 말단(TransformTap)에서 부모의 전역 행렬을 당겨 월드 경계를 만듭니다.
//   움직임 구분 항목의 성질입니다(SceneMotion, 씬마다 다르지 않음). 윗단이 정하고 엔진은 추측하지 않습니다. 기본 DYNAMIC.
//             STATIC   첫 씬 갱신에서 한 번 당기고 다시 보지 않습니다. 등록 뒤 움직이면 계약 위반(디버그에서 알림).
//             DYNAMIC  매 씬 갱신마다 당겨 비교 없이 다시 씁니다.
//             SEMI     매 씬 갱신마다 당겨 그 씬이 직전에 쓴 행렬과 비교하고, 다를 때만 다시 씁니다.
//           등록된 동안에는 구분을 바꿀 수 없습니다(모든 씬에서 빼고 바꾼 뒤 다시 등록).
//           STATIC·SEMI 는 행렬만 보므로, 등록 뒤 지역 경계 값을 바꾸면 행렬이 바뀔 때까지 반영되지 않습니다(바로 반영하려면 빼고 다시 등록).
//           씬은 말단의 dirty 로 변경을 판정하지 않습니다(씬 여럿에 등록해도 서로 방해하지 않음). dirty 는 STATIC 검사에 읽기만 합니다.
//   경계    씬마다 종류 하나를 고릅니다(SceneBounds). 항목도 지역 경계를 종류 하나로 들고, 종류가 같은 씬에만 등록됩니다.
//           등록된 동안에는 경계 종류를 바꿀 수 없습니다(같은 종류 안에서 값 바꾸기는 됨).
//   시간    씬 갱신은 PRIORITY_SCENE(수거 뒤·렌더 앞)의 Updatee 입니다. 이번 프레임에 죽은 항목은 수거 때 이미 빠져 있습니다.
//           새로 등록한 항목은 다음 씬 갱신부터 경계 목록(bounds)에 들어갑니다.
//   스레드  전부 tick 스레드에서. 경계 목록은 다음 씬 갱신 전까지 읽기 전용이라, 그 사이에는 다른 스레드가 읽어도 됩니다.

#include "../core/yr_transform.h"
#include "../core/yr_update.h"
#include "../core/yr_update_priority.h"
#include "../math/yr_volume.h"

#include <cstdint>
#include <vector>

namespace yr {

    class Scene3D;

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

    namespace detail {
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

    /// 씬에 등록하는 그릴 것 하나(합친 묶음도 하나). 복사·이동하지 않습니다(말단이 Transform 계층의 노드라 주소가 고정되어야 함).
    /// 엔티티 컴포넌트로 쓰려면 윗단 컴포넌트가 멤버로 들고, 그 Manager 는 MarkOnly 정책이어야 합니다.
    /// 소멸하면 등록된 모든 씬에서 빠집니다.
    class RenderItem3D {
        friend class Scene3D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        /// 지역 경계는 빈 AABB, 구분은 DYNAMIC.
        RenderItem3D();
        ~RenderItem3D();
        RenderItem3D(const RenderItem3D&) = delete;
        RenderItem3D& operator=(const RenderItem3D&) = delete;

        /// 행렬을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(부모가 없으면 항등).
        TransformTap<3> tap;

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

    private:
        struct Registration {
            Scene3D* scene;
            uint32_t index;        // 씬의 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        alignas(16) float localBounds[8];   // AABB: min(0~3)·max(4~7), 구: 중심(0~3)·반지름(4)
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        SceneBounds boundsKind = SceneBounds::AABB;
        SceneMotion motion = SceneMotion::DYNAMIC;
    };

    /// 3D 렌더 씬. 머리말 참고. 복사·이동하지 않습니다.
    class Scene3D final : Updatee {
        friend class RenderItem3D;
    public:
        explicit Scene3D(SceneBounds bounds = SceneBounds::AABB);
        /// 남은 항목의 등록을 지웁니다(항목은 그대로 삶).
        ~Scene3D() override;
        Scene3D(const Scene3D&) = delete;
        Scene3D& operator=(const Scene3D&) = delete;

        SceneBounds boundsKind() const noexcept { return boundsType; }

        /// 등록합니다. 항목의 움직임 구분에 맞는 구획으로, 다음 씬 갱신에서 첫 당김을 하고 경계 목록에 들어갑니다.
        /// nullptr·이미 이 씬에 있음·지역 경계 종류가 씬과 다름·지역 AABB 가 빔은 알린 뒤 false(등록 안 함).
        bool add(RenderItem3D* item);
        /// 이 씬에서 뺍니다. 등록되어 있지 않으면 알린 뒤 아무것도 하지 않습니다.
        void remove(RenderItem3D* item);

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
            RenderItem3D* const* items;
            uint32_t count;
        };
        BoundsView bounds(SceneMotion motion) const;

    private:
        /// 구분 하나의 구획. 번호 i 의 항목·역참조·경계가 같은 칸에 있습니다.
        struct Block {
            std::vector<RenderItem3D*> items;
            std::vector<uint32_t> registrationSlot;   // items[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, cz, ex, ey, ez, r;
            std::vector<cmat4> lastMatrix;             // SEMI 만: 마지막으로 경계를 쓴 행렬
        };
        /// 아직 첫 당김 전인 등록.
        struct Pending {
            std::vector<RenderItem3D*> items;
            std::vector<uint32_t> registrationSlot;
        };

        void update(std::chrono::nanoseconds dt) override;
        /// 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 항목의 기록 번호를 고칩니다.
        void removeAt(SceneMotion motion, bool pending, uint32_t i);
        /// 항목 기록이 옮겨졌을 때(dropRegistration) 이 씬 쪽 역참조를 고칩니다.
        void setRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 경계를 씁니다.
        void writeBounds(Block& b, uint32_t i, const RenderItem3D& item, const cmat4& m);

        Block blocks[SCENE_MOTION_COUNT];
        Pending pending;
        SceneBounds boundsType;
    };
}

#endif // YR_SCENE_H_
