// renderplan 블록(spec-70 RP1): 구성 파일(.yrplan)로 세운 화면이 코드로 엮은 것과 같은지, 거절·알림·이름 재사용을 봅니다.
//   장면  사각형 셋 — 불투명 하나, 반투명이면서 앱 종류 rp.glow 도 가진 것 하나, 아무도 안 그리는 종류 rp.typo 만 가진 것 하나.
//         화면 노드(PresentGraph, 이름 rp_screen)에 깊이 선행·불투명·반투명·rp.glow 차례로 그림. 찍는 패스는 지움 색뿐.
//   같음  A 코드로 엮음 · B 구성 파일 · D 풀고 다시 코드로 — 프레임 캡처(spec-65 FC)의 명령 목록(타깃의 지움 색·깊이, 파이프라인, 그리기 차례)이 같음.
//         C 종류 차례와 지움 색을 바꾼 구성은 달라야 함(견줌이 차이를 잡는가). 그리기 수는 넷(rp.typo 는 안 그려짐). 캡처를 끈 판은 이 견줌을 뺌.
//   거절  parse 의 이유와 자리(표), 애셋 로더의 세부 값, build 의 EMPTY·LIT_MISMATCH·UNKNOWN_PASS(이름)·SCREEN_BUSY — 선 구성은 그대로(B 가 그 뒤의 것)
//   이름  같은 이름 = 같은 종류, 다른 정렬·남의 이름 거절, 기술이 등록된 이름을 찾음(정렬이 다르면 KIND_SORT), 기술을 40 번(상한 32) 다시 읽어도 안 늘어남
//   알림  구성이 없으면 짝 없는 종류에 아무 말이 없음(경고 0) → 구성을 세우면 먼저 읽은 기술도, 뒤에 읽은 기술도 한 번씩. unused 는 빠짐
//   크기  창 크기를 여섯 번 바꿔도 화면 패스가 따라오고 알림(YR_DEBUG_ALERT)이 늘지 않음(창 크기를 못 바꾸는 플랫폼은 뺌)
#include "yr_gputest.h"
#include "yr_gputest_mesh_yrpack.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_data_pipeline.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_render_plan.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        // lit.vert 의 세트 2 와 맞는 기술 머리(datamesh 블록과 같은 꼴)
        const char* const HEAD =
            "vertex = POSITION:F32x3 NORMAL:F32x3 TEXCOORD0:F32x2 TANGENT:F32x4\n"
            "value = baseColorFactor vec4 1 1 1 1\nvalue = metallicFactor float 1\nvalue = roughnessFactor float 1\n"
            "value = emissiveFactor vec3 0 0 0\nvalue = normalTexture.scale float 1\nvalue = alphaMode string OPAQUE\nvalue = doubleSided bool 0\n"
            "texture = baseColorTexture srgb rgba\ntexture = normalTexture linear rgb\ntexture = metallicRoughnessTexture linear gb\n"
            "texture = emissiveTexture srgb rgb\ntexture = yr.joints linear r\n"
            "alpha = OPAQUE BLEND\ndoubleSided = yes\n"
            "block = baseColorFactor vec4\nblock = emissiveFactor vec3\nblock = - float\nblock = metallicFactor float\nblock = roughnessFactor float\n"
            "block = normalTexture.scale float\nblock = - float\n"
            "slot = baseColorTexture white\nslot = normalTexture normal\nslot = metallicRoughnessTexture white\nslot = emissiveTexture white\nslot = yr.joints black\n"
            "samplers = 2\n";

        const char* const PLAN =
            "{ \"plan\": 1, // 주석\n"
            "  \"lit\": { \"output\": \"TONEMAPPED\" },\n"
            "  \"targets\": { \"screen\": { \"clear\": [0.25, 0.5, 0.75, 1], \"depth\": \"AUTO\" } },\n"
            "  \"passes\": [ { \"name\": \"main\", \"draw\": [\"lit.depthPrepass\", \"lit.opaque\", \"lit.transparent\", \"rp.glow\"],\n"
            "                \"write\": { \"color\": [\"screen\"], \"depth\": \"screen\" } } ],\n"
            "  \"unused\": [\"lit.shadow\", \"rp.skip\"] }";
        const char* const PLAN_OTHER =
            "{ \"plan\": 1, \"targets\": { \"screen\": { \"clear\": [0, 0, 0, 1] } },\n"
            "  \"passes\": [ { \"name\": \"main\", \"draw\": [\"lit.depthPrepass\", \"lit.opaque\", \"rp.glow\", \"lit.transparent\"],\n"
            "                \"write\": { \"color\": [\"screen\"], \"depth\": \"screen\" } } ], \"unused\": [\"rp.skip\"] }";

        const GpuCaptureOptions LIST{ false };
        const char* const WARNING_TEXT = "no render plan draws this pass";

        class RenderPlanBlock final : public GpuTestBlock {
        public:
            ~RenderPlanBlock() override {
                plan.clear();
                if (handBuilt) { view.removeTarget(screen.get()); }
                if (sinkSet) { setLogSink(previousSink, previousUser); }
            }

            bool setup(PassGraph&) override {
                previousSink = setLogSink(&RenderPlanBlock::onLog, this, &previousUser);
                sinkSet = true;
                if (!lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP)) { return failed("lit"); }
                names();
                parsing();
                if (!makeScene()) { return false; }

                // 애셋(스레드 없이 주문 자리에서)
                static Array<uint8_t> pack;
                static bool attached = false;
                if (!attached) {
                    makePack(&pack);
                    if (!attachAssetPack(yr_gputest_mesh_yrpack, yr_gputest_mesh_yrpack_size) || !attachAssetPack(pack.data(), pack.size())) { return failed("packs"); }
                    attached = true;
                }
                assets.addLoader<ShaderAsset>();
                assets.addLoader<RenderPlanAsset>();
                if (!assets.addLoader<DataPipeline>(DataPipelineLoading{ nullptr, 0 })) { return failed("DataPipeline loader"); }
                uint32_t detail = 0;
                want(load<RenderPlanAsset>("rp/main.yrplan", &asset, &detail), "main.yrplan loads");
                AssetRef<RenderPlanAsset> bad;
                want(!load<RenderPlanAsset>("rp/bad.yrplan", &bad, &detail) && detail == uint32_t(RenderPlanAsset::Result::SCREEN_ONLY), "bad.yrplan fails with the reason");
                if (!asset) { return false; }

                // 구성이 없을 때: 짝 없는 종류를 가진 기술이 들어와도 조용함
                want(load<DataPipeline>("rp/typo", &typo, &detail), "technique typo loads");
                want(warnings == 0, "no warning while no plan is built");
                want(ScenePass::find("rp.typo").isValid(), "the technique registered its kind by name");
                AssetRef<DataPipeline> p;
                want(load<DataPipeline>("rp/reuse", &p, &detail) && p->findKind("rp.glow") == glow, "a technique finds the registered kind");
                p = {};
                want(!load<DataPipeline>("rp/sort", &p, &detail) && (detail & 0xff) == uint32_t(DataPipelineResult::KIND_SORT), "another sort order is refused");
                const ScenePass before = ScenePass::create(ViewSortOrder::NONE);
                for (uint32_t i = 0; i < 40; ++i) {
                    p = {};
                    if (!load<DataPipeline>("rp/reuse", &p, &detail)) { want(false, "reload"); break; }
                }
                p = {};
                const ScenePass after = ScenePass::create(ViewSortOrder::NONE);
                want(before.isValid() && after.isValid() && after.index() == before.index() + 1, "40 reloads register no kind");

                screen = makeUnique<PresentGraph>(Window::getMainWindow());
                screen->setDebugName("rp_screen");
                if (!ghostMaterial.setPass(ScenePass::find("rp.typo"), *glass.passOptions(lit.transparent()))) { return failed("ghost recipe"); }
                return byHand();
            }

            void update(uint32_t frame) override {
                // 틀의 찍는 패스는 10 프레임까지만 돎 — 그 뒤에 잡아야 네 캡처의 노드가 같음
                if (finished || frame <= FIRST) { return; }
                frame -= FIRST;
                switch (frame) {
                    case 5: capture(0); break;
                    case 7:
                        closed(0);
                        // 코드가 이미 그리는 화면
                        want(plan.build(*asset, &view, screen.get(), 0, &lit) == RenderPlan::Result::SCREEN_BUSY && !plan.isBuilt(), "a busy screen is refused");
                        view.removeTarget(screen.get());
                        handBuilt = false;
                        want(warnings == 0, "no warning before the first plan");
                        want(plan.build(*asset, &view, screen.get(), 0, &lit) == RenderPlan::Result::OK && plan.isBuilt(), "build");
                        planWarnings();
                        refusals();
                        break;
                    case 12: capture(1); break;
                    case 14: {
                        closed(1);
                        RenderPlanAsset other;
                        want(RenderPlanAsset::parse(PLAN_OTHER, std::strlen(PLAN_OTHER), &other) == RenderPlanAsset::Result::OK, "the other plan parses");
                        want(plan.build(other, &view, screen.get()) == RenderPlan::Result::OK, "rebuild in place");
                        break;
                    }
                    case 19: capture(2); break;
                    case 21:
                        closed(2);
                        plan.clear();
                        want(!plan.isBuilt() && !screen->getRecorder() && !screen->getPredecessor(0), "clear frees the screen");
                        want(byHand(), "by hand again");
                        break;
                    case 26: capture(3); break;
                    case 28: {
                        closed(3);
                        compare();
                        view.removeTarget(screen.get());
                        handBuilt = false;
                        RenderPlanAsset builtin;
                        want(RenderPlanAsset::builtin("lit.forward", &builtin) && !RenderPlanAsset::builtin("nope", &builtin), "builtin names");
                        want(plan.build(builtin, &view, screen.get(), 0, &lit) == RenderPlan::Result::OK, "builtin builds");
                        want(plan.build(*asset, &view, screen.get(), 0, &lit) == RenderPlan::Result::OK, "back to the file");
                        // 내장 구성의 unused 에는 rp.skip 이 없어 이때 한 번(나머지 셋은 되풀이 안 함)
                        want(warnings == 4 && lastWarning.find("rp.skip") != String::NPOS, "only the newly unmatched pass warns");
                        Window::getMainWindow().getSize(&firstW, &firstH);
                        alerts = debugAlertCount();
                        break;
                    }
                    default:
                        if (frame > 28) { sizes(frame - 29); }
                        break;
                }
            }

            bool busy() const override { return !finished; }

            bool passed() const override {
                YR_LOG("[renderplan] %s: %u checks, %u failed, %u sizes\n", backendName(), checks, wrong, resized);
                return finished && wrong == 0;
            }

        private:
            static constexpr uint32_t FIRST = 10;

            void want(bool ok, const char* what) {
                ++checks;
                if (!ok) { ++wrong; YR_LOG("[renderplan] WRONG: %s\n", what); }
            }

            static bool failed(const char* what) {
                YR_LOG("[renderplan] %s (result %u reason %u asset %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()), unsigned(lastAssetReason()));
                return false;
            }

            static void onLog(LogLevel level, const char* line, size_t length, void* user) {
                RenderPlanBlock* self = static_cast<RenderPlanBlock*>(user);
                if (level == LogLevel::WARNING && std::strstr(line, WARNING_TEXT)) {
                    ++self->warnings;
                    self->lastWarning = line;
                }
                if (self->previousSink) { self->previousSink(level, line, length, self->previousUser); }
            }

            template<class T> bool load(const char* path, AssetRef<T>* out, uint32_t* detail) {
                AssetReceipt<T> slot;
                assets.order<T>(path, &slot);
                assets.wait(slot.order());
                *detail = slot.detail();
                if (slot.status() != AssetReceipt<T>::Status::RECEIVED) { return false; }
                *out = slot.ref();
                return true;
            }

            void names() {
                want(lit.registerNames() && lit.registerNames(), "registerNames twice");
                want(ScenePass::find("lit.opaque") == lit.opaque() && ScenePass::find("lit.shadow") == lit.shadow() && std::strcmp(lit.transparent().name(), "lit.transparent") == 0,
                     "the Lit kinds have names");
                want(!ScenePass::find(nullptr).isValid() && !ScenePass::find("").isValid() && !ScenePass::find("rp.none").isValid(), "unknown names are empty");
                glow = ScenePass::create("rp.glow", ViewSortOrder::BACK_TO_FRONT);
                want(glow.isValid() && ScenePass::create("rp.glow", ViewSortOrder::BACK_TO_FRONT) == glow, "one name, one kind");
                want(!ScenePass::create("rp.glow", ViewSortOrder::NONE).isValid(), "one name, one sort order");
                want(!lit.opaque().registerName("rp.glow") && !glow.registerName("rp.glow2"), "names are not taken over or changed");
            }

            void parsing() {
                using R = RenderPlanAsset::Result;
#define RP_PASS(draw, write) "\"passes\": [{\"name\": \"m\", \"draw\": " draw ", \"write\": " write "}]"
#define RP_OK RP_PASS("[\"a\"]", "{\"color\": [\"screen\"]}")
                struct Case { const char* text; R result; const char* where; uint32_t line; };
                const Case cases[] = {
                    { "{ \"plan\": 1,\n \"passes\": [ }", R::JSON, "", 2 },
                    { "[]", R::BAD_VALUE, "", 0 },
                    { "{" RP_OK "}", R::MISSING, "plan", 0 },
                    { "{\"plan\": 2, \"new\": 1}", R::VERSION, "plan", 0 },
                    { "{\"plan\": 1, \"effects\": [], " RP_OK "}", R::UNKNOWN_FIELD, "effects", 0 },
                    { "{\"plan\": 1, \"lit\": {\"output\": \"LDR\"}, " RP_OK "}", R::BAD_VALUE, "lit.output", 0 },
                    { "{\"plan\": 1, \"targets\": {\"hdr\": {}}, " RP_OK "}", R::SCREEN_ONLY, "targets.hdr", 0 },
                    { "{\"plan\": 1, \"targets\": {\"screen\": {\"clear\": [0, 0, 0]}}, " RP_OK "}", R::BAD_VALUE, "targets.screen.clear", 0 },
                    { "{\"plan\": 1, \"targets\": {\"screen\": {\"depth\": \"D32\"}}, " RP_OK "}", R::BAD_VALUE, "targets.screen.depth", 0 },
                    { "{\"plan\": 1}", R::MISSING, "passes", 0 },
                    { "{\"plan\": 1, " RP_PASS("[]", "{\"color\": [\"screen\"]}") "}", R::BAD_VALUE, "passes[0].draw", 0 },
                    { "{\"plan\": 1, " RP_PASS("[\"a\", \"b\", \"a\"]", "{\"color\": [\"screen\"]}") "}", R::DUPLICATE, "passes[0].draw[2]", 0 },
                    { "{\"plan\": 1, " RP_PASS("[\"a\"]", "{}") "}", R::MISSING, "passes[0].write.color", 0 },
                    { "{\"plan\": 1, " RP_PASS("[\"a\"]", "{\"color\": [\"hdr\"]}") "}", R::SCREEN_ONLY, "passes[0].write.color", 0 },
                    { "{\"plan\": 1, \"targets\": {\"screen\": {\"depth\": \"NONE\"}}, " RP_PASS("[\"a\"]", "{\"color\": [\"screen\"], \"depth\": \"screen\"}") "}", R::BAD_VALUE,
                      "passes[0].write.depth", 0 },
                    { "{\"plan\": 1, \"passes\": [{\"name\": \"m\", \"draw\": [\"a\"], \"read\": [], \"write\": {\"color\": [\"screen\"]}}]}", R::UNKNOWN_FIELD, "passes[0].read", 0 },
                    { "{\"plan\": 1, \"passes\": [{}, {}]}", R::SCREEN_ONLY, "passes[1]", 0 },
                    { "{\"plan\": 1, " RP_OK ", \"unused\": [\"a\"]}", R::DUPLICATE, "unused[0]", 0 },
                };
#undef RP_OK
#undef RP_PASS
                for (const Case& c : cases) {
                    RenderPlanAsset a;
                    uint32_t line = 99;
                    String where;
                    const R r = RenderPlanAsset::parse(c.text, std::strlen(c.text), &a, &line, &where);
                    const bool ok = r == c.result && where == c.where && line == c.line && !a.isLoaded();
                    if (!ok) { YR_LOG("[renderplan] parse %s: %s at \"%s\" line %u\n", c.text, RenderPlanAsset::resultName(r), where.cStr(), line); }
                    want(ok, "parse refusal");
                }
                RenderPlanAsset a;
                want(RenderPlanAsset::parse(PLAN, std::strlen(PLAN), &a) == R::OK && a.isLoaded() && a.draws().size() == 4 && a.unused().size() == 2 && a.hasLit() &&
                         a.litOutput() == LitOutput::TONEMAPPED && a.hasDepth() && a.clearColor()[2] == 0.75f && a.passName() == "main", "the plan reads back");
            }

            /// 구성이 선 뒤의 알림: 먼저 읽은 기술(rp.typo) 한 번, 다시 세워도 그대로, 뒤에 읽은 기술(rp.late) 한 번, unused(rp.skip) 는 없음.
            void planWarnings() {
                want(warnings == 1 && lastWarning.find("rp.typo") != String::NPOS && lastWarning.find("tech_typo") != String::NPOS, "the earlier technique is named once");
                want(plan.build(*asset, &view, screen.get(), 0, &lit) == RenderPlan::Result::OK && warnings == 1, "building again does not repeat it");
                uint32_t detail = 0;
                want(load<DataPipeline>("rp/late", &late, &detail) && warnings == 2 && lastWarning.find("rp.late") != String::NPOS, "the later technique is named once");
                want(load<DataPipeline>("rp/skip", &skip, &detail) && warnings == 2, "unused names are quiet");
                plan.clear();
                want(load<DataPipeline>("rp/after", &afterClear, &detail) && warnings == 2, "quiet again after clear");
                want(plan.build(*asset, &view, screen.get(), 0, &lit) == RenderPlan::Result::OK && warnings == 3 && lastWarning.find("rp.after") != String::NPOS, "the next plan names it");
            }

            /// 선 구성은 그대로여야 합니다(뒤의 캡처 B 가 봄).
            void refusals() {
                using R = RenderPlan::Result;
                RenderPlanAsset a;
                PassRecorder* const recorder = screen->getRecorder();
                want(plan.build(a, &view, screen.get()) == R::EMPTY && plan.build(*asset, nullptr, screen.get(), 0, &lit) == R::EMPTY, "EMPTY");
                want(plan.build(*asset, &view, screen.get(), 0, nullptr) == R::LIT_MISMATCH, "LIT_MISMATCH without a Lit");
                const char* hdr = "{\"plan\": 1, \"lit\": {\"output\": \"HDR\"}, \"passes\": [{\"name\": \"m\", \"draw\": [\"lit.opaque\"], \"write\": {\"color\": [\"screen\"]}}]}";
                want(RenderPlanAsset::parse(hdr, std::strlen(hdr), &a) == RenderPlanAsset::Result::OK && plan.build(a, &view, screen.get(), 0, &lit) == R::LIT_MISMATCH, "LIT_MISMATCH");
                const char* wrongName = "{\"plan\": 1, \"passes\": [{\"name\": \"m\", \"draw\": [\"lit.opaque\", \"lit.opaqe\"], \"write\": {\"color\": [\"screen\"]}}]}";
                want(RenderPlanAsset::parse(wrongName, std::strlen(wrongName), &a) == RenderPlanAsset::Result::OK && plan.build(a, &view, screen.get(), 0, &lit) == R::UNKNOWN_PASS &&
                         plan.failedName() == "lit.opaqe", "UNKNOWN_PASS names the pass");
                RenderPlan second;
                want(second.build(*asset, &view, screen.get(), 0, &lit) == R::SCREEN_BUSY, "a second plan on the same screen is refused");
                want(plan.isBuilt() && recorder && screen->getRecorder() == recorder && warnings == 3, "refusals leave the plan alone");
            }

            bool byHand() {
                RenderPassCreationOptions so;
                so.color[0].clear[0] = 0.25f;
                so.color[0].clear[1] = 0.5f;
                so.color[0].clear[2] = 0.75f;
                so.color[0].clear[3] = 1.0f;
                so.depth.format = std::strcmp(backendName(), "opengles3") == 0 || std::strcmp(backendName(), "webgl") == 0 ? TextureFormat::D24_UNORM_S8_UINT : TextureFormat::D32_FLOAT;
                screen->setPassOptions(so);
                const ScenePass kinds[4] = { lit.depthPrepass(), lit.opaque(), lit.transparent(), glow };
                if (!view.addTarget(screen.get(), 0, kinds, 4)) { return failed("addTarget"); }
                handBuilt = true;
                return true;
            }

            bool makeScene() {
                struct V { float p[3], n[3], uv[2], t[4]; };
                const V vtx[4] = { { { 0.8f, -0.8f, 0 }, { 0, 0, -1 }, { 0, 0 }, { 0, 0, 0, 1 } }, { { -0.8f, -0.8f, 0 }, { 0, 0, -1 }, { 1, 0 }, { 0, 0, 0, 1 } },
                                   { { -0.8f, 0.8f, 0 }, { 0, 0, -1 }, { 1, 1 }, { 0, 0, 0, 1 } }, { { 0.8f, 0.8f, 0 }, { 0, 0, -1 }, { 0, 1 }, { 0, 0, 0, 1 } } };
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(V);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                mesh = Graphics::createMesh(mo);
                if (!mesh || !solid.create(lit, LitMode::SOLID) || !glass.create(lit, LitMode::BLENDED) || !glass.setBaseColor(vec4(0.2f, 0.9f, 0.3f, 0.5f))) { return failed("scene"); }
                const PipelineCreationOptions glowRecipe = *glass.passOptions(lit.transparent());
                if (!glass.setPass(glow, glowRecipe)) { return failed("glow recipe"); }
                Material* const materials[3] = { &solid, &glass, &ghostMaterial };
                for (uint32_t i = 0; i < 3; ++i) {
                    places[i].setLocalPosition(vec3(float(i) * 0.3f - 0.3f, 0, 4.0f - float(i) * 0.5f));
                    items[i].setLocalAABB(AABB3D(vec4(-1, -1, -0.1f, 0), vec4(1, 1, 0.1f, 0)));
                    items[i].setMotion(SceneMotion::STATIC);
                    items[i].setMaterial(materials[i]);
                    SceneGeometry g;
                    g.mesh = mesh;
                    g.count = 6;
                    items[i].setGeometry(g);
                    items[i].source.attachTo(&places[i]);
                    scene.add(&items[i]);
                }
                scene.setAmbient(vec3(0.5f, 0.5f, 0.5f), vec3(0.5f, 0.5f, 0.5f));
                view.addScene(&scene);
                view.camera.attachTo(&eye);
                view.setPerspective(1.0f, 0.1f, 100.0f);
                return true;
            }

            // ---- 캡처 ----
            void capture(uint32_t i) {
#if YR_GPU_CAPTURE
                const char* base = std::getenv("TEMP");
                if (!base) { base = std::getenv("TMPDIR"); }   // android: 앱의 캐시 폴더
                paths[i] = String(base ? base : "/tmp") + "/yr_renderplan_" + backendName() + "_" + String::number(uint32_t(uintptr_t(this) >> 4)) + "_" + String::number(i) + ".json";
                want(GpuCapture::captureFrame(paths[i], 1, LIST) == GfxReason::NONE, "capture");
#else
                (void)i;
#endif
            }

            void closed(uint32_t i) {
#if YR_GPU_CAPTURE
                GfxReason r = GfxReason::NONE;
                want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "capture closed");
                Array<char> text;
                if (std::FILE* f = std::fopen(paths[i].cStr(), "rb")) {
                    char buffer[4096];
                    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) { text.insert(text.end(), buffer, buffer + n); }
                    std::fclose(f);
                }
                std::remove(paths[i].cStr());
                shots[i] = Json::parse(text.data(), text.size());
                want(shots[i].isObject(), "capture parses");
                shots[i].erase("unstable");
                if (!shots[i].contains("nodes")) { return; }
                Json& nodes = shots[i]["nodes"];
                for (size_t k = 0; k < nodes.size(); ++k) { nodes.at(k).erase("unstable"); }
