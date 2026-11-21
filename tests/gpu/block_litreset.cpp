// litreset 블록(spec-27 LL ②a): LitPipeline::reset 으로 꼴을 바꿔 가며 다시 만들 때 패스 종류(전역 SCENE_PASS_MAX, 풀리지 않음)가 늘지 않는지.
// 블록 안 CPU 검사(그림 대조 없음 — suite noref):
//   ① HDR·SHADOW_MAP: 바탕 여섯 + 그림자 → ② reset: 만들기 전(isCreated 거짓, shadow() 빔, 바탕 번호 그대로)
//   → ③ HDR·SHADOW_MAP·SURFACE_PREPASS·AO: 그림자 번호 같음, 덧 종류 새로 하나 → ④ reset 뒤 TONEMAPPED: 그림자 같음, 덧 종류 빔
//   → ⑤ reset 뒤 다시 SURFACE_PREPASS: 덧 종류가 ③ 의 번호 → ⑥ 앞뒤로 등록한 표식 종류의 번호 차 = 바탕 6 + 그림자 1 + 덧 1 + 1.
//   그 뒤 reset·TONEMAPPED 로 머티리얼(reset 전에 만든 것)을 다시 create 해 화면 가운데 사각형(방출)을 그리고, 찍은 가운데 픽셀이 그 색인지 봄.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/core/yr_array.h"
#include <cstdint>

namespace yr {
    namespace {
        class LitResetBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[3] = 1.0f;
                po.depth.format = TextureFormat::D32_FLOAT;
                return po;
            }

