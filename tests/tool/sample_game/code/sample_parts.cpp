// 견본 게임(spec-17 T2 시험): 사용자 부품 셋. 정적 꼴은 툴 exe ouroboros_sample_<백엔드>(tool/ouroboros/ouroboros.cmake 의 yr_add_ouroboros)가
// 이 등록 함수를 링크하고, 동적 꼴(T5)은 code/CMakeLists.txt 의 yr_add_game_dll 이 게임 DLL 로 짓습니다. 툴 안에서는 편집 표식 때문에 Spin·Bob 의 update 가 돌지 않습니다(놓인 장을 편집만 함).
//   Spin    노드의 Transform 을 축 둘레로 돌림(speed 슬라이더 0~10, axis 숫자 칸 셋).
//   Follow  다른 노드를 따라감(target 노드 참조, distance).
//   Bob     위아래로 흔들림(height·period, 켜기 체크, 꼴 드롭다운, 이름 글, 색).
//   Glow    굽는 스크립트 부품(game/parts/glow.yrs — 굽기 단위 game, spec-37 — 등록은 생성된 registerHardParts). Spin 이 strength 를 빠르기에 곱함.

#include "core/yr_stage.h"          // 엔진 헤더는 <엔진 리포>/src 기준(yr_add_game_dll·yr_add_ouroboros 가 경로를 붙임)
#include "scene/yr_stage_scene.h"
#include "core/yr_string.h"
#include "parts/glow.yrs.h"     // 굽는 스크립트 부품(굽기 단위 game 의 생성 헤더 — 단위 산출 폴더가 include 경로)

#include <cmath>

namespace sample {

    using namespace yr;

    struct Spin {
        float speed = 1.0f;
        vec3 axis{ 0, 1, 0 };
        float angle = 0;
        void update(size_t dt, const Entity& e) {
            const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
            if (!t || !t->transform) { return; }
            const auto glow = e.getComponent<Glow>();   // 스크립트 부품(등록과 같은 저장소 — 생성 헤더의 Manager 고르기)
            angle += speed * (glow ? glow->strength : 1.0f) * float(double(dt) * 1e-9);
            t->transform->setLocalRotation(quat::rotation(axis, angle));
        }
    };

    struct Follow {
        Entity target{ nullptr };
        float distance = 2.0f;
    };

    enum class BobShape : uint8_t { SINE, TRIANGLE, SQUARE };

    struct Bob {
        float height = 0.25f;
        float period = 2.0f;
        bool enabled = true;
        BobShape shape = BobShape::SINE;
        String label;
        vec4 tint{ 1, 1, 1, 1 };
        float time = 0;
        void update(size_t dt, const Entity& e) {
            if (!enabled || !(period > 0)) { return; }
            const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
            if (!t || !t->transform) { return; }
            time += float(double(dt) * 1e-9);
            vec3 p = t->transform->getLocalPosition();
            p.y = height * std::sin(time * 6.2831853f / period);
            t->transform->setLocalPosition(p);
        }
    };
}

namespace yr::game {
    void registerParts(StageRegistry& registry) {
        using namespace sample;
        registry.registerPart<Spin, 0>("Spin", {
            StageRegistry::field<&Spin::speed, UiSlider>("speed", { 0, 10, 0.1f }),
            StageRegistry::field<&Spin::axis>("axis"),
        });
        registry.registerPart<Follow, NEVER>("Follow", {
            StageRegistry::field<&Follow::target>("target"),
            StageRegistry::field<&Follow::distance, UiInput>("distance", {}),
        });
        registry.registerPart<Bob, 0>("Bob", {
            StageRegistry::field<&Bob::height>("height"),
            StageRegistry::field<&Bob::period, UiSlider>("period", { 0.5f, 8, 0.5f }),
            StageRegistry::field<&Bob::enabled, UiCheck>("enabled", {}),
            StageRegistry::enumField<&Bob::shape, UiDropdown>("shape", { { "SINE", 0 }, { "TRIANGLE", 1 }, { "SQUARE", 2 } }, {}),
            StageRegistry::field<&Bob::label, UiText>("label", {}),
            StageRegistry::field<&Bob::tint, UiColor>("tint", {}),
        });
    }
}