#else
                (void)i;
#endif
            }

            /// 화면 노드의 명령들. 없으면 nullptr.
            static const Json* screenCommands(const Json& shot) {
                const Json* nodes = shot.find("nodes");
                for (size_t k = 0; nodes && k < nodes->size(); ++k) {
                    const Json* name = nodes->at(k).find("name");
                    if (name && name->isString() && std::strcmp(name->asString(), "rp_screen") == 0) { return nodes->at(k).find("commands"); }
                }
                return nullptr;
            }

            void compare() {
#if YR_GPU_CAPTURE
                const Json* c[4];
                for (uint32_t i = 0; i < 4; ++i) {
                    c[i] = screenCommands(shots[i]);
                    uint32_t draws = 0;
                    for (size_t k = 0; c[i] && k < c[i]->size(); ++k) { draws += std::strncmp(c[i]->at(k).value("op", "?"), "draw", 4) == 0 ? 1u : 0u; }
                    YR_LOG("[renderplan] shot %u: %u commands, %u draws\n", i, c[i] ? uint32_t(c[i]->size()) : 0u, draws);
                    want(draws == 4, "four draws (the unmatched kind is not drawn)");
                    if (!c[i]) { return; }
                }
                want(shots[0] == shots[1], "the plan gives the same commands as the code");
                want(shots[0] == shots[3], "by hand after clear is the same");
                want(!(*c[0] == *c[2]), "another order and clear color is seen as different");
#else
                YR_LOG("[renderplan] no capture in this build: command lists not compared\n");
#endif
            }

            void sizes(uint32_t step) {
                static const int SIZES[6][2] = { { 320, 200 }, { 500, 300 }, { 201, 333 }, { 640, 360 }, { 400, 400 }, { 320, 200 } };
                Window& w = Window::getMainWindow();
                const uint32_t i = step / 5;
                if (step % 5 == 0 && i < 6) {
                    if (!w.setSize(SIZES[i][0], SIZES[i][1])) { finished = true; YR_LOG("[renderplan] this platform does not resize windows\n"); }
                    return;
                }
                if (step % 5 != 4) { return; }
                int width = 0, height = 0;
                w.getSize(&width, &height);
                const bool follows = width == SIZES[i][0] && height == SIZES[i][1] && screen->passWidth() == uint32_t(width) && screen->passHeight() == uint32_t(height);
                if (!follows) { YR_LOG("[renderplan] size %u: window %dx%d pass %ux%u\n", i, width, height, screen->passWidth(), screen->passHeight()); }
                want(follows && screen->surfaceStatus() == SurfaceStatus::READY, "the screen pass follows the window");
                ++resized;
                if (i < 5) { return; }
                want(debugAlertCount() == alerts && warnings == 4, "no alert or warning while resizing");
                w.setSize(firstW, firstH);
                finished = true;
            }

            /// 기술과 구성의 메모리 팩. 묶음 "rp", 항목은 종류, 경로 차례.
            static void makePack(Array<uint8_t>* pack) {
                struct Item { const char* path; AssetType type; String text; };
                auto technique = [](const char* name, const char* kind, const char* sort) {
                    return String("name = ") + name + "\n" + HEAD + "pass = " + kind + " vertex=scene/lit.vert colorWrite=0 sort=" + sort + "\n";
                };
                Item items[8] = {
                    { "rp/after", AssetType::PIPELINE_DESC, technique("tech_after", "rp.after", "back") },
                    { "rp/late", AssetType::PIPELINE_DESC, technique("tech_late", "rp.late", "back") },
                    { "rp/reuse", AssetType::PIPELINE_DESC, technique("tech_reuse", "rp.glow", "back") },
                    { "rp/skip", AssetType::PIPELINE_DESC, technique("tech_skip", "rp.skip", "back") },
                    { "rp/sort", AssetType::PIPELINE_DESC, technique("tech_sort", "rp.glow", "front") },
                    { "rp/typo", AssetType::PIPELINE_DESC, technique("tech_typo", "rp.typo", "back") },
                    { "rp/bad.yrplan", AssetType::RENDER_PLAN, String("{\"plan\": 1, \"targets\": {\"hdr\": {}}}") },
                    { "rp/main.yrplan", AssetType::RENDER_PLAN, String(PLAN) },
                };
                constexpr uint32_t COUNT = 8;
                String chars("rp", 3);   // 묶음 이름 "rp" + NUL
                uint32_t pathAt[COUNT];
                size_t raw = 0;
                for (uint32_t i = 0; i < COUNT; ++i) {
                    pathAt[i] = uint32_t(chars.size());
                    chars.append(items[i].path);
                    chars.pushBack('\0');
                    raw += items[i].text.size();
                }
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + COUNT * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                pack->assign(dataAt + raw, 0);
                const PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack->size(), 1, 1, COUNT, uint32_t(chars.size()) };
                const PackBundle bundle{ 0, 2, 0, 1 };
                const PackRegion region{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = 0;
                std::memcpy(pack->data() + at, &h, sizeof(h)); at += sizeof(h);
                std::memcpy(pack->data() + at, &bundle, sizeof(bundle)); at += sizeof(bundle);
                std::memcpy(pack->data() + at, &region, sizeof(region)); at += sizeof(region);
                uint64_t offset = 0;
                for (uint32_t i = 0; i < COUNT; ++i) {
                    const size_t n = items[i].text.size();
                    const PackEntry e{ items[i].type, pathAt[i], uint32_t(std::strlen(items[i].path)), 0, offset, n };
                    std::memcpy(pack->data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack->data() + dataAt + offset, items[i].text.data(), n);
                    offset += n;
                }
                std::memcpy(pack->data() + at, chars.data(), chars.size());
            }

            uint32_t checks = 0, wrong = 0, warnings = 0, alerts = 0, resized = 0;
            bool finished = false, sinkSet = false, handBuilt = false;
            int firstW = 0, firstH = 0;
            String lastWarning;
            LogSink previousSink = nullptr;
            void* previousUser = nullptr;
            String paths[4];
            Json shots[4];
            // 소멸 순서(아래에서 위): 구성 → 항목 → 보기 → 씬 → 머티리얼 → 파이프라인, 화면 노드는 끝
            UniquePtr<PresentGraph> screen;
            LitPipeline lit;
            ScenePass glow;
            Mesh mesh;
            LitMaterial solid, glass;
            Material ghostMaterial;
            Scene3D<> scene;
            View3D view;
            Transform3D<> eye, places[3];
            RenderItem3D<> items[3];
            AssetManager assets{ 0 };
            AssetRef<RenderPlanAsset> asset;
            AssetRef<DataPipeline> typo, late, skip, afterClear;
            RenderPlan plan;
        };
    }

    GpuTestBlock* createRenderPlanBlock() { return new RenderPlanBlock; }
}