            ~LitResetBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& t) override {
                const ScenePass before = ScenePass::create(ViewSortOrder::FRONT_TO_BACK);
                if (!before.isValid()) { YR_LOG("[litreset] marker kind\n"); return false; }
                // ①
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP)) { YR_LOG("[litreset] create 1\n"); return false; }
                uint32_t base[LitPipeline::PASS_COUNT];
                for (uint32_t i = 0; i < LitPipeline::PASS_COUNT; ++i) { base[i] = lit.passes()[i].index(); }
                const uint32_t gbuffer = lit.gbuffer().index(), shadow = lit.shadow().index();
                if (!lit.shadow().isValid() || lit.depthSurfacePrepass().isValid()) { YR_LOG("[litreset] kinds 1\n"); return false; }
                // 머티리얼(reset 전 파이프라인으로)
                if (!material.create(lit, LitMode::SOLID) || !material.setBaseColor(vec4(0.1f, 0.1f, 0.1f, 1)) || !material.setEmissive(vec3(1.0f, 0.5f, 0.0f))) {
                    YR_LOG("[litreset] material\n");
                    return false;
                }
                // ②
                lit.reset();
                if (lit.isCreated() || lit.shadow().isValid() || lit.passes()[0].index() != base[0] || lit.gbuffer().index() != gbuffer) {
                    YR_LOG("[litreset] after reset 1\n");
                    return false;
                }
                // ③
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_PREPASS,
                                LitScreenSpace::AMBIENT_OCCLUSION)) {
                    YR_LOG("[litreset] create 3 (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (lit.shadow().index() != shadow || !lit.depthSurfacePrepass().isValid() || !lit.getScreenSpace().has(LitScreenSpace::AMBIENT_OCCLUSION)) {
                    YR_LOG("[litreset] kinds 3\n");
                    return false;
                }
                for (uint32_t i = 0; i < LitPipeline::PASS_COUNT; ++i) {
                    if (lit.passes()[i].index() != base[i]) { YR_LOG("[litreset] base kind %u moved\n", i); return false; }
                }
                const uint32_t surface = lit.depthSurfacePrepass().index();
                // ④
                lit.reset();
                if (!lit.create(LitOutput::TONEMAPPED)) { YR_LOG("[litreset] create 4\n"); return false; }
                if (lit.shadow().index() != shadow || lit.depthSurfacePrepass().isValid() || lit.getOutput() != LitOutput::TONEMAPPED || lit.getScreenSpace().any()) {
                    YR_LOG("[litreset] kinds 4\n");
                    return false;
                }
                // ⑤
                lit.reset();
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_PREPASS) ||
                    lit.depthSurfacePrepass().index() != surface || lit.shadow().index() != shadow) {
                    YR_LOG("[litreset] kinds 5\n");
                    return false;
                }
                // ⑥ 새 종류가 늘지 않음: 표식 사이 = 바탕 6 + 그림자 1 + 덧 1
                const ScenePass after = ScenePass::create(ViewSortOrder::FRONT_TO_BACK);
                if (!after.isValid() || after.index() != before.index() + LitPipeline::PASS_COUNT + 3 + 1 + 1 + 1) {
                    YR_LOG("[litreset] kinds registered %u (want %u)\n", after.isValid() ? after.index() - before.index() - 1 : 0u, LitPipeline::PASS_COUNT + 3u + 2u);
                    return false;
                }
                // 그리기: reset·TONEMAPPED 로 다시 만들고 머티리얼을 그것으로 다시 create(값 그대로)
                lit.reset();
                if (!lit.create(LitOutput::TONEMAPPED) || !material.create(lit, LitMode::SOLID)) { YR_LOG("[litreset] recreate for draw\n"); return false; }
                mesh = makeQuad();
                if (!mesh) { YR_LOG("[litreset] mesh\n"); return false; }
                quadT.setLocalPosition(vec3(0, 0, 3));
                quad.setLocalAABB(AABB3D(vec4(-1, -1, -0.1f, 0), vec4(1, 1, 0.1f, 0)));
                quad.setMotion(SceneMotion::STATIC);
                quad.setMaterial(&material);
                SceneGeometry g;
                g.mesh = mesh;
                g.count = 6;
                quad.setGeometry(g);
                quad.source.attachTo(&quadT);
                scene.add(&quad);
                scene.setAmbient(vec3(0, 0, 0), vec3(0, 0, 0));
                view.addScene(&scene);
                view.camera.attachTo(&camT);
                view.setPerspective(1.0f, 0.1f, 100.0f);
                if (!view.addTarget(&t, 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[litreset] addTarget\n"); return false; }
                target = &t;
                YR_LOG("[litreset] kinds ok: base %u gbuffer %u shadow %u surface %u (markers %u..%u)\n", base[0], gbuffer, shadow, surface, before.index(), after.index());
                return true;
            }

            bool check(uint32_t, const ReadbackResult& color) override {
                // 방출 (1, 0.5, 0) 을 톤 매핑(ACES)·sRGB 로 낸 색: R 이 G 보다 크고 B 는 거의 0, 빈 바탕(검정)이 아님
                const uint8_t* p = static_cast<const uint8_t*>(color.data) + (size_t(color.height / 2) * color.width + color.width / 2) * 4;
                const bool ok = p[0] > 150 && p[1] > 60 && p[1] < p[0] && p[2] < 30;
                YR_LOG("[litreset] center %u %u %u %s\n", unsigned(p[0]), unsigned(p[1]), unsigned(p[2]), ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            LitPipeline lit;
            LitMaterial material;
            Scene3D<> scene;
            View3D view;
            Transform3D<> camT, quadT;
            RenderItem3D<> quad;
            Mesh mesh;
            PassGraph* target = nullptr;

            /// 카메라(원점, +Z) 쪽을 보는 사각형 하나(법선 −Z, 반 0.8) — 감김은 shadow 블록의 makeQuads 꼴.
            static Mesh makeQuad() {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const vec3 u(-0.8f, 0, 0), v(0, 0.8f, 0), n(0, 0, -1);
                const vec3 corner[4] = { vec3(0, 0, 0) - u - v, u - v, u + v, v - u };
                V vtx[4];
                for (int i = 0; i < 4; ++i) { vtx[i] = { corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }; }
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(V);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }
        };
    }

    GpuTestBlock* createLitResetBlock() { return new LitResetBlock; }
}
