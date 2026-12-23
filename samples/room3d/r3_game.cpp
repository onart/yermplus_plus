#include "r3_game.h"
#include "room3d_yrpack.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_stage_record.h"
#include "../../src/physics/yr_physics_world3d_jolt.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/core/yr_string.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {
    /// 견본 글 머티리얼: 수 아홉(바탕색 r g b a, 금속도, 거칠기, 방출 r g b).
    struct R3MaterialValues {
        float v[9] = {};
    };

    template<> struct AssetLoader<r3::R3Material> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Context = const LitPipeline*;
        using Staged = R3MaterialValues;
        static bool checkContext(const Context& context) { return context && context->isCreated(); }
        static bool dependencies(const Context&, const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        /// detail: 1 수가 모자람.
        static bool decode(const Context&, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const String text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const char* p = text.cStr();
            for (int i = 0; i < 9; ++i) {
                char* end = nullptr;
                out->v[i] = std::strtof(p, &end);
                if (end == p) { *detail = 1; return false; }
                p = end;
            }
            return true;
        }
        /// detail: 2 만들기·setter 실패.
        template<bool MT> static bool create(const Context& context, Staged&& s, const detail::AssetDepsOf<MT>&, r3::R3Material* out, uint32_t* detail) {
            const bool ok = out->create(*context, LitMode::SOLID) && out->setBaseColor(vec4(s.v[0], s.v[1], s.v[2], s.v[3])) && out->setMetallic(s.v[4]) &&
                            out->setRoughness(s.v[5]) && out->setEmissive(vec3(s.v[6], s.v[7], s.v[8]));
            *detail = ok ? 0 : 2;
            return ok;
        }
    };
}

namespace yr::r3 {
    namespace {
        constexpr float WALK_SPEED = 3.0f;       // m/s
        constexpr float JUMP_SPEED = 5.5f;       // m/s(위로) — 중력 9.81 에서 약 1.5 m
        // 오르내리는 발판(스텝 수로 높이 — 400 스텝 한 바퀴): 아래 100 쉼 → 150 스텝 오름(1/60 m 씩 — 2.5 m) → 위 50 쉼 → 100 스텝 내림
        constexpr uint64_t LIFT_CYCLE = 400;
        constexpr uint64_t LIFT_BASE = 9;   // 발판 가운데 바닥 높이(1/60 m 단위, 0.15 m). 높이는 정수 / 60 — 반올림 한 번이라 FMA 로 합치는 arm64 에서도 비트가 같음
        constexpr uint32_t PLAYER_CATEGORY = 2;  // 캐릭터(장의 category) — 발밑 질의에서 뺌
        constexpr float CAMERA_BACK = 6.0f, CAMERA_UP = 3.0f;
        constexpr float CAMERA_LIMIT = 14.4f;    // 카메라 x·z 는 벽(±15) 안쪽 — 벽을 등지면(시작 자리 포함) 벽 밖에서 벽만 보임
        constexpr float CAMERA_PITCH = 0.32175055f;   // atan(2 / 6): 발 위 1 m 를 봄

        /// 여덟 방향(45° 단위, 0 = +Z)의 앞 벡터 x·z. 오른쪽은 (z, −x)(왼손 Y-up).
        constexpr float S = 0.70710678f;
        const float HEADING_X[8] = { 0.0f, S, 1.0f, S, 0.0f, -S, -1.0f, -S };
        const float HEADING_Z[8] = { 1.0f, S, 0.0f, -S, -1.0f, -S, 0.0f, S };

        const char* const CRATE_KEYS[] = { "crate1", "crate2", "crate3", "crate4", "crate5" };

        uint64_t fnv(uint64_t h, const void* data, size_t n) {
            const uint8_t* p = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < n; ++i) { h = (h ^ p[i]) * 0x100000001B3ull; }
            return h;
        }

        Transform3D<>* transformOf(const Entity& e) {
            const auto t = e.getComponent<StageTransform>();
            return t ? t->transform : nullptr;
        }

