#include "pf_game.h"
#include "platformer_yrpack.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_stage_record.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/physics/yr_physics_world2d_box2d.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_input_record.h"

#include <cstring>

namespace yr::pf {
    namespace {
        constexpr float RUN_SPEED = 140.0f;      // px/s
        constexpr float JUMP_SPEED = 420.0f;     // px/s(위로) — 중력 1100 에서 약 80px(다섯 칸)
        constexpr float LIFT_SPEED = 50.0f;      // 오르내리는 발판 px/s
        constexpr uint64_t LIFT_HALF = 100;      // 이 스텝마다 방향을 바꿈
        constexpr uint32_t PLAYER_CATEGORY = 2;  // 캐릭터 모양(장의 category) — 땅 질의에서 뺌
        constexpr float FOOT = 13.0f;            // 캡슐 가운데에서 발까지(반 길이 6 + 반지름 7)

        const char* const MOVER_KEYS[] = { "player", "lift", "crate1", "crate2", "crate3", "crate4", "crate5" };

        uint64_t fnv(uint64_t h, const void* data, size_t n) {
            const uint8_t* p = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < n; ++i) { h = (h ^ p[i]) * 0x100000001B3ull; }
            return h;
        }

        b2BodyId bodyOf(const Entity& e) {
            const auto b = e.getComponent<RigidBody2D>();
            return b ? bodyIdOf(*b) : b2_nullBodyId;
        }
    }

    PlatformerInput readInput(const Window& w) {
        PlatformerInput in;
        in.left = w.isKeyDown(Key::LEFT) || w.isKeyDown(Key::A);
        in.right = w.isKeyDown(Key::RIGHT) || w.isKeyDown(Key::D);
        in.down = w.isKeyDown(Key::DOWN) || w.isKeyDown(Key::S);
        in.jump = w.isKeyDownNow(Key::SPACE) || w.isKeyDownNow(Key::UP) || w.isKeyDownNow(Key::W);
        int width = 0, height = 0;
        w.getSize(&width, &height);
        if (width > 0 && height > 0) {
            for (const Touch& t : w.touches()) {
                if (!t.isPressed()) { continue; }
                const float fx = t.pos.x / float(width), fy = t.pos.y / float(height);
                if (fx < 0.25f) { in.left = true; }
                else if (fx < 0.5f) { in.right = true; }
                else if (t.isPressedNow()) {
                    in.jump = true;
                    in.down = in.down || fy >= 0.5f;
                }
            }
        }
        return in;
    }

    void buildDemoScript(InputRecording* out) {
        constexpr uint64_t FRAME = 16'666'667;
        InputScriptBuilder b;
        uint64_t now = 0;
        auto at = [&](double seconds) {   // 그 시각까지 프레임 단위로 기다림
            const uint64_t until = uint64_t(seconds * 60.0 + 0.5) * FRAME;
            while (now < until) { b.wait(FRAME); now += FRAME; }
        };
        auto key = [&](Key k, bool down) {
            InputEvent e;
            e.kind = down ? InputEvent::Kind::KEY_DOWN : InputEvent::Kind::KEY_UP;
            e.key = k;
            b.input(e);
        };
        at(0.3);  key(Key::RIGHT, true);                   // 언덕 넘어 오른쪽으로
        at(1.95); b.tap(Key::SPACE);                       // 내리막에서 한 방향 발판으로 점프
        at(2.75); key(Key::RIGHT, false);
        at(3.3);  key(Key::DOWN, true); b.tap(Key::SPACE); // 내려가기
        at(3.5);  key(Key::DOWN, false);
        at(3.9);  key(Key::RIGHT, true);                   // 상자 밀기
        at(5.3);  b.tap(Key::SPACE);
        at(6.0);  key(Key::RIGHT, false);
        at(6.6);
        b.build(out);
    }

    PlatformerGame::~PlatformerGame() {
        stage.unload();
    }

    bool PlatformerGame::attachPack() {
        static bool attached = false;   // 팩은 떼지 않음(프로그램 끝까지)
        if (attached) { return true; }
        attached = attachAssetPack(platformer_yrpack, platformer_yrpack_size);
        if (!attached) { LOGWARN("[platformer] attachAssetPack; reason:", uint32_t(lastAssetReason())); }
        return attached;
    }

    void PlatformerGame::addLoaders(AssetManager& assets) {
        assets.addLoader<StageRecord>();
        assets.addLoader<Material2DAsset>();
        assets.addLoader<Texture>();
        assets.addLoader<TileSet>();
        assets.addLoader<TileMap>();
    }

    bool PlatformerGame::create(AssetManager& assets, Scene2D<>* scene_, const SpritePipeline* pipeline_) {
        scene = scene_;
        pipeline = pipeline_;
        context = makeUnique<StageScene2DContext>(scene, pipeline);
        world.setRunning(false);
        world.setGravity(vec2(0.0f, 1100.0f));
        if (!context->registerParts(registry) || !world.registerParts(registry)) {
            LOGWARN("[platformer] registerParts");
            return false;
        }
        if (!stage.loadSync(assets, "pf/level.yrstage", registry) || stage.failures() != 0) {
            LOGWARN("[platformer] stage; state:", uint32_t(stage.state()), "reason:", uint32_t(stage.lastReason()), "result:", uint32_t(stage.loadResult()),
                    "failures:", stage.failures());
            return false;
        }
        world.flush();
        for (const char* key : MOVER_KEYS) {
            const Entity e = stage.find(StageKey(key));
            if (!b2Body_IsValid(bodyOf(e))) {
                LOGWARN("[platformer] no body; key:", key);
                return false;
            }
            movers.pushBack(e);
        }
        player = movers[0];
        lift = movers[1];
        const vec2 p = playerPosition();
        stats_.minY = p.y;
        stats_.maxX = p.x;
        if (scene && pipeline) { setDebugDraw(true); }
        return true;
    }

    void PlatformerGame::setDebugDraw(bool on) {
        if (!scene || !pipeline) { return; }
        drawOn = on && world.setDebugDraw(scene, pipeline, PhysicsWorld2D::DRAW_SHAPES | PhysicsWorld2D::DRAW_CONTACTS);
        if (!drawOn) { world.setDebugDraw(nullptr, nullptr, 0); }
    }

    void PlatformerGame::control(const PlatformerInput& in, bool firstStep) {
        const b2BodyId body = bodyOf(player);
        // 땅: 발밑 세 줄 레이(캐릭터 모양은 뺌)
        PhysicsQueryFilter2D filter;
        filter.mask = ~PLAYER_CATEGORY;
        const b2Vec2 at = b2Body_GetPosition(body);
        PhysicsHit2D ground, hit;
        bool grounded = false;
        const float feet[3] = { -5.0f, 0.0f, 5.0f };
        for (const float dx : feet) {
            if (world.rayCast(vec2(at.x + dx, at.y), vec2(at.x + dx, at.y + FOOT + 3.0f), &hit, filter) && hit.normal.y < -0.5f) {
                if (!grounded || hit.fraction < ground.fraction) { ground = hit; }
                grounded = true;
            }
        }
        b2Vec2 v = b2Body_GetLinearVelocity(body);
        // 좌우: 누르면 그 속도 — 땅에서는 땅 접선을 따라(경사를 오름) 서 있는 몸의 속도를 더하고, 공중에서는 x 만. 안 누르면 마찰에 맡김.
        const float dir = (in.right ? 1.0f : 0.0f) - (in.left ? 1.0f : 0.0f);
        if (dir != 0.0f && grounded) {
            b2Vec2 base{ 0.0f, 0.0f };
            const b2BodyId under = bodyOf(ground.body);
            if (b2Body_IsValid(under)) { base = b2Body_GetLinearVelocity(under); }
            const b2Vec2 tangent{ -ground.normal.y, ground.normal.x };   // 법선(위)을 오른쪽으로 돌린 것(y 아래)
            v = b2Vec2{ base.x + dir * RUN_SPEED * tangent.x, base.y + dir * RUN_SPEED * tangent.y };
        }
        else if (dir != 0.0f) {
            v.x = dir * RUN_SPEED;
        }
        if (firstStep && in.jump && grounded) {
            const bool oneWay = b2Shape_ArePreSolveEventsEnabled(shapeIdOf(ground));   // oneWay 모양만 사전 풀이를 켬
            if (in.down && oneWay) {
                if (world.passThrough(player, ground.node)) { ++stats_.drops; }
            }
            else if (!in.down) {
                v.y = -JUMP_SPEED;
                ++stats_.jumps;
            }
        }
        b2Body_SetLinearVelocity(body, v);
        // 오르내리는 발판: 스텝 수로 방향(위 먼저)
        const float lv = (stats_.steps / LIFT_HALF) % 2 == 0 ? -LIFT_SPEED : LIFT_SPEED;
        b2Body_SetLinearVelocity(bodyOf(lift), b2Vec2{ 0.0f, lv });
    }

    void PlatformerGame::frame(const PlatformerInput& in, uint64_t dtNs) {
        const uint64_t period = uint64_t(world.stepPeriod().nanoseconds());
        carry += dtNs;
        if (carry > period * 8) { carry = period * 8; }   // 멈췄다 돌아오면 따라잡기를 자름
        bool first = true;
        while (carry >= period) {
            carry -= period;
            control(in, first);
            first = false;
            world.step();
            ++stats_.steps;
            const vec2 p = playerPosition();
            if (p.y < stats_.minY) { stats_.minY = p.y; }
            if (p.x > stats_.maxX) { stats_.maxX = p.x; }
        }
    }

    uint64_t PlatformerGame::poseHash() const {
        uint64_t h = 0xCBF29CE484222325ull;
        h = fnv(h, &stats_.steps, sizeof stats_.steps);
        for (const Entity& e : movers) {
            const b2BodyId b = bodyOf(e);
            const b2Transform t = b2Body_GetTransform(b);
            const b2Vec2 v = b2Body_GetLinearVelocity(b);
            const float w = b2Body_GetAngularVelocity(b);
            h = fnv(h, &t, sizeof t);
            h = fnv(h, &v, sizeof v);
            h = fnv(h, &w, sizeof w);
        }
        return h;
    }

    CameraRig2D* PlatformerGame::camera() const {
        const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera2D>();
        return cam ? cam->rig : nullptr;
    }

    vec2 PlatformerGame::playerPosition() const {
        const b2Vec2 p = b2Body_GetPosition(bodyOf(player));
        return vec2(p.x, p.y);
    }
}
