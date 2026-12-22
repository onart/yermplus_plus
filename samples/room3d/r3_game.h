#ifndef R3_GAME_H_
#define R3_GAME_H_

// 3D 방 견본(spec-59 PJ5)의 게임 몸통. 견본 앱(r3_app.cpp)과 GPU 시험 블록 physics3dreplay 가 같이 씁니다.
//   장   r3/room.yrstage(팩 room3d — attachPack): 바닥·벽, 계단, 경사로(20°)와 위 단, 오르내리는 발판(키네마틱), 한 방향 발판(oneWay +Y),
//        상자 다섯(동적), 센서 구역, 캐릭터(CharacterController3D — 발 = 노드 원점, 몸 그림은 자식 노드), 해·점광, 카메라.
//        머티리얼은 견본의 글 머티리얼(R3Material — "r g b a 금속 거칠기 방출r g b", 팩의 MATERIAL 글).
//   조작 걷기(카메라 기준 앞뒤좌우), 점프(누른 프레임 — 이동기가 땅에 있을 때만 씀), 아래 + 점프는 한 방향 발판 내려가기(passThrough),
//        카메라 45° 돌리기. 키보드 W S A D·화살표, 점프 Space, 아래 C, 돌리기 Q E. 터치: 화면 왼쪽 절반은 누른 자리를 그 절반 가운데에서 본
//        방향으로 걷기, 오른쪽 절반 위 = 점프, 아래 = 내려가기.
//   스텝 맥락의 스텝 작업은 끄고(setRunning(false)) frame 이 dt 를 쌓아 고정 주기(stepPeriod)로 step 을 직접 부릅니다. 조작은 스텝마다
//        적용하고(점프·내려가기·돌리기는 그 프레임의 첫 스텝에만), 오르내리는 발판 높이는 스텝 수로 정합니다. 카메라 방향은 여덟 방향 표
//        (삼각 함수 없음)라 같은 입력 열과 같은 dt 열이면 자세가 비트로 같습니다(축 10) — 녹화·재생 맞대기(poseHash)가 그것을 봅니다.
//   그리기 create 에 씬·Lit 파이프라인을 주면 장의 RenderItem 을 그 씬에 놓고 디버그 그리기(모양·접점)를 겁니다. 없으면(시험) 그리지 않습니다.

#include <cstdint>
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_stage.h"
#include "../../src/physics/yr_physics_world3d.h"
#include "../../src/scene/yr_debug_draw3d.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"

namespace yr {
    class Window;
    class InputRecording;
}

namespace yr::r3 {

    /// 견본의 글 머티리얼(로더는 r3_game.cpp — 맥락은 Lit 파이프라인).
    class R3Material : public LitMaterial {};

    /// 한 프레임의 조작.
    struct RoomInput {
        /// 카메라 기준 걷기(x 오른쪽, y 앞, 길이 ≤ 1).
        float moveX = 0.0f, moveY = 0.0f;
        bool down = false;
        /// 이 프레임에 누름.
        bool jump = false;
        /// 이 프레임에 누른 돌리기(−1 왼쪽, +1 오른쪽, 0 없음).
        int turn = 0;
    };

    /// 창의 이번 프레임 입력(마지막 pollEvents)을 조작으로.
    RoomInput readInput(const Window& window);

    /// 보기 각본(키 입력만): 계단을 올라 내려오고, 한 방향 발판 밑에서 뛰어 올라 아래 + 점프로 내려오고, 상자를 밀고, 카메라를 돌려 경사로를
    /// 오르고, 센서 구역을 지나 오르내리는 발판에 탐. 녹화와 같은 InputRecording(프레임 dt 16.667ms)으로 지어 InputReplay 로 창에 넣습니다.
    void buildDemoScript(InputRecording* out);

    class RoomGame {
    public:
        /// 진단 수치.
        struct Stats {
            uint64_t steps = 0;
            uint32_t jumps = 0;
            /// passThrough 가 받아들인 수.
            uint32_t drops = 0;
            /// 캐릭터의 센서 구역 들어감 수.
            uint32_t sensors = 0;
            /// 캐릭터 발의 가장 높은 y·움직인 상자의 가장 먼 이동(m).
            float maxY = 0.0f, crateMoved = 0.0f;
        };

        RoomGame() = default;
        ~RoomGame();
        RoomGame(const RoomGame&) = delete;
        RoomGame& operator=(const RoomGame&) = delete;

        /// 견본 팩을 붙입니다(프로그램에 한 번 — 두 번째부터 true).
        static bool attachPack();
        /// 장이 쓰는 로더(StageRecord·R3Material)를 넣습니다. lit 은 만든 Lit 파이프라인(게임보다 오래 살아야 함 — 시험도 머티리얼을 만듦).
        static void addLoaders(AssetManager& assets, const LitPipeline* lit);

        /// 장을 놓습니다. scene·draw 가 있으면 RenderItem 을 그 씬에 놓고 디버그 그리기를 겁니다(둘 다 이 게임보다 오래 살아야 함).
        /// 실패면 알리고 false.
        bool create(AssetManager& assets, Scene3D<>* scene, DebugDraw3D* draw);
        /// dt(ns)만큼 진행합니다(고정 주기로 쌓아 step).
        void frame(const RoomInput& input, uint64_t dtNs);
        /// 움직이는 것(캐릭터·발판·상자)의 자리·회전·속도, 땅 상태와 스텝 수의 해시.
        uint64_t poseHash() const;
        /// 장의 카메라를 view 에 겁니다(StageCamera::applyTo — 카메라 Transform 은 frame 이 캐릭터 뒤로 옮김).
        bool applyCamera(View3D& view) const;
        /// 디버그 그리기를 켜고 끕니다(create 에 draw 가 있었을 때만).
        void setDebugDraw(bool on);
        bool debugDraw() const noexcept { return drawOn; }
        vec3 playerPosition() const;
        const Stats& stats() const noexcept { return stats_; }
        /// 카메라 방향(0~7, 45° 단위 — 0 은 +Z 를 봄).
        uint32_t heading() const noexcept { return heading_; }

    private:
        /// 스텝 하나 앞의 조작.
        void control(const RoomInput& input, bool firstStep);
        void placeCamera();
        Transform3D<>* cameraTransform() const;

        // 소멸 순서: 장(엔티티) → 맥락·월드(디버그 그리기를 뗌)
        UniquePtr<StageSceneContext> context;
        PhysicsWorld3D world;
        StageRegistry registry;
        Stage stage;
        DebugDraw3D* draw = nullptr;
        bool drawOn = false;
        uint64_t carry = 0;   // 스텝으로 쓰지 않은 dt(ns)
        uint32_t heading_ = 0;
        Array<Entity> crates;   // 해시에 넣는 몸(장 차례)
        Array<vec3> crateStart;
        Entity player{ nullptr }, lift{ nullptr }, ledge{ nullptr }, zone{ nullptr };
        Stats stats_;
    };
}

#endif // R3_GAME_H_
