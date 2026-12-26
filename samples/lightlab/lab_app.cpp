#include "lab_app.h"
#include "lab_camera.h"
#include "lab_material.h"
#include "lightlab_yrpack.h"
#include "lab_show_vert_yrsh.h"
#include "lab_show_frag_yrsh.h"
#include "lab_show_pyramid_frag_yrsh.h"
#include "lab_show_pyramid_atlas_frag_yrsh.h"
#include "lab_show_mask_frag_yrsh.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_debug_param_enum.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/core/yr_model_asset.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_stage.h"
#include "../../src/core/yr_stage_record.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_string.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/math/yr_projection.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_settings.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_contact_shadow.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_ray_shadow_mask.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/scene/yr_temporal.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_debug_param.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// 웹 인자(④c): 명령줄이 없으므로 URL 쿼리 ?yr_args=... 하나를 공백으로 잘라 씁니다(gputest 와 같은 꼴 — tests/gpu/yr_gputest.cpp).
EM_JS_DEPS(yr_lightlab, "$stringToNewUTF8");
EM_JS(char*, yr_lightlab_query_args, (), {
    const v = new URLSearchParams(location.search).get('yr_args');
    return v === null ? 0 : stringToNewUTF8(v);
});
// 프레임 캡처 파일을 브라우저의 내려받기로(가상 파일은 페이지를 닫으면 사라짐)
EM_JS(void, yr_lightlab_download, (const char* name, const void* data, int size), {
    const url = URL.createObjectURL(new Blob([HEAPU8.slice(data, data + size)]));
    const a = document.createElement('a');
    a.href = url;
    a.download = UTF8ToString(name);
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
});
#endif

namespace yr::lab {

    // 길 스위치의 값(spec-27 축 5 — Debug Parameter 드롭다운에 이름 그대로 보임). 이름 표는 magic_enum 이 만듦(namespace 자리에 둠).
    enum class LabRender { FORWARD, DEFERRED };
    enum class LabOutput { HDR, TONEMAPPED };
    enum class LabShadow { OFF, SHADOW_MAP, RAY_QUERY, RAY_MASK };
    enum class LabMsaa { OFF, X2, X4, X8 };
    enum class LabCellRes { S512, S1024, S2048 };
    enum class LabView { FINAL, DEPTH, DEPTH_PYRAMID, NORMAL, AO, SSR, CONTACT, RAY_MASK, GBUFFER_BASE, GBUFFER_NORMAL, GBUFFER_MATERIAL, PROBE_IRRADIANCE };

    namespace {
        // GLES·WebGL(gles_common)의 제약(④c, 사용자 2026-11-22 — 엔진은 바꿔 주지 않으므로 실험장이 고름):
        // 화면 패스 깊이는 샘플링하지 않는 D24_UNORM_S8_UINT 만, MSAA 깊이 resolve 는 blit 이라 SAMPLE_ZERO 만(yr_gfx_gles_common.cpp).
        // 다른 백엔드는 D32_FLOAT·NEAREST(기본) 그대로입니다.
#if defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
        constexpr TextureFormat LAB_SCREEN_DEPTH = TextureFormat::D24_UNORM_S8_UINT;
        constexpr DepthResolve LAB_DEPTH_RESOLVE = DepthResolve::SAMPLE_ZERO;
#else
        constexpr TextureFormat LAB_SCREEN_DEPTH = TextureFormat::D32_FLOAT;
        constexpr DepthResolve LAB_DEPTH_RESOLVE = DepthResolve::NEAREST;
#endif
        struct Args {
            int width = 1280, height = 720;
            bool hidden = false;
            uint32_t frames = 0;   // 0 = 손으로 닫을 때까지
            uint32_t cycle = 0;    // --cycle N: 고를 수 있는 길 조합마다 N 프레임(0 = 안 함)
            String error;
        };
        Args gArgs;
        int gExit = 0;

        constexpr float DEG = 0.0174532925f;
        constexpr float Z_NEAR = 0.1f;
        constexpr uint32_t MAX_CASCADES = 4;   // 아틀라스 2×2 칸
        constexpr uint32_t RETIRE_TICKS = 4;   // 갈아 끼운 노드를 지우기 전까지 기다리는 tick(앞 프레임이 아직 쓸 수 있음)

        // Debug Parameter 경로(사용자 2026-11-21: config/<평평한 한글 이름>, 지금 길에서 안 쓰는 손잡이는 drop). 순서는 order.
        const char* const P_FOV = "config/시야각";
        const char* const P_SPEED = "config/날기 속도";
        const char* const P_RESET = "config/처음 자리로";
        const char* const P_CAPTURE = "config/프레임 캡처";
        const char* const P_RENDER = "config/렌더 길";
        const char* const P_OUTPUT = "config/출력";
        const char* const P_SHADOW = "config/그림자";
        const char* const P_MASK_RES = "config/마스크 해상도";
        const char* const P_CLUSTERS = "config/클러스터 빛";
        const char* const P_MSAA = "config/MSAA";
        const char* const P_TAA = "config/TAA";
        const char* const P_EXPOSURE = "config/노출";
        const char* const P_CURVE = "config/톤 곡선";
        const char* const P_CELL = "config/그림자 칸 해상도";
        const char* const P_CASCADES = "config/캐스케이드 수";
        const char* const P_SHADOW_FAR = "config/그림자 거리";
        const char* const P_NORMAL_OFFSET = "config/법선 밀기";
        const char* const P_TAA_BLEND = "config/TAA 섞기";
        const char* const P_TAA_SHARPEN = "config/TAA 선명";
        const char* const P_CLUSTER_TILE = "config/클러스터 타일";
        const char* const P_CLUSTER_SLICES = "config/클러스터 깊이 조각";
        const char* const P_AO = "config/AO";
        const char* const P_SSR = "config/SSR";
        const char* const P_CONTACT = "config/접촉 그림자";
        const char* const P_PROBES = "config/프로브 GI";
        const char* const P_AO_RADIUS = "config/AO 반경";
        const char* const P_AO_STEPS = "config/AO 걸음";
        const char* const P_AO_BLEND = "config/AO 시간 섞기";
        const char* const P_SSR_STEPS = "config/SSR 최대 걸음";
        const char* const P_SSR_THICKNESS = "config/SSR 두께";
        const char* const P_SSR_CUTOFF = "config/SSR 거칠기 한계";
        const char* const P_SSR_FADE = "config/SSR 거칠기 흐림";
        const char* const P_SSR_EDGE = "config/SSR 가장자리 흐림";
        const char* const P_SSR_BLEND = "config/SSR 시간 섞기";
        const char* const P_CONTACT_LENGTH = "config/접촉 길이";
        const char* const P_CONTACT_STEPS = "config/접촉 걸음";
        const char* const P_CONTACT_THICKNESS = "config/접촉 두께";
        const char* const P_CONTACT_OFFSET = "config/접촉 법선 밀기";
        const char* const P_PROBE_CELL = "config/프로브 간격";
        const char* const P_PROBE_FRACTION = "config/프로브 갱신 몫";
        const char* const P_PROBE_RAYS = "config/프로브 광선 수";
        const char* const P_PROBE_HYSTERESIS = "config/프로브 히스테리시스";
        const char* const P_VOLUME_FRACTION = "config/부피 갱신 몫";
        const char* const P_VIEW = "config/버퍼 보기";
        const char* const P_LEVEL = "config/피라미드 수준";
        const char* const P_LIGHT = "config/빛 번호";
        const char* const P_MOTION = "config/움직임";
        const char* const P_MOTION_SPEED = "config/움직임 속도";
        const char* const P_PAUSE = "config/시간 멈춤";
        constexpr float VIEW_DEPTH_RANGE = 30.0f;   // 깊이 보기: 이 거리에서 검정

        /// 다시 세움이 필요한 길 꼴(바뀌면 다음 프레임 맨 앞에서 파이프라인·노드를 다시 세움 — 축 5). 크기도 함께.
        struct PathConfig {
            LabRender render = LabRender::FORWARD;
            LabOutput output = LabOutput::HDR;
            LabShadow shadow = LabShadow::SHADOW_MAP;
            bool clusters = false;
            LabMsaa msaa = LabMsaa::OFF;
            bool taa = false;
            LabCellRes cell = LabCellRes::S1024;
            uint32_t cascades = 3;
            bool ao = false, ssr = false, contact = false, probes = false;
            float probeCell = 0.5f;   // 프로브 간격(ProbeGIOptions::clipmapFirstCell — 만들 때 정함)
            uint32_t width = 0, height = 0;
            bool operator==(const PathConfig& o) const {
                return render == o.render && output == o.output && shadow == o.shadow && clusters == o.clusters && msaa == o.msaa && taa == o.taa && cell == o.cell &&
                       cascades == o.cascades && ao == o.ao && ssr == o.ssr && contact == o.contact && probes == o.probes &&
                       (!probes || probeCell == o.probeCell) && width == o.width && height == o.height;
            }
            bool operator!=(const PathConfig& o) const { return !(*this == o); }
        };

        uint32_t samplesOf(LabMsaa m) {
            if (m == LabMsaa::OFF) { return 1; }
            if (m == LabMsaa::X2) { return 2; }
            if (m == LabMsaa::X4) { return 4; }
            if (m == LabMsaa::X8) { return 8; }
            return 1;
        }
        uint32_t cellOf(LabCellRes c) {
            if (c == LabCellRes::S512) { return 512; }
            if (c == LabCellRes::S1024) { return 1024; }
            if (c == LabCellRes::S2048) { return 2048; }
            return 1024;
        }
        const char* nameOf(LabShadow s) {
            if (s == LabShadow::OFF) { return "shadow off"; }
            if (s == LabShadow::SHADOW_MAP) { return "shadow_map"; }
            if (s == LabShadow::RAY_QUERY) { return "ray_query"; }
            if (s == LabShadow::RAY_MASK) { return "ray_mask"; }
            return "?";
        }

        /// 실험장 본체. 렌더 트리거(PRIORITY_RENDER) 앞에 돌며 입력·카메라·길·그림자 칸·UI 를 맞추고, 화면 노드의 기록(톤 매핑 또는 장면 뒤 UI)을 맡습니다.
        class LabApp final : public Updatee, public PassRecorder {
        public:
            LabApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                // 끝낼 때(창을 닫은 다음 tick, Graphics::free 전) GPU 자원을 놓고 스스로 지웁니다.
                Context::callOnTerminate([this] {
                    release();
                    delete this;
                });
            }

        private:
            enum class Drag { NONE, FLY, ORBIT, PAN };
            /// 터치 하나가 맡은 것(④b): 가상 막대(걷기)·둘러보기 손가락(하나 = 둘러보기, 둘 = 벌리기 앞뒤·끌기 옆)·판 위에서 시작(카메라로 안 넘김).
            enum class TouchRole : uint8_t { NONE, STICK, LOOK, PANEL };

            // ---- 애셋·장면 ----
            UniquePtr<AssetManager> assets;
            AssetRef<PipelineDescriptor> litDescriptor;
            LitPipeline lit;
            LabMaterialContext materialContext;
            Scene3D<> scene;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            SceneLight<>* sun = nullptr;
            Transform3D<>* sunT = nullptr;
            Array<SceneLight<>*> lights;
            Array<LitMaterial*> materials;   // 장의 머티리얼(겹침 없이) — 길을 바꾸면 새 파이프라인으로 다시 create
            // ---- 보기·노드 ----
            View3D view;
            Transform3D<> cameraT;
            LabCamera camera;
            float fovY = 1.0f;
            UniquePtr<PresentGraph> present;
            ToneMapper tone;
            UniquePtr<PassGraph> preNode;   // 깊이·법선(·모션) 선행(RAY_MASK·TAA)
            UniquePtr<PassGraph> hdrNode;   // HDR 주 패스(HDR 출력)
            UniquePtr<PassGraph> taaNode;   // TAA(빈 패스 노드 — TemporalAA 가 자기 타깃)
            Texture hdrTex;
            bool viewOnPresent = false;     // TONEMAPPED: 보기가 화면 노드에 바로 그림
            struct Retired { UniquePtr<PassGraph> node; UniquePtr<SubpassGraph> sub; uint32_t ticks; };
            Array<Retired> retired;
            SceneAccelBuilder accel;
            RayShadowMask mask;
            TemporalAA taa;
            AmbientOcclusion ao;
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            ContactShadow contact;
            ProbeGI probe;
            // ---- deferred(②d): 사슬(G 버퍼·조명·forward 전용·반투명) 또는 갈림 패스(G 버퍼·조명·forward), 후처리(합성·프로브 간접) ----
            DeferredLighting deferredLight;
            ScreenSpaceComposite composite;
            ProbeIndirectLighting indirect;
            UniquePtr<SubpassGraph> sub[3];
            UniquePtr<PassGraph> gNode, lNode, fNode, onNode;
            bool deferredBuilt = false;
            // ---- 중간 버퍼 보기(③, 축 7): 지금 길이 남긴 원본(rebuild 가 채움)·보기 셰이더·세트 ----
            Texture dbgDepth, dbgNormal, gbBase, gbNormal, gbMaterial;
            bool dbgNormalGBuffer = false;
            ShaderModule showVs, showFs, showPyramidFs, showMaskFs;
            Sampler showSampler;
            TargetLayout showLayout{};
            bool showLayoutSet = false;
            Pipeline showPipe, showPyramidPipe, showMaskPipe;
            ShaderResourceSet showSet;
            const detail::GfxObject* showKey = nullptr;
            LabView viewMode = LabView::FINAL;
            const Pipeline* showUse = nullptr;   // 이번 프레임 그릴 보기(nullptr 면 마지막 그림)
            struct ShowPush { int32_t mode[4]; int32_t size[4]; float param[4]; } showPush{};
            bool showMissing = false;             // 고른 보기의 원본이 이 길에 없음(검정 — 몰래 다른 그림을 보이지 않음)
            // ---- 움직임(③, 축 6): 점광 하나 궤도·구 하나 왕복 ----
            Transform3D<>* orbitT = nullptr;
            Transform3D<>* moverT = nullptr;
            vec3 orbitHome{ 0, 0, 0 }, moverHome{ 0, 0, 0 };
            float motionTime = 0.0f;
            bool motionOn = false, paused = false;
            float probeBuiltCell = 0.0f;   // probe 를 만든 간격(0 = 아직)
            PathConfig built;               // 지금 세운 꼴(width 0 = 아직)
            bool builtOk = false;
            // ---- 그림자(방향광 CSM) ----
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            Texture atlasTex;
            View3D cascadeView[MAX_CASCADES];
            Transform3D<> cascadeT[MAX_CASCADES];
            float splits[MAX_CASCADES] = {};
            float shadowFar = 40.0f, normalOffset = 0.02f;
            RayShadowMaskResolution maskRes = RayShadowMaskResolution::FULL;
            // ---- 지원(시작 때 한 번) ----
            bool rayQuery = false;
            String rayQueryWhy;
            bool storageBuffer = false;
            bool msaaOk[4] = { true, false, false, false };
            bool aoFormat = false, ssrFormat = false, probeOk = false;
            String probeWhy;
            // ---- UI ----
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            DebugParamView paramView;
            GpuProfileParams gpuParams;   // GPU 측정 표(spec-29 GT ④a — Debug Parameter 의 "GPU" 묶음, 「측정」 체크로 켬)
            String gpuLine;               // 겹침 둘째 줄(1 초마다)
            int64_t gpuLineFrame = -1000000;
            ui::FloatingWindow* panel = nullptr;
            UniquePtr<Settings> prefs;   // 창 상태(손으로 띄운 때만 — 숨김·프레임 수·훑기 실행은 읽지도 쓰지도 않음)
            ui::Text* overlay = nullptr;
            String overlayText;
            bool panelVisible = true;
            bool vsync = true;   // 엔진 기본(setVSync 의 처음 값, yr_gfx.h)
            // ---- 입력 ----
            Drag drag = Drag::NONE;
            vec2 lastCursor{ 0, 0 };
            // 터치(④b): 칸마다 터치 번호·맡음·지난 자리(칸은 터치가 끝날 때까지 그대로 — yr_gui.h Touch)
            int64_t touchId[Touch::MAX_TOUCHES];
            TouchRole touchRole[Touch::MAX_TOUCHES];
            vec2 touchLast[Touch::MAX_TOUCHES];
            vec2 stickCenter{ 0, 0 };
            /// 지난 프레임 둘러보기 손가락 수와 두 손가락 거리·가운데(수가 바뀌면 다시 잡아 튀지 않게)
            int lookFingers = 0;
            float pinchLast = 0;
            vec2 pinchMidLast{ 0, 0 };
            ui::Element* stickBase = nullptr;
            ui::Element* stickKnob = nullptr;
            /// 가상 막대 반지름(픽셀 — UI 배율 1)과 막대를 시작할 수 있는 왼쪽 아래 구역(창 너비·높이의 몫)
            static constexpr float STICK_RADIUS = 60.0f, STICK_ZONE_X = 0.4f, STICK_ZONE_Y = 0.5f;
            /// 막대 손잡이 한 변(픽셀 — main.xml 의 stick-knob 크기와 같게, 바탕은 반지름 × 2)
            static constexpr float STICK_KNOB = 44.0f;
            TimePoint lastTick;
            // ---- 흐름 ----
            bool ready = false;
            bool failed = false;
            uint32_t frame = 0;
            // ---- 프레임 캡처(spec-65 FC2) ----
            bool captureReady = false;   // 손으로 볼 때만(재기·순회는 비용이 달라지지 않게 안 켬), 캡처를 뺀 빌드면 거짓
            String captureFile;          // 잡는 중인 파일(비었으면 없음)
            uint32_t recordWidth = 0, recordHeight = 0;   // 화면 패스 크기(record 가 봄)
            // ---- 길 순회(--cycle N, spec-27 축 8): 조합 번호·그 조합에서 지난 프레임·센 것 ----
            uint32_t cycleIndex = 0, cycleFrame = 0;
            uint32_t cycleBuilt = 0, cycleFailed = 0, cycleBlocked = 0;
            bool cycleStarted = false;
            PathConfig cycleWant;
            uint32_t cycleViewTurn = 0, cycleViewsDrawn = 0;
            bool cycleMotionSet = false;
            // 재기 판(spec-29 GT ⑤a): 순회를 시작할 때 GPU 측정이 켜져 있으면(YR_GPU_PROFILE=1) 조합마다 데움 N 프레임 뒤 1.1 초를 더 돌고
            // 측정 창(최근 1 초 — 앞 조합 값이 빠짐)을 [gpu-cycle] 줄로 냄. 보기는 최종 그림, 움직임 끔, 카메라 처음 자리. vsync 는 그대로
            // (사용자 2026-11-22 — GPU 를 몰아붙이지 않음; 백엔드끼리 맞댈 땐 비교 판 YR_GPU_PROFILE_COMPARE 와 클럭 칸).
            bool cycleMeasure = false;
            TimePoint cycleWarmEnd{};

