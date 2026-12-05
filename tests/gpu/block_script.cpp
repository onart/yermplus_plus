// script 블록(spec-37 JIe): 굽는 스크립트 부품이 모든 대상(PC 네 백엔드·웹·android)에서 구워져 도는지. 시험 앱이 tests/gpu/scripts 의
// 굽기 단위 gputest 를 구워 넣고(src/CMakeLists.txt, cmake/YrScripting.cmake — 스텁은 대상 플랫폼 정의로), 블록은 생성 등록
// yr::game::registerHardParts 로 장 등록표에 스크립트 부품 Turn 을 더해 장 파일 tests/gpu/stages/script.yrstage(팩 yr_gputest_stages)를 놓습니다.
// 장면: 바닥 + 상자 둘(왼쪽 "turner" 에 Turn — 장 값 step 0.2·turns 3, 오른쪽 "still" 은 그대로) + 방향광 + 카메라, forward Lit TONEMAPPED.
// Turn 은 dt 대신 update 횟수를 세어 turns 번까지만 돌므로 찍는 프레임의 그림은 프레임 시간과 무관(백엔드끼리 그림 비교는 testrec).
// 검사: 장이 READY·칸 오류 0, Turn 의 칸이 장 값대로 읽혔고 ticks == turns, turner 의 지역 회전이 C++ 로 셈한 quat::rotation(axis, step * turns)
// 와 같음, 그려진 픽셀이 넉넉히 있음.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "turn.yrs.h"   // 생성 헤더(굽기 단위 gputest 의 산출 폴더가 include 경로)
#include "../../src/core/yr_unique_ptr.h"
#include <cstdio>

namespace yr::game {
    /// 생성 등록(yrs/<대상>/hard_parts.cpp).
    void registerHardParts(StageRegistry& registry);
}

namespace yr {
    namespace {
        class ScriptBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 0.02f; po.color[0].clear[1] = 0.02f; po.color[0].clear[2] = 0.03f; po.color[0].clear[3] = 1.0f;
                po.depth.format = TextureFormat::D32_FLOAT;
                return po;
            }

            ~ScriptBlock() override {
                if (target) { view.removeTarget(target); }
                stage.unload();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!lit.create(LitOutput::TONEMAPPED)) { YR_LOG("[script] LitPipeline::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[script] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                materialContext.lit = &lit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[script] stage loaders\n");
                    return false;
                }
                game::registerHardParts(registry);
                view.addScene(&scene);
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                view.setExposure(0.8f);
                if (!stage.loadSync(*assets, "stages/script.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[script] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (!cam || !cam->applyTo(view)) { YR_LOG("[script] camera\n"); return false; }
                if (!view.addTarget(target, 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[script] addTarget\n"); return false; }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.format != TextureFormat::RGBA8_UNORM) { YR_LOG("[script] frame %u: format %u\n", frame, unsigned(r.format)); return false; }
                const Entity turner = stage.find(StageKey("turner"));
                const auto turn = turner.getComponent<gputest::Turn>();
                const auto t = turner.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                if (!turn || !t || !t->transform) { YR_LOG("[script] frame %u: turner parts missing\n", frame); return false; }
                // 장 값(부품 기본값과 다름)이 칸으로 읽혔는지
                const bool fields = turn->step == 0.2f && turn->turns == 3 && turn->axis.x == 0 && turn->axis.y == 1 && turn->axis.z == 0;
                const quat expected = quat::rotation(vec3(0, 1, 0), 0.2f * float(3));
                const quat got = t->transform->getLocalRotation();
                const bool rotated = got.x == expected.x && got.y == expected.y && got.z == expected.z && got.w == expected.w;
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t drawn = 0;
                for (uint32_t i = 0; i < r.width * r.height; ++i) { drawn += (p[i * 4] | p[i * 4 + 1] | p[i * 4 + 2]) > 16 ? 1u : 0u; }
                const uint32_t total = r.width * r.height;
                YR_LOG("[script] frame %u: fields %d ticks %d/%d rotation %g %g %g %g (expected %g %g %g %g) drawn %u of %u\n", frame, int(fields),
                       turn->ticks, turn->turns, got.x, got.y, got.z, got.w, expected.x, expected.y, expected.z, expected.w, drawn, total);
                return fields && turn->ticks == turn->turns && rotated && drawn > total / 4;
            }

        private:
            PassGraph* target = nullptr;
            LitPipeline lit;
            Scene3D<> scene;
            View3D view;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
        };
    }

    GpuTestBlock* createScriptBlock() { return new ScriptBlock(); }
}
