#ifndef PF_GAME_H_
#define PF_GAME_H_

// 플랫포머 견본(spec-52 PH5)의 게임 몸통. 견본 앱(pf_app.cpp)과 GPU 시험 블록 physics2dreplay 가 같이 씁니다.
//   장   pf/level.yrstage(팩 platformer — attachPack): 타일맵 층 + TileMapCollider2D·종류 표 넷(땅·한 방향 발판·경사·컨베이어),
//        캐릭터(캡슐, 회전 고정), 오르내리는 발판(키네마틱, 한 방향), 상자 다섯(동적), Camera2D(캐릭터를 따라감).
//   조작 좌우 이동, 점프(땅에 닿아 있을 때 — 누른 프레임), 아래 + 점프는 한 방향 발판 내려가기(passThrough). 키보드 ←→·A D, 점프 Space·↑·W,
//        아래 ↓·S. 터치: 화면 왼쪽 1/4 = 왼쪽, 그다음 1/4 = 오른쪽, 오른쪽 절반 위 = 점프, 아래 = 내려가기.
//   스텝 맥락의 스텝 작업은 끄고(setRunning(false)) frame 이 dt 를 쌓아 고정 주기(stepPeriod)로 step 을 직접 부릅니다. 조작은 스텝마다
//        적용하고(점프·내려가기는 그 프레임의 첫 스텝에만), 오르내리는 발판의 방향은 스텝 수로 바꿉니다. 그래서 같은 입력 열과 같은 dt 열이면
//        자세가 비트로 같습니다(축 9-2) — 녹화·재생 맞대기(poseHash)가 그것을 봅니다.
//   그리기 create 에 씬·파이프라인을 주면 타일을 그리고 디버그 그리기(모양·접점)를 겁니다. 없으면(시험) 그리지 않습니다.

#include <cstdint>
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_stage.h"
#include "../../src/physics/yr_physics_world2d.h"
#include "../../src/scene/yr_stage_scene2d.h"

namespace yr {
    class Window;
    class InputRecording;
}

namespace yr::pf {

    /// 한 프레임의 조작.
    struct PlatformerInput {
        bool left = false, right = false, down = false;
        /// 이 프레임에 누름.
        bool jump = false;
    };

    /// 창의 이번 프레임 입력(마지막 pollEvents)을 조작으로.
    PlatformerInput readInput(const Window& window);

    /// 보기 각본(키 입력만): 오른쪽으로 달려 언덕을 넘고, 점프로 한 방향 발판에 올라 아래 + 점프로 내려오고, 다시 달려 상자를 밀고 점프.
    /// 녹화와 같은 InputRecording(프레임 dt 16.667ms)으로 지어 InputReplay 로 창에 넣습니다(견본 --script, 시험 블록 physics2dreplay).
    void buildDemoScript(InputRecording* out);

    class PlatformerGame {
    public:
        /// 진단 수치.
        struct Stats {
            uint64_t steps = 0;
            uint32_t jumps = 0;
            /// passThrough 가 받아들인 수.
            uint32_t drops = 0;
            /// 캐릭터 자리의 가장 작은 y(가장 높이 오름)와 가장 큰 x.
            float minY = 0.0f, maxX = 0.0f;
        };

        PlatformerGame() = default;
        ~PlatformerGame();
        PlatformerGame(const PlatformerGame&) = delete;
        PlatformerGame& operator=(const PlatformerGame&) = delete;

        /// 견본 팩을 붙입니다(프로그램에 한 번 — 두 번째부터 true).
        static bool attachPack();
        /// 장이 쓰는 로더(StageRecord·Material2DAsset·Texture·TileSet·TileMap)를 넣습니다.
        static void addLoaders(AssetManager& assets);

        /// 장을 놓습니다. scene·pipeline 이 있으면 타일을 그리고 디버그 그리기를 겁니다(둘 다 이 게임보다 오래 살아야 함). 실패면 알리고 false.
        bool create(AssetManager& assets, Scene2D<>* scene, const SpritePipeline* pipeline);
        /// dt(ns)만큼 진행합니다(고정 주기로 쌓아 step).
        void frame(const PlatformerInput& input, uint64_t dtNs);
        /// 움직이는 몸(캐릭터·발판·상자)의 자리·회전·속도와 스텝 수의 해시.
        uint64_t poseHash() const;
        /// Camera2D 의 리그(없으면 nullptr).
        CameraRig2D* camera() const;
        /// 디버그 그리기를 켜고 끕니다(create 에 씬이 있었을 때만).
        void setDebugDraw(bool on);
        bool debugDraw() const noexcept { return drawOn; }
        vec2 playerPosition() const;
        const Stats& stats() const noexcept { return stats_; }

    private:
        /// 스텝 하나 앞의 조작.
        void control(const PlatformerInput& input, bool firstStep);

        // 소멸 순서: 장(엔티티) → 월드(디버그 그리기 항목을 씬에서 뺌) → 맥락
        UniquePtr<StageScene2DContext> context;
        PhysicsWorld2D world;
        StageRegistry registry;
        Stage stage;
        Scene2D<>* scene = nullptr;
        const SpritePipeline* pipeline = nullptr;
        bool drawOn = false;
        uint64_t carry = 0;   // 스텝으로 쓰지 않은 dt(ns)
        Array<Entity> movers;   // 해시에 넣는 몸(장 차례)
        Entity player{ nullptr }, lift{ nullptr };
        Stats stats_;
    };
}

#endif // PF_GAME_H_