        JPH::BodyID bodyOf(const Entity& e) {
            const auto b = e.getComponent<RigidBody3D>();
            return b ? bodyIdOf(*b) : JPH::BodyID();
        }
    }

    RoomInput readInput(const Window& w) {
        RoomInput in;
        in.moveY = (w.isKeyDown(Key::W) || w.isKeyDown(Key::UP) ? 1.0f : 0.0f) - (w.isKeyDown(Key::S) || w.isKeyDown(Key::DOWN) ? 1.0f : 0.0f);
        in.moveX = (w.isKeyDown(Key::D) || w.isKeyDown(Key::RIGHT) ? 1.0f : 0.0f) - (w.isKeyDown(Key::A) || w.isKeyDown(Key::LEFT) ? 1.0f : 0.0f);
        in.down = w.isKeyDown(Key::C);
        in.jump = w.isKeyDownNow(Key::SPACE);
        in.turn = (w.isKeyDownNow(Key::E) ? 1 : 0) - (w.isKeyDownNow(Key::Q) ? 1 : 0);
        int width = 0, height = 0;
        w.getSize(&width, &height);
        if (width > 0 && height > 0) {
            for (const Touch& t : w.touches()) {
                if (!t.isPressed()) { continue; }
                const float fx = t.pos.x / float(width), fy = t.pos.y / float(height);
                if (fx < 0.5f) {
                    // 왼쪽 절반 가운데에서 본 방향(화면 위 = 앞), 가운데 근처 10% 는 멈춤
                    const float dx = (fx - 0.25f) * 4.0f, dy = (0.5f - fy) * 2.0f;
                    const float len = std::sqrt(dx * dx + dy * dy);
                    if (len > 0.1f) {
                        in.moveX = dx / len;
                        in.moveY = dy / len;
                    }
                }
                else if (t.isPressedNow()) {
                    in.jump = true;
                    in.down = in.down || fy >= 0.5f;
                }
            }
        }
        if (in.moveX != 0.0f && in.moveY != 0.0f && w.touches().empty()) {   // 키 대각선은 길이 1 로
            in.moveX *= S;
            in.moveY *= S;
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
        at(0.3);  key(Key::W, true);                       // 앞(+Z)으로 — 한 방향 발판 밑
        at(1.0);  b.tap(Key::SPACE);                       // 밑에서 뛰어 올라섬
        at(1.9);  key(Key::W, false);
        at(2.4);  key(Key::C, true); b.tap(Key::SPACE);    // 내려가기
        at(2.6);  key(Key::C, false);
        at(3.0);  key(Key::W, true);                       // 상자 더미를 밀며 앞으로
        at(5.0);  key(Key::W, false);
        at(5.1);  b.tap(Key::E);                           // 오른쪽(+X)으로 돌아(45° 둘) 경사로 → 위 단(센서 구역) → 계단 내려감
        at(5.2);  b.tap(Key::E);
        at(5.4);  key(Key::W, true);
        at(10.2); key(Key::W, false);
        at(10.4); b.tap(Key::Q);                           // 다시 앞(+Z) — 아래에서 쉬는 오르내리는 발판에 타 오름
        at(10.5); b.tap(Key::Q);
        at(10.7); key(Key::W, true);
        at(13.6); key(Key::W, false);
        at(18.0);
        b.build(out);
    }

    RoomGame::~RoomGame() {
        if (drawOn) { world.setDebugDraw(nullptr, 0); }
        stage.unload();
    }

    bool RoomGame::attachPack() {
        static bool attached = false;   // 팩은 떼지 않음(프로그램 끝까지)
        if (attached) { return true; }
        attached = attachAssetPack(room3d_yrpack, room3d_yrpack_size);
        if (!attached) { LOGWARN("[room3d] attachAssetPack; reason:", uint32_t(lastAssetReason())); }
        return attached;
    }

    void RoomGame::addLoaders(AssetManager& assets, const LitPipeline* lit) {
        assets.addLoader<StageRecord>();
        assets.addLoader<R3Material>(lit);
    }

    bool RoomGame::create(AssetManager& assets, Scene3D<>* scene, DebugDraw3D* draw_) {
        draw = draw_;
        context = makeUnique<StageSceneContext>(scene);
        world.setRunning(false);
        if (!context->registerParts<R3Material>(registry) || !world.registerParts(registry)) {
            LOGWARN("[room3d] registerParts");
            return false;
        }
        if (!stage.loadSync(assets, "r3/room.yrstage", registry) || stage.failures() != 0) {
            LOGWARN("[room3d] stage; state:", uint32_t(stage.state()), "reason:", uint32_t(stage.lastReason()), "result:", uint32_t(stage.loadResult()),
                    "failures:", stage.failures());
            return false;
        }
        world.flush();
        for (const char* key : CRATE_KEYS) {
            const Entity e = stage.find(StageKey(key));
            if (bodyOf(e).IsInvalid()) {
                LOGWARN("[room3d] no body; key:", key);
                return false;
            }
            crates.pushBack(e);
            crateStart.pushBack(transformOf(e)->getGlobalPosition());
        }
        player = stage.find(StageKey("player"));
        lift = stage.find(StageKey("lift"));
        ledge = stage.find(StageKey("ledge"));
        zone = stage.find(StageKey("zone"));
        const auto hero = player.getComponent<CharacterController3D>();
        if (!hero || !hero->handle() || bodyOf(lift).IsInvalid() || !transformOf(lift) || !ledge.getComponent<BoxCollider3D>() || !zone.getComponent<BoxCollider3D>() ||
            !cameraTransform()) {
            LOGWARN("[room3d] missing player, lift, ledge, zone or camera");
            return false;
        }
        stats_.maxY = playerPosition().y;
        placeCamera();
        if (draw) { setDebugDraw(true); }
        return true;
    }

    void RoomGame::setDebugDraw(bool on) {
        if (!draw) { return; }
        drawOn = on;
        world.setDebugDraw(on ? draw : nullptr, on ? PhysicsWorld3D::DRAW_SHAPES | PhysicsWorld3D::DRAW_WIREFRAME | PhysicsWorld3D::DRAW_CONTACTS : 0);
    }

    void RoomGame::control(const RoomInput& in, bool firstStep) {
        const auto hero = player.getComponent<CharacterController3D>();
        if (firstStep && in.turn != 0) { heading_ = (heading_ + uint32_t(in.turn + 8)) % 8; }
        // 걷기: 카메라 방향 기준(앞 = heading, 오른쪽 = (z, −x))
        const float fx = HEADING_X[heading_], fz = HEADING_Z[heading_];
        hero->setWalk(vec3((in.moveY * fx + in.moveX * fz) * WALK_SPEED, 0.0f, (in.moveY * fz - in.moveX * fx) * WALK_SPEED));
        if (firstStep && in.jump && hero->onGround()) {
            if (in.down) {
                // 발밑이 한 방향 발판이면 내려감(캐릭터 모양은 질의에서 뺌)
                PhysicsQueryFilter3D filter;
                filter.mask = ~PLAYER_CATEGORY;
                const vec3 at = playerPosition();
                PhysicsHit3D hit;
                if (world.rayCast(at + vec3(0.0f, 0.3f, 0.0f), at - vec3(0.0f, 0.3f, 0.0f), &hit, filter) && hit.node == ledge &&
                    world.passThrough(player, ledge)) {
                    ++stats_.drops;
                }
            }
            else {
                hero->jump(JUMP_SPEED);
                ++stats_.jumps;
            }
        }
        // 오르내리는 발판: 스텝 수로 높이 — 키네마틱 몸은 Transform 을 따라감
        const uint64_t phase = stats_.steps % LIFT_CYCLE;
        const uint64_t up = phase < 100 ? 0 : phase < 250 ? phase - 100 : phase < 300 ? 150 : 150 - (phase - 300) * 3 / 2;
        Transform3D<>* t = transformOf(lift);
        const vec3 p = t->getLocalPosition();
        t->setLocalPosition(vec3(p.x, float(LIFT_BASE + up) / 60.0f, p.z));
    }

    void RoomGame::frame(const RoomInput& in, uint64_t dtNs) {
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
            for (const PhysicsEvent3D& e : world.stepEvents()) {
                if (e.kind == PhysicsEvent3DKind::SENSOR_BEGIN && e.nodeA == zone && e.nodeB == player) { ++stats_.sensors; }
            }
            const vec3 p = playerPosition();
            if (p.y > stats_.maxY) { stats_.maxY = p.y; }
            for (size_t i = 0; i < crates.size(); ++i) {
                const vec3 d = transformOf(crates[i])->getGlobalPosition() - crateStart[i];
                const float moved = std::sqrt(d.x * d.x + d.z * d.z);
                if (moved > stats_.crateMoved) { stats_.crateMoved = moved; }
            }
        }
        placeCamera();
    }

    void RoomGame::placeCamera() {
        Transform3D<>* t = cameraTransform();
        const vec3 p = playerPosition();
        const float fx = HEADING_X[heading_], fz = HEADING_Z[heading_];
        const float x = p.x - fx * CAMERA_BACK, z = p.z - fz * CAMERA_BACK;
        t->setLocalPosition(vec3(x < -CAMERA_LIMIT ? -CAMERA_LIMIT : x > CAMERA_LIMIT ? CAMERA_LIMIT : x, p.y + CAMERA_UP,
                                 z < -CAMERA_LIMIT ? -CAMERA_LIMIT : z > CAMERA_LIMIT ? CAMERA_LIMIT : z));
        t->setLocalRotation(quat::rotation(vec3(0, 1, 0), float(heading_) * 0.78539816f) * quat::rotation(vec3(1, 0, 0), CAMERA_PITCH));
    }

    uint64_t RoomGame::poseHash() const {
        uint64_t h = 0xCBF29CE484222325ull;
        h = fnv(h, &stats_.steps, sizeof stats_.steps);
        h = fnv(h, &heading_, sizeof heading_);
        const auto hero = player.getComponent<CharacterController3D>();
        const JPH::CharacterVirtual* c = characterOf(*hero);
        const JPH::RVec3 cp = c->GetPosition();
        const JPH::Vec3 cv = c->GetLinearVelocity();
        const float cf[6] = { float(cp.GetX()), float(cp.GetY()), float(cp.GetZ()), cv.GetX(), cv.GetY(), cv.GetZ() };
        const uint8_t ground = uint8_t(hero->groundState());
        h = fnv(h, cf, sizeof cf);
        h = fnv(h, &ground, sizeof ground);
        const JPH::BodyInterface& bi = systemOf(world)->GetBodyInterfaceNoLock();
        auto body = [&](const JPH::BodyID id) {
            const JPH::RVec3 p = bi.GetPosition(id);
            const JPH::Quat q = bi.GetRotation(id);
            const JPH::Vec3 v = bi.GetLinearVelocity(id), w = bi.GetAngularVelocity(id);
            const float f[13] = { float(p.GetX()), float(p.GetY()), float(p.GetZ()), q.GetX(), q.GetY(), q.GetZ(), q.GetW(),
                                  v.GetX(), v.GetY(), v.GetZ(), w.GetX(), w.GetY(), w.GetZ() };
            h = fnv(h, f, sizeof f);
        };
        body(bodyOf(lift));
        for (const Entity& e : crates) { body(bodyOf(e)); }
        return h;
    }

    Transform3D<>* RoomGame::cameraTransform() const {
        const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera>();
        return cam ? cam->transform : nullptr;
    }

    bool RoomGame::applyCamera(View3D& view) const {
        const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera>();
        return cam && cam->applyTo(view);
    }

    vec3 RoomGame::playerPosition() const {
        const Transform3D<>* t = transformOf(player);
        return t ? t->getGlobalPosition() : vec3(0, 0, 0);
    }
}