            void fail(const char* what) {
                LOGERROR("[lightlab] setup failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                paramView.detach();
                if (present) { present->setRecorder(nullptr); }
                tearDown();
                tone.clearTarget();
                atlas.clearTarget();
                present.reset();
                retired.clear();
                stage.unload();
            }

            bool setup() {
                captureReady = !gArgs.hidden && gArgs.frames == 0 && gArgs.cycle == 0 && GpuCapture::prepare() == GfxReason::NONE;   // 패스를 만들기 전
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(lightlab_yrpack, lightlab_yrpack_size)) {
                    LOGERROR("[lightlab] attachAssetPack reason", unsigned(lastAssetReason()));
                    fail("pack");
                    return false;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                assets->addLoader<MeshAsset>();
                assets->addLoader<ModelAsset>();
                assets->addLoader<PipelineDescriptor>();
                assets->addLoader<StageRecord>();
                {
                    AssetReceipt<PipelineDescriptor> slot;
                    assets->order<PipelineDescriptor>("lab/lit", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) { fail("lit descriptor"); return false; }
                    litDescriptor = slot.ref();
                }
                // 장을 부를 때의 파이프라인(머티리얼 첫 create). 길은 첫 rebuild 가 reset 으로 다시 세움.
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) { fail("LitPipeline"); return false; }
                materialContext.lit = &lit;
                materialContext.descriptor = litDescriptor.get();
                if (!assets->addLoader<LabMaterial>(&materialContext) || !stageContext.registerParts<LabMaterial>(registry)) { fail("stage loaders"); return false; }
                if (!stage.loadSync(*assets, "lab/lab.yrstage", registry) || stage.failures() != 0) {
                    LOGERROR("[lightlab] stage state", unsigned(stage.state()), "failures", stage.failures(), "reason", unsigned(stage.lastReason()),
                             "result", unsigned(stage.loadResult()), "detail", stage.loadDetail());
                    fail("stage");
                    return false;
                }
                // 카메라·해·빛·머티리얼 모으기
                for (uint32_t i = 0; i < stage.nodeSlots(); ++i) {
                    const Stage::NodeView v = stage.nodeView(i);
                    if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                    const auto l = v.entity.getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    if (l && l->light) { lights.pushBack(l->light); }
                    const auto r = v.entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                    if (!r) { continue; }
                    auto addMaterial = [this](Material* m) {
                        LitMaterial* lm = dynamic_cast<LitMaterial*>(m);
                        if (!lm) { return; }
                        for (LitMaterial* k : materials) {
                            if (k == lm) { return; }
                        }
                        materials.pushBack(lm);
                    };
                    if (r->item) { addMaterial(r->item->getMaterial()); }
                    for (RenderItem3D<>* it : r->items) {
                        if (it) { addMaterial(it->getMaterial()); }
                    }
                }
                {
                    const auto c = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                    const auto st = stage.find(StageKey("sun")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    const auto sl = stage.find(StageKey("sun")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    if (!c || !c->transform || !st || !st->transform || !sl || !sl->light) { fail("stage camera or sun"); return false; }
                    camera.setHome(c->transform->getLocalPosition(), c->transform->getLocalRotation(), 6.0f);
                    fovY = c->fovY;
                    sunT = st->transform;
                    sun = sl->light;
                    const StageSceneContext::Stats ss = stageContext.stats();
                    LOGWITH("[lightlab] stage items", ss.itemsRegistered, "lights", ss.lightsRegistered, "materials", uint32_t(materials.size()));
                }
                {
                    const auto ot = stage.find(StageKey("lamp_orbit")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    const auto mt = stage.find(StageKey("mover")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                    if (!ot || !ot->transform || !mt || !mt->transform) { fail("stage lamp_orbit or mover"); return false; }
                    orbitT = ot->transform;
                    moverT = mt->transform;
                    orbitHome = orbitT->getLocalPosition();
                    moverHome = moverT->getLocalPosition();
                }
                {
                    ShaderModuleCreationOptions so{ lab_show_vert_yrsh, lab_show_vert_yrsh_size };
                    showVs = Graphics::createShaderModule(so);
                    so = ShaderModuleCreationOptions{ lab_show_frag_yrsh, lab_show_frag_yrsh_size };
                    showFs = Graphics::createShaderModule(so);
                    so = ShaderModuleCreationOptions{ lab_show_pyramid_frag_yrsh, lab_show_pyramid_frag_yrsh_size };
                    showPyramidFs = Graphics::createShaderModule(so);
                    if (!showPyramidFs) {
                        so = ShaderModuleCreationOptions{ lab_show_pyramid_atlas_frag_yrsh, lab_show_pyramid_atlas_frag_yrsh_size };
                        showPyramidFs = Graphics::createShaderModule(so);
                    }
                    so = ShaderModuleCreationOptions{ lab_show_mask_frag_yrsh, lab_show_mask_frag_yrsh_size };
                    showMaskFs = Graphics::createShaderModule(so);   // 저장 버퍼 없는 백엔드는 빈 것(마스크 보기 잠금)
                    SamplerCreationOptions sa;
                    sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                    showSampler = Graphics::createSampler(sa);
                    if (!showVs || !showFs || !showSampler) { fail("show shaders"); return false; }
                }
                scene.setAmbient(vec3(0.10f, 0.11f, 0.13f), vec3(0.04f, 0.035f, 0.03f));
                view.addScene(&scene);
                view.camera.attachTo(&cameraT);
                view.setPerspective(fovY, Z_NEAR, INFINITY);
                camera.apply(&cameraT);
                for (uint32_t i = 0; i < MAX_CASCADES; ++i) {
                    cascadeView[i].addScene(&scene);
                    cascadeView[i].setLightsEnabled(false);
                    cascadeView[i].camera.attachTo(&cascadeT[i]);
                }
                // 지원 질의(못 하는 길은 잠그고 이유 — 축 5)
                rayQuery = Graphics::supports(GfxFeature::RAY_QUERY);
                if (!rayQuery) {
                    RayShadowMask probe;   // 실패 길이 이유를 남김(lastReason)
                    probe.create();
                    const auto reason = magic_enum::enum_name(Graphics::lastReason());
                    rayQueryWhy = String("RAY_QUERY 없음(") + String(reason.data(), reason.size()) + ")";
                }
                storageBuffer = Graphics::supports(GfxFeature::STORAGE_BUFFER);
                for (uint32_t i = 1; i < 4; ++i) {
                    const uint32_t s = 1u << i;
                    msaaOk[i] = Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET, s) &&
                                Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, s) &&
                                Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, s);
                }
                aoFormat = Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET);
                ssrFormat = Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET);
                probeOk = rayQuery && Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D);
                probeWhy = !rayQuery ? rayQueryWhy.clone() : String(!Graphics::supports(GfxFeature::COMPUTE) ? "COMPUTE 없음" : "STORAGE_TEXTURE_3D 없음");
                if (rayQuery) {
                    accel.setGeometryAccess(SceneGeometryAccess::POOL);   // 프로브 GI 추적이 씀(광선 그림자도 같은 가속 구조)
                    if (!accel.setScene(&scene)) { fail("SceneAccelBuilder"); return false; }
                }
                // 화면: 톤 매핑을 화면 노드에 걸고(파이프라인 캐시를 tone 이 채움) 기록은 이것이 맡아 톤 매핑(또는 장면) 뒤 UI 를 그립니다.
                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");   // 노드 이름 — GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
                atlasNode.setDebugName("shadow_atlas");
                if (!tone.create() || !tone.setTarget(present.get(), 0)) { fail("tone mapper"); return false; }
                present->setRecorder(this);
                if (!taa.create() || !taa.setView(&view)) { fail("TemporalAA"); return false; }
                // UI
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("lab/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                        LOGERROR("[lightlab] ui document result", unsigned(slot.result()), "detail", slot.detail());
                        fail("ui document");
                        return false;
                    }
                    document = slot.ref();
                    if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                    input.add(&root);
                    panel = dynamic_cast<ui::FloatingWindow*>(root.find("panel"));
                    overlay = dynamic_cast<ui::Text*>(root.find("overlay"));
                    ui::Element* box = root.find("debug");
                    stickBase = root.find("stick-base");
                    stickKnob = root.find("stick-knob");
                    if (!panel || !overlay || !box || !stickBase || !stickKnob) { fail("ui elements"); return false; }
                    if (!paramView.attach(box)) { fail("debug param view (YR_DEBUG_PARAM 0?)"); return false; }
                    if (!gArgs.hidden && gArgs.frames == 0 && gArgs.cycle == 0) {
                        prefs = UniquePtr<Settings>(new Settings("lightlab"));
                        ui::WindowState st;
                        st.placed = prefs->getBool("panel.placed", false);
                        st.position = vec2(float(prefs->getDouble("panel.x", 0)), float(prefs->getDouble("panel.y", 0)));
                        st.size = vec2(float(prefs->getDouble("panel.width", 0)), float(prefs->getDouble("panel.height", 0)));
                        st.collapsed = prefs->getBool("panel.collapsed", false);
                        panel->setState(st);
                        panel->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE || ev.target != panel) { return false; }
                            const ui::WindowState now = panel->state();
                            prefs->setBool("panel.placed", now.placed);
                            prefs->setDouble("panel.x", now.position.x);
                            prefs->setDouble("panel.y", now.position.y);
                            prefs->setDouble("panel.width", now.size.x);
                            prefs->setDouble("panel.height", now.size.y);
                            prefs->setBool("panel.collapsed", now.collapsed);
                            return true;
                        });
                    }
                }
                lastCursor = Window::getMainWindow().cursorPos();
                for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
                    touchId[i] = -1;
                    touchRole[i] = TouchRole::NONE;
                }
                lastTick = TimePoint::now();
                LOGWITH("[lightlab] ready backend", backendName(), "ray query", rayQuery, "storage buffer", storageBuffer);
                return true;
            }

            /// 세운 노드를 풉니다(보기 타깃·선행·TAA·마스크). 노드는 몇 tick 묵혀 지웁니다.
            void tearDown() {
                if (viewOnPresent && present) { view.removeTarget(present.get()); }
                viewOnPresent = false;
                if (preNode) { view.removeTarget(preNode.get()); }
                if (hdrNode) { view.removeTarget(hdrNode.get()); }
                view.setRayShadowMask(nullptr);
                if (mask.isCreated()) { mask.setAccel(nullptr); }
                taa.clearTarget();
                view.setAmbientOcclusion(nullptr);
                view.setScreenSpaceReflection(nullptr);
                view.setContactShadow(nullptr);
                view.setProbeGI(nullptr);
                tone.setSource(nullptr);
                if (present) { present->setPredecessor(1, nullptr); }
                // deferred
                deferredLight.clearTarget();
                composite.clearTarget();
                indirect.clearTarget();
                if (sub[0]) { view.removeTarget(sub[0].get()); }
                if (sub[2]) { view.removeTarget(sub[2].get()); }
                if (gNode) { view.removeTarget(gNode.get()); }
                if (fNode) { view.removeTarget(fNode.get()); }
                for (UniquePtr<SubpassGraph>& n : sub) {
                    if (n) { retired.pushBack({ UniquePtr<PassGraph>(), static_cast<UniquePtr<SubpassGraph>&&>(n), RETIRE_TICKS }); }
                }
                deferredBuilt = false;
                for (UniquePtr<PassGraph>* n : { &preNode, &hdrNode, &taaNode, &gNode, &lNode, &fNode, &onNode }) {
                    if (*n) { retired.pushBack({ static_cast<UniquePtr<PassGraph>&&>(*n), UniquePtr<SubpassGraph>(), RETIRE_TICKS }); }
                }
                hdrTex = Texture();
                dbgDepth = dbgNormal = gbBase = gbNormal = gbMaterial = Texture();
                dbgNormalGBuffer = false;
                showSet = ShaderResourceSet();
                showKey = nullptr;
                builtOk = false;
            }

            /// 그림자 아틀라스를 칸 해상도·캐스케이드 수로 (다시) 세웁니다(SHADOW_MAP·RAY_QUERY — 방향광 칸).
            bool buildAtlas(uint32_t cell, uint32_t cascades) {
                atlas.clearTarget();   // 등록한 보기도 함께 풂(yr_scene.h)
                RenderPassCreationOptions ao;
                ao.width = cell * 2;
                ao.height = cell * 2;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { return false; }
                atlasNode.setPass(ap);
                atlasTex = atlasNode.getPass().depthTarget();
                const ScenePass sk = lit.shadow();
                bool ok = atlas.setTarget(&atlasNode, 1, &sk, 1);
                for (uint32_t i = 0; i < cascades && ok; ++i) {
                    ok = atlas.addView(&cascadeView[i], 10 + int(i), float((i % 2) * cell), float((i / 2) * cell), float(cell), float(cell));
                }
                return ok;
            }

            /// 길을 다시 세웁니다(축 5 — 다음 프레임 맨 앞, 한 번 끊김 허용): 노드를 풀고 → LitPipeline::reset·create → 머티리얼 다시 create
            /// → 아틀라스·선행·주 패스·마스크·TAA·화면 잇기. 실패하면 builtOk 거짓(그리지 않음)이고 이유를 로그에 남깁니다.
            bool rebuild(const PathConfig& c) {
                tearDown();
                built = c;
                const bool hdr = c.output == LabOutput::HDR;
                const bool rq = c.shadow == LabShadow::RAY_QUERY, rm = c.shadow == LabShadow::RAY_MASK;
                const uint32_t samples = samplesOf(c.msaa);
                const LitShadowMode mode = rq ? LitShadowMode::RAY_QUERY : rm ? LitShadowMode::RAY_MASK : LitShadowMode::SHADOW_MAP;
                const bool screen = c.ao || c.ssr || c.contact;
                const bool deferred = c.render == LabRender::DEFERRED;
                BitFlags<LitExtraKind> extras;
                if (deferred) {
                    // 갈림(마스크·접촉) + AO 는 G 버퍼 모션 판, 사슬 + SSR 은 표면·모션 선행, 사슬 + AO 는 법선·모션 선행(프로브만이면 바탕 깊이·법선 선행)
                    if ((rm || c.contact) && c.ao) { extras = LitExtraKind::GBUFFER_MOTION; }
                    else if (!(rm || c.contact) && c.ssr) { extras = LitExtraKind::SURFACE_MOTION_PREPASS; }
                    else if (!(rm || c.contact) && c.ao) { extras = LitExtraKind::NORMAL_MOTION_PREPASS; }
                }
                else if (screen) { extras = LitExtraKind::SURFACE_MOTION_PREPASS; }   // 표면(법선·거칠기·금속도) + 모션 — TAA 모션도 이 칸 1
                else if (c.taa) { extras = LitExtraKind::NORMAL_MOTION_PREPASS; }
                BitFlags<LitScreenSpace> flags;
                if (c.ao) { flags |= LitScreenSpace::AMBIENT_OCCLUSION; }
                if (c.ssr) { flags |= LitScreenSpace::REFLECTION; }
                if (c.contact) { flags |= LitScreenSpace::CONTACT_SHADOW; }
                lit.reset();
                if (!lit.create(hdr ? LitOutput::HDR : LitOutput::TONEMAPPED, mode, LitVertexFormat::FLOAT, c.probes ? LitIndirectMode::PROBES : LitIndirectMode::AMBIENT,
                                extras, flags)) {
                    LOGERROR("[lightlab] LitPipeline::create for path, result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                    return false;
                }
                for (LitMaterial* m : materials) {
                    if (!m->create(lit, m->getMode())) { LOGERROR("[lightlab] material re-create"); return false; }
                }
                // 그림자
                sun->clearShadow();
                for (SceneLight<>* l : lights) { l->setRayShadow(rm); }
                const bool maps = c.shadow == LabShadow::SHADOW_MAP;
                if (maps) {
                    if (!buildAtlas(cellOf(c.cell), c.cascades)) { LOGERROR("[lightlab] shadow atlas"); return false; }
                    view.setShadowAtlas(&atlasTex);
                }
                else {
                    atlas.clearTarget();
                    view.setShadowAtlas(nullptr);
                }
                view.setLightClustersEnabled(c.clusters);
                if (!view.setJitter(c.taa, 8)) { LOGERROR("[lightlab] setJitter"); return false; }
                // 화면 패스: HDR 은 색만(톤 매핑), TONEMAPPED 는 깊이 + 표본 수(보기가 바로 그림)
                {
                    RenderPassCreationOptions o;
                    o.color[0].clear[0] = 0.02f; o.color[0].clear[1] = 0.025f; o.color[0].clear[2] = 0.035f; o.color[0].clear[3] = 1.0f;
                    if (!hdr && !deferred) {
                        o.depth.format = LAB_SCREEN_DEPTH;
                        o.sampleCount = samples;
                    }
                    present->setPassOptions(o);
                }
                if (deferred) {
                    present->setPredecessor(-5, nullptr);
                    present->setPredecessor(-6, nullptr);
                    builtOk = buildDeferred(c, hdr, rm, maps);
                    return builtOk;
                }
                if (!hdr) {
                    if (!view.addTarget(present.get(), 2, lit.passes(), LitPipeline::PASS_COUNT, false)) { LOGERROR("[lightlab] present addTarget"); return false; }
                    viewOnPresent = true;
                    if (maps) { present->setPredecessor(-5, &atlasNode); }
                    else { present->setPredecessor(-5, nullptr); }
                    if (rq) { present->setPredecessor(-6, &accel); }
                    else { present->setPredecessor(-6, nullptr); }
                    builtOk = true;
                    return true;
                }
                present->setPredecessor(-5, nullptr);
                present->setPredecessor(-6, nullptr);
                // 선행(RAY_MASK·프로브의 깊이·법선, TAA 의 법선·모션, 화면 공간의 표면·모션) → 주 패스(깊이 이어받음)
                const bool pre = rm || c.taa || screen || c.probes;
                const bool motion = c.taa || screen;
                RenderPass pp;
                if (pre) {
                    RenderPassCreationOptions po;
                    po.width = c.width;
                    po.height = c.height;
                    po.color[0].format = screen ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                    po.color[0].sampledAfter = true;
                    if (motion) {
                        po.color[1].format = TextureFormat::RG16_FLOAT;
                        po.color[1].sampledAfter = true;
                    }
                    po.depth.format = TextureFormat::D32_FLOAT;
                    po.depth.store = StoreOp::STORE;
                    po.depth.sampledAfter = true;
                    pp = Graphics::createRenderPass(po);
                    if (!pp) { LOGERROR("[lightlab] prepass", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                RenderPassCreationOptions o;
                o.width = c.width;
                o.height = c.height;
                o.sampleCount = samples;
                o.depth.resolve = LAB_DEPTH_RESOLVE;   // 깊이 보기·TAA 가 읽는 resolve 결과(다중 표본일 때만 뜻이 있음)
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                o.color[0].clear[0] = 0.02f; o.color[0].clear[1] = 0.025f; o.color[0].clear[2] = 0.035f; o.color[0].clear[3] = 1.0f;
                o.color[0].sampledAfter = true;
                o.depth.format = TextureFormat::D32_FLOAT;
                if (!pre) {
                    o.depth.store = StoreOp::STORE;   // 깊이 보기(③)가 읽음
                    o.depth.sampledAfter = true;
                }
                if (pre) {
                    // 선행 깊이를 이어 그린 뒤에도 셰이더가 읽음(TAA·깊이 보기) — 이 패스가 끝에 셰이더 읽기로 넘겨야 함(yr_gfx_pass.h 타깃 공유 절)
                    o.depth.load = LoadOp::LOAD;
                    o.depth.shareFrom = pp;
                    o.depth.store = StoreOp::STORE;
                    o.depth.sampledAfter = true;
                }
                RenderPass hp = Graphics::createRenderPass(o);
                if (!hp) { LOGERROR("[lightlab] hdr pass", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                hdrNode = makeUnique<PassGraph>(hp);
                hdrNode->setDebugName("main");
                hdrTex = hp.colorTarget(0);
                dbgDepth = pre ? pp.depthTarget() : hp.depthTarget();
                if (pre) { dbgNormal = pp.colorTarget(0); }   // 팔면체 xy(법선 RG16F 또는 표면 RGBA16F)
                if (pre) {
                    preNode = makeUnique<PassGraph>(pp);
                    preNode->setDebugName("prepass");
                    const ScenePass preKind = screen ? lit.depthSurfaceMotionPrepass() : c.taa ? lit.depthNormalMotionPrepass() : lit.depthNormalPrepass();
                    const ScenePass mainKinds[2] = { lit.opaque(), lit.transparent() };
                    if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(hdrNode.get(), 0, mainKinds, 2)) {
                        LOGERROR("[lightlab] addTarget (prepass)");
                        return false;
                    }
                    hdrNode->setPredecessor(1, preNode.get());
                }
                else if (!view.addTarget(hdrNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) {
                    LOGERROR("[lightlab] addTarget");
                    return false;
                }
                if (maps) { hdrNode->setPredecessor(-5, &atlasNode); }
                if (rq) { hdrNode->setPredecessor(-6, &accel); }
                if (rm) {
                    if (!mask.isCreated() && !mask.create()) { LOGERROR("[lightlab] RayShadowMask::create", unsigned(Graphics::lastReason())); return false; }
                    if (mask.setResolution(maskRes) == false) { return false; }
                    RayShadowMaskInput in;
                    in.depth = pp.depthTarget();
                    in.normal = pp.colorTarget(0);
                    view.setRayShadowMask(&mask);
                    if (!mask.setInput(in) || !mask.setAccel(&accel)) { LOGERROR("[lightlab] mask input"); return false; }
                    mask.setPredecessor(0, preNode.get());
                    mask.setPredecessor(1, &accel);
                    hdrNode->setPredecessor(2, &mask);
                }
                // 화면 공간(spec-09c RT4d~f): 선행이 쓴 깊이·표면(·모션)을 읽어 주 패스 앞에
                if (c.contact) {
                    if (!contact.isCreated() && !contact.create()) { LOGERROR("[lightlab] ContactShadow::create", unsigned(Graphics::lastReason())); return false; }
                    ContactShadowInput in;
                    in.depth = pp.depthTarget();
                    in.normal = pp.colorTarget(0);
                    if (!contact.setInput(in)) { LOGERROR("[lightlab] contact input"); return false; }
                    view.setContactShadow(&contact);
                    contact.setPredecessor(0, preNode.get());
                    hdrNode->setPredecessor(3, &contact);
                }
                if (c.ao) {
                    if (!ao.isCreated() && !ao.create()) { LOGERROR("[lightlab] AmbientOcclusion::create", unsigned(Graphics::lastReason())); return false; }
                    AmbientOcclusionInput in;
                    in.depth = pp.depthTarget();
                    in.normal = pp.colorTarget(0);
                    in.motion = pp.colorTarget(1);
                    if (!ao.setInput(in)) { LOGERROR("[lightlab] ao input"); return false; }
                    view.setAmbientOcclusion(&ao);
                    ao.setPredecessor(0, preNode.get());
                    hdrNode->setPredecessor(4, &ao);
                }
                if (c.ssr) {
                    if (!pyramid.isCreated() && !pyramid.create(DepthPyramidReduce::NEAREST)) { LOGERROR("[lightlab] DepthPyramid::create"); return false; }
                    if (!ssr.isCreated() && !ssr.create()) { LOGERROR("[lightlab] ScreenSpaceReflection::create", unsigned(Graphics::lastReason())); return false; }
                    if (!pyramid.setSource(pp.depthTarget())) { LOGERROR("[lightlab] pyramid source"); return false; }
                    pyramid.setPredecessor(0, preNode.get());
                    ScreenSpaceReflectionInput in;
                    in.pyramid = &pyramid;
                    in.surface = pp.colorTarget(0);
                    in.motion = pp.colorTarget(1);
                    in.history = hp.colorTarget(0);   // 지난 프레임의 주 HDR 색(선행 아님 — yr_screen_reflection.h "노드")
                    if (!ssr.setInput(in)) { LOGERROR("[lightlab] ssr input"); return false; }
                    view.setScreenSpaceReflection(&ssr);
                    ssr.setPredecessor(0, &pyramid);
                    ssr.invalidate();
                    hdrNode->setPredecessor(5, &ssr);
                }
                if (c.probes) {
                    if (probeBuiltCell != c.probeCell) {
                        ProbeGIOptions po;
                        po.clipmapFirstCell = c.probeCell;
                        if (!probe.create(po)) { LOGERROR("[lightlab] ProbeGI::create", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                        probeBuiltCell = c.probeCell;
                    }
                    ProbeGIInput in;
                    in.depth = pp.depthTarget();
                    in.normal = pp.colorTarget(0);
                    in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                    view.setProbeGI(&probe);
                    if (!probe.setInput(in) || !probe.setAccel(&accel)) { LOGERROR("[lightlab] probe input"); return false; }
                    probe.setPredecessor(0, preNode.get());
                    probe.setPredecessor(1, &accel);
                    hdrNode->setPredecessor(6, &probe);
                }
                GfxGraph* last = hdrNode.get();
                if (c.taa) {
                    taaNode = makeUnique<PassGraph>(RenderPass());
                    taaNode->setDebugName("taa");
                    if (!taa.setSources(hp.colorTarget(0), hp.depthTarget(), pp.colorTarget(1), TemporalAAMotion::RG) || !taa.setTarget(taaNode.get(), 0)) {
                        LOGERROR("[lightlab] TemporalAA sources", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    taaNode->setPredecessor(1, hdrNode.get());
                    taaNode->setPredecessor(2, preNode.get());
                    taa.invalidate();
                    last = taaNode.get();
                }
                present->setPredecessor(1, last);
                if (!c.taa) { tone.setSource(&hdrTex); }
                builtOk = true;
                return true;
            }

            /// deferred 길(②d, 블록 꼴 — block_deferred·rtmaskpath·contactlit·ssaolit·ssrlit·probesynth):
            ///   갈림(RAY_MASK·접촉): G 버퍼 패스 → (마스크·접촉) → 조명 패스(누적 공유) → forward 전용·반투명(깊이 공유) [→ AO 합성]
            ///   사슬: G 버퍼·조명·forward 전용·반투명 서브패스(누적 0 을 남김) [+ 따로 선행 → AO·SSR·프로브 → 합성 또는 프로브 간접]
            /// 마지막 HDR 을 화면의 톤 매퍼가 읽습니다(TONEMAPPED 는 사슬이 이미 톤 매핑한 sRGB 를 톤 매퍼 NONE·1 로 옮김).
            bool buildDeferred(const PathConfig& c, bool hdr, bool rm, bool maps) {
                const bool split = rm || c.contact;
                const bool post = c.ao || c.ssr || c.probes;
                Texture result;
                GfxGraph* last = nullptr;
                if (!deferredLight.create(lit)) { LOGERROR("[lightlab] DeferredLighting::create", unsigned(Graphics::lastReason())); return false; }
                if (split) {
                    // ---- 갈림 패스 ----
                    RenderPass gp = Graphics::createRenderPass(c.ao ? lit.gbufferMotionPassOptions(c.width, c.height) : lit.gbufferPassOptions(c.width, c.height));
                    RenderPassCreationOptions lo;
                    lo.width = c.width;
                    lo.height = c.height;
                    lo.color[0].format = TextureFormat::RGBA16_FLOAT;
                    lo.color[0].load = LoadOp::LOAD;
                    lo.color[0].sampledAfter = true;
                    lo.color[0].shareFrom = gp;
                    RenderPass lp = gp ? Graphics::createRenderPass(lo) : RenderPass();
                    RenderPassCreationOptions fo = lo;
                    fo.depth.format = TextureFormat::D32_FLOAT;
                    fo.depth.load = LoadOp::LOAD;
                    fo.depth.shareFrom = gp;
                    fo.depth.store = StoreOp::STORE;   // forward 전용·반투명 뒤에도 셰이더가 읽음(AO 합성·깊이 보기)
                    fo.depth.sampledAfter = true;
                    RenderPass fp = lp ? Graphics::createRenderPass(fo) : RenderPass();
                    if (!fp) { LOGERROR("[lightlab] deferred split passes", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    gNode = makeUnique<PassGraph>(gp);
                    lNode = makeUnique<PassGraph>(lp);
                    fNode = makeUnique<PassGraph>(fp);
                    gNode->setDebugName("gbuffer");
                    lNode->setDebugName("lighting");
                    fNode->setDebugName("forward_transparent");
                    const ScenePass gk = c.ao ? lit.gbufferMotion() : lit.gbuffer();
                    const ScenePass fk[2] = { lit.forwardOnly(), lit.transparent() };
                    if (!view.addTarget(gNode.get(), 0, &gk, 1) || !view.addTarget(fNode.get(), 0, fk, 2)) { LOGERROR("[lightlab] deferred split addTarget"); return false; }
                    if (maps) { gNode->setPredecessor(-5, &atlasNode); }
                    if (!deferredLight.setTarget(lNode.get(), 0) || !deferredLight.setSources(gp.colorTarget(1), gp.colorTarget(2), gp.colorTarget(3), gp.depthTarget())) {
                        LOGERROR("[lightlab] deferred split lighting");
                        return false;
                    }
                    deferredLight.setView(&view, 0);
                    lNode->setPredecessor(2, gNode.get());
                    if (rm) {
                        if (!mask.isCreated() && !mask.create()) { LOGERROR("[lightlab] RayShadowMask::create", unsigned(Graphics::lastReason())); return false; }
                        if (!mask.setResolution(maskRes)) { return false; }
                        RayShadowMaskInput in;
                        in.depth = gp.depthTarget();
                        in.normal = gp.colorTarget(2);
                        in.encoding = ProbeNormalEncoding::GBUFFER;
                        view.setRayShadowMask(&mask);
                        if (!mask.setInput(in) || !mask.setAccel(&accel)) { LOGERROR("[lightlab] deferred mask input"); return false; }
                        mask.setPredecessor(0, gNode.get());
                        mask.setPredecessor(1, &accel);
                        lNode->setPredecessor(1, &mask);
                    }
                    if (c.contact) {
                        if (!contact.isCreated() && !contact.create()) { LOGERROR("[lightlab] ContactShadow::create", unsigned(Graphics::lastReason())); return false; }
                        ContactShadowInput in;
                        in.depth = gp.depthTarget();
                        in.normal = gp.colorTarget(2);
                        in.encoding = ProbeNormalEncoding::GBUFFER;
                        if (!contact.setInput(in)) { LOGERROR("[lightlab] deferred contact input"); return false; }
                        view.setContactShadow(&contact);
                        contact.setPredecessor(0, gNode.get());
                        lNode->setPredecessor(1, &contact);
                    }
                    fNode->setPredecessor(1, lNode.get());
                    dbgDepth = gp.depthTarget();
                    dbgNormal = gbNormal = gp.colorTarget(2);
                    dbgNormalGBuffer = true;
                    gbBase = gp.colorTarget(1);
                    gbMaterial = gp.colorTarget(3);
                    result = gp.colorTarget(0);
                    last = fNode.get();
                    if (c.ao) {
                        if (!ao.isCreated() && !ao.create()) { LOGERROR("[lightlab] AmbientOcclusion::create", unsigned(Graphics::lastReason())); return false; }
                        AmbientOcclusionInput in;
                        in.depth = gp.depthTarget();
                        in.normal = gp.colorTarget(2);
                        in.encoding = ProbeNormalEncoding::GBUFFER;
                        in.motion = gp.colorTarget(3);
                        in.motionChannels = TemporalAAMotion::GB;
                        if (!ao.setInput(in)) { LOGERROR("[lightlab] deferred ao input"); return false; }
                        view.setAmbientOcclusion(&ao);
                        ao.setPredecessor(0, gNode.get());
                        RenderPassCreationOptions oo;
                        oo.width = c.width;
                        oo.height = c.height;
                        oo.color[0].format = TextureFormat::RGBA16_FLOAT;
                        oo.color[0].sampledAfter = true;
                        RenderPass op = Graphics::createRenderPass(oo);
                        if (!op || !composite.create(lit) ||
                            !composite.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2), gp.depthTarget(), ao.output())) {
                            LOGERROR("[lightlab] deferred composite", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                            return false;
                        }
                        onNode = makeUnique<PassGraph>(op);
                        onNode->setDebugName("composite");
                        composite.setView(&view, 0);
                        if (!composite.setTarget(onNode.get(), 0)) { return false; }
                        onNode->setPredecessor(1, &ao);
                        onNode->setPredecessor(2, fNode.get());
                        result = op.colorTarget(0);
                        last = onNode.get();
                    }
                }
                else {
                    // ---- 사슬(서브패스 셋: G 버퍼·조명·forward 전용·반투명) — 누적 0 을 남겨 화면 톤 매퍼(또는 합성)가 읽음 ----
                    RenderPassChainCreationOptions co = lit.gbufferChainOptions(c.width, c.height);
                    if (hdr) {
                        co.subpassCount = 3;   // 사슬 톤 매핑 서브패스를 빼고 누적을 남김(yr_lit.h "사슬" — 옵션은 윗단이 고침)
                        co.color[0].store = StoreOp::STORE;
                        co.color[0].sampledAfter = true;
                        co.color[1].store = StoreOp::DISCARD;
                        co.color[1].sampledAfter = false;
                    }
                    if (post) {
                        for (uint32_t a = 0; a < 3; ++a) {
                            co.color[a].store = StoreOp::STORE;
                            co.color[a].sampledAfter = true;
                        }
                        if (c.ssr) {
                            co.color[3].store = StoreOp::STORE;
                            co.color[3].sampledAfter = true;   // 금속도(합성이 읽음)
                        }
                        co.depth.store = StoreOp::STORE;
                        co.depth.sampledAfter = true;
                    }
                    RenderPassChain chain = Graphics::createRenderPassChain(co);
                    if (!chain) { LOGERROR("[lightlab] deferred chain", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    for (uint32_t k = 0; k < 3; ++k) {
                        sub[k] = makeUnique<SubpassGraph>(chain, k);
                        sub[k]->setDebugName(k == LitPipeline::GBUFFER_SUBPASS ? "gbuffer" : k == LitPipeline::LIGHTING_SUBPASS ? "lighting" : "forward_transparent");
                        if (k > 0) { sub[k]->setPredecessor(1, sub[k - 1].get()); }
                    }
                    const ScenePass gk = lit.gbuffer();
                    const ScenePass fk[2] = { lit.forwardOnly(), lit.transparent() };
                    if (!view.addTarget(sub[LitPipeline::GBUFFER_SUBPASS].get(), 0, &gk, 1) || !view.addTarget(sub[LitPipeline::FORWARD_SUBPASS].get(), 0, fk, 2)) {
                        LOGERROR("[lightlab] deferred chain addTarget");
                        return false;
                    }
                    deferredLight.setView(&view, 0);
                    if (!deferredLight.setTarget(sub[LitPipeline::LIGHTING_SUBPASS].get(), 0)) { LOGERROR("[lightlab] deferred chain lighting"); return false; }
                    if (maps) { sub[0]->setPredecessor(-5, &atlasNode); }
                    result = chain.colorTarget(0);
                    last = sub[2].get();
                    if (post) {
                        // 따로 선행(SSR = 표면 + 모션, AO = 법선 + 모션, 프로브만 = 법선) — AO·SSR·프로브의 입력
                        RenderPassCreationOptions po;
                        po.width = c.width;
                        po.height = c.height;
                        po.color[0].format = c.ssr ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                        po.color[0].sampledAfter = true;
                        if (c.ssr || c.ao) {
                            po.color[1].format = TextureFormat::RG16_FLOAT;
                            po.color[1].sampledAfter = true;
                        }
                        po.depth.format = TextureFormat::D32_FLOAT;
                        po.depth.store = StoreOp::STORE;
                        po.depth.sampledAfter = true;
                        RenderPass pp = Graphics::createRenderPass(po);
                        RenderPassCreationOptions oo;
                        oo.width = c.width;
                        oo.height = c.height;
                        oo.color[0].format = TextureFormat::RGBA16_FLOAT;
                        oo.color[0].sampledAfter = true;
                        RenderPass op = pp ? Graphics::createRenderPass(oo) : RenderPass();
                        if (!op) { LOGERROR("[lightlab] deferred post passes", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                        preNode = makeUnique<PassGraph>(pp);
                        onNode = makeUnique<PassGraph>(op);
                        preNode->setDebugName("prepass");
                        onNode->setDebugName("composite");
                        const ScenePass preKind = c.ssr ? lit.depthSurfaceMotionPrepass() : c.ao ? lit.depthNormalMotionPrepass() : lit.depthNormalPrepass();
                        if (!view.addTarget(preNode.get(), 0, &preKind, 1)) { LOGERROR("[lightlab] deferred prepass addTarget"); return false; }
                        if (c.ao) {
                            if (!ao.isCreated() && !ao.create()) { LOGERROR("[lightlab] AmbientOcclusion::create", unsigned(Graphics::lastReason())); return false; }
                            AmbientOcclusionInput in;
                            in.depth = pp.depthTarget();
                            in.normal = pp.colorTarget(0);
                            in.motion = pp.colorTarget(1);
                            if (!ao.setInput(in)) { LOGERROR("[lightlab] deferred ao input"); return false; }
                            view.setAmbientOcclusion(&ao);
                            ao.setPredecessor(0, preNode.get());
                            onNode->setPredecessor(1, &ao);
                        }
                        if (c.ssr) {
                            if (!pyramid.isCreated() && !pyramid.create(DepthPyramidReduce::NEAREST)) { LOGERROR("[lightlab] DepthPyramid::create"); return false; }
                            if (!ssr.isCreated() && !ssr.create()) { LOGERROR("[lightlab] ScreenSpaceReflection::create", unsigned(Graphics::lastReason())); return false; }
                            if (!pyramid.setSource(pp.depthTarget())) { LOGERROR("[lightlab] deferred pyramid source"); return false; }
                            pyramid.setPredecessor(0, preNode.get());
                            ScreenSpaceReflectionInput in;
                            in.pyramid = &pyramid;
                            in.surface = pp.colorTarget(0);
                            in.motion = pp.colorTarget(1);
                            in.history = op.colorTarget(0);   // 지난 프레임의 마지막 HDR(선행 아님)
                            if (!ssr.setInput(in)) { LOGERROR("[lightlab] deferred ssr input"); return false; }
                            view.setScreenSpaceReflection(&ssr);
                            ssr.setPredecessor(0, &pyramid);
                            ssr.invalidate();
                            onNode->setPredecessor(4, &ssr);
                        }
                        if (c.probes) {
                            if (probeBuiltCell != c.probeCell) {
                                ProbeGIOptions pgo;
                                pgo.clipmapFirstCell = c.probeCell;
                                if (!probe.create(pgo)) { LOGERROR("[lightlab] ProbeGI::create", unsigned(Graphics::lastReason())); return false; }
                                probeBuiltCell = c.probeCell;
                            }
                            ProbeGIInput in;
                            in.depth = pp.depthTarget();
                            in.normal = pp.colorTarget(0);
                            in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                            view.setProbeGI(&probe);
                            if (!probe.setInput(in) || !probe.setAccel(&accel)) { LOGERROR("[lightlab] deferred probe input"); return false; }
                            probe.setPredecessor(0, preNode.get());
                            probe.setPredecessor(1, &accel);
                            onNode->setPredecessor(3, &probe);
                        }
                        if (c.ao || c.ssr) {
                            if (!composite.create(lit) || !composite.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget(),
                                                                               c.ao ? ao.output() : Texture(), c.ssr ? chain.colorTarget(3) : Texture(),
                                                                               c.ssr ? ssr.output() : Texture())) {
                                LOGERROR("[lightlab] deferred composite", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                                return false;
                            }
                            composite.setView(&view, 0);
                            if (!composite.setTarget(onNode.get(), 0)) { return false; }
                        }
                        else {
                            if (!indirect.create(lit) || !indirect.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget())) {
                                LOGERROR("[lightlab] deferred probe indirect", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                                return false;
                            }
                            indirect.setView(&view, 0);
                            if (!indirect.setTarget(onNode.get(), 0)) { return false; }
                        }
                        onNode->setPredecessor(2, sub[2].get());
                        dbgDepth = pp.depthTarget();
                        dbgNormal = pp.colorTarget(0);
                        gbBase = chain.colorTarget(1);
                        gbNormal = chain.colorTarget(2);
                        if (c.ssr) { gbMaterial = chain.colorTarget(3); }
                        result = op.colorTarget(0);
                        last = onNode.get();
                    }
                }
                hdrTex = result;
                tone.setSource(&hdrTex);
                present->setPredecessor(1, last);
                deferredBuilt = true;
                return true;
            }

            /// 보기 하나가 지금 길에서 없는 이유(있으면 nullptr). 잠금 이유로도 씀.
            const char* viewWhy(LabView v) const {
                if (!builtOk) { return "길을 세우지 못함"; }
                if (v == LabView::FINAL) { return nullptr; }
                if (v == LabView::DEPTH) { return dbgDepth ? nullptr : "이 길은 깊이를 남기지 않음(TONEMAPPED forward 는 화면에 바로, 기본 사슬은 타일 메모리)"; }
                if (v == LabView::DEPTH_PYRAMID) { return built.ssr && showPyramidFs ? nullptr : "깊이 피라미드는 SSR 을 켰을 때만"; }
                if (v == LabView::NORMAL) { return dbgNormal ? nullptr : "이 길은 법선을 남기지 않음(선행·G 버퍼 없음)"; }
                if (v == LabView::AO) { return built.ao ? nullptr : "AO 를 켰을 때만"; }
                if (v == LabView::SSR) { return built.ssr ? nullptr : "SSR 을 켰을 때만"; }
                if (v == LabView::CONTACT) { return built.contact ? nullptr : "접촉 그림자를 켰을 때만"; }
                if (v == LabView::RAY_MASK) { return built.shadow == LabShadow::RAY_MASK ? (showMaskFs ? nullptr : "STORAGE_BUFFER 없음(마스크 보기 셰이더)") : "RAY_MASK 일 때만"; }
                if (v == LabView::GBUFFER_BASE) { return gbBase ? nullptr : "G 버퍼는 deferred 갈림·후처리 길에서만(기본 사슬은 타일 메모리)"; }
                if (v == LabView::GBUFFER_NORMAL) { return gbNormal ? nullptr : "G 버퍼는 deferred 갈림·후처리 길에서만(기본 사슬은 타일 메모리)"; }
                if (v == LabView::GBUFFER_MATERIAL) { return gbMaterial ? nullptr : "G 버퍼 재질은 deferred 갈림 길·SSR 사슬에서만"; }
                if (v == LabView::PROBE_IRRADIANCE) { return built.probes ? nullptr : "프로브 GI 를 켰을 때만"; }
                return "모르는 보기";
            }

            /// 보기 파이프라인을 화면 패스 꼴에 맞춰 (다시) 만듭니다.
            void ensureShowPipelines(const TargetLayout& layout) {
                if (showLayoutSet && showLayout == layout) { return; }
                showLayout = layout;
                showLayoutSet = true;
                PipelineCreationOptions po;
                po.vertexShader = &showVs;
                po.cullMode = Culling::NONE;
                po.depthStencil.depthTest = false;
                po.depthStencil.depthWrite = false;
                po.targets = layout;
                po.fragmentShader = &showFs;
                showPipe = Graphics::createPipeline(po);
                if (showPyramidFs) {
                    po.fragmentShader = &showPyramidFs;
                    showPyramidPipe = Graphics::createPipeline(po);
                }
                if (showMaskFs) {
                    po.fragmentShader = &showMaskFs;
                    showMaskPipe = Graphics::createPipeline(po);
                }
            }

            /// 이번 프레임의 보기(③): 원본을 고르고 세트(원본이 바뀌면 다시)·push 를 맞춥니다. FINAL·원본 없음이면 showUse = nullptr.
            void prepareShow() {
                showUse = nullptr;
                showMissing = false;
                if (viewMode == LabView::FINAL || !present) { return; }
                if (viewWhy(viewMode)) {
                    showMissing = true;
                    return;
                }
                const TargetLayout layout = present->targetLayout();
                if (layout.color[0] == TextureFormat::NONE) { return; }
                ensureShowPipelines(layout);
                const bool srgbTarget = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
                ShowPush pc{};
                pc.mode[1] = 0;
                pc.mode[3] = srgbTarget ? 0 : 1;
                pc.size[2] = int32_t(present->passWidth() ? present->passWidth() : built.width);
                pc.size[3] = int32_t(present->passHeight() ? present->passHeight() : built.height);
                pc.param[0] = Z_NEAR;
                pc.param[1] = VIEW_DEPTH_RANGE;
                const int32_t light = DebugParam::get<Ranged<int32_t>, UiSlider>(P_LIGHT, { 0, 6, 0, 1 }, 92).val;
                const Texture* tex = nullptr;
                const StorageBuffer* buf = nullptr;
                const Pipeline* pipe = &showPipe;
                switch (viewMode) {
                case LabView::DEPTH: tex = &dbgDepth; pc.mode[0] = 2; break;
                case LabView::NORMAL: tex = &dbgNormal; pc.mode[0] = dbgNormalGBuffer ? 4 : 3; break;
                case LabView::AO: tex = &ao.output(); pc.mode[0] = 1; break;
                case LabView::SSR: tex = &ssr.output(); pc.mode[0] = 6; break;
                case LabView::CONTACT: tex = &contact.output(); pc.mode[0] = 1; pc.mode[1] = light < 3 ? light : 3; break;
                case LabView::GBUFFER_BASE: tex = &gbBase; pc.mode[0] = 0; break;
                case LabView::GBUFFER_NORMAL: tex = &gbNormal; pc.mode[0] = 4; break;
                case LabView::GBUFFER_MATERIAL: tex = &gbMaterial; pc.mode[0] = 5; break;
                case LabView::PROBE_IRRADIANCE: tex = &probe.surfaceIrradiance(); pc.mode[0] = 6; break;
                case LabView::DEPTH_PYRAMID: {
                    tex = &pyramid.texture();
                    pipe = &showPyramidPipe;
                    const int32_t count = int32_t(pyramid.levelCount());
                    const int32_t level = DebugParam::get<Ranged<int32_t>, UiSlider>(P_LEVEL, { 0, 12, 0, 1 }, 91).val;
                    const uint32_t lv = uint32_t(level < count ? level : (count > 0 ? count - 1 : 0));
                    const DepthPyramidRect lr = pyramid.levelRect(lv);
                    pc.mode[2] = int32_t(lv);
                    pc.size[0] = int32_t(pyramid.baseWidth());
                    pc.size[1] = int32_t(pyramid.baseHeight());
                    pc.param[2] = float(lr.width);
                    pc.param[3] = float(lr.height);
                    break;
                }
                case LabView::RAY_MASK:
                    buf = &mask.maskWords();
                    pipe = &showMaskPipe;
                    pc.mode[1] = light;
                    pc.size[0] = int32_t(mask.maskWidth());
                    pc.size[1] = int32_t(mask.maskHeight());
                    break;
                case LabView::FINAL:
                default: return;
                }
                if (tex) {
                    if (!*tex) { showMissing = true; return; }
                    if (viewMode != LabView::DEPTH_PYRAMID) {
                        pc.size[0] = int32_t(tex->width());
                        pc.size[1] = int32_t(tex->height());
                    }
                }
                else if (!buf || !*buf) { showMissing = true; return; }
                if (!*pipe) { showMissing = true; return; }
                const detail::GfxObject* key = tex ? tex->get() : buf->get();
                if (key != showKey || !showSet) {
                    ShaderResourceSetCreationOptions so;
                    so.set = 0;
                    const Texture* ts[1] = { tex };
                    const Sampler* ss[1] = { &showSampler };
                    const StorageBuffer* bs[1] = { buf };
                    if (tex) {
                        so.shader = viewMode == LabView::DEPTH_PYRAMID ? &showPyramidFs : &showFs;
                        so.textures = ts;
                        so.textureCount = 1;
                        so.samplers = ss;
                        so.samplerCount = 1;
                    }
                    else {
                        so.shader = &showMaskFs;
                        so.storageBuffers = bs;
                        so.storageBufferCount = 1;
                    }
                    showSet = Graphics::createShaderResourceSet(so);
                    showKey = showSet ? key : nullptr;
                }
                if (!showSet) { showMissing = true; return; }
                showPush = pc;
                showUse = pipe;
            }

            /// 움직임(③, 축 6): 켜면 점광 lamp_orbit 이 집 자리 둘레로 돌고 구 mover 가 x 로 왕복. 시간 멈춤은 그 시각에서 멈춤. 끄면 집 자리로.
            void motion(float seconds) {
                motionOn = DebugParam::get<bool, UiCheck>(P_MOTION, false, 85);
                if (!motionOn) {
                    for (const char* p : { P_MOTION_SPEED, P_PAUSE }) { DebugParam::drop(p); }
                    if (motionTime != 0.0f) {
                        motionTime = 0.0f;
                        orbitT->setLocalPosition(orbitHome);
                        moverT->setLocalPosition(moverHome);
                    }
                    paused = false;
                    return;
                }
                const float speed = DebugParam::get<Ranged<float>, UiSlider>(P_MOTION_SPEED, { 0.0f, 3.0f, 1.0f, 0.0f }, 86).val;
                paused = DebugParam::get<bool, UiCheck>(P_PAUSE, false, 87);
                if (!paused) { motionTime += seconds * speed; }
                const float a = motionTime * 0.8f;
                orbitT->setLocalPosition(orbitHome + vec3(std::cos(a) * 2.2f - 2.2f, 0.0f, std::sin(a) * 2.2f));
                moverT->setLocalPosition(moverHome + vec3(std::sin(motionTime * 1.3f) * 1.5f, 0.0f, 0.0f));
            }

            /// 방향광 캐스케이드: 카메라를 따라 칸마다 그림자 보기·빛의 칸을 다시 셉니다(SHADOW_MAP 만).
            void cascades() {
                const uint32_t n = built.cascades, cell = cellOf(built.cell), size = cell * 2;
                if (!csmSplits(Z_NEAR, shadowFar, 0.7f, n, splits)) { return; }
                const cmat4 cam = cameraT.getGlobalTransform();
                const vec3 dir = sunT->getLocalRotation().rotate(vec3(0, 0, 1));
                ShadowSlot slots[MAX_CASCADES];
                float near = Z_NEAR;
                for (uint32_t i = 0; i < n; ++i) {
                    CsmCascade c;
                    if (!csmCascade(cam, fovY, float(built.width) / float(built.height), dir, near, splits[i], cell, &c)) { return; }
                    cascadeT[i].setLocalPosition(c.position);
                    cascadeT[i].setLocalRotation(c.rotation);
                    cascadeView[i].setProjectionMatrix(c.projection);
                    slots[i].viewProj = c.viewProj;
                    slots[i].rect = vec4(float((i % 2) * cell) / size, float((i / 2) * cell) / size, float(cell) / size, float(cell) / size);
                    slots[i].splitFar = splits[i];
                    near = splits[i];
                }
                sun->setShadow(slots, n, normalOffset, 1.0f);
            }

            /// 카메라 입력(축 4, PC·web). 조절 판 위에서 시작한 누름과 입력칸 글쓰기는 카메라로 가지 않습니다.
            void cameraInput(Window& w, float seconds) {
                const vec2 cursor = w.cursorPos();
                const vec2 d = cursor - lastCursor;
                lastCursor = cursor;
                const ui::Rect pr = panel->rect();
                vec2 onPanel;   // 창의 놓인 좌표(옮긴 만큼 되돌린 것)
                const bool overPanel = panelVisible && panel->toLocal(cursor, &onPanel) && onPanel.x >= pr.x && onPanel.x < pr.x + pr.width &&
                                       onPanel.y >= pr.y && onPanel.y < pr.y + pr.height;
                const bool typing = dynamic_cast<ui::TextField*>(root.focus()) != nullptr;
                const bool alt = w.isKeyDown(Key::LEFT_ALT) || w.isKeyDown(Key::RIGHT_ALT);
                // 끌기 시작·끝
                if (drag == Drag::NONE && !overPanel) {
                    // 가운데 = 둘러보기(날기), 오른쪽 = 화면 이동(사용자 2026-11-21 — 처음 꼴에서 둘을 맞바꿈)
                    if (w.isKeyDownNow(MouseButton::MIDDLE)) { drag = Drag::FLY; }
                    else if (w.isKeyDownNow(MouseButton::LEFT) && alt) { drag = Drag::ORBIT; }
                    else if (w.isKeyDownNow(MouseButton::RIGHT)) { drag = Drag::PAN; }
                }
                if ((drag == Drag::FLY && !w.isKeyDown(MouseButton::MIDDLE)) || (drag == Drag::ORBIT && !w.isKeyDown(MouseButton::LEFT)) ||
                    (drag == Drag::PAN && !w.isKeyDown(MouseButton::RIGHT))) {
                    drag = Drag::NONE;
                }
                if (drag == Drag::FLY) {
                    camera.look(d.x, d.y);
                    vec3 move(0, 0, 0);
                    if (w.isKeyDown(Key::W)) { move.z += 1; }
                    if (w.isKeyDown(Key::S)) { move.z -= 1; }
                    if (w.isKeyDown(Key::D)) { move.x += 1; }
                    if (w.isKeyDown(Key::A)) { move.x -= 1; }
                    if (w.isKeyDown(Key::E)) { move.y += 1; }
                    if (w.isKeyDown(Key::Q)) { move.y -= 1; }
                    const bool fast = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                    camera.fly(move, seconds * (fast ? 4.0f : 1.0f));
                }
                else if (drag == Drag::ORBIT) { camera.orbit(d.x, d.y); }
                else if (drag == Drag::PAN) { camera.pan(d.x, d.y, camera.worldPerPixel(fovY, float(built.height))); }
                const vec2 wheel = w.scroll();
                if (wheel.y != 0.0f && (!overPanel || drag != Drag::NONE)) {
                    if (drag == Drag::FLY) {
                        camera.changeFlySpeed(wheel.y);
                        const float s = camera.state().flySpeed;
                        DebugParam::request<Ranged<float>>(P_SPEED, { LabCamera::MIN_FLY_SPEED, LabCamera::MAX_FLY_SPEED, s, 0.0f });
                    }
                    else { camera.dolly(wheel.y); }
                }
                if (!typing && w.isKeyDownNow(Key::R)) { camera.reset(); }
                if (!typing && w.isKeyDownNow(Key::V)) {   // vsync 켬/끔(사용자 2026-11-21)
                    vsync = !vsync;
                    setVSync(w, vsync);
                }
                if (!typing && w.isKeyDownNow(Key::TAB)) {
                    panelVisible = !panelVisible;
                    panel->setProperty("visible", panelVisible ? "true" : "false");
                }
            }

            /// 터치 카메라(축 4, ④b — 터치가 들어오는 곳 어디서나): 한 손가락 끌기 = 둘러보기, 두 손가락 벌리기 = 앞뒤,
            /// 두 손가락 끌기 = 옆(화면 이동), 왼쪽 아래 구역에서 누르면 그 자리가 가상 막대 중심(누르는 동안만 보임).
            /// 조절 판 위에서 시작한 터치는 끝날 때까지 카메라로 안 갑니다. 마우스 조작(cameraInput)은 그대로입니다.
            void touchInput(Window& w, float seconds) {
                const ConstRange<Touch> ts = w.touches();
                const ui::Rect pr = panel->rect();
                const float width = float(built.width), height = float(built.height);
                bool stickOn = false;
                vec2 stickPos{ 0, 0 };
                int fingers = 0;
                vec2 at[2], from[2];
                for (size_t i = 0; i < ts.size() && i < size_t(Touch::MAX_TOUCHES); ++i) {
                    const Touch& t = ts.first[i];
                    if (!t.isPressed()) {
                        touchId[i] = -1;
                        touchRole[i] = TouchRole::NONE;
                        continue;
                    }
                    if (touchId[i] != t.id) {
                        // 새 터치: 맡음을 정함(막대는 하나만)
                        touchId[i] = t.id;
                        touchLast[i] = t.pos;
                        vec2 onPanel;
                        const bool overPanel = panelVisible && panel->toLocal(t.pos, &onPanel) && onPanel.x >= pr.x && onPanel.x < pr.x + pr.width &&
                                               onPanel.y >= pr.y && onPanel.y < pr.y + pr.height;
                        bool stickTaken = false;
                        for (int k = 0; k < Touch::MAX_TOUCHES; ++k) { stickTaken = stickTaken || (size_t(k) != i && touchId[k] >= 0 && touchRole[k] == TouchRole::STICK); }
                        if (overPanel) { touchRole[i] = TouchRole::PANEL; }
                        else if (!stickTaken && t.pos.x < width * STICK_ZONE_X && t.pos.y > height * (1.0f - STICK_ZONE_Y)) {
                            touchRole[i] = TouchRole::STICK;
                            stickCenter = t.pos;
                        }
                        else { touchRole[i] = TouchRole::LOOK; }
                    }
                    if (touchRole[i] == TouchRole::STICK) {
                        stickOn = true;
                        stickPos = t.pos;
                    }
                    else if (touchRole[i] == TouchRole::LOOK) {
                        if (fingers < 2) {
                            at[fingers] = t.pos;
                            from[fingers] = touchLast[i];
                        }
                        ++fingers;
                    }
                    touchLast[i] = t.pos;
                }
                // 둘러보기 손가락
                if (fingers == 1 && lookFingers == 1) { camera.look(at[0].x - from[0].x, at[0].y - from[0].y); }
                else if (fingers == 2) {
                    const vec2 gap = at[1] - at[0];
                    const float dist = std::sqrt(gap.x * gap.x + gap.y * gap.y);
                    const vec2 mid = (at[0] + at[1]) * 0.5f;
                    if (lookFingers == 2 && pinchLast > 1.0f && dist > 1.0f) {
                        camera.dolly(std::log(dist / pinchLast) / 0.16251893f);   // 벌린 몫을 dolly 눈금(15%)으로: ln(1 / 0.85)
                        camera.pan(mid.x - pinchMidLast.x, mid.y - pinchMidLast.y, camera.worldPerPixel(fovY, height));
                    }
                    pinchLast = dist;
                    pinchMidLast = mid;
                }
                lookFingers = fingers;
                // 가상 막대: 중심에서 민 만큼(반지름에서 1) 카메라 축으로 걷기 — 위로 밀면 앞
                vec2 push{ 0, 0 };
                if (stickOn) {
                    push = (stickPos - stickCenter) * (1.0f / STICK_RADIUS);
                    const float len = std::sqrt(push.x * push.x + push.y * push.y);
                    if (len > 1.0f) { push = push * (1.0f / len); }
                    camera.fly(vec3(push.x, 0.0f, -push.y), seconds);
                }
                // 보임은 그리기 값(opacity·offset)으로만 — visible 속성을 바꾸면 다시 풀려 offset 이 속성 값으로 돌아감(yr_ui_element.h)
                stickBase->setOpacity(stickOn ? 1.0f : 0.0f);
                stickKnob->setOpacity(stickOn ? 1.0f : 0.0f);
                if (stickOn) {
                    // offset 은 루트(안전 영역) 왼쪽 위 기준, 터치는 창 좌표
                    const vec2 origin{ root.target().x, root.target().y };
                    stickBase->setOffset(stickCenter - origin - vec2(STICK_RADIUS, STICK_RADIUS));
                    const vec2 knob = stickCenter + push * STICK_RADIUS;
                    stickKnob->setOffset(knob - origin - vec2(STICK_KNOB * 0.5f, STICK_KNOB * 0.5f));
                }
            }

            /// 카메라 손잡이(축 4 — 속도·FOV·되돌리기).
            void cameraParams() {
                const float fovDeg = DebugParam::get<Ranged<float>, UiSlider>(P_FOV, { 30.0f, 110.0f, fovY / DEG, 1.0f }, 10).val;
                const float f = fovDeg * DEG;
                if (f != fovY && std::isfinite(f)) {
                    fovY = f;
                    view.setPerspective(fovY, Z_NEAR, INFINITY);
                }
                const float speed = DebugParam::get<Ranged<float>, UiSlider>(P_SPEED,
                    { LabCamera::MIN_FLY_SPEED, LabCamera::MAX_FLY_SPEED, camera.state().flySpeed, 0.0f }, 11).val;
                camera.setFlySpeed(speed);
                if (DebugParam::popTrigger(P_RESET, 12)) { camera.reset(); }
            }

            /// 단추를 누르면 다음 프레임을 실행 폴더의 lightlab_f<프레임>.json·.bin 에 잡습니다(웹은 내려받기). 보기는 scripts/gpucapture.py.
            void captureParam() {
                if (!captureReady) { return; }
                GfxReason r = GfxReason::NONE;
                if (!captureFile.empty() && GpuCapture::isDone(&r)) {
                    if (r != GfxReason::NONE) { LOGERROR("[lightlab] frame capture failed: reason", unsigned(r)); }
                    else {
                        LOGWITH("[lightlab] frame capture:", captureFile + ".json");
#ifdef __EMSCRIPTEN__
                        for (const char* extension : { ".json", ".bin" }) {
                            const String name = captureFile + extension;
                            FILE* fp = std::fopen(name.cStr(), "rb");
                            if (!fp) { continue; }
                            std::fseek(fp, 0, SEEK_END);
                            Array<uint8_t> bytes;
                            bytes.resize(size_t(std::ftell(fp)));
                            std::fseek(fp, 0, SEEK_SET);
                            if (std::fread(bytes.data(), 1, bytes.size(), fp) == bytes.size()) { yr_lightlab_download(name.cStr(), bytes.data(), int(bytes.size())); }
                            std::fclose(fp);
                            std::remove(name.cStr());
                        }
#endif
                    }
                    captureFile = String();
                }
                if (DebugParam::popTrigger(P_CAPTURE, 13) && captureFile.empty()) {
                    captureFile = "lightlab_f" + String::number(frame + 1);
                    r = GpuCapture::captureFrame(captureFile + ".json");
                    if (r != GfxReason::NONE) {
                        LOGERROR("[lightlab] frame capture: reason", unsigned(r));
                        captureFile = String();
                    }
                }
            }

            /// 길 스위치를 읽어 원하는 꼴을 냅니다(다시 세움 손잡이 — 칸 해상도·캐스케이드 수 — 도 여기서, 그림자 맵 길일 때만 등록).
            PathConfig readSwitches(uint32_t w, uint32_t h) {
                PathConfig c;
                c.render = DebugParam::get<LabRender, UiDropdown>(P_RENDER, LabRender::FORWARD, 19);
                c.output = DebugParam::get<LabOutput, UiDropdown>(P_OUTPUT, LabOutput::HDR, 20);
                c.shadow = DebugParam::get<LabShadow, UiDropdown>(P_SHADOW, LabShadow::SHADOW_MAP, 21);
                c.clusters = DebugParam::get<bool, UiCheck>(P_CLUSTERS, false, 23);
                c.msaa = DebugParam::get<LabMsaa, UiDropdown>(P_MSAA, LabMsaa::OFF, 24);
                c.taa = DebugParam::get<bool, UiCheck>(P_TAA, false, 25);
                c.ao = DebugParam::get<bool, UiCheck>(P_AO, false, 26);
                c.ssr = DebugParam::get<bool, UiCheck>(P_SSR, false, 27);
                c.contact = DebugParam::get<bool, UiCheck>(P_CONTACT, false, 28);
                c.probes = DebugParam::get<bool, UiCheck>(P_PROBES, false, 29);
                if (c.probes) { c.probeCell = DebugParam::get<Ranged<float>, UiSlider>(P_PROBE_CELL, { 0.1f, 2.0f, 0.5f, 0.05f }, 80).val; }
                if (c.shadow == LabShadow::SHADOW_MAP) {
                    c.cell = DebugParam::get<LabCellRes, UiDropdown>(P_CELL, LabCellRes::S1024, 40);
                    c.cascades = uint32_t(DebugParam::get<Ranged<int32_t>, UiSlider>(P_CASCADES, { 1, 4, 3, 1 }, 41).val);
                }
                c.width = w;
                c.height = h;
                return c;
            }

            /// 못 하는 조합을 잠그고 이유를 보임(축 5 — 엔진이 몰래 다른 길로 바꾸지 않음, 고르지 못하게 막음). 매 프레임 지금 값으로 다시 맞춤.
            void applyLocks(const PathConfig& c) {
                const bool tm = c.output == LabOutput::TONEMAPPED;
                const bool ray = c.shadow == LabShadow::RAY_QUERY || c.shadow == LabShadow::RAY_MASK;
                auto option = [](const char* path, auto value, const char* why) {
                    if (why) { DebugParam::lockOption(path, value, why); }
                    else { DebugParam::unlockOption(path, value); }
                };
                auto whole = [](const char* path, const char* why) {
                    if (why) { DebugParam::lock(path, why); }
                    else { DebugParam::unlock(path); }
                };
                // 그림자 길
                for (LabShadow s : { LabShadow::RAY_QUERY, LabShadow::RAY_MASK }) {
                    const char* why = !rayQuery ? rayQueryWhy.cStr()
                                    : tm ? "광선 그림자는 HDR 출력만(LitPipeline)"
                                    : (c.ao || c.ssr) ? "화면 공간 효과는 HDR·SHADOW_MAP 만(LitPipeline)"
                                    : c.contact ? "CONTACT_RAY_SHADOW(접촉 그림자는 그림자 맵 판에만)"
                                    : (s == LabShadow::RAY_QUERY && c.probes) ? "PROBES 는 HDR·SHADOW_MAP·RAY_MASK 만(LitPipeline)"
                                    : (s == LabShadow::RAY_MASK && c.msaa != LabMsaa::OFF) ? "실험장: RAY_MASK 는 MSAA 와 엮지 않음(선행·마스크가 단일 표본)"
                                    : nullptr;
                    option(P_SHADOW, s, why);
                }
                // 출력
                option(P_OUTPUT, LabOutput::TONEMAPPED, ray ? "광선 그림자는 HDR 출력만(LitPipeline)" : c.taa ? "실험장: TAA 는 HDR 출력에만 엮음"
                                                       : (c.ao || c.ssr || c.contact) ? "화면 공간 효과는 HDR·SHADOW_MAP 만(LitPipeline)"
                                                       : c.probes ? "PROBES 는 HDR·SHADOW_MAP·RAY_MASK 만(LitPipeline)" : nullptr);
                // MSAA
                for (LabMsaa m : { LabMsaa::X2, LabMsaa::X4, LabMsaa::X8 }) {
                    const uint32_t i = m == LabMsaa::X2 ? 1u : m == LabMsaa::X4 ? 2u : 3u;
                    const char* why = !msaaOk[i] ? "MULTISAMPLE(이 표본 수의 타깃 포맷 없음 — supportsFormat)"
                                    : c.taa ? "TEMPORAL_MULTISAMPLE(TAA·지터와 MSAA 는 같이 못 씀)"
                                    : c.shadow == LabShadow::RAY_MASK ? "실험장: RAY_MASK 는 MSAA 와 엮지 않음(선행·마스크가 단일 표본)"
                                    : (c.ao || c.ssr || c.contact || c.probes) ? "실험장: 화면 공간·프로브는 MSAA 와 엮지 않음(선행이 단일 표본)"
                                    : nullptr;
                    option(P_MSAA, m, why);
                }
                // TAA·클러스터(통째)
                whole(P_TAA, c.msaa != LabMsaa::OFF ? "TEMPORAL_MULTISAMPLE(TAA·지터와 MSAA 는 같이 못 씀)" : tm ? "실험장: TAA 는 HDR 출력에만 엮음" : nullptr);
                const bool screenOn = c.ao || c.ssr || c.contact;
                whole(P_CLUSTERS, !storageBuffer ? "STORAGE_BUFFER 없음(forward+ 판 없음)"
                                 : c.shadow == LabShadow::RAY_QUERY ? "RAY_QUERY 판은 forward+ 변형 없음(lit_rayquery)"
                                 : ((screenOn || c.probes) && c.render == LabRender::FORWARD) ? "화면 공간·프로브 판은 forward+ 변형 없음(블록 빛 경로 — LitPipeline)" : nullptr);
                // 화면 공간·프로브(통째)
                const char* screenWhy = tm ? "화면 공간 효과는 HDR·SHADOW_MAP 만(LitPipeline)"
                                      : ray ? "화면 공간 효과는 HDR·SHADOW_MAP 만(LitPipeline)"
                                      : c.msaa != LabMsaa::OFF ? "실험장: 화면 공간·프로브는 MSAA 와 엮지 않음(선행이 단일 표본)"
                                      : (c.clusters && c.render == LabRender::FORWARD) ? "화면 공간·프로브 판은 forward+ 변형 없음(블록 빛 경로 — LitPipeline)" : nullptr;
                const char* contactWhy = (c.shadow == LabShadow::RAY_QUERY || c.shadow == LabShadow::RAY_MASK) ? "CONTACT_RAY_SHADOW(접촉 그림자는 그림자 맵 판에만)" : screenWhy;
                whole(P_AO, !aoFormat ? "FORMAT_COLOR_TARGET(RG16_FLOAT 렌더 타깃 없음)" : screenWhy);
                whole(P_SSR, !ssrFormat ? "FORMAT_COLOR_TARGET(RGBA16_FLOAT 렌더 타깃 없음)" : screenWhy);
                whole(P_CONTACT, contactWhy);
                whole(P_PROBES, !probeOk ? probeWhy.cStr()
                               : tm ? "PROBES 는 HDR·SHADOW_MAP·RAY_MASK 만(LitPipeline)"
                               : c.shadow == LabShadow::RAY_QUERY ? "PROBES 는 HDR·SHADOW_MAP·RAY_MASK 만(LitPipeline)"
                               : c.msaa != LabMsaa::OFF ? "실험장: 화면 공간·프로브는 MSAA 와 엮지 않음(선행이 단일 표본)"
                               : (c.clusters && c.render == LabRender::FORWARD) ? "화면 공간·프로브 판은 forward+ 변형 없음(블록 빛 경로 — LitPipeline)" : nullptr);
                // deferred: 렌더 길을 바꿨을 때 막히는 것과, deferred 에서 고르면 막히는 것(이유는 deferredWhy — 앞 잠금보다 앞섬)
                {
                    PathConfig d = c;
                    d.render = LabRender::DEFERRED;
                    option(P_RENDER, LabRender::DEFERRED, c.render == LabRender::FORWARD ? deferredWhy(d) : nullptr);
                }
                if (c.render == LabRender::DEFERRED) {
                    auto over = [&](auto apply, const char* why) { if (why) { apply(why); } };
                    for (LabShadow v : { LabShadow::RAY_QUERY, LabShadow::RAY_MASK }) {
                        PathConfig d = c; d.shadow = v;
                        over([&](const char* w) { DebugParam::lockOption(P_SHADOW, v, w); }, c.shadow == v ? nullptr : deferredWhy(d));
                    }
                    for (LabMsaa v : { LabMsaa::X2, LabMsaa::X4, LabMsaa::X8 }) {
                        PathConfig d = c; d.msaa = v;
                        over([&](const char* w) { DebugParam::lockOption(P_MSAA, v, w); }, c.msaa == v ? nullptr : deferredWhy(d));
                    }
                    {
                        PathConfig d = c; d.output = LabOutput::TONEMAPPED;
                        over([&](const char* w) { DebugParam::lockOption(P_OUTPUT, LabOutput::TONEMAPPED, w); }, c.output == d.output ? nullptr : deferredWhy(d));
                    }
                    struct Flag { const char* path; bool PathConfig::* field; };
                    const Flag flags[] = { { P_TAA, &PathConfig::taa }, { P_AO, &PathConfig::ao }, { P_SSR, &PathConfig::ssr }, { P_CONTACT, &PathConfig::contact },
                                           { P_PROBES, &PathConfig::probes }, { P_CLUSTERS, &PathConfig::clusters } };
                    for (const Flag& f : flags) {
                        if (c.*(f.field)) { continue; }   // 켜 있는 것은 끌 수 있게 둠
                        PathConfig d = c; d.*(f.field) = true;
                        over([&](const char* w) { DebugParam::lock(f.path, w); }, deferredWhy(d));
                    }
                }
            }

            /// deferred 에서만의 막힘 이유(없으면 nullptr). 엔진이 몰래 다르게 그리는 것(RAY_QUERY)·엔진 시험이 없는 조합은 실험장이 막음.
            const char* deferredWhy(const PathConfig& c) const {
                const bool split = c.shadow == LabShadow::RAY_MASK || c.contact;
                if (c.shadow == LabShadow::RAY_QUERY) { return "deferred 에 RAY_QUERY 판 없음(DeferredLighting 이 그림자 맵으로 그림)"; }
                if (c.msaa != LabMsaa::OFF) { return "deferred 는 단일 표본(사슬·G 버퍼에 표본 수 없음)"; }
                if (c.taa) { return "실험장: deferred 는 TAA 와 엮지 않음(엔진 시험 없음)"; }
                if (c.output == LabOutput::TONEMAPPED && (split || c.ao || c.ssr || c.probes)) { return "deferred 갈림·후처리는 HDR 만(DeferredLighting·합성)"; }
                if (c.contact && (c.ssr || c.probes)) { return "실험장: deferred 접촉 + SSR·프로브는 엮지 않음(엔진 시험 없음)"; }
                if (c.shadow == LabShadow::RAY_MASK && c.probes) { return "실험장: deferred RAY_MASK + 프로브는 엮지 않음(엔진 시험 없음)"; }
                if (c.contact && c.clusters) { return "deferred 접촉 판은 forward+ 변형 없음(DeferredLighting)"; }
                return nullptr;
            }

            /// 지금 꼴이 고를 수 있는 조합인가(잠금과 같은 규칙 — UI 가 막지만 코드 request 등으로 들어온 것은 세우지 않음).
            bool allowed(const PathConfig& c) const {
                const bool tm = c.output == LabOutput::TONEMAPPED;
                const bool ray = c.shadow == LabShadow::RAY_QUERY || c.shadow == LabShadow::RAY_MASK;
                if (ray && (!rayQuery || tm)) { return false; }
                if (c.msaa != LabMsaa::OFF && (c.taa || c.shadow == LabShadow::RAY_MASK || !msaaOk[c.msaa == LabMsaa::X2 ? 1 : c.msaa == LabMsaa::X4 ? 2 : 3])) {
                    return false;
                }
                if (c.taa && tm) { return false; }
                if (c.clusters && (!storageBuffer || c.shadow == LabShadow::RAY_QUERY)) { return false; }
                const bool screen = c.ao || c.ssr || c.contact;
                if ((screen || c.probes) && (c.msaa != LabMsaa::OFF || (c.clusters && c.render == LabRender::FORWARD))) { return false; }
                if (screen && (tm || ray)) { return false; }
                if ((c.ao && !aoFormat) || (c.ssr && !ssrFormat)) { return false; }
                if (c.probes && (!probeOk || tm || c.shadow == LabShadow::RAY_QUERY)) { return false; }
                if (c.render == LabRender::DEFERRED && deferredWhy(c) != nullptr) { return false; }
                return true;
            }

            /// 다시 세우지 않는 손잡이(바로 — 축 5). 지금 길에서 안 쓰는 것은 드롭(사용자 2026-11-21).
            void knobs() {
                const bool hdr = built.output == LabOutput::HDR;
                const float exposure = DebugParam::get<Ranged<float>, UiSlider>(P_EXPOSURE, { 0.05f, 8.0f, 1.0f, 0.0f }, 30).val;
                const ToneMapCurve curve = DebugParam::get<ToneMapCurve, UiDropdown>(P_CURVE, ToneMapCurve::ACES, 31);
                if (hdr) {
                    tone.setExposure(exposure);
                    tone.setCurve(curve);
                }
                else {
                    view.setExposure(exposure);
                    view.setToneMapCurve(curve);
                    if (built.render == LabRender::DEFERRED) {   // 사슬이 톤 매핑한 sRGB 를 화면으로 옮기기만
                        tone.setExposure(1.0f);
                        tone.setCurve(ToneMapCurve::NONE);
                    }
                }
                if (built.shadow == LabShadow::SHADOW_MAP) {
                    shadowFar = DebugParam::get<Ranged<float>, UiSlider>(P_SHADOW_FAR, { 5.0f, 150.0f, 40.0f, 0.0f }, 42).val;
                    normalOffset = DebugParam::get<Ranged<float>, UiSlider>(P_NORMAL_OFFSET, { 0.0f, 0.2f, 0.02f, 0.0f }, 43).val;
                }
                else {
                    for (const char* p : { P_CELL, P_CASCADES, P_SHADOW_FAR, P_NORMAL_OFFSET }) { DebugParam::drop(p); }
                }
                if (built.shadow == LabShadow::RAY_MASK) {
                    const RayShadowMaskResolution res = DebugParam::get<RayShadowMaskResolution, UiDropdown>(P_MASK_RES, RayShadowMaskResolution::FULL, 22);
                    if (res != maskRes && mask.setResolution(res)) { maskRes = res; }
                }
                else { DebugParam::drop(P_MASK_RES); }
                if (built.taa) {
                    taa.setBlend(DebugParam::get<Ranged<float>, UiSlider>(P_TAA_BLEND, { 0.02f, 1.0f, 0.1f, 0.0f }, 50).val);
                    taa.setSharpen(DebugParam::get<Ranged<float>, UiSlider>(P_TAA_SHARPEN, { 0.0f, 1.0f, 0.0f, 0.0f }, 51).val);
                }
                else {
                    DebugParam::drop(P_TAA_BLEND);
                    DebugParam::drop(P_TAA_SHARPEN);
                }
                if (built.ao) {
                    ao.setRadius(DebugParam::get<Ranged<float>, UiSlider>(P_AO_RADIUS, { 0.05f, 3.0f, 0.5f, 0.0f }, 70).val);
                    ao.setStepCount(uint32_t(DebugParam::get<Ranged<int32_t>, UiSlider>(P_AO_STEPS, { 1, 16, 4, 1 }, 71).val));
                    ao.setTemporalBlend(DebugParam::get<Ranged<float>, UiSlider>(P_AO_BLEND, { 0.02f, 1.0f, 0.1f, 0.0f }, 72).val);
                }
                else {
                    for (const char* p : { P_AO_RADIUS, P_AO_STEPS, P_AO_BLEND }) { DebugParam::drop(p); }
                }
                if (built.ssr) {
                    ssr.setMaxSteps(uint32_t(DebugParam::get<Ranged<int32_t>, UiSlider>(P_SSR_STEPS, { 1, 256, 32, 1 }, 73).val));
                    ssr.setThickness(DebugParam::get<Ranged<float>, UiSlider>(P_SSR_THICKNESS, { 0.01f, 1.0f, 0.1f, 0.0f }, 74).val);
                    ssr.setRoughnessCutoff(DebugParam::get<Ranged<float>, UiSlider>(P_SSR_CUTOFF, { 0.05f, 1.0f, 0.4f, 0.0f }, 75).val);
                    ssr.setRoughnessFade(DebugParam::get<Ranged<float>, UiSlider>(P_SSR_FADE, { 0.0f, 1.0f, 0.1f, 0.0f }, 76).val);
                    ssr.setEdgeFade(DebugParam::get<Ranged<float>, UiSlider>(P_SSR_EDGE, { 0.01f, 0.5f, 0.1f, 0.0f }, 77).val);
                    ssr.setTemporalBlend(DebugParam::get<Ranged<float>, UiSlider>(P_SSR_BLEND, { 0.02f, 1.0f, 0.1f, 0.0f }, 78).val);
                }
                else {
                    for (const char* p : { P_SSR_STEPS, P_SSR_THICKNESS, P_SSR_CUTOFF, P_SSR_FADE, P_SSR_EDGE, P_SSR_BLEND }) { DebugParam::drop(p); }
                }
                if (built.contact) {
                    contact.setLength(DebugParam::get<Ranged<float>, UiSlider>(P_CONTACT_LENGTH, { 0.01f, 1.0f, 0.1f, 0.0f }, 79).val);
                    contact.setStepCount(uint32_t(DebugParam::get<Ranged<int32_t>, UiSlider>(P_CONTACT_STEPS, { 1, 64, 16, 1 }, 79).val));
                    contact.setThickness(DebugParam::get<Ranged<float>, UiSlider>(P_CONTACT_THICKNESS, { 0.001f, 0.2f, 0.02f, 0.0f }, 79).val);
                    contact.setNormalOffset(DebugParam::get<Ranged<float>, UiSlider>(P_CONTACT_OFFSET, { 0.0f, 0.1f, 0.01f, 0.0f }, 79).val);
                }
                else {
                    for (const char* p : { P_CONTACT_LENGTH, P_CONTACT_STEPS, P_CONTACT_THICKNESS, P_CONTACT_OFFSET }) { DebugParam::drop(p); }
                }
                if (built.probes) {
                    const ProbeGIBudget& now = probe.getBudget();
                    ProbeGIBudget b = now;
                    b.updateFraction = DebugParam::get<Ranged<float>, UiSlider>(P_PROBE_FRACTION, { 0.01f, 1.0f, 0.25f, 0.0f }, 81).val;
                    b.raysPerProbe = uint32_t(DebugParam::get<Ranged<int32_t>, UiSlider>(P_PROBE_RAYS, { 1, 256, 64, 1 }, 82).val);
                    b.hysteresis = DebugParam::get<Ranged<float>, UiSlider>(P_PROBE_HYSTERESIS, { 0.0f, 0.99f, 0.9f, 0.0f }, 83).val;
                    b.volumeUpdateFraction = DebugParam::get<Ranged<float>, UiSlider>(P_VOLUME_FRACTION, { 0.0f, 1.0f, 0.0625f, 0.0f }, 84).val;
                    if (b.updateFraction != now.updateFraction || b.raysPerProbe != now.raysPerProbe || b.hysteresis != now.hysteresis ||
                        b.volumeUpdateFraction != now.volumeUpdateFraction) {
                        probe.setBudget(b);
                    }
                }
                else {
                    for (const char* p : { P_PROBE_CELL, P_PROBE_FRACTION, P_PROBE_RAYS, P_PROBE_HYSTERESIS, P_VOLUME_FRACTION }) { DebugParam::drop(p); }
                }
                if (built.clusters) {
                    const int32_t tile = DebugParam::get<Ranged<int32_t>, UiSlider>(P_CLUSTER_TILE, { 16, 256, 64, 8 }, 60).val;
                    const int32_t slices = DebugParam::get<Ranged<int32_t>, UiSlider>(P_CLUSTER_SLICES, { 4, 64, 24, 1 }, 61).val;
                    view.setLightClusterGrid(uint32_t(tile), uint32_t(slices), 0.1f, 1000.0f);
                }
                else {
                    DebugParam::drop(P_CLUSTER_TILE);
                    DebugParam::drop(P_CLUSTER_SLICES);
                }
            }

            /// 겹침 둘째 줄: "GPU 2.31 ms | gbuffer 0.80 · lighting 0.62 · …"(노드 줄만, 큰 순 다섯), 타일이면 「타일 — 참고」, 못 재면 까닭.
            static String gpuOverlayLine() {
                const GpuProfile p = Context::gpuProfile();
                char buf[256];
                if (p.reason == GfxReason::GPU_PROFILE_DISABLED) { return String("GPU 측정 꺼짐 (Debug Parameter GPU/측정)"); }
                if (p.reason != GfxReason::NONE) {
                    std::snprintf(buf, sizeof(buf), "GPU 없음 (까닭 %u)", unsigned(p.reason));
                    return String(buf);
                }
                const GpuProfileEntry* top[5] = {};
                float total = 0;
                for (const GpuProfileEntry& e : p.entries) {
                    if (e.scope) { continue; }
                    total += e.averageMs;
                    for (uint32_t k = 0; k < 5; ++k) {   // 큰 순 다섯 칸에 끼워 넣기
                        if (top[k] && top[k]->averageMs >= e.averageMs) { continue; }
                        for (uint32_t m = 4; m > k; --m) { top[m] = top[m - 1]; }
                        top[k] = &e;
                        break;
                    }
                }
                int n = std::snprintf(buf, sizeof(buf), "GPU %.2f ms%s |", double(total), p.tiled ? " (타일 — 참고)" : "");
                for (uint32_t k = 0; k < 5 && top[k] && n > 0 && size_t(n) < sizeof(buf); ++k) {
                    n += std::snprintf(buf + n, sizeof(buf) - size_t(n), "%s %s %.2f", k ? " ·" : "", top[k]->name, double(top[k]->averageMs));
                }
                return String(buf);
            }

            void updateOverlay() {
                // 한 줄: 백엔드·해상도·vsync | fps·평균 프레임 시간(대기 뺌)·대기·최대·백분위 90·99(최근 1 초 창)·펜스(잰 백엔드만) | 길
                const FrameStats fs = Context::frameStats();
                char fence[48] = "";
                if (fs.fenceWaitTime.nanoseconds() >= 0) { std::snprintf(fence, sizeof(fence), ", fence %.2f", fs.fenceWaitTime.nanoseconds() / 1e6); }
                char path[256];
                std::snprintf(path, sizeof(path), "%s %s %s%s%s%s%s", built.render == LabRender::DEFERRED ? "deferred" : "forward", built.output == LabOutput::HDR ? "HDR" : "TONEMAPPED", nameOf(built.shadow),
                    built.clusters ? " forward+" : "", built.msaa != LabMsaa::OFF ? (built.msaa == LabMsaa::X2 ? " MSAAx2" : built.msaa == LabMsaa::X4 ? " MSAAx4" : " MSAAx8") : "",
                    built.taa ? " TAA" : "", builtOk ? "" : " (세우지 못함 — 로그)");
                char extra[64];
                std::snprintf(extra, sizeof(extra), "%s%s%s%s", built.ao ? " AO" : "", built.ssr ? " SSR" : "", built.contact ? " contact" : "", built.probes ? " probes" : "");
                std::strncat(path, extra, sizeof(path) - std::strlen(path) - 1);
                if (viewMode != LabView::FINAL) {
                    const auto vn = magic_enum::enum_name(viewMode);
                    char vb[96];
                    std::snprintf(vb, sizeof(vb), " | view %.*s%s", int(vn.size()), vn.data(), showMissing ? " (이 길에 없음)" : "");
                    std::strncat(path, vb, sizeof(path) - std::strlen(path) - 1);
                }
                if (motionOn) { std::strncat(path, paused ? " | motion paused" : " | motion", sizeof(path) - std::strlen(path) - 1); }
                char line[400];
                std::snprintf(line, sizeof(line), "%s %ux%u vsync %s | %.1f fps %.2f ms (wait %.2f, max %.2f, p90 %.2f, p99 %.2f%s) | %s",
                    backendName(), built.width, built.height, vsync ? "on" : "off", fs.fps, fs.frameTime.nanoseconds() / 1e6, fs.waitTime.nanoseconds() / 1e6,
                    fs.maxFrameTime.nanoseconds() / 1e6, fs.p90FrameTime.nanoseconds() / 1e6, fs.p99FrameTime.nanoseconds() / 1e6, fence, path);
                // 둘째 줄: GPU 합계 + 큰 순 노드 다섯(spec-29 GT ④a — 전부는 Debug Parameter 「GPU」 표). fps 쯤이 1 초라 프레임 수로 거름
                const int64_t frameNow = Context::frameSN;
                if (frameNow - gpuLineFrame >= int64_t(fs.fps > 1 ? fs.fps : 60)) {
                    gpuLineFrame = frameNow;
                    gpuLine = gpuOverlayLine();
                }
                std::strncat(line, "\n", sizeof(line) - std::strlen(line) - 1);
                std::strncat(line, gpuLine.cStr(), sizeof(line) - std::strlen(line) - 1);
                if (overlayText.view() != StringView(line)) {
                    overlayText = line;
                    overlay->setText(overlayText.view());
                }
            }

            void update(Duration) override {
                if (failed) { return; }
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[lightlab]", gArgs.error);
                        gExit = 1;
                        failed = true;
                        w.close();
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }   // WebGPU 는 장치가 비동기로 옴(④c)
                    if (!setup()) { return; }
                    ready = true;
                }
                for (size_t i = 0; i < retired.size();) {
                    if (--retired[i].ticks == 0) { retired.erase(retired.begin() + i); }
                    else { ++i; }
                }
                // 크기: 화면 패스를 한 번 그린 뒤엔 그 크기, 그 전엔 창 크기
                uint32_t pw = recordWidth, ph = recordHeight;
                if (pw == 0 || ph == 0) {
                    int iw = 0, ih = 0;
                    w.getSize(&iw, &ih);
                    pw = uint32_t(iw > 0 ? iw : 0);
                    ph = uint32_t(ih > 0 ? ih : 0);
                }
                if (pw == 0 || ph == 0) { return; }
                cameraParams();
                captureParam();
                if (gArgs.cycle > 0 && !cycleStep(pw, ph, w)) { return; }
                // 길: 원하는 꼴 → 잠금 → 바뀌었으면 다시 세움(프레임 맨 앞 — Debug Parameter 반영 뒤)
                const PathConfig want = readSwitches(pw, ph);
                applyLocks(want);
                if (want != built) {
                    if (allowed(want)) {
                        const bool ok = rebuild(want);
                        LOGWITH("[lightlab] path", ok ? "built" : "FAILED", want.render == LabRender::DEFERRED ? "deferred" : "forward", want.output == LabOutput::HDR ? "HDR" : "TONEMAPPED", nameOf(want.shadow),
                                "clusters", want.clusters, "msaa", samplesOf(want.msaa), "taa", want.taa, "ao", want.ao, "ssr", want.ssr,
                                "contact", want.contact, "probes", want.probes, "cell", cellOf(want.cell), "cascades", want.cascades,
                                "size", want.width, want.height);
                    }
                    else if (want.width != built.width || want.height != built.height || !builtOk) {
                        // 크기만 바뀌었는데 원하는 꼴이 막힌 조합이면(코드 request 등) 지금 꼴을 새 크기로
                        PathConfig keep = built;
                        keep.width = pw;
                        keep.height = ph;
                        if (keep != built) { rebuild(keep); }
                    }
                }
                const TimePoint now = TimePoint::now();
                float seconds = float((now - lastTick).nanoseconds() / 1e9);
                lastTick = now;
                if (seconds > 0.1f) { seconds = 0.1f; }
                knobs();
                motion(seconds);
                viewMode = DebugParam::get<LabView, UiDropdown>(P_VIEW, LabView::FINAL, 90);
                for (uint32_t v = 1; v <= uint32_t(LabView::PROBE_IRRADIANCE); ++v) {
                    const char* why = viewWhy(LabView(v));
                    if (why) { DebugParam::lockOption(P_VIEW, LabView(v), why); }
                    else { DebugParam::unlockOption(P_VIEW, LabView(v)); }
                }
                if (viewMode != LabView::DEPTH_PYRAMID) { DebugParam::drop(P_LEVEL); }
                if (viewMode != LabView::CONTACT && viewMode != LabView::RAY_MASK) { DebugParam::drop(P_LIGHT); }
                prepareShow();
                cameraInput(w, seconds);
                touchInput(w, seconds);
                camera.apply(&cameraT);
                if (builtOk && built.shadow == LabShadow::SHADOW_MAP) { cascades(); }
                if (builtOk && built.taa) { tone.setSource(&taa.output()); }   // 이번 실행이 그릴 TAA 결과(번갈아)
                updateOverlay();
                gpuParams.update();
                paramView.update();
                {
                    // UI 루트는 안전 영역(spec-35 SA — android 상태바·내비 바·컷아웃을 피함, PC·웹은 창 전체). 창 px 라 화면 패스 크기로 비율을 맞춤.
                    int ww = 0, wh = 0, sx = 0, sy = 0, sw = 0, sh = 0;
                    w.getSize(&ww, &wh);
                    w.getSafeArea(&sx, &sy, &sw, &sh);
                    if (ww > 0 && wh > 0 && sw > 0 && sh > 0) {
                        const float kx = float(pw) / float(ww), ky = float(ph) / float(wh);
                        root.setTarget(ui::Rect{ float(sx) * kx, float(sy) * ky, float(sw) * kx, float(sh) * ky });
                    }
                    else { root.setTarget(ui::Rect{ 0, 0, float(pw), float(ph) }); }
                }
                root.update();
                input.feed(w);
                root.update();
                root.buildDrawList(&list);
                ++frame;
                if (gArgs.frames > 0 && frame >= gArgs.frames) {
                    LOGWITH("[lightlab] frames", frame, "backend", backendName(), "alerts", debugAlertCount());
                    w.close();
                }
            }

            /// 길 순회 한 걸음(축 8 — 고를 수 있는 모든 조합을 한 번씩 세워 봄). 스위치는 손과 같은 길(request → 프레임 맨 앞 반영)로 바꾸고,
            /// 조합마다 N 프레임 뒤 세워졌는지(builtOk·꼴 같음) 봅니다. 막힌 조합(allowed 거짓 — UI 가 잠금)은 세지 않고 셉니다.
            /// 다 돌면 결과를 남기고 창을 닫습니다(못 세운 조합·디버그 알림이 있으면 종료 코드 1). false 면 이 프레임은 그만.
            /// 재기 판 줄(spec-29 GT ⑤a). 머리 "[gpu-cycle] <번호> <길> | fps … cpu_ms … p90 … p99 … | reason <N> tiled <0|1> ok <0|1>",
            /// 노드·구간마다 "[gpu-cycle-node] <번호>\t<이름>\t<avg>\t<last>\t<samples>\t<statsReason>\t<통계 다섯>". 값은 최근 1 초 창
            /// (같은 이름이 한 프레임에 여럿이면 avg 는 한 번 값 — 프레임당은 avg × samples / (fps × 1 초)).
            void printCycleGpu(bool ok) const {
                const FrameStats fs = Context::frameStats();
                const GpuProfile p = Context::gpuProfile();
                const PathConfig& c = cycleWant;
                YR_LOG("[gpu-cycle] %u %s %s %s clusters %d msaa %u taa %d ao %d ssr %d contact %d probes %d | fps %.1f cpu_ms %.3f p90 %.3f p99 %.3f | reason %u tiled %d ok %d | clock %.0f mem %.0f clock_reason %u\n",
                       cycleIndex, c.render == LabRender::DEFERRED ? "DEFERRED" : "FORWARD", c.output == LabOutput::HDR ? "HDR" : "TONEMAPPED", nameOf(c.shadow),
                       c.clusters ? 1 : 0, samplesOf(c.msaa), c.taa ? 1 : 0, c.ao ? 1 : 0, c.ssr ? 1 : 0, c.contact ? 1 : 0, c.probes ? 1 : 0, double(fs.fps),
                       fs.frameTime.nanoseconds() / 1e6, fs.p90FrameTime.nanoseconds() / 1e6, fs.p99FrameTime.nanoseconds() / 1e6, unsigned(p.reason), p.tiled ? 1 : 0, ok ? 1 : 0,
                       double(p.gpuClockMHz), double(p.memoryClockMHz), unsigned(p.clockReason));
                for (const GpuProfileEntry& e : p.entries) {
                    YR_LOG("[gpu-cycle-node] %u\t%s\t%.6f\t%.6f\t%u\t%u\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\n", cycleIndex, e.name, double(e.averageMs), double(e.lastMs),
                           e.samples, e.statsReason, e.vertexInvocations, e.fragmentInvocations, e.computeInvocations, e.clippingInputPrimitives, e.clippingOutputPrimitives);
                }
            }

            bool cycleStep(uint32_t pw, uint32_t ph, Window& w) {
                constexpr uint32_t COUNT = 2 * 4 * 2 * 4 * 2 * 16 * 2;   // 출력 × 그림자 × 클러스터 × MSAA × TAA × (AO·SSR·접촉·프로브) × 렌더 길
                auto combo = [&](uint32_t i) {
                    PathConfig c;
                    c.output = LabOutput(i % 2); i /= 2;
                    c.shadow = LabShadow(i % 4); i /= 4;
                    c.clusters = (i % 2) != 0; i /= 2;
                    c.msaa = LabMsaa(i % 4); i /= 4;
                    c.taa = (i % 2) != 0; i /= 2;
                    c.ao = (i & 1) != 0;
                    c.ssr = (i & 2) != 0;
                    c.contact = (i & 4) != 0;
                    c.probes = (i & 8) != 0; i /= 16;
                    c.render = LabRender(i % 2);
                    c.probeCell = built.probeCell;
                    c.cell = built.cell;
                    c.cascades = built.cascades;
                    c.width = pw;
                    c.height = ph;
                    return c;
                };
                if (!cycleStarted) {
                    const GfxReason r = Context::gpuProfile().reason;
                    cycleMeasure = r != GfxReason::GPU_PROFILE_DISABLED && r != GfxReason::GPU_PROFILE_BUILD_OFF;
                    if (cycleMeasure) { LOGWITH("[lightlab] cycle measures GPU: warm", gArgs.cycle, "frames + 1.1 s per path, vsync as set"); }
                }
                if (cycleStarted && ++cycleFrame < gArgs.cycle) { return true; }
                if (cycleStarted && cycleMeasure) {   // 데움 뒤 1.1 초(창 1 초 + 늦게 읽기 몫)
                    const TimePoint now = TimePoint::now();
                    if (cycleFrame == gArgs.cycle) { cycleWarmEnd = now; }
                    if (now - cycleWarmEnd < Duration::ms(1100)) { return true; }
                }
                if (cycleStarted) {
                    // 지난 조합 판정
                    PathConfig got = built;
                    got.cell = cycleWant.cell;
                    got.cascades = cycleWant.cascades;
                    // 세워졌고, 고른 버퍼 보기가 이 길에 있으면 실제로 그릴 수 있어야 함(③)
                    const bool viewOk = viewWhy(viewMode) != nullptr || viewMode == LabView::FINAL || showUse != nullptr;
                    const bool ok = builtOk && got == cycleWant && viewOk;
                    if (cycleMeasure) { printCycleGpu(ok); }
                    if (ok && showUse) { ++cycleViewsDrawn; }
                    if (ok) { ++cycleBuilt; }
                    else {
                        ++cycleFailed;
                        LOGERROR("[lightlab] cycle FAILED", cycleIndex, "view", uint32_t(viewMode), "viewOk", viewOk, cycleWant.output == LabOutput::HDR ? "HDR" : "TONEMAPPED", nameOf(cycleWant.shadow),
                                 "clusters", cycleWant.clusters, "msaa", samplesOf(cycleWant.msaa), "taa", cycleWant.taa);
                    }
                    ++cycleIndex;
                }
                cycleStarted = true;
                cycleFrame = 0;
                while (cycleIndex < COUNT && !allowed(combo(cycleIndex))) {
                    const PathConfig b = combo(cycleIndex);
                    LOGWITH("[lightlab] cycle blocked", cycleIndex, b.output == LabOutput::HDR ? "HDR" : "TONEMAPPED", nameOf(b.shadow), "clusters", b.clusters,
                            "msaa", samplesOf(b.msaa), "taa", b.taa);
                    ++cycleBlocked;
                    ++cycleIndex;
                }
                if (cycleIndex >= COUNT) {
                    const uint32_t alerts = debugAlertCount();
                    LOGWITH("[lightlab] cycle done: built", cycleBuilt, "views drawn", cycleViewsDrawn, "failed", cycleFailed, "blocked", cycleBlocked, "alerts", alerts, "backend", backendName());
                    if (cycleFailed > 0 || alerts > 0) { gExit = 1; }
                    failed = true;   // 더 돌지 않음
                    w.close();
                    return false;
                }
                cycleWant = combo(cycleIndex);
                // 버퍼 보기는 조합마다 하나씩 돌아가며(③), 움직임은 켠 채 — 재기 판은 최종 그림·움직임 끔(고정)
                DebugParam::request<LabView>(P_VIEW, cycleMeasure ? LabView::FINAL : LabView(cycleViewTurn++ % (uint32_t(LabView::PROBE_IRRADIANCE) + 1)));
                if (!cycleMotionSet && !cycleMeasure) {
                    DebugParam::request<bool>(P_MOTION, true);
                    cycleMotionSet = true;
                }
                DebugParam::request<LabRender>(P_RENDER, cycleWant.render);
                DebugParam::request<LabOutput>(P_OUTPUT, cycleWant.output);
                DebugParam::request<LabShadow>(P_SHADOW, cycleWant.shadow);
                DebugParam::request<bool>(P_CLUSTERS, cycleWant.clusters);
                DebugParam::request<LabMsaa>(P_MSAA, cycleWant.msaa);
                DebugParam::request<bool>(P_TAA, cycleWant.taa);
                DebugParam::request<bool>(P_AO, cycleWant.ao);
                DebugParam::request<bool>(P_SSR, cycleWant.ssr);
                DebugParam::request<bool>(P_CONTACT, cycleWant.contact);
                DebugParam::request<bool>(P_PROBES, cycleWant.probes);
                return true;
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                if (viewOnPresent) {
                    // 화면 패스 꼴(깊이)이 바뀐 첫 프레임은 아직 옛 꼴일 수 있음 — 깊이가 있을 때만 장면
                    if (pass.targetLayout().depthStencil != TextureFormat::NONE) { view.record(pass); }
                }
                else if (!showUse && !showMissing) { tone.record(pass); }
                if (showUse && pass.targetLayout() == showLayout) {
                    // 중간 버퍼 보기(③): 장면 위를 덮음(TONEMAPPED forward 는 장면을 그린 뒤)
                    DrawItem d;
                    d.pipeline = showUse;
                    d.sets[0] = &showSet;
                    d.push = &showPush;
                    d.pushSize = sizeof(showPush);
                    d.count = 3;
                    pass.record(d);
                }
                renderer.record(pass, list);
            }
        };
    }

    WindowCreationOptions LightLab::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
#ifdef __EMSCRIPTEN__
        // 웹: URL 쿼리 yr_args 를 공백으로 잘라 argv 로(android 는 yr_entry_mobile.cpp 가 인텐트 yr_args 를 같은 꼴로 넘김)
        Array<String> words{ "yerm_lightlab" };
        if (char* query = yr_lightlab_query_args()) {
            const String q = query;
            std::free(query);
            size_t i = 0;
            while (i < q.size()) {
                while (i < q.size() && q[i] == ' ') { ++i; }
                size_t j = i;
                while (j < q.size() && q[j] != ' ') { ++j; }
                if (j > i) { words.pushBack(q.substr(i, j - i)); }
                i = j;
            }
        }
        Array<char*> av;
        for (String& w : words) { av.pushBack(&w[0]); }
        argc = int(av.size());
        argv = av.data();
#endif
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; }
            else if (s == "--size" && i + 1 < argc) {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(argv[++i], "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + argv[i]; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--cycle" && i + 1 < argc) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(argv[++i], &end, 10);
                if (end == argv[i] || *end || n < 2 || n > 1000) { a.error = String("bad --cycle ") + argv[i] + " (2..1000)"; }
                else { a.cycle = uint32_t(n); }
            }
            else if (s == "--frames" && i + 1 < argc) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(argv[++i], &end, 10);
                if (end == argv[i] || *end || n == 0 || n > 1000000) { a.error = String("bad --frames ") + argv[i]; }
                else { a.frames = uint32_t(n); }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "lightlab (%s)", backendName());
        return o;
    }

    void LightLab::start(int, char**) {
        new LabApp();   // 끝낼 때 스스로 지움
    }

    int LightLab::exitCode() {
        LOGWITH("[lightlab] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
