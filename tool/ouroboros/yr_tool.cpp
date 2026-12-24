#include "yr_tool.h"
#include "yr_tool_camera.h"
#include "yr_tool_command.h"
#include "yr_tool_game.h"
#include "yr_tool_export.h"
#include "yr_tool_gizmo.h"
#include "yr_tool_gizmo2d.h"
#include "yr_tool_idpass.h"
#include "yr_tool_inspector.h"
#include "yr_tool_log.h"
#include "yr_tool_mcp.h"
#include "yr_tool_overlay.h"
#include "yr_tool_pipe.h"
#include "yr_tool_project.h"
#include "yr_tool_request.h"
#include "yr_tool_selection.h"
#include "yr_tool_settings.h"
#include "yr_tool_stage.h"
#include "yr_tool_journal.h"
#include "yr_tool_titlebar.h"
#include "yr_tool_view.h"
#include "yr_tool_watch.h"
#include "ouroboros_ui_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/math/yr_projection.h"
#include "../../src/core/yr_model_asset.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_lit_asset.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/script/yr_script_runtime.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"
#include "../../src/ui/yr_ui_values.h"
#include "../../tests/gpu/yr_gputest_image.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <atomic>
#include <chrono>
#include "../../src/core/yr_mutex.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include "../../src/core/yr_unique_ptr.h"
#include <string>
#include <thread>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_function.h"
#include "../../src/core/yr_deque.h"
#include "../../src/core/yr_map.h"
#include "../../src/core/yr_pair.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    namespace {
        /// 뷰포트의 지우기 색(장이 없으면 이것만 그림 — StageView::CLEAR 와 같음).
        constexpr float VIEW_CLEAR[4] = { StageView::CLEAR[0], StageView::CLEAR[1], StageView::CLEAR[2], StageView::CLEAR[3] };
        /// 트리 끝 자리(Stage::insert·move 의 "넘으면 끝").
        constexpr uint32_t END = 0xFFFFFFFFu;
        constexpr int CHECK_TOLERANCE = 2;
        /// 가장자리를 끌어 크기를 바꾸는 띠(창 픽셀). 커서 모양은 엔진에 없어 바꾸지 않습니다.
        constexpr int EDGE_BAND = 6;

        struct Args {
            String project, settings, capture, stage, select;
            uint32_t width = 0, height = 0, frames = 3;
            /// --pick x,y(뷰포트 픽셀): 장을 연 뒤 그 픽셀을 눌러 고름(T3, T7 의 조작 꼴).
            bool pick = false;
            uint32_t pickX = 0, pickY = 0;
            /// CLI·MCP(T7): --batch <요청.jsonl | ->, --keep-going, --attach, --mcp.
            String batch;
            bool keepGoing = false, attach = false, mcp = false;
            /// --hidden: 보통 툴(파이프를 엶)을 숨긴 창으로(시험용 — --attach·바뀜 신호를 화면 없이 몰 때).
            bool hidden = false;
            /// 게임 내보내기(T8 P6): --export windows|android|web, --backend <b>, --out <폴더>(산출 자리 — 프로젝트 칸 export.folder 대신).
            String exportTarget, exportBackend, exportOut;
            String error;
        };
        Args gArgs;
        int gExit = 0;
        UniquePtr<Settings> gSettings;
        Array<String> gSettingsIssues;

        /// MCP 를 스스로 처리하는 툴(숨긴 창)의 자기 클라이언트 번호 표식(파이프 클라이언트 번호와 겹치지 않음).
        constexpr uint64_t LOCAL_CLIENT = 1ull << 62;

        class ToolApp final : public Updatee, public PassRecorder, public RequestHost {
        public:
            ToolApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                logs.install();
                settings = std::move(*gSettings);
                gSettings.reset();
                capture = !gArgs.capture.empty();
                // 숨긴 창(G8e): 캡처·--batch·스스로 처리하는 --mcp. 입력·설정 쓰기 없이 화면 밖 패스에 그림
                headless = capture || !gArgs.batch.empty() || gArgs.mcp || !gArgs.exportTarget.empty();
                width = headless ? (gArgs.width ? gArgs.width : 1280) : (gArgs.width ? gArgs.width : uint32_t(settings.width));
                height = headless ? (gArgs.height ? gArgs.height : 720) : (gArgs.height ? gArgs.height : uint32_t(settings.height));
                // 끝낼 때(창을 닫은 다음 tick, Graphics::free 전) 설정을 쓰고 GPU 자원을 놓습니다.
                Context::callOnTerminate([this] {
                    if (!headless && built) { saveSettings(); }
                    delete this;
                });
            }

            ~ToolApp() override {
                // 파이프·감시·MCP 스레드를 먼저(요청이 장을 만지지 않게)
                pipe.reset();
                watcher.stop();
                scriptWatchers.clear();
                {
                    LockGuard g(local.mutex);
                    local.closing = true;
                }
                local.cv.notifyAll();
                if (mcpThread.joinable()) {
                    if (mcpDone) { mcpThread.join(); }
                    else { mcpThread.detach(); }   // stdin 을 기다리는 중(프로세스가 끝남)
                }
                requests.reset();
                // 게임 빌드·게임 프로세스(작업 개체째). 올린 게임 DLL 은 내리지 않음(Manager 마무리가 이 뒤 — yr_tool_game.h)
                gameBuild.stop();
                exporter.cancel();
                download.stop();
                if (gameRunning) {
                    gameRun.stop();
                    GameModule::removeTemp(gameRun.pid());
                }
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                uiNode.reset();
                // 장(엔티티·등록표)을 먼저, 그다음 씬·보기
                inspector.bind(nullptr, nullptr);
                doc.reset();
                scripts.reset();   // 해석 단위 저장소는 장·등록표 뒤(호스트와 같은 차례)
                retired.clear();
                view.reset();
                logs.uninstall();
            }

            void record(RenderPass& pass) override {
                if (!headless && (pass.width() != width || pass.height() != height) && pass.width() && pass.height()) {
                    width = pass.width();
                    height = pass.height();
                }
                renderer.record(pass, list);
            }

        private:
            // ---- 상태 ----
            bool capture = false, headless = false, built = false, closed = false;
            uint32_t width = 0, height = 0, frame = 0;
            Settings settings;
            Project project;
            bool hasProject = false;
            LogBuffer logs;
            Array<LogBuffer::Line> drained;
            /// 패널에 넣은 로그 줄(테마를 바꿔 UI 를 다시 만들 때 되살림).
            Deque<LogBuffer::Line> history;
            /// 테마가 바뀌어 다음 tick 에 UI 를 다시 만듦.
            bool rebuildWanted = false;
            UniquePtr<AssetManager> assets;
            AssetRef<ui::Document> document;
            ui::Registry registry = ui::Registry::builtin();
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            UniquePtr<PresentGraph> present;
            UniquePtr<PassGraph> uiNode;
            CopyTarget captureTarget;
            uint32_t pendingReadback = 0;
            bool harnessFailed = false, checkFailed = false;
            // ---- 외부 요청(spec-17 T7): 큐 → 프레임 맨 앞(12-6)·파이프·배치·MCP ----
            RequestQueue queue;
            UniquePtr<Requests> requests;
            UniquePtr<PipeServer> pipe;
            /// 파이프 클라이언트 번호 → 출처(상태 표시줄 — 요청의 "from").
            Map<uint64_t, CommandSource> clientKinds;
            Array<String> batchLines;
            size_t batchNext = 0;
            bool batchWaiting = false, batchStopped = false;
            uint32_t batchFailures = 0;
            /// 스스로 처리하는 MCP: stdin 스레드가 자기 큐로 요청을 넣고 답을 기다림.
            std::thread mcpThread;
            std::atomic<bool> mcpDone{ false };
            struct LocalCalls {
                Mutex mutex;
                ConditionVariable cv;
                Map<uint64_t, String> replies;
                uint64_t next = 1;
                bool closing = false;
            } local;
            /// 요청이 기다리는 비동기 결과(장 열기·고르기·캡처).
            Function<void(bool, const String&)> stageReply;
            Function<void(Selection::Node)> pickReply;
            Function<void(bool, uint32_t, uint32_t, Array<uint8_t>)> captureReply;
            bool captureWanted = false;
            uint32_t capturePhase = 0;
            CopyTarget viewCopy;
            uint32_t viewCopyWidth = 0, viewCopyHeight = 0;
            /// 숨긴 창이 화면 밖 패스를 돌릴 남은 프레임(요청이 오면 채움 — 놀 때는 그리지 않음).
            uint32_t activity = 8;
            /// 알림 띠(덮지 않은 바깥 바뀜 등)와 상태 표시줄(붙은 클라이언트).
            String noticeText, shownExternal, shownNotice;
            /// 상태 표시줄의 프레임 통계(Context::frameStats — 0.5 초마다 고쳐 씀, 펜스 대기는 잰 백엔드만).
            String shownPerf;
            /// 상태 표시줄의 저널 줄 수(T6 P8)와 정리 권함 띠를 이미 보였는지(줄 수가 설정 아래로 내려가면 다시).
            String shownJournal;
            bool journalSuggested = false;
            /// 정리(T6 P5): 단추가 눌림, 저장 안 한 변경이 있어 한 번 더 누르기를 기다림.
            bool consolidateWanted = false, consolidateArmed = false;
            TimePoint perfNext{};
            // ---- 고쳐 쓰기(spec-17 T4): assets/ 감시 → 팩 다시 붙이기 → 다시 읽기(관리자) → 장 다시 놓기 ----
            AssetWatcher watcher;
            /// 감시가 내놓았는데 사람이 끄는 중이라 미룬 묶음.
            AssetWatcher::Batch watchPending;
            bool watchWaiting = false;
            /// 맞바꾼 애셋이 있어 장을 다시 놓을 것(이벤트 밖, 사람 끌기가 끝난 뒤).
            bool assetsSwapped = false;
            /// 다시 읽기 전에 메시 전체를 그리던 RenderItem 의 노드 경로(다시 놓을 때 first·count 를 빼 새 메시 전체로 — 장의 글은 그 칸을
            /// 지금 값으로 적으므로).
            Set<String> wholeRange;
            /// 상태 표시줄의 "Reloaded N"(잠깐)과 query.status 의 마지막 결과.
            String reloadShown;
            TimePoint reloadShownUntil{};
            Json lastReload;
            // ---- 게임 코드(spec-17 T5): 빌드(동적 꼴, P5)·게임 DLL 바꾸기(P4)·게임 띄우기(P6) ----
            GameModule game;
            GameBuild gameBuild;
            ChildProcess gameRun;
            bool building = false, gameRunning = false, buildWanted = false, runWanted = false, stopWanted = false;
            /// 저장 안 한 변경이 있어 한 번 물은 빌드(다시 누르면 저장하고 빌드 — 빌드가 끝난 DLL 을 미뤘으면 gameBuiltDll 로 바로 바꿈).
            bool buildArmed = false;
            String gameBuiltDll;
            /// 게임 DLL 바꾸기: 장을 닫은 뒤 수거를 기다리는 남은 tick, 올릴 DLL(빈 글이면 내리기만), 다시 열 장.
            bool gameSwapping = false;
            uint32_t gameSwapWait = 0;
            String gameSwapDll, gameSwapStage;
            /// query.status 의 "game"."build"(마지막 빌드: result·detail·at).
            Json lastBuild;
            Array<String> gameLines;
            /// Game 탭에 넣은 줄(UI 를 다시 만들 때 되살림).
            Deque<String> gameHistory;
            LogList* gameLogList = nullptr;
            // ---- 게임 내보내기(spec-17 T8): 사슬(P1)·Export 창(P6)·CLI --export ----
            ExportChain exporter;
            bool exportWanted = false, exporting = false, exportFailed = false;
            ExportChain::Step exportShownStep = ExportChain::Step::DONE;
            /// Export 창: 대상(0 Windows, 1 android, 2 web)·백엔드, 내려받기 명령줄을 보였음(「Run download」가 돎)·그 프로세스.
            uint32_t exportTargetIndex = 0;
            String exportBackendPick;
            /// MCP·파이프 op.export(앱 요청 E20): 요청한 백엔드(비면 기본), 끝나면 부를 것, 모은 단계 줄, 내보낸 폴더.
            String exportBackendAsked;
            Function<void(bool, Json, const String&)> exportDone;
            Json exportSteps = Json::array();
            String exportDirNow;
            bool downloadArmed = false, downloadRunning = false;
            ChildProcess download;
            ui::Dropdown* exportTargetList = nullptr;
            ui::Dropdown* exportBackendList = nullptr;
            ui::Text* exportStatus = nullptr;
            ui::Text* exportCommand = nullptr;
            /// 대상이 바뀌어 감지·글을 다시(다음 tick).
            bool exportPanelDirty = true;
            // ---- 성분 ----
            ui::Element* dock = nullptr;
            ui::Element* holder = nullptr;
            ui::TextField* pathField = nullptr;
            ui::Dropdown* recentList = nullptr;
            ui::Dropdown* themeList = nullptr;
            ui::Text* projectName = nullptr;
            ui::Viewport* viewport = nullptr;
            LogList* logList = nullptr;
            ui::Check* logChecks[3] = {};
            TitleBar* titleBar = nullptr;
            // ---- 장 편집(spec-17 T2): 뷰포트 렌더러·편집 중 장·인스펙터. GPU 를 쓰므로 setup 에서 만듦 ----
            UniquePtr<StageView> view;
            /// 해석 단위(spec-51 「JR 남은 것」 2): 프로젝트의 interpreted 단위를 doc 의 등록표에 올림(loadScripts). 등록표를 새로 지으면
            /// (resetParts) 다시 실음. 프로젝트에 해석 단위가 없으면 비어 있음. doc 보다 오래 삶(소멸자가 doc 다음에 지움).
            UniquePtr<ScriptRuntime> scripts;
            /// 해석 단위 폴더마다 .yrs 감시(설정 hotReload, 숨기지 않은 툴) → ScriptRuntime::reload.
            Array<UniquePtr<AssetWatcher>> scriptWatchers;
            /// 감시가 내놓았는데 사람이 끄는 중이라 미룬 .yrs(절대 경로).
            Array<String> scriptsPending;
            UniquePtr<StageDoc> doc;
            Inspector inspector;
            AssetRef<PipelineDescriptor> litDescriptor;
            /// 바꾼 뷰포트 노드(몇 tick 뒤에 놓음 — 앞 프레임이 아직 쓸 수 있음).
            Array<Pair<uint32_t, UniquePtr<PassGraph>>> retired;
            uint32_t ticks = 0;
            ui::TreeView* tree = nullptr;
            /// 트리 바로가기 메뉴(R3)와 그것을 연 노드(빈 곳이면 menuNode false).
            ui::ContextMenu* menu = nullptr;
            bool menuNode = false;
            uint64_t menuId = 0;
            ui::Dropdown* stageList = nullptr;
            ui::TextField* stagePath = nullptr;
            Array<String> stageFiles;
            /// 트리 항목 번호 → 노드(범위, 번호). 펼친 노드는 다시 지어도 펼침.
            Array<Selection::Node> treeNodes;
            Set<Selection::Node> expandedNodes;
            /// 트리와 뷰포트가 함께 쓰는 선택(T3 P3).
            Selection selection;
            // ---- 뷰포트(spec-17 T3): 툴 카메라·기즈모·고르기(ID 패스)·윤곽(가림 패스)·겹그리기 ----
            ToolCamera camera;
            /// "Stage camera": 장의 첫 Camera 로 봄(툴 카메라 조작 꺼짐).
            bool stageCamera = false;
            /// 카메라를 움직임(버튼을 다 놓으면 설정에 적음).
            bool cameraDirty = false, frameWanted = false;
            Gizmo gizmo;
            /// 지난 프레임의 보기(이벤트가 광선을 셈) — 장이 그려질 때만 유효.
            GizmoView gizmoView;
            bool viewValid = false, gizmoShown = false;
            IdPass pickPass, maskPass;
            ViewOverlay overlay;
            enum class ViewDrag : uint8_t { NONE, ORBIT, PAN, DOLLY, FLY, GIZMO, PAN2D, GIZMO2D };
            ViewDrag viewDrag = ViewDrag::NONE;
            int64_t dragPointer = 0;
            vec2 dragLast{ 0, 0 };
            /// 기즈모 끌기의 노드(번호·시작 지역 값·부모 전역).
            struct GizmoNode {
                uint64_t id;
                Gizmo::Local start;
                cmat4 parent;
            };
            Array<GizmoNode> gizmoNodes;
            bool gizmoMoved = false;
            // ---- 2D 보기(spec-53 J2D-5): 툴 2D 카메라·2D 기즈모·CPU 고르기 ----
            bool view2d = false;
            ToolCamera2D camera2d;
            /// camera2d 를 장 카메라에서 처음 맞춘 장(다른 장이면 다시 맞춤).
            String camera2dStage;
            Gizmo2D gizmo2d;
            GizmoView2D gizmoView2d;
            bool view2dValid = false, gizmo2dShown = false;
            /// 2D 끌기의 노드(번호·시작 Transform2D 값·부모 전역).
            struct Gizmo2DNode {
                uint64_t id;
                Gizmo2D::Local start;
                Affine2D parent;
            };
            Array<Gizmo2DNode> gizmo2dNodes;
            /// 2D 끌기가 고칠 수 있는 칸의 시작 값(놓을 때 바뀐 것만 명령으로).
            struct Gizmo2DField {
                uint64_t id;
                const char* part;
                const char* field;
                StageValue before;
            };
            Array<Gizmo2DField> gizmo2dFields;
            /// 피벗 끌기: 노드·부품·시작 pivot·크기·노드 전역·부모 전역.
            uint64_t pivot2dId = 0;
            const char* pivot2dPart = nullptr;
            vec2 pivot2dStart{ 0, 0 }, pivot2dSize{ 0, 0 };
            Affine2D pivot2dGlobal, pivot2dParent;
            /// 고르기: 요청(픽셀·수식키) → 1 = 이번 프레임에 그림·복사 → 2 = 읽기 기다림.
            bool pickWanted = false, pickCtrl = false, pickShift = false, pickAlt = false;
            vec2 pickPixel{ 0, 0 };
            uint32_t pickPhase = 0;
            /// 캡처의 --pick 결과가 왔는가.
            bool pickDone = false;
            float outlineColor[4] = { 1.0f, 0.6f, 0.0f, 1.0f };
            TimePoint lastTick = TimePoint::now();
            /// 다음 tick 에 할 일(이벤트 안에서 트리·인스펙터를 다시 짓지 않게 모음).
            bool treeDirty = false, inspectorDirty = false, expandAll = false, addWanted = false, removeWanted = false;
            String stageWanted;
            /// stageWanted 가 켤 때 되살리는 마지막 장인지(못 열면 알림 "Reopen failed").
            bool stageRestoring = false;
            bool stageCreate = false;
            /// 저장하지 않은 장을 버리고 다른 장을 열려면 같은 요청을 한 번 더(그 경로).
            String discardArmed;
            /// 트리 끌어 놓기(놓인 항목 -1 = 맨 위 끝, 자리, 끈 항목).
            bool moveWanted = false;
            int64_t moveTarget = -1;
            ui::DropPlace movePlace = ui::DropPlace::NONE;
            uint32_t moveSource = 0;
            String shownTitle;
            // ---- 창 꼴(spec-18 Y): 테두리 없는 창을 툴이 끌어 옮기고 크기를 바꿈 ----
            WindowDrag drag;
            WindowDrag::Rect applied{};
            /// 최대화된 창의 제목 표시줄을 누름(움직이면 되돌리고 끌기로 — 커서가 잡은 자리를 비율로 둠).
            bool restoreDragArmed = false;
            int armX = 0, armY = 0;
            float armRatio = 0.5f;
            int armGrabY = 0;

            void fail(const char* what) {
                LOGERROR("[tool] FAIL", what);
                harnessFailed = true;
            }

            void close() {
                gExit = harnessFailed ? 1 : checkFailed ? 2 : 0;
                // CLI·MCP(T7): 0 모두 성공, 1 요청 실패 있음, 2 명령줄·시작 오류
                if (!gArgs.batch.empty() || gArgs.mcp) { gExit = harnessFailed ? 2 : batchFailures ? 1 : 0; }
                if (!gArgs.exportTarget.empty()) { gExit = harnessFailed ? 2 : exportFailed ? 1 : 0; }
                if (capture) { YR_LOG("[tool] capture backend=%s size=%ux%u exit=%d\n", backendName(), width, height, gExit); }
                closed = true;
                Window::getMainWindow().close();
            }

            void update(Duration) override {
                if (closed) { return; }
                if (!built) {
                    built = true;
                    if (!gArgs.error.empty()) { fail(gArgs.error.cStr()); close(); return; }
                    if (!setup()) { close(); return; }
                }
                // 로그 줄을 패널로
                drained.clear();
                logs.drain(&drained);
                if (rebuildWanted) {
                    rebuildWanted = false;
                    saveSettings();   // 지금 배치를 읽어 두고(새 UI 가 씀) 테마를 씀
                    if (!buildUi()) { close(); return; }
                }
                if (!capture) {
                    for (LogBuffer::Line& l : drained) {
                        logList->append(l.level, l.text);
                        history.pushBack(std::move(l));
                        if (history.size() > LogList::MAX_LINES) { history.popFront(); }
                    }
                }

                root.setTarget(ui::Rect{ 0, 0, float(width), float(height) });
                root.update();
                if (!headless) {
                    // 창 끌기를 먼저 봄: 끄는 동안(과 시작한 프레임)은 UI 에 입력을 주지 않음
                    if (!windowFrame()) { input.feed(Window::getMainWindow()); }
                    root.update();
                    // 커서 모양: 가장자리 크기 바꾸기(끄는 중 또는 띠 위) > UI 가 원하는 것(엔진은 알려 주기만 — 놓는 것은 툴)
                    Window& w = Window::getMainWindow();
                    uint8_t edge = drag.active() && drag.mode() != WindowDrag::MOVE ? drag.mode() : WindowDrag::NONE;
                    if (!drag.active() && !restoreDragArmed && !w.isMaximized() && !w.isFullscreenWindow()) {
                        int ex = 0, ey = 0, ew = 0, eh = 0;
                        if (w.getPosition(&ex, &ey)) {
                            w.getSize(&ew, &eh);
                            const vec2 c = w.cursorPos();
                            edge = WindowDrag::edgeAt(int(std::floor(c.x)), int(std::floor(c.y)), ew, eh, EDGE_BAND);
                        }
                    }
                    CursorShape shape = root.wantedCursor();
                    const bool horizontal = (edge & (WindowDrag::LEFT | WindowDrag::RIGHT)) != 0, vertical = (edge & (WindowDrag::TOP | WindowDrag::BOTTOM)) != 0;
                    if (horizontal && vertical) {
                        const bool main = ((edge & WindowDrag::LEFT) != 0) == ((edge & WindowDrag::TOP) != 0);   // 왼쪽 위·오른쪽 아래
                        shape = main ? CursorShape::RESIZE_NWSE : CursorShape::RESIZE_NESW;
                    }
                    else if (horizontal) { shape = CursorShape::RESIZE_EW; }
                    else if (vertical) { shape = CursorShape::RESIZE_NS; }
                    w.setCursor(shape);
                }
                ++ticks;
                for (size_t i = retired.size(); i-- > 0;) {
                    if (ticks >= retired[i].first) { retired.erase(retired.begin() + ptrdiff_t(i)); }
                }

                // ---- 외부 요청(spec-17 T7): 받은 것을 프레임 맨 앞에서(12-6 — 편집은 이 스레드만) ----
                if (requests) {
                    const auto now = TimePoint::now();
                    Array<RequestQueue::Item> items;
                    queue.drain(&items);
                    for (RequestQueue::Item& item : items) {
                        activity = yr::max(activity, 8u);
                        const uint64_t client = item.client;
                        if (client & LOCAL_CLIENT) {
                            // 스스로 처리하는 MCP: 답을 기다리는 stdin 스레드에
                            requests->submit(std::move(item.line), CommandSource::MCP, item.arrived, [this, client](const Reply& r) {
                                {
                                    LockGuard g(local.mutex);
                                    local.replies[client] = r.toJson();
                                }
                                local.cv.notifyAll();
                            });
                            continue;
                        }
                        // 파이프 클라이언트: 출처는 요청의 "from"(상태 표시줄)
                        const Json j = Json::parse(item.line.data(), item.line.size());
                        if (j.isObject() && j.contains("from") && j["from"] == "mcp") { clientKinds[client] = CommandSource::MCP; }
                        else if (!clientKinds.contains(client)) { clientKinds[client] = CommandSource::CLI; }
                        requests->submit(std::move(item.line), item.source, item.arrived, [this, client](const Reply& r) {
                            if (pipe) { pipe->send(client, r.toJson()); }
                        });
                    }
                    // --batch: 장(--stage)을 연 뒤 한 줄씩 — 앞 줄의 답이 온 뒤 다음 줄
                    if (!gArgs.batch.empty() && stageWanted.empty() && !harnessFailed && !batchWaiting && !batchStopped) {
                        while (batchNext < batchLines.size() && batchLines[batchNext].findFirstNotOf(" \t\r") == String::NPOS) { ++batchNext; }
                        if (batchNext < batchLines.size()) {
                            batchWaiting = true;
                            requests->submit(batchLines[batchNext++].clone(), CommandSource::CLI
, now, [this](const Reply& r) {
                                ResultOut::write(r.toJson());
                                batchWaiting = false;
                                if (!r.ok) {
                                    ++batchFailures;
                                    if (!gArgs.keepGoing) { batchStopped = true; }
                                }
                            });
                        }
                    }
                    requests->pump(now);
                }
                // ---- 고쳐 쓰기(spec-17 T4): 감시 묶음(사람 끌기 중이면 미룸) → 다시 붙이기·다시 읽기, 맞바꾼 뒤 장 다시 놓기 ----
                {
                    AssetWatcher::Batch b;
                    if (watcher.running() && watcher.drain(&b)) {
                        for (String& p : b.packs) {
                            if (yr::find(watchPending.packs.begin(), watchPending.packs.end(), p) == watchPending.packs.end()) { watchPending.packs.pushBack(std::move(p)); }
                        }
                        for (const String& f : b.later) {
                            const String ext = f.size() > 6 ? f.substr(f.rfind('.')) : String();
                            const char* what = ext == ".yrstage" ? "stage" : ext == ".yrsh" ? "shader" : "pipeline";
                            LOGWITH("[tool]", f, "changed:", what, "reload comes later");
                            noticeText = f + " changed: " + what + " reload comes later";
                        }
                        watchPending.overflow = watchPending.overflow || b.overflow;
                        watchWaiting = watchWaiting || !watchPending.packs.empty() || watchPending.overflow;
                    }
                    // 해석 단위 원본(spec-51 「JR 남은 것」 2): 바뀐 .yrs 가 든 단위마다 폴더 원본을 다시 읽어 reload(실패면 옛 판 + 알림)
                    for (UniquePtr<AssetWatcher>& w : scriptWatchers) {
                        AssetWatcher::Batch sb;
                        if (!w->drain(&sb)) { continue; }
                        if (sb.overflow && sb.scripts.empty()) { sb.scripts.pushBack(w->folder().clone()); }
                        for (String& f : sb.scripts) {
                            if (yr::find(scriptsPending.begin(), scriptsPending.end(), f) == scriptsPending.end()) { scriptsPending.pushBack(std::move(f)); }
                        }
                    }
                    if (!scriptsPending.empty() && !humanEditing() && doc && scripts && !gameSwapping) {
                        const Array<String> changed = std::move(scriptsPending);
                        scriptsPending = Array<String>();
                        reloadScripts(changed);
                    }
                    if (watchWaiting && !humanEditing() && doc) {
                        watchWaiting = false;
                        const Array<String> packs = watchPending.overflow ? Array<String>() : std::move(watchPending.packs);
                        watchPending = AssetWatcher::Batch();
                        reloadAssets(packs, [](Json) {});
                    }
                    if (assetsSwapped && !humanEditing() && doc && doc->isOpen()) {
                        // 장을 지금 글로 다시 놓음(번호 그대로 — 기록의 명령이 그대로 찾음, 되돌리기에는 경계만)
                        assetsSwapped = false;
                        Stage& s = doc->stage();
                        const String text = s.write(doc->registry());
                        StageRecord record;
                        String error;
                        if (doc->parseBound(text, &record, &error)) {
                            // 메시 전체를 그리던 항목은 first·count 를 빼서 새 메시 전체로(장 안 경로 = 열쇠, 품은 장의 안쪽은 "품은/안쪽")
                            auto dropRange = [](Array<StageFieldRecord>& fields) {
                                fields.erase(yr::removeIf(fields.begin(), fields.end(), [](const StageFieldRecord& f) { return f.name == "first" || f.name == "count"; }),
                                             fields.end());
                            };
                            for (StageNodeRecord& n : record.nodes) {
                                if (!n.key.empty() && wholeRange.contains(n.key)) {
                                    for (StagePartRecord& part : n.parts) {
                                        if (part.type == "RenderItem") { dropRange(part.fields); }
                                    }
                                }
                                for (StageOverrideRecord& o : n.overrides) {
                                    if (o.type == "RenderItem" && wholeRange.contains(n.key + "/" + o.node)) { dropRange(o.fields); }
                                }
                            }
                            wholeRange.clear();
                            s.unload();
                            if (s.insert(Stage::NONE, 0, record, doc->registry(), doc->assets()) == Stage::NONE && !record.nodes.empty()) {
                                LOGERROR("[tool] reload: placing the stage again failed, reason", unsigned(s.lastReason()));
                            }
                            doc->assignIds();
                            doc->history().markBoundary();
                            gizmo.endDrag();
                            treeDirty = inspectorDirty = true;
                            LOGWITH("[tool] reload: stage placed again, nodes", s.nodeCount(), "field errors", s.failures(), "last reason", unsigned(s.lastReason()));
                        }
                        else { LOGERROR("[tool] reload: stage text", error); }
                    }
                }

                // ---- 게임 코드(spec-17 T5): 빌드·게임 DLL 바꾸기·게임 프로세스 ----
                gameTick();

                // ---- 장 편집(spec-17 T2): 이벤트가 모은 일을 이벤트 밖에서 ----
                Window& w = Window::getMainWindow();
                if (!headless) {
                    // 탐색기에서 놓인 파일 → 그 자리의 애셋 칸
                    Array<String> dropped;
                    w.takeDroppedFiles(&dropped);
                    for (const String& f : dropped) {
                        if (!inspector.dropFile(w.cursorPos(), f)) { LOGWARN("[tool] drop a file on an asset field of the inspector:", f); }
                    }
                    // 단축키(입력칸에 포커스가 없을 때): Ctrl+Z 되돌리기, Ctrl+Y·Ctrl+Shift+Z 다시 하기, Ctrl+S 저장
                    const bool ctrl = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL);
                    const bool shift = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                    const bool typing = dynamic_cast<ui::TextField*>(root.focus()) != nullptr;
                    if (ctrl && !typing && doc && doc->isOpen()) {
                        if (w.isKeyDownNow(Key::Z) && !shift) {
                            if (doc->history().undo(*doc)) { treeDirty = inspectorDirty = true; }
                        }
                        else if (w.isKeyDownNow(Key::Y) || (w.isKeyDownNow(Key::Z) && shift)) {
                            if (doc->history().redo(*doc)) { treeDirty = inspectorDirty = true; }
                        }
                    }
                    if (ctrl && w.isKeyDownNow(Key::S) && doc && doc->isOpen()) {
                        String error;
                        if (!doc->save(&error)) { LOGERROR("[tool] save", error); }
                    }
                    // 정리(T6 P5): 저장 안 한 변경이 있으면 첫 누름은 띠, 둘째에 저장하고 정리
                    if (consolidateWanted) {
                        consolidateWanted = false;
                        if (!doc || !doc->isOpen()) { LOGWARN("[tool] consolidate: open a stage first"); }
                        else if (doc->history().dirty() && !consolidateArmed) {
                            consolidateArmed = true;
                            noticeText = "Unsaved changes: Consolidate again saves and consolidates";
                        }
                        else {
                            consolidateArmed = false;
                            String error;
                            if (!doc->consolidate(&error)) { LOGERROR("[tool] consolidate", error); }
                            else if (noticeText.startsWith("Unsaved changes: Consolidate") || noticeText.startsWith("Journal has")) { noticeText.clear(); }
                        }
                    }
                    // 게임(spec-17 T5): F7 빌드, F5 실행, Shift+F5 멈추기
                    if (!typing) {
                        if (w.isKeyDownNow(Key::F7)) { buildWanted = true; }
                        if (w.isKeyDownNow(Key::F5)) { (shift ? stopWanted : runWanted) = true; }
                    }
                    // 숫자 끌기는 놓을 때까지 한 명령(P4)
                    if (doc && !w.isKeyDown(MouseButton::LEFT)) { doc->history().seal(); }
                }
                if (doc && !stageWanted.empty() && !gameSwapping) {
                    const String path = std::move(stageWanted);
                    const bool create = stageCreate;
                    stageWanted.clear();
                    // 요청이 연 것이면 결과를 돌려줌(T7)
                    Function<void(bool, const String&)> reply = std::move(stageReply);
                    stageReply = nullptr;
                    if (doc->isOpen() && doc->history().dirty() && discardArmed != path) {
                        LOGWARN("[tool] the stage has unsaved changes: save, or ask again to discard them and open", path);
                        discardArmed = path.clone();
                        if (reply) {
                            discardArmed.clear();   // 외부 요청은 "discard": true 로만 버림
                            reply(false, "the stage has unsaved changes (save first, or pass \"discard\": true)");
                        }
                    }
                    else {
                        discardArmed.clear();
                        String error;
                        const bool restoring = stageRestoring;
                        stageRestoring = false;
                        if (!(create ? doc->openNew(path, &error) : doc->open(path, &error))) {
                            LOGERROR("[tool] stage", path, error);
                            if (restoring) { noticeText = "Reopen failed: " + path + " (" + error + ")"; }
                            if (reply) { reply(false, "stage " + path + ": " + error); }
                            else if (headless && !capture) { fail("--stage could not be opened"); }
                        }
                        else {
                            noticeText.clear();
                            if (hasProject && !create) { settings.setLastStage(project.folder, path); }   // 다음에 켤 때 되살림(Q5). 새 장은 저장된 뒤 saveSettings 가 기록
                            if (reply) { reply(true, String()); }
                            selection.clear();
                            expandedNodes.clear();
                            expandAll = true;
                            if (stagePath) { stagePath->setProperty("text", path); }
                            if (!gArgs.select.empty()) {
                                for (uint32_t i = 0; i < doc->stage().nodeSlots(); ++i) {
                                    const Stage::NodeView v = doc->stage().nodeView(i);
                                    if (v.path == gArgs.select) { selection.set({ v.scope, v.id }); }
                                }
                                gArgs.select.clear();
                            }
                            // 툴 카메라: 이 장의 지난 상태(설정), 없으면 기본. 캡처는 늘 기본(설정에 따라 그림이 바뀌지 않게).
                            const ToolCamera::State* st = headless ? nullptr : settings.camera(path);
                            if (st) { camera.setState(*st); }
                            else { camera.reset(); }
                            viewDrag = ViewDrag::NONE;
                            gizmo.endDrag();
                            if (gArgs.pick) {
                                pickAt(float(gArgs.pickX), float(gArgs.pickY), false, false, false);
                                gArgs.pick = false;
                            }
                        }
                        treeDirty = inspectorDirty = true;
                        // 목록(새 장은 저장 뒤에 들어옴)
                        stageFiles = doc->listFiles(".yrstage");
                        if (stageList) {
                            Array<String> names{ "Open stage" };
                            for (const String& f : stageFiles) { names.pushBack(f.clone()); }
                            stageList->setOptions(names);
                            stageList->setSelected(0);
                        }
                    }
                }
                if (doc && doc->isOpen() && (addWanted || removeWanted || moveWanted)) {
                    Stage& s = doc->stage();
                    const Selection::Node primary = selection.primary();
                    const uint64_t selScope = primary.first, selId = primary.second;
                    const uint32_t sel = selId ? s.findId(selScope, selId) : Stage::NONE;
                    const bool selEditable = sel != Stage::NONE && s.nodeView(sel).editable();
                    if (addWanted) {
                        // 고른 노드(고칠 수 있으면)의 마지막 아이로, 없으면 맨 위 끝. 열쇠는 node1, node2, … 중 빈 것
                        const uint64_t parentId = selEditable ? selId : 0;
                        String key;
                        for (int n = 1; key.empty(); ++n) {
                            const String k = "node" + String::number(n);
                            bool used = false;
                            for (uint32_t i = 0; i < s.nodeSlots() && !used; ++i) { used = s.nodeView(i).path == k; }
                            if (!used) { key = k.clone(); }
                        }
                        const uint64_t id = doc->freshId();
                        char hex[17];
                        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(id));
                        auto c = InsertCommand::insert(parentId, END, String("{ \"stage\": 1, \"nodes\": [ { \"key\": \"") + key + "\", \"id\": \"" + hex + "\" } ] }\n", id);
                        if (c->apply(*doc)) {
                            doc->history().push(std::move(c));
                            if (parentId) { expandedNodes.insert(Selection::Node{ 0, parentId }); }
                            selection.set({ 0, id });
                        }
                    }
                    if (removeWanted) {
                        // 고른 것 중 고칠 수 있는 것을 모두(되돌리기 한 칸). 조상이 함께 고른 노드는 그 갈래와 함께 빠지므로 뺌.
                        Array<uint64_t> ids;
                        Array<uint8_t> picked(s.nodeSlots(), 0);
                        for (const Selection::Node& n : selection.nodes()) {
                            const uint32_t k = s.findId(n.first, n.second);
                            if (k != Stage::NONE && s.nodeView(k).editable()) { picked[k] = 1; }
                        }
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            if (!picked[i]) { continue; }
                            bool under = false;
                            for (uint32_t p = s.nodeView(i).parent; p != Stage::NONE && !under; p = s.nodeView(p).parent) { under = picked[p] != 0; }
                            if (!under) { ids.pushBack(s.nodeView(i).id); }
                        }
                        if (ids.empty()) { LOGWARN("[tool] select a node of this stage to remove (embedded and model nodes are read only)"); }
                        else if (ids.size() == 1) {
                            auto c = InsertCommand::remove(ids[0]);
                            if (c->apply(*doc)) { doc->history().push(std::move(c)); }
                        }
                        else {
                            auto g = makeUnique<GroupCommand>("remove nodes");
                            for (uint64_t id : ids) { g->commands.pushBack(InsertCommand::remove(id)); }
                            if (g->apply(*doc)) { doc->history().push(std::move(g)); }   // 실패면 묶음이 스스로 되돌림
                        }
                        selection.prune(s);
                    }
                    if (moveWanted && moveSource < treeNodes.size()) {
                        // 끈 노드 → (새 부모, 차례). 차례는 옮긴 노드를 뺀 아이 차례(MoveCommand·Stage::move 와 같음).
                        const uint32_t src = s.findId(treeNodes[moveSource].first, treeNodes[moveSource].second);
                        uint32_t target = Stage::NONE;
                        if (moveTarget >= 0 && size_t(moveTarget) < treeNodes.size()) {
                            target = s.findId(treeNodes[size_t(moveTarget)].first, treeNodes[size_t(moveTarget)].second);
                        }
                        if (src == Stage::NONE || !s.nodeView(src).editable() || (moveTarget >= 0 && (target == Stage::NONE || !s.nodeView(target).editable()))) {
                            LOGWARN("[tool] embedded and model nodes cannot be moved or used as a drop place");
                        }
                        else if (target != src) {
                            uint32_t newParent = Stage::NONE, position = END;
                            if (target != Stage::NONE && movePlace == ui::DropPlace::INSIDE) { newParent = target; }
                            else if (target != Stage::NONE) {
                                newParent = s.nodeView(target).parent;
                                uint32_t k = 0;
                                for (uint32_t i = 0; i < target; ++i) {
                                    const Stage::NodeView o = s.nodeView(i);
                                    if (i != src && o.parent == newParent && o.editable()) { ++k; }
                                }
                                position = movePlace == ui::DropPlace::BEFORE ? k : k + 1;
                            }
                            const Stage::NodeView sv = s.nodeView(src);
                            uint32_t fromPosition = 0;
                            for (uint32_t i = 0; i < src; ++i) {
                                const Stage::NodeView o = s.nodeView(i);
                                if (o.parent == sv.parent && o.editable()) { ++fromPosition; }
                            }
                            const uint64_t fromParent = sv.parent == Stage::NONE ? 0 : s.nodeView(sv.parent).id;
                            const uint64_t toParent = newParent == Stage::NONE ? 0 : s.nodeView(newParent).id;
                            if (newParent != Stage::NONE) { expandedNodes.insert(Selection::Node{ 0, toParent }); }
                            auto c = makeUnique<MoveCommand>(sv.id, fromParent, fromPosition, toParent, position);
                            if (c->apply(*doc)) { doc->history().push(std::move(c)); }
                        }
                    }
                    addWanted = removeWanted = moveWanted = false;
                    treeDirty = inspectorDirty = true;
                }
                if (treeDirty && tree) {
                    treeDirty = false;
                    // 펼침 상태를 들고 다시 지음(항목 번호는 지은 차례 = treeNodes 번호)
                    for (size_t i = 0; i < treeNodes.size(); ++i) {
                        if (tree->expanded(uint32_t(i))) { expandedNodes.insert(treeNodes[i]); }
                        else { expandedNodes.erase(treeNodes[i]); }
                    }
                    tree->clear();
                    treeNodes.clear();
                    if (doc && doc->isOpen()) {
                        Stage& s = doc->stage();
                        Array<uint32_t> itemOf(s.nodeSlots(), ui::TreeView::NONE);
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            String label = v.key.empty() ? String("(no key)") : String(v.key);
                            if (!v.embed.empty()) { label += "  [" + String(v.embed) + "]"; }
                            for (uint32_t k = 0; k < v.partCount; ++k) { label += (k ? ", " : "  - ") + v.part(k)->name; }
                            if (label[0] == '@') { label = "@" + label; }
                            const uint32_t item = tree->addItem(v.parent != Stage::NONE ? itemOf[v.parent] : ui::TreeView::NONE, label);
                            itemOf[i] = item;
                            if (item == ui::TreeView::NONE) { continue; }
                            if (treeNodes.size() <= item) { treeNodes.resize(size_t(item) + 1); }
                            treeNodes[item] = { v.scope, v.id };
                            if (!v.editable()) { tree->setItemDim(item, true); }
                            if (expandAll || expandedNodes.contains(Selection::Node{ v.scope, v.id })) { tree->setExpanded(item, true); }
                            if (v.id && v.scope == selection.primary().first && v.id == selection.primary().second) { tree->setSelected(item); }
                        }
                    }
                    expandAll = false;
                }
                if (inspectorDirty) {
                    inspectorDirty = false;
                    inspector.show(selection.primary().first, selection.primary().second);
                }
                // ---- 뷰포트(spec-17 T3): 카메라·고르기·기즈모·윤곽·격자·아이콘 ----
                const auto now = TimePoint::now();
                const float seconds = yr::min(float((now - lastTick).seconds()), 0.1f);
                lastTick = now;
                const bool stageOpen = doc && doc->isOpen();
                if (stageOpen && selection.prune(doc->stage())) { treeDirty = inspectorDirty = true; }
                if (!headless && stageOpen && viewport) {
                    // 날기(오른쪽을 누른 채): WASD 앞뒤·옆, QE 아래·위
                    if (viewDrag == ViewDrag::FLY) {
                        vec3 m(0, 0, 0);
                        if (w.isKeyDown(Key::W)) { m.z += 1.0f; }
                        if (w.isKeyDown(Key::S)) { m.z -= 1.0f; }
                        if (w.isKeyDown(Key::D)) { m.x += 1.0f; }
                        if (w.isKeyDown(Key::A)) { m.x -= 1.0f; }
                        if (w.isKeyDown(Key::E)) { m.y += 1.0f; }
                        if (w.isKeyDown(Key::Q)) { m.y -= 1.0f; }
                        if (m.length2() > 0.0f) {
                            camera.fly(m, seconds);
                            cameraDirty = true;
                        }
                    }
                    // 단축키(포인터가 뷰포트 위, 입력칸 포커스·Ctrl·날기가 아닐 때): W/E/R 꼴, X 월드/로컬, F 맞추기
                    const vec2 cur = w.cursorPos();
                    const ui::Rect& vr = viewport->rect();
                    const bool overView = cur.x >= vr.x && cur.y >= vr.y && cur.x < vr.x + vr.width && cur.y < vr.y + vr.height;
                    const bool ctrlDown = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL);
                    const bool typingNow = dynamic_cast<ui::TextField*>(root.focus()) != nullptr;
                    if (overView && !ctrlDown && !typingNow && viewDrag != ViewDrag::FLY && !gizmo.dragging() && !gizmo2d.dragging()) {
                        // 2: 2D 보기 켜기·끄기(spec-53 J2D-5)
                        if (w.isKeyDownNow(Key::D2)) { setView2D(!view2d); }
                        if (w.isKeyDownNow(Key::W)) { gizmo.mode = GizmoMode::MOVE; }
                        if (w.isKeyDownNow(Key::E)) { gizmo.mode = GizmoMode::ROTATE; }
                        if (w.isKeyDownNow(Key::R)) { gizmo.mode = GizmoMode::SCALE; }
                        if (w.isKeyDownNow(Key::X)) {
                            gizmo.space = gizmo.space == GizmoSpace::WORLD ? GizmoSpace::LOCAL : GizmoSpace::WORLD;
                            settings.gizmoSpace = gizmo.space;
                            layoutDirty = true;
                        }
                        if (w.isKeyDownNow(Key::F) && (!stageCamera || view2d)) { frameWanted = true; }
                    }
                    // 카메라 상태는 버튼을 다 놓으면 설정에(장 경로별)
                    if (cameraDirty && !w.isKeyDown(MouseButton::LEFT) && !w.isKeyDown(MouseButton::RIGHT) && !w.isKeyDown(MouseButton::MIDDLE)) {
                        settings.rememberCamera(doc->path(), camera.state());
                        layoutDirty = true;
                        cameraDirty = false;
                    }
                }
                // 뷰포트 막대: 꼴 단추는 고른 것을 selected 로, 월드/로컬·중심 글
                {
                    const char* modeIds[3] = { "gizmo-move", "gizmo-rotate", "gizmo-scale" };
                    for (int i = 0; i < 3; ++i) {
                        ui::Element* b = root.find(modeIds[i]);
                        const bool on = int(gizmo.mode) == i;
                        if (b && on != b->hasClass("selected")) {
                            if (on) { b->addClass("selected"); }
                            else { b->removeClass("selected"); }
                        }
                    }
                    if (auto* b = dynamic_cast<ui::Text*>(root.find("gizmo-space"))) {
                        const char* t = gizmo.space == GizmoSpace::LOCAL ? "Local" : "World";
                        if (b->shownText() != t) { b->setText(t); }
                    }
                    if (auto* b = dynamic_cast<ui::Text*>(root.find("gizmo-pivot"))) {
                        const char* t = gizmo.pivot == GizmoPivot::CENTER ? "Pivot: center" : "Pivot: last";
                        if (b->shownText() != t) { b->setText(t); }
                    }
                }
                if (stageOpen && view) { view->frame(doc->stage(), stageCamera ? nullptr : &camera, view2d ? &camera2d : nullptr); }
                viewValid = false;
                gizmoShown = false;
                const RenderPass mainPass = view && view->node() ? view->node()->getPass() : RenderPass();
                GfxGraph* sink = present ? static_cast<GfxGraph*>(present.get()) : static_cast<GfxGraph*>(uiNode.get());
                // 고르기 둘째 단계: 지난 프레임에 그리고 복사한 픽셀을 읽음(콜백이 선택을 바꿈)
                if (pickPhase == 1) {
                    if (sink) { sink->setPredecessor(2, nullptr); }
                    Graphics::readback(pickPass.pixelTarget(), &ToolApp::onPick, this);
                    pickPhase = 2;
                }
                ViewOverlay::Frame& of = overlay.frame();
                of.shapes.clear();
                of.outline = false;
                of.grid = false;
                maskPass.draws().clear();
                if (stageOpen && view && mainPass && mainPass.width() > 0 && mainPass.height() > 0) {
                    Stage& s = doc->stage();
                    const uint32_t pw = mainPass.width(), ph = mainPass.height();
                    const float aspect = float(pw) / float(ph);
                    const StageView::Lens& lens = view->lens();
                    cmat4 viewM;
                    if (!lens.global.affineInverse(&viewM)) { viewM = cmat4(); }
                    // 보기와 같은 투영(View3D 와 같은 식) — 패스 규약은 GPU 그리기, STANDARD 는 CPU 셈
                    auto projection = [&](ClipConvention c) {
                        if (lens.perspective) {
                            return std::isinf(lens.zFar) ? perspectiveInfinite<cmat4>(lens.fovY, aspect, lens.zNear, c)
                                                         : perspective<cmat4>(lens.fovY, aspect, lens.zNear, lens.zFar, c);
                        }
                        const float hh = lens.height * 0.5f, hw = hh * aspect;
                        return orthographic<cmat4>(-hw, hw, -hh, hh, lens.zNear, lens.zFar, c);
                    };
                    const cmat4 passVP = projection(mainPass.clipConvention()) * viewM;
                    GizmoView& gv = gizmoView;
                    gv.viewProj = projection(ClipConvention::STANDARD) * viewM;
                    if (!gv.viewProj.inverse(&gv.invViewProj)) { gv.invViewProj = cmat4(); }
                    gv.eye = vec3(lens.global.entry[12], lens.global.entry[13], lens.global.entry[14]);
                    gv.forward = vec3(lens.global.entry[8], lens.global.entry[9], lens.global.entry[10]).normal();
                    gv.right = vec3(lens.global.entry[0], lens.global.entry[1], lens.global.entry[2]).normal();
                    gv.viewport = vec2(float(pw), float(ph));
                    gv.perspective = lens.perspective;
                    gv.fovY = lens.fovY;
                    gv.orthoHeight = lens.height;
                    viewValid = std::isfinite(gv.forward.length2()) && std::isfinite(gv.right.length2());
                    const vec3 camUp = gv.forward.cross(gv.right);

                    // F: 선택(없으면 장 전체)의 월드 경계에 맞춤(2D 보기면 아래 2D 쪽에서)
                    if (frameWanted && !view2d) {
                        frameWanted = false;
                        vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
                        bool any = false;
                        Array<uint8_t> in(s.nodeSlots(), 0);
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            in[i] = selection.empty() || selection.contains({ v.scope, v.id }) || (v.parent != Stage::NONE && in[v.parent]);
                            if (!in[i]) { continue; }
                            Array<RenderItem3D<>*> items;
                            if (const auto r = v.entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>()) {
                                if (r->item) { items.pushBack(r->item); }
                                for (RenderItem3D<>* it : r->items) { items.pushBack(it); }
                            }
                            for (RenderItem3D<>* it : items) {
                                if (!it) { continue; }
                                vec3 bmin, bmax;
                                if (it->getLocalBoundsKind() == SceneBounds::AABB) {
                                    const AABB3D b = it->getLocalAABB();
                                    if (b.isEmpty()) { continue; }
                                    bmin = vec3(b.min);
                                    bmax = vec3(b.max);
                                }
                                else {
                                    const Sphere sp = it->getLocalSphere();
                                    bmin = vec3(sp.center) - vec3(sp.radius);
                                    bmax = vec3(sp.center) + vec3(sp.radius);
                                }
                                const cmat4 m = it->source.getGlobalTransform();
                                for (int c = 0; c < 8; ++c) {
                                    const vec4 p = m * vec4(c & 1 ? bmax.x : bmin.x, c & 2 ? bmax.y : bmin.y, c & 4 ? bmax.z : bmin.z, 1.0f);
                                    for (size_t k = 0; k < 3; ++k) {
                                        lo[k] = yr::min(lo[k], p[k]);
                                        hi[k] = yr::max(hi[k], p[k]);
                                    }
                                    any = true;
                                }
                            }
                            if (items.empty()) {
                                if (const auto t = v.entity.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>()) {
                                    if (t->transform) {
                                        const vec3 p = t->transform->getGlobalPosition();
                                        for (size_t k = 0; k < 3; ++k) {
                                            lo[k] = yr::min(lo[k], p[k]);
                                            hi[k] = yr::max(hi[k], p[k]);
                                        }
                                        any = true;
                                    }
                                }
                            }
                        }
                        if (any && camera.frame(AABB3D(vec4(lo, 0.0f), vec4(hi, 0.0f)), StageView::TOOL_FOV, aspect)) { cameraDirty = true; }
                    }

                    // 그릴 것 모으기(고르기·가림): 항목 하나 → ID 그리기 하나(위치만 — F32×3 이 아닌 꼴은 건너뜀)
                    auto addItem = [&](RenderItem3D<>* it, uint32_t value, Array<IdPass::Draw>& out) {
                        if (!it) { return; }
                        const SceneGeometry& g = it->getGeometry();
                        if (!g.mesh || g.kind == SceneGeometryKind::NONE) { return; }
                        IdPass::Draw d;
                        d.mesh = g.mesh;
                        d.first = g.first;
                        d.count = g.count;
                        if (!g.vertexLayout.empty()) {
                            const MeshVertexLayout::Entry* e = g.vertexLayout.find(VertexSemantic::POSITION);
                            if (!e || e->type != uint8_t(VertexType::F32) || e->components != 3) { return; }
                            d.stride = g.vertexLayout.stride;
                            d.positionOffset = e->offset;
                        }
                        d.mvp = passVP * it->source.getGlobalTransform();
                        d.value = value;
                        out.pushBack(d);
                    };
                    // 노드마다 아이콘(빛·카메라): 화면 크기 일정, 회전은 노드의 전역(크기 뺌)
                    struct Icon {
                        uint32_t slot;
                        OverlayMesh mesh;
                        cmat4 model;
                    };
                    Array<Icon> icons;
                    if (settings.showIcons && !view2d) {
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            cmat4 g;
                            OverlayMesh mesh = OverlayMesh::COUNT;
                            float spread = 1.0f;
                            if (const auto c = v.entity.getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>()) {
                                if (c->transform) {
                                    g = c->transform->getGlobalTransform();
                                    mesh = OverlayMesh::FRUSTUM;
                                }
                            }
                            if (const auto l = v.entity.getComponent<StageLight, NEVER, 0, Reap::MarkCompact>()) {
                                if (l->light) {
                                    g = l->light->source.getGlobalTransform();
                                    const LightType type = l->light->getType();
                                    mesh = type == LightType::DIRECTIONAL ? OverlayMesh::ARROW : type == LightType::SPOT ? OverlayMesh::CONE : OverlayMesh::CIRCLE;
                                    if (type == LightType::SPOT) { spread = yr::min(std::tan(yr::min(l->light->getOuterAngle(), 1.4f)), 3.0f); }
                                }
                            }
                            if (mesh == OverlayMesh::COUNT) { continue; }
                            const vec3 pos(g.entry[12], g.entry[13], g.entry[14]);
                            // 보고 있는 장 카메라 자신은 그리지 않음
                            if (pos.distance(gv.eye) < 1e-3f) { continue; }
                            const float size = 30.0f * gv.worldPerPixel(pos);
                            vec3 ax = vec3(g.entry[0], g.entry[1], g.entry[2]).normal(), ay = vec3(g.entry[4], g.entry[5], g.entry[6]).normal(),
                                 az = vec3(g.entry[8], g.entry[9], g.entry[10]).normal();
                            if (mesh == OverlayMesh::CIRCLE) {
                                // 점빛: 카메라를 마주보는 원
                                ax = gv.right;
                                ay = camUp;
                                az = gv.forward;
                            }
                            const float lx = mesh == OverlayMesh::CONE ? size * spread : size * 0.5f;
                            cmat4 model;
                            for (int k = 0; k < 3; ++k) {
                                model.entry[k] = ax[size_t(k)] * (mesh == OverlayMesh::ARROW ? size * 0.5f : lx);
                                model.entry[4 + k] = ay[size_t(k)] * (mesh == OverlayMesh::ARROW ? size * 0.5f : lx);
                                model.entry[8 + k] = az[size_t(k)] * size;
                                model.entry[12 + k] = pos[size_t(k)];
                            }
                            icons.pushBack({ i, mesh, model });
                        }
                    }
                    // 고르기 첫 단계: 모든 노드를 칸 번호 + 1 로, 아이콘은 카메라를 마주보는 판으로
                    if (pickWanted && pickPhase == 0 && pickPass.node() && sink) {
                        pickWanted = false;
                        Array<IdPass::Draw>& draws = pickPass.draws();
                        draws.clear();
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            const auto r = v.entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                            if (!r) { continue; }
                            addItem(r->item, i + 1, draws);
                            for (RenderItem3D<>* it : r->items) { addItem(it, i + 1, draws); }
                        }
                        for (const Icon& ic : icons) {
                            const vec3 pos(ic.model.entry[12], ic.model.entry[13], ic.model.entry[14]);
                            const float size = 16.0f * gv.worldPerPixel(pos);
                            cmat4 model;
                            for (int k = 0; k < 3; ++k) {
                                model.entry[k] = gv.right[size_t(k)] * size;
                                model.entry[4 + k] = camUp[size_t(k)] * size;
                                model.entry[8 + k] = gv.forward[size_t(k)];
                                model.entry[12 + k] = pos[size_t(k)];
                            }
                            IdPass::Draw d;
                            d.mesh = overlay.mesh(OverlayMesh::BILLBOARD);
                            d.stride = ViewOverlay::STRIDE;
                            d.mvp = passVP * model;
                            d.value = ic.slot + 1;
                            draws.pushBack(d);
                        }
                        pickPass.prepare();
                        const float px = std::floor(pickPixel.x), py = std::floor(pickPixel.y);
                        if (px >= 0 && py >= 0 && px < float(pw) && py < float(ph) && pickPass.copyPixel(uint32_t(px), uint32_t(py))) {
                            sink->setPredecessor(2, pickPass.node());
                            pickPhase = 1;
                        }
                        else {
                            LOGWARN("[tool] pick outside the viewport", pickPixel.x, pickPixel.y);
                            pickDone = true;
                            if (pickReply) {
                                Function<void(Selection::Node)> reply = std::move(pickReply);
                                pickReply = nullptr;
                                reply({ 0, 0 });
                            }
                        }
                    }
                    // 가림(윤곽): 고른 노드와 그 아래 갈래(읽기만 노드도)
                    if (!selection.empty()) {
                        Array<uint8_t> in(s.nodeSlots(), 0);
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            in[i] = (v.id && selection.contains({ v.scope, v.id })) || (v.parent != Stage::NONE && in[v.parent]);
                            if (!in[i]) { continue; }
                            const auto r = v.entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                            if (!r) { continue; }
                            addItem(r->item, 1, maskPass.draws());
                            for (RenderItem3D<>* it : r->items) { addItem(it, 1, maskPass.draws()); }
                        }
                        maskPass.prepare();
                    }
                    of.outline = !maskPass.draws().empty();
                    if (overlay.node()) { overlay.node()->setPredecessor(2, of.outline ? maskPass.node() : nullptr); }
                    for (int k = 0; k < 4; ++k) { of.outlineColor[size_t(k)] = outlineColor[k]; }
                    // 격자: 칸은 카메라 높이에 따라 10 배씩, 가운데는 큰 칸에 맞춰 카메라 아래
                    of.viewProj = passVP;
                    of.eye = gv.eye;
                    of.grid = settings.showGrid && !view2d;
                    {
                        const float h = yr::max(std::fabs(gv.eye.y), 0.05f);
                        const float cell = std::pow(10.0f, std::floor(std::log10(h)));
                        of.gridCell = cell;
                        of.gridFade = cell * 60.0f;
                        of.gridExtent = cell * 80.0f;
                        const float big = cell * 10.0f;
                        of.gridCenter = vec2(std::round(gv.eye.x / big) * big, std::round(gv.eye.z / big) * big);
                    }
                    // 아이콘(고른 것은 윤곽 색)
                    for (const Icon& ic : icons) {
                        ViewOverlay::Shape sh;
                        sh.mesh = ic.mesh;
                        sh.mvp = passVP * ic.model;
                        sh.width = 1.5f;
                        const Stage::NodeView v = s.nodeView(ic.slot);
                        const bool picked = v.id && selection.contains({ v.scope, v.id });
                        sh.color = picked ? vec4(outlineColor[0], outlineColor[1], outlineColor[2], 1.0f)
                                 : ic.mesh == OverlayMesh::FRUSTUM ? vec4(0.85f, 0.87f, 0.9f, 0.9f) : vec4(1.0f, 0.86f, 0.35f, 0.9f);
                        of.shapes.pushBack(sh);
                    }
                    // 기즈모: 고른 것 중 고칠 수 있고 Transform 이 있는 노드(읽기만 노드에는 뜨지 않음 — P4)
                    Array<Transform3D<>*> targets;
                    for (const Selection::Node& n : selection.nodes()) {
                        const uint32_t k = s.findId(n.first, n.second);
                        if (k == Stage::NONE || !s.nodeView(k).editable()) { continue; }
                        const auto t = s.nodeView(k).entity.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                        if (t && t->transform) { targets.pushBack(t->transform); }
                    }
                    gizmoShown = !targets.empty() && viewValid && !view2d;
                    if (gizmoShown && !gizmo.dragging()) {
                        const cmat4 g = targets.back()->getGlobalTransform();
                        vec3 origin(g.entry[12], g.entry[13], g.entry[14]);
                        if (gizmo.pivot == GizmoPivot::CENTER) {
                            vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
                            for (Transform3D<>* t : targets) {
                                const vec3 p = t->getGlobalPosition();
                                for (size_t k = 0; k < 3; ++k) {
                                    lo[k] = yr::min(lo[k], p[k]);
                                    hi[k] = yr::max(hi[k], p[k]);
                                }
                            }
                            origin = (lo + hi) * 0.5f;
                        }
                        quat axes;
                        if (gizmo.space == GizmoSpace::LOCAL) {
                            vec3 t, sc;
                            if (!decompose(g, &t, &axes, &sc)) { axes = quat(); }
                        }
                        gizmo.place(origin, axes);
                    }
                    if (gizmoShown) {
                        const float k = gizmo.unit(gv);
                        const vec3 o = gizmo.origin();
                        const vec4 axisColors[3] = { vec4(0.92f, 0.28f, 0.24f, 1.0f), vec4(0.42f, 0.80f, 0.30f, 1.0f), vec4(0.27f, 0.52f, 0.96f, 1.0f) };
                        const vec4 hot(1.0f, 0.86f, 0.10f, 1.0f);
                        const GizmoHandle axisHandles[3] = { GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z };
                        const GizmoHandle lit = gizmo.dragging() ? gizmo.active() : gizmo.hover;
                        const vec3 a[3] = { gizmo.axis(0), gizmo.axis(1), gizmo.axis(2) };
                        // 열(x·y·z 축, 자리)로 모델 행렬
                        auto basis = [](const vec3& p, const vec3& x, const vec3& y, const vec3& z) {
                            cmat4 m;
                            for (int c = 0; c < 3; ++c) {
                                m.entry[c] = x[size_t(c)];
                                m.entry[4 + c] = y[size_t(c)];
                                m.entry[8 + c] = z[size_t(c)];
                                m.entry[12 + c] = p[size_t(c)];
                            }
                            return m;
                        };
                        auto push = [&](OverlayMesh mesh, const cmat4& model, const vec4& color, const vec4& clip) {
                            ViewOverlay::Shape sh;
                            sh.mesh = mesh;
                            sh.mvp = passVP * model;
                            sh.color = color;
                            sh.clip = clip;
                            of.shapes.pushBack(sh);
                        };
                        const vec4 noClip(0, 0, 0, 1);
                        const vec3 toCam = gv.perspective ? (gv.eye - o).normal() : -gv.forward;
                        if (gizmo.mode == GizmoMode::MOVE) {
                            const int planes[3][3] = { { 2, 0, 1 }, { 0, 1, 2 }, { 1, 2, 0 } };
                            const GizmoHandle planeHandles[3] = { GizmoHandle::XY, GizmoHandle::YZ, GizmoHandle::ZX };
                            for (int i = 0; i < 3; ++i) {
                                const vec3& u = a[planes[i][1]];
                                const vec3& v = a[planes[i][2]];
                                vec4 c = lit == planeHandles[i] ? hot : axisColors[planes[i][0]];
                                c.w = 0.35f;
                                push(OverlayMesh::SQUARE, basis(o + (u + v) * (0.25f * k), u * (0.3f * k), v * (0.3f * k), a[planes[i][0]]), c, noClip);
                            }
                            for (int i = 0; i < 3; ++i) {
                                const vec3& u = a[(i + 1) % 3];
                                const vec3& v = a[(i + 2) % 3];
                                push(OverlayMesh::ARROW, basis(o, u * k, v * k, a[i] * (1.15f * k)), lit == axisHandles[i] ? hot : axisColors[i], noClip);
                            }
                            push(OverlayMesh::CIRCLE, basis(o, gv.right * (0.12f * k), camUp * (0.12f * k), gv.forward), lit == GizmoHandle::CENTER ? hot : vec4(0.95f, 0.95f, 0.95f, 1.0f),
                                 noClip);
                        }
                        else if (gizmo.mode == GizmoMode::ROTATE) {
                            for (int i = 0; i < 3; ++i) {
                                const vec3& u = a[(i + 1) % 3];
                                const vec3& v = a[(i + 2) % 3];
                                // 뒤쪽 반은 버림: 물체 공간 면 (k·u·t, k·v·t, ·, 0)
                                const vec4 clip(k * u.dot(toCam), k * v.dot(toCam), 0.0f, 0.0f);
                                push(OverlayMesh::CIRCLE, basis(o, u * k, v * k, a[i] * k), lit == axisHandles[i] ? hot : axisColors[i], clip);
                            }
                            push(OverlayMesh::CIRCLE, basis(o, gv.right * (1.2f * k), camUp * (1.2f * k), gv.forward),
                                 lit == GizmoHandle::SCREEN ? hot : vec4(0.85f, 0.85f, 0.85f, 1.0f), noClip);
                            push(OverlayMesh::CIRCLE, basis(o, gv.right * k, camUp * k, gv.forward), vec4(0.6f, 0.6f, 0.6f, 0.5f), noClip);
                        }
                        else {
                            for (int i = 0; i < 3; ++i) {
                                const vec3& u = a[(i + 1) % 3];
                                const vec3& v = a[(i + 2) % 3];
                                const vec4 c = lit == axisHandles[i] ? hot : axisColors[i];
                                push(OverlayMesh::LINE, basis(o, u, v, a[i] * k), c, noClip);
                                push(OverlayMesh::BOX, basis(o + a[i] * k, u * (0.07f * k), v * (0.07f * k), a[i] * (0.07f * k)), c, noClip);
                            }
                            push(OverlayMesh::BOX, basis(o, a[0] * (0.09f * k), a[1] * (0.09f * k), a[2] * (0.09f * k)),
                                 lit == GizmoHandle::CENTER ? hot : vec4(0.9f, 0.9f, 0.9f, 1.0f), noClip);
                        }
                    }
                    // ---- 2D 보기(spec-53 J2D-5): 선택 사각·그리지 않는 2D 노드 점·2D 기즈모(화면 픽셀 공간에서 그림) ----
                    gizmo2dShown = false;
                    if (view2d) {
                        updateView2D();
                        if (frameWanted) {
                            frameWanted = false;
                            frame2D();
                            updateView2D();
                        }
                        const cmat4 pixelVP = orthographic<cmat4>(0.0f, float(pw), float(ph), 0.0f, -1.0f, 1.0f, mainPass.clipConvention());
                        const GizmoView2D& g2 = gizmoView2d;
                        // 열(x·y 는 화면 평면, z 는 셋째 축)과 자리로 모델 행렬
                        auto basis2 = [](const vec2& p, const vec2& x, const vec2& y, const vec3& z) {
                            cmat4 m;
                            m.entry[0] = x.x;
                            m.entry[1] = x.y;
                            m.entry[2] = 0.0f;
                            m.entry[4] = y.x;
                            m.entry[5] = y.y;
                            m.entry[6] = 0.0f;
                            m.entry[8] = z.x;
                            m.entry[9] = z.y;
                            m.entry[10] = z.z;
                            m.entry[12] = p.x;
                            m.entry[13] = p.y;
                            m.entry[14] = 0.0f;
                            return m;
                        };
                        auto push2 = [&](OverlayMesh mesh, const cmat4& model, const vec4& color, float width) {
                            ViewOverlay::Shape sh;
                            sh.mesh = mesh;
                            sh.mvp = pixelVP * model;
                            sh.color = color;
                            sh.width = width;
                            of.shapes.pushBack(sh);
                        };
                        auto line2 = [&](const vec2& a, const vec2& b, const vec4& color, float width) {
                            push2(OverlayMesh::LINE, basis2(a, vec2(0, 0), vec2(0, 0), vec3(b.x - a.x, b.y - a.y, 0.0f)), color, width);
                        };
                        const vec4 sel(outlineColor[0], outlineColor[1], outlineColor[2], 1.0f);
                        Array<Item2D> items;
                        vec2 corners[4];
                        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                            const Stage::NodeView v = s.nodeView(i);
                            if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                            const bool picked = v.id && selection.contains({ v.scope, v.id });
                            items.clear();
                            nodeItems2D(v.entity, nullptr, &items);
                            if (items.empty()) {
                                Affine2D g;
                                if (settings.showIcons && nodeGlobal2D(v.entity, &g)) {
                                    const vec2 c = g2.toPixel.point(g.t);
                                    push2(OverlayMesh::CIRCLE, basis2(c, vec2(DOT2D_PIXELS, 0), vec2(0, DOT2D_PIXELS), vec3(0, 0, 1)),
                                          picked ? sel : vec4(1.0f, 0.86f, 0.35f, 0.9f), 1.5f);
                                }
                                continue;
                            }
                            if (!picked) { continue; }
                            for (const Item2D& it : items) {
                                if (!itemCorners2D(it, corners)) { continue; }
                                for (int c = 0; c < 4; ++c) { line2(g2.toPixel.point(corners[c]), g2.toPixel.point(corners[(c + 1) % 4]), sel, 1.5f); }
                            }
                        }
                        if (view2dValid && placeGizmo2D()) {
                            const float L = Gizmo2D::SIZE_PIXELS;
                            const vec2 o = g2.toPixel.point(gizmo2d.origin());
                            const vec2 a[2] = { gizmo2d.screenAxis(g2, 0), gizmo2d.screenAxis(g2, 1) };
                            const vec4 axisColors[2] = { vec4(0.92f, 0.28f, 0.24f, 1.0f), vec4(0.42f, 0.80f, 0.30f, 1.0f) };
                            const vec4 hot(1.0f, 0.86f, 0.10f, 1.0f), ring(0.27f, 0.52f, 0.96f, 1.0f), white(0.95f, 0.95f, 0.95f, 1.0f);
                            const Gizmo2DHandle lit = gizmo2d.dragging() ? gizmo2d.active() : gizmo2d.hover;
                            const Gizmo2DHandle axisHandles[2] = { Gizmo2DHandle::X, Gizmo2DHandle::Y };
                            const vec3 flat(0.0f, 0.0f, 0.5f);
                            if (gizmo2d.mode == GizmoMode::MOVE) {
                                vec4 c = lit == Gizmo2DHandle::CENTER || lit == Gizmo2DHandle::BODY ? hot : ring;
                                c.w = 0.35f;
                                push2(OverlayMesh::SQUARE, basis2(o + (a[0] + a[1]) * (0.2f * L), a[0] * (0.25f * L), a[1] * (0.25f * L), flat), c, 2.0f);
                                for (int i = 0; i < 2; ++i) {
                                    push2(OverlayMesh::ARROW, basis2(o, vec2(-a[i].y, a[i].x) * L, vec2(0, 0), vec3(a[i].x * 1.15f * L, a[i].y * 1.15f * L, 0.0f)),
                                          lit == axisHandles[i] ? hot : axisColors[i], 2.0f);
                                }
                            }
                            else if (gizmo2d.mode == GizmoMode::ROTATE) {
                                push2(OverlayMesh::CIRCLE, basis2(o, vec2(L, 0), vec2(0, L), vec3(0, 0, 1)), lit == Gizmo2DHandle::RING ? hot : ring, 2.0f);
                            }
                            else {
                                for (int i = 0; i < 2; ++i) {
                                    const vec4 c = lit == axisHandles[i] ? hot : axisColors[i];
                                    line2(o, o + a[i] * L, c, 2.0f);
                                    push2(OverlayMesh::BOX, basis2(o + a[i] * L, a[0] * (0.06f * L), a[1] * (0.06f * L), flat), c, 2.0f);
                                }
                                push2(OverlayMesh::BOX, basis2(o, a[0] * (0.08f * L), a[1] * (0.08f * L), flat), lit == Gizmo2DHandle::CENTER ? hot : white, 2.0f);
                            }
                            if (gizmo2d.pivotHandle && gizmo2d.mode != GizmoMode::SCALE) {
                                push2(OverlayMesh::CIRCLE, basis2(o, vec2(5, 0), vec2(0, 5), vec3(0, 0, 1)), lit == Gizmo2DHandle::PIVOT ? hot : white, 2.0f);
                            }
                        }
                    }
                }
                if (overlay.node() && !of.outline) { overlay.node()->setPredecessor(2, nullptr); }
                // 뷰포트 캡처(T7 op.capture): 이번 프레임의 겹그리기 뒤 색을 복사하고 다음 tick 에 읽음(고르기와 같은 두 단계)
                if (capturePhase == 1) {
                    capturePhase = 2;
                    Graphics::readback(viewCopy, &ToolApp::onViewCapture, this);
                }
                if (captureWanted && capturePhase == 0) {
                    captureWanted = false;
                    PassGraph* top = overlay.node();
                    if (top && stageOpen) {
                        const RenderPass p = top->getPass();
                        if (!viewCopy || viewCopyWidth != p.width() || viewCopyHeight != p.height()) {
                            viewCopy = Graphics::createColorCopyTarget(p, 0, CopyTargetKind::BUFFER);
                            viewCopyWidth = p.width();
                            viewCopyHeight = p.height();
                        }
                        if (viewCopy) {
                            top->copyColorAfter(0, viewCopy);
                            capturePhase = 1;
                        }
                    }
                    if (capturePhase == 0 && captureReply) {
                        LOGERROR("[tool] viewport capture: no copy target", unsigned(Graphics::lastResult()));
                        Function<void(bool, uint32_t, uint32_t, Array<uint8_t>)> reply = std::move(captureReply);
                        captureReply = nullptr;
                        reply(false, 0, 0, {});
                    }
                }
                // 저널(T6): 장이 알린 글(틀린 머리·어긋남·줄 실패·깨진 꼬리·막힘), 줄 수가 설정을 넘으면 정리를 권하는 띠(한 번)
                if (doc) {
                    String n = doc->takeNotice();
                    if (!n.empty()) { noticeText = std::move(n); }
                    const uint32_t lines = doc->isOpen() ? doc->journalLines() : 0;
                    if (settings.journalSuggestLines && lines > settings.journalSuggestLines) {
                        if (!journalSuggested) {
                            journalSuggested = true;
                            noticeText = "Journal has " + String::number(lines) + " lines: Consolidate folds it into the stage";
                        }
                    }
                    else { journalSuggested = false; }
                }
                if (titleBar) {
                    const String title = doc && doc->isOpen() ? "Ouroboros  -  " + doc->path() + (doc->history().dirty() ? " *" : "") : String("Ouroboros");
                    if (title != shownTitle) {
                        titleBar->setText(title);
                        shownTitle = title.clone();
                    }
                }
                if (!headless) {
                    // 상태 표시줄: 붙은 클라이언트(12-5), 알림 띠(덮지 않은 바깥 바뀜 등)
                    if (pipe) {
                        const Array<uint64_t> alive = pipe->clients();
                        for (auto it = clientKinds.begin(); it != clientKinds.end();) {
                            if (yr::find(alive.begin(), alive.end(), it->first) == alive.end()) { it = clientKinds.erase(it); }
                            else { ++it; }
                        }
                    }
                    else { clientKinds.clear(); }
                    uint32_t cli = 0, mcp = 0;
                    for (const auto& k : clientKinds) { (k.second == CommandSource::MCP ? mcp : cli)++; }
                    String ext = cli + mcp ? "External: " + String::number(cli) + " CLI, " + String::number(mcp) + " MCP" : String();
                    if (!reloadShown.empty() && TimePoint::now() < reloadShownUntil) { ext = reloadShown + (ext.empty() ? "" : "  ") + ext; }
                    if (ext != shownExternal) {
                        if (auto* t = dynamic_cast<ui::Text*>(root.find("external"))) { t->setText(ext); }
                        shownExternal = std::move(ext);
                    }
                    // 저널 줄 수(정리 안 된 것 — "저장 뒤 바뀜"과 따로, T6 P8)
                    {
                        const uint32_t lines = doc && doc->isOpen() ? doc->journalLines() : 0;
                        const String journal = lines ? "Journal " + String::number(lines) + " lines" : String();
                        if (journal != shownJournal) {
                            if (auto* t = dynamic_cast<ui::Text*>(root.find("journal"))) { t->setText(journal); }
                            shownJournal = journal.clone();
                        }
                    }
                    // 프레임 통계: 0.5 초마다, 값이 생기기 전엔 고정 글(캡처·배치는 headless 라 상태 표시줄을 고치지 않음 — 그림이 백엔드마다 같음)
                    const auto perfNow = TimePoint::now();
                    if (shownPerf.empty() || perfNow >= perfNext) {
                        perfNext = perfNow + Duration::ms(500);
                        String perf = "-- fps · -- ms";
                        const FrameStats fs = Context::frameStats();
                        if (fs.fps > 0) {
                            char b[64];
                            std::snprintf(b, sizeof(b), "%.1f fps · %.1f ms", static_cast<double>(fs.fps), static_cast<double>(fs.frameTime.nanoseconds()) / 1e6);
                            perf = b;
                            if (fs.fenceWaitTime.nanoseconds() >= 0) {   // 펜스를 기다리는 백엔드만(Vulkan·D3D12)
                                std::snprintf(b, sizeof(b), " · fence %.1f ms", static_cast<double>(fs.fenceWaitTime.nanoseconds()) / 1e6);
                                perf += b;
                            }
                        }
                        if (perf != shownPerf) {
                            if (auto* t = dynamic_cast<ui::Text*>(root.find("perf"))) { t->setText(perf); }
                            shownPerf = std::move(perf);
                        }
                    }
                    if (noticeText != shownNotice) {
                        if (auto* t = dynamic_cast<ui::Text*>(root.find("notice"))) { t->setText(!noticeText.empty() && noticeText[0] == '@' ? "@" + noticeText : noticeText.clone()); }
                        shownNotice = noticeText.clone();
                    }
                }
                root.update();
                root.buildDrawList(&list);
                // ---- CLI·MCP 꼴의 끝(T7): 배치를 다 했거나 MCP 의 stdin 이 닫힘 ----
                if (!gArgs.batch.empty() && requests
                    && (harnessFailed || ((batchStopped || batchNext >= batchLines.size()) && !batchWaiting && requests->idle() && stageWanted.empty()))) {
                    // 저장했으면 열린 툴에 바뀜 신호(P5 — 파이프가 없으면 조용히 넘어감)
                    if (!requests->saved().empty() && hasProject) {
                        PipeClient c;
                        if (c.connect(PipeServer::nameFor(project.folder), 500)) {
                            for (const auto& changedStage : requests->saved()) {
                                if (changedStage.second.empty()) { continue; }
                                Json ids = Json::array();
                                for (uint64_t id : changedStage.second) {
                                    char hex[17];
                                    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(id));
                                    ids.pushBack(hex);
                                }
                                const Json n = { { "id", "changed" }, { "op", "notify.changed" }, { "from", "cli" },
                                                                   { "args", { { "stage", changedStage.first.cStr() }, { "nodes", std::move(ids) } } } };
                                String reply;
                                if (c.call(n.dump(), &reply)) { LOGWITH("[tool] told the open tool", reply); }
                            }
                        }
                    }
                    close();
                    return;
                }
                if (gArgs.mcp && headless && mcpDone && requests && requests->idle()) {
                    close();
                    return;
                }
                if (!headless) { return; }
                if (!capture) {
                    // 숨긴 창(--batch·--mcp): 요청이 있을 때만 화면 밖 패스를 돌림(고르기·캡처는 읽기까지)
                    if (activity > 0 || pickWanted || pickPhase != 0 || captureWanted || capturePhase != 0) {
                        if (activity > 0) { --activity; }
                        uiNode->run(uint64_t(Context::frameSN));
                    }
                    else { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
                    return;
                }

                // ---- 캡처: 화면 밖 패스에 그리고 N 번째 프레임을 읽음 ----
                // --pick 이 끝나고(읽기·선택) 윤곽·기즈모가 한 번 그려질 때까지 마지막 프레임을 미룸(상한 120 프레임)
                if (frame + 1 >= gArgs.frames && (pickWanted || pickPhase != 0 || captureHold > 0) && captureWaits < 120) {
                    ++captureWaits;
                    if (captureHold > 0 && !pickWanted && pickPhase == 0) { --captureHold; }
                    uiNode->run(uint64_t(Context::frameSN));
                    return;
                }
                ++frame;
                if (frame < gArgs.frames) {
                    uiNode->run(uint64_t(Context::frameSN));
                    return;
                }
                if (frame == gArgs.frames) {
                    uiNode->copyColorAfter(0, captureTarget);
                    uiNode->run(uint64_t(Context::frameSN));
                    ++pendingReadback;
                    Graphics::readback(captureTarget, &ToolApp::onReadback, this);
                    return;
                }
                if (pendingReadback == 0) { close(); }
            }

            /// 고르기 읽기(T3 P2): 픽셀 값 = 칸 번호 + 1(0 = 없음). 바깥 노드로 바꾸고(Alt 면 그대로) 수식키대로 선택을 바꿉니다(P3).
            static void onPick(const ReadbackResult& r, void* user) {
                ToolApp* self = static_cast<ToolApp*>(user);
                self->pickPhase = 0;
                self->pickDone = true;
                self->captureHold = 2;
                if (r.result != GfxResult::OK || !r.data || r.size < sizeof(uint32_t) || r.format != TextureFormat::R32_UINT) {
                    LOGERROR("[tool] pick readback", unsigned(r.result), unsigned(r.format));
                    if (self->pickReply) {
                        Function<void(Selection::Node)> reply = std::move(self->pickReply);
                        self->pickReply = nullptr;
                        reply({ 0, 0 });
                    }
                    return;
                }
                uint32_t value = 0;
                std::memcpy(&value, r.data, sizeof(value));
                self->applyPick(value);
            }

            /// 고르기 결과를 선택에 넣습니다(T7 의 조작 꼴 — 값은 ID 타깃의 픽셀 값).
            void applyPick(uint32_t value) {
                Function<void(Selection::Node)> reply = std::move(pickReply);
                pickReply = nullptr;
                if (!doc || !doc->isOpen()) {
                    if (reply) { reply({ 0, 0 }); }
                    return;
                }
                const Stage& s = doc->stage();
                uint32_t slot = value >= 1 && value <= s.nodeSlots() ? value - 1 : Stage::NONE;
                if (slot != Stage::NONE && !pickAlt) { slot = Selection::outer(s, slot); }
                // 번호 없는 노드(모델 펼치기)는 고를 수 없어 바깥으로
                if (slot != Stage::NONE && !s.nodeView(slot).id) { slot = Selection::outer(s, slot); }
                const Selection::Node n = slot != Stage::NONE ? Selection::Node{ s.nodeView(slot).scope, s.nodeView(slot).id } : Selection::Node{ 0, 0 };
                if (pickCtrl) { selection.toggle(n); }
                else if (pickShift) { selection.add(n); }
                else { selection.set(n); }
                LOGWITH("[tool] pick", int(pickPixel.x), int(pickPixel.y), "->",
                        slot != Stage::NONE ? (s.nodeView(slot).path.empty() ? String("(no key)") : String(s.nodeView(slot).path)) : String("none"));
                treeDirty = inspectorDirty = true;
                if (reply) { reply(n); }
            }

            /// 뷰포트 캡처 읽기(T7 op.capture): RGBA8 → PNG(알파는 불투명으로 — 겹그리기 섞기가 알파를 남김).
            static void onViewCapture(const ReadbackResult& r, void* user) {
                ToolApp* self = static_cast<ToolApp*>(user);
                self->capturePhase = 0;
                Function<void(bool, uint32_t, uint32_t, Array<uint8_t>)> reply = std::move(self->captureReply);
                self->captureReply = nullptr;
                if (!reply) { return; }
                if (r.result != GfxResult::OK || !r.data || r.format != TextureFormat::RGBA8_UNORM) {
                    LOGERROR("[tool] viewport capture readback", unsigned(r.result), unsigned(r.format));
                    reply(false, 0, 0, {});
                    return;
                }
                Array<uint8_t> pixels(size_t(r.width) * r.height * 4);
                for (uint32_t y = 0; y < r.height; ++y) {
                    std::memcpy(pixels.data() + size_t(y) * r.width * 4, static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, size_t(r.width) * 4);
                }
                for (size_t i = 3; i < pixels.size(); i += 4) { pixels[i] = 255; }
                Array<uint8_t> png;
                auto sink = [](void* ctx, void* data, int size) {
                    auto* v = static_cast<Array<uint8_t>*>(ctx);
                    v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
                };
                if (!stbi_write_png_to_func(sink, &png, int(r.width), int(r.height), 4, pixels.data(), int(r.width * 4))) {
                    reply(false, 0, 0, {});
                    return;
                }
                reply(true, r.width, r.height, std::move(png));
            }

        public:
            /// 선택을 칸들로 바꿉니다(T7 의 조작 꼴 — 되돌리기 기록에 남지 않음). 마지막이 primary.
            void setSelection(const Array<Selection::Node>& nodes) {
                selection.clear();
                for (const Selection::Node& n : nodes) { selection.add(n); }
                treeDirty = inspectorDirty = true;
            }

            /// 뷰포트 픽셀 (x, y) 를 누른 것처럼 고릅니다(T7 의 조작 꼴, --pick). 결과는 1~2 프레임 뒤(onPick).
            /// 2D 보기면 CPU 로 바로 고릅니다(spec-53 J2D-5).
            void pickAt(float x, float y, bool ctrl, bool shift, bool alt) {
                pickPixel = vec2(x, y);
                pickCtrl = ctrl;
                pickShift = shift;
                pickAlt = alt;
                if (view2d) {
                    const uint32_t slot = pick2D(pickPixel);
                    pickDone = true;
                    captureHold = 2;
                    applyPick(slot == Stage::NONE ? 0 : slot + 1);
                    return;
                }
                pickWanted = true;
            }

            // ---- 2D 보기(spec-53 J2D-5) ----
            /// 그리지 않는 2D 노드(Transform2D 만 — 빛·마스크·카메라·묶음)의 점 반지름(픽셀, 고르기도 이 안).
            static constexpr float DOT2D_PIXELS = 6.0f;

            /// 뷰포트 픽셀(왼쪽 위 원점)의 2D 노드 칸(없으면 Stage::NONE). 그리기 항목 경계 안이면 맞고, 겹치면 앞에 그려진 것,
            /// 그리지 않는 노드는 점(아이콘을 보일 때만)이 이깁니다.
            uint32_t pick2D(const vec2& pixel) const {
                if (!doc || !doc->isOpen()) { return Stage::NONE; }
                const Stage& s = doc->stage();
                const vec2 c(pixel.x + 0.5f, pixel.y + 0.5f);
                const vec2 p = camera2d.toWorld(c);
                uint32_t best = Stage::NONE;
                int32_t bestPriority = 0;
                float bestKey = 0.0f;
                Array<Item2D> items;
                for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                    const Stage::NodeView v = s.nodeView(i);
                    if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                    items.clear();
                    nodeItems2D(v.entity, nullptr, &items);
                    if (items.empty()) {
                        Affine2D g;
                        if (settings.showIcons && nodeGlobal2D(v.entity, &g) && (camera2d.toPixel(g.t) - c).length() <= DOT2D_PIXELS) {
                            best = i;
                            bestPriority = std::numeric_limits<int32_t>::max();
                            bestKey = std::numeric_limits<float>::lowest();
                        }
                        continue;
                    }
                    for (const Item2D& it : items) {
                        if (!itemContains2D(it, p)) { continue; }
                        int32_t pr = 0;
                        float k = 0.0f;
                        itemOrder2D(it, &pr, &k);
                        if (best == Stage::NONE || pr > bestPriority || (pr == bestPriority && k <= bestKey)) {
                            best = i;
                            bestPriority = pr;
                            bestKey = k;
                        }
                    }
                }
                return best;
            }

            /// 피벗 손잡이를 둘 부품 이름(pivot 칸이 듣는 것 — Shape, 시트가 없는 Sprite·NineSlice). 없으면 nullptr.
            static const char* pivotPart2D(const Entity& e) {
                if (e.getComponent<StageShape2D, NEVER, 0, Reap::MarkCompact>()) { return "Shape"; }
                if (const auto c = e.getComponent<StageSprite2D, NEVER, 0, Reap::MarkCompact>()) { return c->sheet ? nullptr : "Sprite"; }
                if (const auto c = e.getComponent<StageNineSlice2D, NEVER, 0, Reap::MarkCompact>()) { return c->sheet ? nullptr : "NineSlice"; }
                return nullptr;
            }

            /// 2D 기즈모의 보기를 툴 2D 카메라·뷰포트 크기로(event·요청이 바로 쓸 수 있게).
            bool updateView2D() {
                view2dValid = false;
                if (!viewport) { return false; }
                const float pw = float(viewport->pixelWidth()), ph = float(viewport->pixelHeight());
                if (!(pw > 0.0f) || !(ph > 0.0f)) { return false; }
                const ToolCamera2D::State& st = camera2d.state();
                Affine2D w;
                w.x = vec2(st.zoom, 0.0f);
                w.y = vec2(0.0f, st.zoom);
                w.t = vec2(-st.position.x * st.zoom, -st.position.y * st.zoom);
                view2dValid = gizmoView2d.set(w, vec2(pw, ph));
                return view2dValid;
            }

            /// 고른 것 중 고칠 수 있고 Transform2D 가 있는 노드에 2D 기즈모를 놓습니다(끄는 중이면 중심 그대로). 놓았으면 true.
            bool placeGizmo2D() {
                gizmo2dShown = false;
                gizmo2d.mode = gizmo.mode;
                gizmo2d.space = gizmo.space;
                gizmo2d.pivot = gizmo.pivot;
                gizmo2d.pivotHandle = false;
                if (!view2d || !view2dValid || !doc || !doc->isOpen()) { return false; }
                const Stage& s = doc->stage();
                Affine2D primary;
                uint32_t primarySlot = Stage::NONE;
                vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
                for (const Selection::Node& n : selection.nodes()) {
                    const uint32_t k = s.findId(n.first, n.second);
                    if (k == Stage::NONE || !s.nodeView(k).editable()) { continue; }
                    Affine2D g;
                    if (!nodeGlobal2D(s.nodeView(k).entity, &g)) { continue; }
                    primary = g;
                    primarySlot = k;
                    lo = vec2(yr::min(lo.x, g.t.x), yr::min(lo.y, g.t.y));
                    hi = vec2(yr::max(hi.x, g.t.x), yr::max(hi.y, g.t.y));
                }
                if (primarySlot == Stage::NONE) { return false; }
                if (!gizmo2d.dragging()) {
                    gizmo2d.place(gizmo.pivot == GizmoPivot::CENTER ? (lo + hi) * 0.5f : primary.t,
                                  gizmo.space == GizmoSpace::LOCAL ? std::atan2(primary.x.y, primary.x.x) : 0.0f);
                }
                gizmo2d.pivotHandle = gizmo.pivot == GizmoPivot::LAST && pivotPart2D(s.nodeView(primarySlot).entity) != nullptr;
                gizmo2dShown = true;
                return true;
            }

            /// 픽셀을 누름: 손잡이면 그 끌기, 아니면 고르기(바로)를 하고 고른 노드의 몸이면 몸 끌기(Ctrl·Shift 고르기는 끌지 않음).
            /// 이미 고른 노드를 수식키 없이 누르면 선택을 그대로 두고 함께 끕니다. 끌기를 시작했으면 true(grabbed = 잡은 손잡이).
            bool press2D(const vec2& pixel, bool ctrl, bool shift, bool alt, Gizmo2DHandle* grabbed) {
                if (grabbed) { *grabbed = Gizmo2DHandle::NONE; }
                if (!doc || !doc->isOpen() || !updateView2D()) { return false; }
                placeGizmo2D();
                Gizmo2DHandle h = gizmo2dShown ? gizmo2d.hit(gizmoView2d, pixel) : Gizmo2DHandle::NONE;
                if (h == Gizmo2DHandle::NONE) {
                    const Stage& s = doc->stage();
                    const uint32_t slot = pick2D(pixel);
                    bool keep = false;
                    if (slot != Stage::NONE && !ctrl && !shift) {
                        uint32_t o = alt ? slot : Selection::outer(s, slot);
                        if (o != Stage::NONE && !s.nodeView(o).id) { o = Selection::outer(s, o); }
                        keep = o != Stage::NONE && selection.contains({ s.nodeView(o).scope, s.nodeView(o).id });
                    }
                    if (!keep) {
                        pickPixel = pixel;
                        pickCtrl = ctrl;
                        pickShift = shift;
                        pickAlt = alt;
                        applyPick(slot == Stage::NONE ? 0 : slot + 1);
                    }
                    if (slot == Stage::NONE || ctrl || shift || !placeGizmo2D()) { return false; }
                    h = Gizmo2DHandle::BODY;
                }
                if (!begin2D(h, pixel)) { return false; }
                if (grabbed) { *grabbed = h; }
                viewDrag = ViewDrag::GIZMO2D;
                return true;
            }

            /// 2D 끌기 시작: 노드마다 시작 Transform2D 값·부모 전역, 고칠 칸의 시작 값(피벗이면 그 부품 pivot 도).
            bool begin2D(Gizmo2DHandle h, const vec2& pixel) {
                if (!gizmo2d.beginDrag(h, gizmoView2d, pixel)) { return false; }
                gizmo2dNodes.clear();
                gizmo2dFields.clear();
                pivot2dPart = nullptr;
                gizmoMoved = false;
                const Stage& s = doc->stage();
                auto remember = [&](uint64_t id, uint32_t k, const char* part, const char* field) {
                    Gizmo2DField f;
                    f.id = id;
                    f.part = part;
                    f.field = field;
                    if (s.getField(k, part, field, &f.before)) { gizmo2dFields.pushBack(std::move(f)); }
                };
                auto numbers = [&](uint32_t k, const char* part, const char* field, float* out, uint8_t n) {
                    StageValue v;
                    if (!s.getField(k, part, field, &v) || v.kind != StageValue::Kind::NUMBERS || v.count < n) { return false; }
                    for (uint8_t i = 0; i < n; ++i) { out[i] = float(v.numbers[i]); }
                    return true;
                };
                uint32_t primarySlot = Stage::NONE;
                for (const Selection::Node& sn : selection.nodes()) {
                    const uint32_t k = s.findId(sn.first, sn.second);
                    if (k == Stage::NONE || !s.nodeView(k).editable()) { continue; }
                    const Stage::NodeView v = s.nodeView(k);
                    Affine2D g;
                    if (!nodeGlobal2D(v.entity, &g)) { continue; }
                    Gizmo2DNode n;
                    n.id = v.id;
                    float p[2] = { 0, 0 }, r[1] = { 0 }, c[2] = { 1, 1 };
                    numbers(k, "Transform2D", "position", p, 2);
                    numbers(k, "Transform2D", "rotation", r, 1);
                    numbers(k, "Transform2D", "scale", c, 2);
                    n.start.position = vec2(p[0], p[1]);
                    n.start.rotation = r[0];
                    n.start.scale = vec2(c[0], c[1]);
                    // 부모 노드에 Transform2D 가 없으면 맨 위(놓기와 같음)
                    if (v.parent != Stage::NONE) { nodeGlobal2D(s.nodeView(v.parent).entity, &n.parent); }
                    gizmo2dNodes.pushBack(n);
                    remember(v.id, k, "Transform2D", "position");
                    remember(v.id, k, "Transform2D", "rotation");
                    remember(v.id, k, "Transform2D", "scale");
                    primarySlot = k;
                }
                if (h == Gizmo2DHandle::PIVOT) {
                    const char* part = primarySlot != Stage::NONE ? pivotPart2D(s.nodeView(primarySlot).entity) : nullptr;
                    float pv[2] = { 0, 0 }, sz[2] = { 0, 0 };
                    if (!part || !numbers(primarySlot, part, "pivot", pv, 2)) {
                        gizmo2d.endDrag();
                        gizmo2dNodes.clear();
                        gizmo2dFields.clear();
                        return false;
                    }
                    const Stage::NodeView v = s.nodeView(primarySlot);
                    numbers(primarySlot, part, "size", sz, 2);
                    // 크기 0(텍스처 픽셀 크기)이면 그 부품 항목의 지역 경계에서
                    if (sz[0] == 0.0f || sz[1] == 0.0f) {
                        Array<Item2D> its;
                        nodeItems2D(v.entity, part, &its);
                        if (!its.empty() && its[0].item->getLocalBoundsKind() == SceneBounds2D::AABB) {
                            const AABB2D b = its[0].item->getLocalAABB();
                            if (!b.isEmpty()) {
                                if (sz[0] == 0.0f) { sz[0] = b.max.x - b.min.x; }
                                if (sz[1] == 0.0f) { sz[1] = b.max.y - b.min.y; }
                            }
                        }
                    }
                    pivot2dPart = part;
                    pivot2dId = v.id;
                    pivot2dStart = vec2(pv[0], pv[1]);
                    pivot2dSize = vec2(sz[0], sz[1]);
                    nodeGlobal2D(v.entity, &pivot2dGlobal);
                    pivot2dParent = gizmo2dNodes.back().parent;
                    remember(v.id, primarySlot, part, "pivot");
                }
                return true;
            }

            /// 끄는 동안: 시작부터의 변화를 노드마다 바로(살아 있는 부품). Ctrl 이면 스냅(이동·피벗은 월드 1 단위 — 픽셀 격자).
            void move2D(const vec2& pixel, bool snapOn) {
                if (!gizmo2d.dragging() || !doc || !doc->isOpen()) { return; }
                GizmoSnap snap = settings.snap;
                snap.move = 1.0f;
                const Gizmo2DDelta d = gizmo2d.drag(gizmoView2d, pixel, snapOn ? &snap : nullptr);
                Stage& s = doc->stage();
                auto set = [&](uint32_t k, const char* part, const char* field, const float* v, uint8_t n) {
                    StageValue x;
                    x.kind = StageValue::Kind::NUMBERS;
                    x.count = n;
                    for (uint8_t i = 0; i < n; ++i) { x.numbers[i] = double(v[i]); }
                    s.setField(k, part, field, x, doc->registry(), doc->assets());
                };
                if (gizmo2d.active() == Gizmo2DHandle::PIVOT) {
                    const uint32_t k = s.findId(0, pivot2dId);
                    if (k == Stage::NONE || !pivot2dPart) { return; }
                    // 새 원점의 노드 지역 자리 / 크기 = pivot 의 변화, 위치는 부모 공간의 새 원점(그림은 제자리)
                    Affine2D inv, parentInv;
                    pivot2dGlobal.inverse(&inv);
                    pivot2dParent.inverse(&parentInv);
                    const vec2 l = inv.point(d.pivotTo);
                    const float np[2] = { pivot2dStart.x + (pivot2dSize.x != 0.0f ? l.x / pivot2dSize.x : 0.0f),
                                          pivot2dStart.y + (pivot2dSize.y != 0.0f ? l.y / pivot2dSize.y : 0.0f) };
                    const vec2 pos = parentInv.point(d.pivotTo);
                    const float pp[2] = { pos.x, pos.y };
                    set(k, pivot2dPart, "pivot", np, 2);
                    set(k, "Transform2D", "position", pp, 2);
                }
                else {
                    for (const Gizmo2DNode& g : gizmo2dNodes) {
                        const uint32_t k = s.findId(0, g.id);
                        if (k == Stage::NONE) { continue; }
                        const Gizmo2D::Local l = Gizmo2D::apply(g.start, g.parent, d);
                        const float p[2] = { l.position.x, l.position.y }, r[1] = { l.rotation }, c[2] = { l.scale.x, l.scale.y };
                        set(k, "Transform2D", "position", p, 2);
                        set(k, "Transform2D", "rotation", r, 1);
                        set(k, "Transform2D", "scale", c, 2);
                    }
                }
                gizmoMoved = true;
            }

            /// 놓음: 끌기 한 번 = 명령 하나(바뀐 칸만, 여럿이면 묶음 — 3D 기즈모와 같음).
            void release2D() {
                const Gizmo2DHandle h = gizmo2d.active();
                gizmo2d.endDrag();
                if (doc && doc->isOpen() && gizmoMoved) {
                    Stage& s = doc->stage();
                    const char* what = h == Gizmo2DHandle::PIVOT ? "gizmo pivot" : h == Gizmo2DHandle::BODY ? "gizmo move"
                                     : gizmo2d.mode == GizmoMode::MOVE ? "gizmo move" : gizmo2d.mode == GizmoMode::ROTATE ? "gizmo rotate" : "gizmo scale";
                    auto group = makeUnique<GroupCommand>(what);
                    for (const Gizmo2DField& f : gizmo2dFields) {
                        const uint32_t k = s.findId(0, f.id);
                        if (k == Stage::NONE) { continue; }
                        StageValue after;
                        if (!s.getField(k, f.part, f.field, &after)) { continue; }
                        bool same = after.kind == f.before.kind && after.count == f.before.count;
                        for (size_t i = 0; same && i < f.before.count && i < 4; ++i) { same = std::fabs(after.numbers[i] - f.before.numbers[i]) <= 1e-7; }
                        if (!same) { group->commands.pushBack(makeUnique<SetFieldCommand>(f.id, f.part, f.field, f.before, after)); }
                    }
                    if (group->commands.size() == 1) { doc->history().push(std::move(group->commands[0])); }
                    else if (!group->commands.empty()) { doc->history().push(std::move(group)); }
                    inspectorDirty = true;
                }
                gizmo2dNodes.clear();
                gizmo2dFields.clear();
                pivot2dPart = nullptr;
                gizmoMoved = false;
            }

            /// 툴 2D 카메라를 선택(없으면 장 전체)의 2D 경계에 맞춤. 맞출 것이 없으면 false.
            bool frame2D() {
                if (!doc || !doc->isOpen() || !viewport) { return false; }
                const Stage& s = doc->stage();
                vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
                bool any = false;
                auto extend = [&](const vec2& p) {
                    lo = vec2(yr::min(lo.x, p.x), yr::min(lo.y, p.y));
                    hi = vec2(yr::max(hi.x, p.x), yr::max(hi.y, p.y));
                    any = true;
                };
                Array<uint8_t> in(s.nodeSlots(), 0);
                Array<Item2D> items;
                vec2 corners[4];
                for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                    const Stage::NodeView v = s.nodeView(i);
                    if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                    in[i] = selection.empty() || selection.contains({ v.scope, v.id }) || (v.parent != Stage::NONE && in[v.parent]);
                    if (!in[i]) { continue; }
                    items.clear();
                    nodeItems2D(v.entity, nullptr, &items);
                    for (const Item2D& it : items) {
                        if (!itemCorners2D(it, corners)) { continue; }
                        for (const vec2& c : corners) { extend(c); }
                    }
                    Affine2D g;
                    if (items.empty() && nodeGlobal2D(v.entity, &g)) { extend(g.t); }
                }
                return any && camera2d.frame(lo, hi, vec2(float(viewport->pixelWidth()), float(viewport->pixelHeight())));
            }

            // ---- RequestHost(spec-17 T7): 요청이 부르는 툴 상태 ----
            StageDoc* stageDoc() override { return doc.get(); }
            bool humanEditing() const override { return (doc && doc->history().isOpen()) || viewDrag == ViewDrag::GIZMO || viewDrag == ViewDrag::GIZMO2D; }
            void openStage(const String& path, bool create, bool discard, Function<void(bool, const String&)> done) override {
                // 장 줄과 같은 길(stageWanted — 이번 tick 에 엶)
                if (discard) { discardArmed = path.clone(); }
                stageWanted = path.clone();
                stageCreate = create;
                stageReply = std::move(done);
            }
            Selection& selected() override { return selection; }
            void changed() override {
                treeDirty = inspectorDirty = true;
                activity = yr::max(activity, 4u);
            }
            bool pick(float x, float y, bool ctrl, bool shift, bool alt, Function<void(Selection::Node)> done) override {
                if (!viewport || !doc || !doc->isOpen() || pickReply) { return false; }
                pickReply = std::move(done);   // 2D 보기는 pickAt 안에서 바로 답함
                pickAt(x, y, ctrl, shift, alt);
                activity = yr::max(activity, 8u);
                return true;
            }
            bool captureView(Function<void(bool, uint32_t, uint32_t, Array<uint8_t>)> done) override {
                if (!overlay.node() || !doc || !doc->isOpen() || captureReply) { return false; }
                captureReply = std::move(done);
                captureWanted = true;
                activity = yr::max(activity, 8u);
                return true;
            }
            ToolCamera* viewCamera() override {
                if (stageCamera) { return nullptr; }
                cameraDirty = true;
                return &camera;
            }
            void frameView() override { frameWanted = true; }
            bool view2D() const override { return view2d; }
            /// 2D 보기를 켜고 끕니다. 처음 켤 때(장마다) 툴 2D 카메라를 지금 보이는 장 Camera2D(없으면 원점·1:1)에 맞춥니다.
            void setView2D(bool on) override {
                if (on == view2d || viewDrag == ViewDrag::GIZMO) { return; }
                if (viewDrag == ViewDrag::GIZMO2D) { release2D(); }
                viewDrag = ViewDrag::NONE;
                gizmo2d.hover = Gizmo2DHandle::NONE;
                view2d = on;
                if (on && doc && doc->isOpen() && camera2dStage != doc->path()) {
                    camera2dStage = doc->path().clone();
                    ToolCamera2D::State st;
                    cmat3 m;
                    if (view && view->stageCamera2D(&m)) {
                        const Affine2D a = Affine2D::from(m);
                        const float k = a.x.length();
                        if (k > 0.0f && std::isfinite(k)) {
                            st.zoom = 1.0f / k;
                            st.position = a.t;
                        }
                    }
                    camera2d.setState(st);
                }
                if (auto* c = dynamic_cast<ui::Check*>(root.find("view-2d"))) {
                    if (c->checked() != on) { c->setChecked(on); }
                }
                activity = yr::max(activity, 4u);
            }
            ToolCamera2D* viewCamera2D() override { return &camera2d; }
            bool frameView2D() override { return frame2D(); }
            bool drag2D(const vec2& from, const vec2& to, bool ctrl, bool shift, bool snap, int mode, String* handle) override {
                if (!view2d || !viewport || !doc || !doc->isOpen() || viewDrag != ViewDrag::NONE) { return false; }
                if (mode >= 0 && mode <= 2) { gizmo.mode = GizmoMode(mode); }
                Gizmo2DHandle h = Gizmo2DHandle::NONE;
                if (press2D(from, ctrl, shift, false, &h)) {
                    move2D(to, snap);
                    release2D();
                    viewDrag = ViewDrag::NONE;
                }
                const char* names[7] = { "none", "x", "y", "center", "ring", "body", "pivot" };
                *handle = names[size_t(h)];
                changed();
                return true;
            }
            Json logTail(size_t n) override {
                Json out = Json::array();
                const size_t from = history.size() > n ? history.size() - n : 0;
                for (size_t i = from; i < history.size(); ++i) {
                    const LogLevel lv = history[i].level;
                    out.pushBack({ { "level", lv == LogLevel::FAILURE ? "failure" : lv == LogLevel::WARNING ? "warning" : "info" }, { "text", history[i].text.cStr() } });
                }
                return out;
            }
            Json status() override {
                uint32_t cli = 0, mcp = 0;
                for (const auto& k : clientKinds) { (k.second == CommandSource::MCP ? mcp : cli)++; }
                if (gArgs.mcp && headless) { ++mcp; }
                return { { "project", hasProject ? Json(project.folder.cStr()) : Json(nullptr) },
                         { "projectName", hasProject ? Json(project.name.cStr()) : Json(nullptr) },
                         { "backend", backendName() },
                         { "headless", headless },
                         { "pipe", pipe ? Json(PipeServer::nameFor(project.folder).cStr()) : Json(nullptr) },
                         { "clients", { { "cli", cli }, { "mcp", mcp } } },
                         { "notice", noticeText.cStr() },
                         { "journal", doc && doc->isOpen() ? Json{ { "lines", doc->journalLines() }, { "base", [&] {
                                                                       char b[17];
                                                                       std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(doc->baseHash()));
                                                                       return Json(b);
                                                                   }() }, { "usable", doc->journalUsable() } }
                                                           : Json(nullptr) },
                         { "reload", lastReload.isNull() ? Json(nullptr) : lastReload },
                         { "game", { { "loaded", game.loaded() },
                                     { "dll", game.loaded() ? Json(game.dll().cStr()) : Json(nullptr) },
                                     { "abi", game.abi() ? Json(game.abi()) : Json(nullptr) },
                                     { "build", lastBuild.isNull() ? Json(nullptr) : lastBuild } } } };
            }
            void reloadProject() override {
                if (!hasProject) { return; }
                Project p;
                String detail;
                if (Project::open(project.folder, &p, &detail) != Project::Result::OK) {
                    LOGERROR("[tool] project: reload failed", project.folder, detail);
                    return;
                }
                project = std::move(p);
                if (doc) { doc->setAssetsDir(project.assetsPath()); }
                LOGWITH("[tool] project settings reloaded", project.folder);
            }
            void notice(const String& text) override {
                LOGWARN("[tool]", text);
                noticeText = text.clone();
            }
            bool stageOpenElsewhere(const String& stage) override {
                // 파이프의 주인(열린 툴 자신)이면 물을 곳이 없음. 아니면 그 툴에 지금 장을 물음(없으면 거절하지 않음)
                if (pipe || !hasProject) { return false; }
                PipeClient c;
                if (!c.connect(PipeServer::nameFor(project.folder), 300)) { return false; }
                String reply;
                if (!c.call(String("{\"id\":\"open?\",\"op\":\"query.status\",\"from\":\"cli\"}"), &reply)) { return false; }
                const Json r = Json::parse(reply.data(), reply.size());
                const char* open = r.isObject() && r["result"].isObject() ? r["result"].value("stage", "") : "";
                String a(open), b = stage.clone();
                for (String* t : { &a, &b }) {
                    for (char& ch : *t) {
                        if (ch == '\\') { ch = '/'; }
                        else if (ch >= 'A' && ch <= 'Z') { ch = char(ch - 'A' + 'a'); }
                    }
                }
                return !a.empty() && a == b;
            }
            void exportGame(const String& backend, Function<void(bool, Json, const String&)> done) override {
                if (exportWanted || exporting || exportDone) {
                    done(false, Json(), "an export is already running");
                    return;
                }
                exportBackendAsked = backend.clone();
                exportSteps = Json::array();
                exportDone = std::move(done);
                exportWanted = true;
            }
            void reloadAssets(const Array<String>& wanted, Function<void(Json)> done) override {
                Json result = Json{ { "packs", Json::array() }, { "swapped", Json::array() }, { "failed", Json::array() }, { "later", Json::array() } };
                if (!doc || !assets) {
                    done(result);
                    return;
                }
                const char* assetReasons[] = { "NONE", "NOT_FOUND", "IO", "BAD_PACK", "DECOMPRESS", "COMPRESSED_REGION", "TOO_LARGE" };
                const char* loadResults[] = { "OK", "READ", "NO_LOADER", "DECODE", "DEPENDENCY", "CYCLE", "CANCELLED", "TYPE_MISMATCH", "NOT_RELOADABLE" };
                const char* typeNames[] = { "shader", "font", "string table", "audio", "texture", "blob", "ui document", "ui style", "ui atlas",
                                            "mesh", "material", "model", "pipeline", "stage" };
                // 붙인 팩과 같은 파일인지(정규화·대소문자 무시)
                auto same = [](const String& a, const String& b) {
                    std::error_code ec;
                    String x(std::filesystem::weakly_canonical(std::filesystem::u8path(a.cStr()), ec).u8string().c_str());
                    String y(std::filesystem::weakly_canonical(std::filesystem::u8path(b.cStr()), ec).u8string().c_str());
                    for (char& c : x) { if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } }
                    for (char& c : y) { if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } }
                    return x == y;
                };
                Array<String> list = wanted.empty() ? doc->packs().clone() : wanted.clone();
                Array<AssetId> ids;
                bool fresh = false;
                for (const String& p : list) {
                    String attached;
                    for (const String& a : doc->packs()) {
                        if (same(a, p)) { attached = a.clone(); }
                    }
                    if (attached.empty()) {
                        fresh = true;   // 새 팩: 붙이기만(살아 있는 것이 없음)
                        continue;
                    }
                    result["packs"].pushBack(attached.cStr());
                    Array<PackChange> changed;
                    if (!assets->reattachPack(attached.cStr(), &changed)) {
                        const uint32_t why = uint32_t(lastAssetReason());
                        result["failed"].pushBack(Json{ { "path", attached.cStr() }, { "result", "READ" }, { "detail", why < 7 ? assetReasons[why] : "?" } });
                        notice("Reload failed: " + attached + " READ " + (why < 7 ? assetReasons[why] : "?") + " - kept the old content");
                        continue;
                    }
                    for (const PackChange& c : changed) {
                        const AssetType t = c.type;
                        if (t == AssetType::TEXTURE || t == AssetType::MATERIAL || t == AssetType::MESH || t == AssetType::MODEL) { ids.pushBack(AssetId{ t, c.path.clone() }); }
                        else if (!c.removed) {
                            const String what = uint32_t(t) < 14 ? typeNames[uint32_t(t)] : "?";
                            result["later"].pushBack(c.path.cStr());
                            LOGWITH("[tool]", c.path, "changed:", what, "reload comes later");
                        }
                    }
                }
                if (fresh) { doc->setAssetsDir(doc->assetsDir()); }   // 새로 생긴 팩을 붙임
                if (!result["later"].empty()) { noticeText = String(result["later"].at(0).asString()) + " changed: reload comes later"; }
                if (ids.empty()) {
                    lastReload = Json{ { "swapped", 0 }, { "failed", result["failed"] }, { "at", Context::frameSN } };
                    done(result);
                    return;
                }
                // 메시 전체를 그리던 항목(바뀐 메시면 새 메시 전체로 다시 놓음 — 장의 글은 first·count 를 지금 값으로 적음)
                if (doc->isOpen()) {
                    const Stage& s = doc->stage();
                    for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                        const auto r = s.nodeView(i).entity.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                        if (!r || !r->mesh || !r->item || s.nodeView(i).path.empty()) { continue; }
                        const SceneGeometry& g = r->item->getGeometry();
                        if (g.first == 0 && g.count == r->mesh->indexCount()) { wholeRange.insert(String(s.nodeView(i).path)); }
                    }
                }
                assets->reload(ids, [this, result, done, loadResults](const AssetReloadReport& report) mutable {
                    for (const AssetId& id : report.swapped) { result["swapped"].pushBack(id.path.cStr()); }
                    for (const AssetReloadReport::Failure& f : report.failed) {
                        const uint32_t r = uint32_t(f.result);
                        result["failed"].pushBack(Json{ { "path", f.id.path.cStr() }, { "result", r < 9 ? loadResults[r] : "?" }, { "detail", f.detail } });
                        notice("Reload failed: " + f.id.path + " " + (r < 9 ? loadResults[r] : "?") + " " + String::number(f.detail) + " - kept the old content");
                    }
                    if (!report.swapped.empty()) {
                        assetsSwapped = true;
                        reloadShown = "Reloaded " + String::number(report.swapped.size());
                        reloadShownUntil = TimePoint::now() + Duration::s(3);
                        LOGWITH("[tool] reloaded", report.swapped.size(), "assets, failed", report.failed.size());
                    }
                    lastReload = Json{ { "swapped", report.swapped.size() }, { "assets", result["swapped"] }, { "failed", result["failed"] }, { "at", Context::frameSN } };
                    activity = yr::max(activity, 8u);
                    done(result);
                });
            }

        private:
            uint32_t captureHold = 0, captureWaits = 0;
            /// 명령줄 --pick 이 있었는가(캡처 검사가 결과를 봄).
            bool pickExpected = false;

            static void onReadback(const ReadbackResult& r, void* user) {
                ToolApp* self = static_cast<ToolApp*>(user);
                --self->pendingReadback;
                if (r.result != GfxResult::OK || !r.data || r.format != TextureFormat::RGBA8_UNORM) {
                    self->fail("readback");
                    return;
                }
                self->writeCapture(r);
                self->checkCapture(r);
            }

            void writeCapture(const ReadbackResult& r) {
                GpuTestImageHeader h;
                h.width = r.width;
                h.height = r.height;
                h.channels = 4;
                h.engineFormat = uint32_t(r.format);
                std::snprintf(h.label, sizeof(h.label), "ouroboros %s", backendName());
                Array<uint8_t> pixels(size_t(r.width) * r.height * 4);
                for (uint32_t y = 0; y < r.height; ++y) {
                    std::memcpy(pixels.data() + size_t(y) * r.width * 4, static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, size_t(r.width) * 4);
                }
                Array<uint8_t> file(sizeof(h));
                std::memcpy(file.data(), &h, sizeof(h));
                file.insert(file.end(), pixels.begin(), pixels.end());
                Array<uint8_t> png;
                auto sink = [](void* ctx, void* data, int size) {
                    auto* v = static_cast<Array<uint8_t>*>(ctx);
                    v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
                };
                const bool encoded = stbi_write_png_to_func(sink, &png, int(r.width), int(r.height), 4, pixels.data(), int(r.width * 4)) != 0;
                const String paths[2] = { gArgs.capture + ".yrimg", gArgs.capture + ".png" };
                const Array<uint8_t>* bytes[2] = { &file, &png };
                for (int i = 0; i < 2; ++i) {
                    std::ofstream o(std::filesystem::u8path(paths[i].cStr()), std::ios::binary | std::ios::trunc);
                    if (!o || !o.write(reinterpret_cast<const char*>(bytes[i]->data()), std::streamsize(bytes[i]->size())) || (i == 1 && !encoded)) {
                        fail(("write " + paths[i]).cStr());
                    }
                }
            }

            /// 자기 검사: 뷰포트 가운데 = 지우기 색, 분할선마다 손잡이 가운데 = handle-color, 윗줄·제목 표시줄 왼쪽 위 = 바탕색.
            void checkCapture(const ReadbackResult& r) {
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t checked = 0, failed = 0;
                auto expect = [&](float fx, float fy, const float* rgba, const char* what) {
                    const int x = int(fx), y = int(fy);
                    if (x < 0 || y < 0 || uint32_t(x) >= r.width || uint32_t(y) >= r.height) {
                        LOGERROR("[tool] check outside", what, x, y);
                        ++failed;
                        return;
                    }
                    const uint8_t* p = px + size_t(y) * r.rowBytes + size_t(x) * 4;
                    ++checked;
                    for (int k = 0; k < 3; ++k) {
                        const int want = int(std::lround(rgba[k] * 255.0f));
                        if (std::abs(int(p[k]) - want) > CHECK_TOLERANCE) {
                            LOGERROR("[tool] check", what, "at", x, y, "got", int(p[0]), int(p[1]), int(p[2]), "want", int(std::lround(rgba[0] * 255.0f)),
                                     int(std::lround(rgba[1] * 255.0f)), int(std::lround(rgba[2] * 255.0f)));
                            ++failed;
                            return;
                        }
                    }
                };
                if (viewport && viewport->layout().visible && viewport->rect().width > 0) {
                    const ui::Rect& v = viewport->rect();
                    if (!doc || !doc->isOpen()) { expect(v.x + v.width * 0.5f, v.y + v.height * 0.5f, VIEW_CLEAR, "viewport"); }
                    else {
                        // 장: 왼쪽 위 모서리 = 바탕(하늘), 가운데 = 그린 것(바탕이 아님)
                        expect(v.x + 3, v.y + 3, VIEW_CLEAR, "viewport corner");
                        const int x = int(v.x + v.width * 0.5f), y = int(v.y + v.height * 0.5f);
                        const uint8_t* p = px + size_t(y) * r.rowBytes + size_t(x) * 4;
                        int d = 0;
                        for (int k = 0; k < 3; ++k) { d += std::abs(int(p[k]) - int(std::lround(VIEW_CLEAR[k] * 255.0f))); }
                        ++checked;
                        if (d <= 3 * CHECK_TOLERANCE) {
                            LOGERROR("[tool] check viewport center shows nothing of the stage at", x, y);
                            ++failed;
                        }
                    }
                }
                bool found = false;
                Array<ui::Element*> stack{ dock };
                while (!stack.empty()) {
                    ui::Element* e = stack.back();
                    stack.popBack();
                    for (size_t i = 0; i < e->childCount(); ++i) { stack.pushBack(e->child(i)); }
                    auto* s = dynamic_cast<ui::Split*>(e);
                    if (!s || !s->layout().visible || s->childCount() < 2) { continue; }
                    float c[4];
                    if (!ui::Values::parseColor(s->property("handle-color", &found), c) || !found) { continue; }
                    const ui::Rect& a = s->child(0)->rect();
                    const ui::Rect& b = s->child(1)->rect();
                    const bool column = s->property("direction", &found) == "column";
                    if (column) { expect(s->rect().x + s->rect().width * 0.5f, (a.y + a.height + b.y) * 0.5f, c, "split handle"); }
                    else { expect((a.x + a.width + b.x) * 0.5f, s->rect().y + s->rect().height * 0.5f, c, "split handle"); }
                }
                if (ui::Element* bar = root.find("topbar")) {
                    float c[4];
                    if (ui::Values::parseColor(bar->property("background", &found), c) && found) { expect(bar->rect().x + 1, bar->rect().y + 1, c, "topbar"); }
                }
                if (titleBar) {
                    float c[4];
                    if (ui::Values::parseColor(titleBar->property("background", &found), c) && found) {
                        expect(titleBar->rect().x + 1, titleBar->rect().y + 1, c, "titlebar");
                    }
                }
                if (pickExpected && !pickDone) {
                    LOGERROR("[tool] check --pick gave no result before the capture");
                    ++failed;
                }
                YR_LOG("[tool] capture checks %u, failed %u\n", checked, failed);
                if (failed || checked < 2) { checkFailed = true; }
            }

            bool setup() {
                for (const String& issue : gSettingsIssues) { LOGWARN("[tool] settings: ignored", issue, "in", gArgs.settings); }
                if (!renderer.create()) { fail("ui renderer"); return false; }
                // ---- 애셋(임베드 팩: 글꼴·테마별 스타일·마크업) ----
                if (!attachAssetPack(ouroboros_ui_yrpack, ouroboros_ui_yrpack_size)) { fail("attachAssetPack"); return false; }
                assets = makeUnique<AssetManager>(1);
                assets->enableReload();   // 고쳐 쓰기(spec-17 T4 — 툴만): 쓰는 쪽을 셈
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                assets->addLoader<MeshAsset>();
                assets->addLoader<ModelAsset>();
                assets->addLoader<PipelineDescriptor>();
                // 2D 장 부품(spec-53 J2D-3)
                assets->addLoader<Material2DAsset>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<TileSet>();
                assets->addLoader<TileMap>();
                registry.add("log-list", [] { return UniquePtr<ui::Element>(new LogList()); });
                registry.add("title-bar", [] { return UniquePtr<ui::Element>(new TitleBar()); });

                // ---- 그릴 자리 ----
                if (headless) {
                    RenderPassCreationOptions o;
                    o.width = width;
                    o.height = height;
                    o.color[0].format = TextureFormat::RGBA8_UNORM;
                    o.color[0].copySource = true;
                    RenderPass pass = Graphics::createRenderPass(o);
                    if (!pass) { fail("capture pass"); return false; }
                    uiNode = makeUnique<PassGraph>(pass, this);
                    captureTarget = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                    if (!captureTarget) { fail("capture copy target"); return false; }
                }
                else {
                    present = makeUnique<PresentGraph>(Window::getMainWindow());
                    RenderPassCreationOptions o;
                    o.color[0].clear[3] = 1.0f;
                    present->setPassOptions(o);
                    present->setRecorder(this);
                    input.add(&root);
                    restoreWindow();
                }
                // ---- 장 편집(T2): 뷰포트 렌더러(S)·Lit 머티리얼 로더(기술은 임베드 팩의 tool/lit)·등록표(빌트인 → 편집 표식 → 게임) ----
                view = makeUnique<StageView>();
                if (!view->create()) { fail("stage view"); return false; }
                // 뷰포트 툴 그리기(T3): 고르기 R32_UINT(G10c 정수 포맷)·윤곽 가림 R8·겹그리기
                if (!pickPass.create(TextureFormat::R32_UINT) || !maskPass.create(TextureFormat::R8_UNORM) || !overlay.create()) {
                    fail("viewport tools");
                    return false;
                }
                gizmo.space = settings.gizmoSpace;
                gizmo.pivot = settings.gizmoPivot;
                {
                    AssetReceipt<PipelineDescriptor> slot;
                    assets->order<PipelineDescriptor>("tool/lit", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) { fail("lit pipeline descriptor"); return false; }
                    litDescriptor = slot.ref();
                }
                if (!assets->addLoader<LitMaterial>(LitMaterialLoading{ &view->lit(), litDescriptor.get() })) { fail("LitMaterial loader"); return false; }
                doc = makeUnique<StageDoc>();
#if defined(YR_ENGINE_DLL)
                GameModule::sweepTemp();   // 끝난 툴·호스트가 남긴 게임 DLL 사본
                const GameParts gameParts = nullptr;   // 동적 꼴: 프로젝트를 열고 게임 DLL 을 올린 뒤(gameSwap)
#else
                // 정적 꼴: 툴 exe 에 링크된 등록(C++ 부품 뒤 굽는 스크립트 부품 — spec-37 JIa)
                const GameParts gameParts = +[](StageRegistry& r) { yr::game::registerParts(r); yr::game::registerHardParts(r); };
#endif
                if (!doc->create(&view->scene(), &view->scene2d(), &view->sprite(), assets.get(), gameParts)) { fail("stage registry"); return false; }
                // 요청 바닥(T7): 파이프·배치·MCP 가 같은 처리기로
                requests = makeUnique<Requests>(*this);
                requests->humanWaitSeconds = settings.humanWaitSeconds;
                inspector.onEdited = [this](bool structure) {
                    if (structure) { treeDirty = inspectorDirty = true; }
                };
                inspector.nodeOfPayload = [this](StringView payload, uint64_t* scope, uint64_t* id) {
                    char* end = nullptr;
                    const String p(payload);
                    const unsigned long item = std::strtoul(p.cStr(), &end, 10);
                    if (p.empty() || *end || item >= treeNodes.size()) { return false; }
                    *scope = treeNodes[item].first;
                    *id = treeNodes[item].second;
                    return true;
                };
                if (!buildUi()) { return false; }
                // 캡처는 설정에 쓰지 않으므로 프로젝트·장을 명령줄대로 열어도 됨(최근 목록은 이번에만)
                if (!gArgs.project.empty()) { openProject(gArgs.project, false); }
                else if (!headless && !settings.recent.empty()) {
                    // 다시 켤 때 되살리기(Q5): 명령줄 프로젝트가 없으면 최근 첫 프로젝트와 그 프로젝트의 마지막 장. 못 열면 알림만.
                    const String last = settings.recent.front().clone();
                    const Project::Result r = openProject(last, false);
                    if (r != Project::Result::OK) { noticeText = "Reopen failed: " + last + " (" + Project::resultName(r) + ")"; }
                    else if (gArgs.stage.empty()) {
                        stageWanted = settings.lastStage(project.folder);
                        stageRestoring = !stageWanted.empty();
                    }
                }
                pickExpected = gArgs.pick;
                if (!gArgs.stage.empty()) {
                    if (!hasProject) { fail("--stage needs a project"); return false; }
                    stageWanted = gArgs.stage.clone();
                }
                if ((!gArgs.batch.empty() || gArgs.mcp || !gArgs.exportTarget.empty()) && !hasProject) { fail("--batch, --mcp and --export need a project that opens"); return false; }
                if (!gArgs.exportTarget.empty()) {
                    // CLI --export(T8 P6): 프로젝트를 연 다음 tick 에 사슬(대상 windows 만 여기까지 옴 — 자리 대상은 windowOptions 에서 끝남)
                    exportBackendPick = gArgs.exportBackend.clone();
                    exportWanted = true;
                }
                if (!gArgs.batch.empty()) {
                    // 요청 줄(--batch -: 표준 입력)
                    String line;
                    if (gArgs.batch == "-") {
                        while (ResultOut::readLine(&line)) { batchLines.pushBack(std::move(line)); }
                    }
                    else {
                        std::ifstream f(std::filesystem::u8path(gArgs.batch.cStr()), std::ios::binary);
                        if (!f) { fail(("cannot read --batch " + gArgs.batch).cStr()); return false; }
                        std::string raw;
                        while (std::getline(f, raw)) {
                            if (!raw.empty() && raw.back() == '\r') { raw.pop_back(); }
                            batchLines.pushBack(String(raw.data(), raw.size()));
                        }
                    }
                    LOGWITH("[tool] batch", gArgs.batch, "lines", batchLines.size(), gArgs.keepGoing ? "(keep going)" : "");
                }
                if (gArgs.mcp) {
                    // 스스로 처리하는 MCP(툴이 떠 있지 않았음): stdin 스레드가 자기 큐로 넣고 메인 스레드의 답을 기다림
                    mcpThread = std::thread([this] {
                        McpBridge bridge([this](const String& request, String* reply) {
                            uint64_t ticket = 0;
                            {
                                LockGuard g(local.mutex);
                                if (local.closing) { return false; }
                                ticket = LOCAL_CLIENT | local.next++;
                            }
                            queue.push(ticket, request.clone(), CommandSource::MCP);
                            LockGuard g(local.mutex);
                            while (!local.closing && !local.replies.contains(ticket)) { local.cv.wait(g); }
                            auto it = local.replies.locate(ticket);
                            if (it == local.replies.end()) { return false; }
                            *reply = std::move(it->second);
                            local.replies.erase(it);
                            return true;
                        });
                        bridge.runStdio();
                        mcpDone = true;
                    });
                    LOGWITH("[tool] mcp: serving on stdio (hidden window — no tool was open for this project)");
                }
                LOGWITH("[tool] ouroboros", backendName(), "settings", gArgs.settings.empty() ? String("(none)") : gArgs.settings.clone());
                return true;
            }

            /// 테마의 문서로 UI 를 (다시) 만듭니다: 설정의 배치·로그 거르기·열린 프로젝트·지금까지의 로그 줄을 그대로 둡니다.
            bool buildUi() {
                const char* docPath = settings.theme == Settings::Theme::DARK ? "tool/main_dark" : "tool/main_light";
                AssetReceipt<ui::Document> slot;
                assets->order<ui::Document>(docPath, &slot);
                assets->wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    LOGERROR("[tool] document", docPath, "result", unsigned(slot.result()), "detail", slot.detail());
                    fail("document");
                    return false;
                }
                AssetRef<ui::Document> uiDoc = slot.ref();
                if (root.build(uiDoc, registry) != ui::Root::Result::OK) { fail("build"); return false; }
                document = uiDoc;   // 옛 문서는 옛 트리를 버린 뒤에 놓음
                dock = root.find("dock");
                holder = root.find("holder");
                pathField = dynamic_cast<ui::TextField*>(root.find("path"));
                recentList = dynamic_cast<ui::Dropdown*>(root.find("recent"));
                themeList = dynamic_cast<ui::Dropdown*>(root.find("theme"));
                projectName = dynamic_cast<ui::Text*>(root.find("project-name"));
                viewport = dynamic_cast<ui::Viewport*>(root.find("viewport"));
                logList = dynamic_cast<LogList*>(root.find("log"));
                gameLogList = dynamic_cast<LogList*>(root.find("game-log"));
                titleBar = dynamic_cast<TitleBar*>(root.find("titlebar"));
                tree = dynamic_cast<ui::TreeView*>(root.find("tree"));
                menu = dynamic_cast<ui::ContextMenu*>(root.find("menu"));
                stageList = dynamic_cast<ui::Dropdown*>(root.find("stages"));
                stagePath = dynamic_cast<ui::TextField*>(root.find("stage-path"));
                shownTitle.clear();
                shownExternal.clear();
                shownPerf.clear();
                shownJournal.clear();
                shownNotice.clear();
                const char* checkIds[3] = { "log-info", "log-warning", "log-failure" };
                for (int i = 0; i < 3; ++i) { logChecks[i] = dynamic_cast<ui::Check*>(root.find(checkIds[i])); }
                if (!dock || !holder || !pathField || !recentList || !themeList || !projectName || !viewport || !logList || !logChecks[0] || !logChecks[1]
                    || !logChecks[2] || !titleBar || !tree || !stageList || !stagePath || !root.find("inspector")) {
                    fail("document elements");
                    return false;
                }

                // ---- 도킹 자리: 설정의 배치대로 split·tabs 를 만들고 패널을 옮겨 넣음 ----
                Array<Pair<const DockNode*, ui::Element*>> stack{ { settings.layout.get(), dock } };
                while (!stack.empty()) {
                    const DockNode* n = stack.back().first;
                    ui::Element* parent = stack.back().second;
                    stack.popBack();
                    if (n->kind == DockNode::Kind::SPLIT) {
                        ui::Element* s = parent->addChild("split");
                        char buf[32];
                        std::snprintf(buf, sizeof(buf), "%g", double(n->ratio));
                        s->setProperty("direction", n->column ? "column" : "row");
                        s->setProperty("ratio", buf);
                        s->setProperty("width", "fill");
                        s->setProperty("height", "fill");
                        stack.pushBack({ n->second.get(), s });
                        stack.pushBack({ n->first.get(), s });
                    }
                    else {
                        auto* t = dynamic_cast<ui::TabGroup*>(parent->addChild("tabs"));
                        if (!t) { fail("tabs"); return false; }
                        t->setProperty("width", "fill");
                        t->setProperty("height", "fill");
                        for (const String& p : n->panels) {
                            ui::Element* panel = root.find("p-" + p);
                            if (!panel || !panel->moveTo(t, t->childCount())) { fail(("panel " + p).cStr()); return false; }
                        }
                        t->setSelected(n->selected);
                    }
                }
                // 배치가 바뀌면 설정에 씀(끄는 동안의 분할선 CHANGE 는 손잡이를 놓을 때까지 모아 쓰지 않음 — 놓는 뗌은 이벤트가 없어 tick 에서)
                dock->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    const bool layoutEvent = ev.type == ui::EventType::DOCK
                        || (ev.type == ui::EventType::CHANGE && (dynamic_cast<ui::Split*>(ev.target) || dynamic_cast<ui::TabGroup*>(ev.target)));
                    if (layoutEvent && !headless) { layoutDirty = true; }
                    return false;
                });

                // ---- 제목 표시줄: 단추(최소화·최대화/되돌리기·닫기). 끌기는 windowFrame ----
                titleBar->setMaximized(capture ? (settings.maximized || settings.fullscreen) : false);
                titleBar->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK || headless) { return false; }
                    Window& w = Window::getMainWindow();
                    const TitleBar::Part p = TitleBar::Part(uint8_t(ev.value));
                    if (p == TitleBar::Part::MINIMIZE) { w.minimize(); }
                    else if (p == TitleBar::Part::MAXIMIZE) {
                        if (w.isFullscreenWindow()) { w.exitFullscreenWindow(); }
                        else if (w.isMaximized()) { w.restore(); }
                        else { w.maximize(); }
                    }
                    else if (p == TitleBar::Part::CLOSE) { w.close(); }
                    return true;
                });

                // ---- 윗줄 ----
                recentList->setOptions(settings.recent);
                if (hasProject) {
                    pathField->setProperty("text", project.folder);
                    const String label = project.name + (project.build == Project::Build::DYNAMIC ? "  (dynamic)" : "  (static)");
                    projectName->setText(label.size() && label[0] == '@' ? "@" + label : label.clone());
                }
                if (ui::Element* b = root.find("open")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK) { openProject(String(pathField->text()), false); }
                        return false;
                    });
                }
                if (ui::Element* b = root.find("create")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK) { openProject(String(pathField->text()), true); }
                        return false;
                    });
                }
                pathField->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::SUBMIT) { openProject(String(pathField->text()), false); }
                    return false;
                });
                recentList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE && size_t(ev.value) < settings.recent.size()) {
                        const String path = settings.recent[size_t(ev.value)].clone();
                        openProject(path, false);
                    }
                    return false;
                });
                // 테마: 바꾸면 다음 tick 에 UI 를 다시 만들고 설정에 씀
                themeList->setOptions({ "Light", "Dark" });
                themeList->setSelected(settings.theme == Settings::Theme::DARK ? 1 : 0);
                themeList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CHANGE) { return false; }
                    settings.theme = ev.value != 0 ? Settings::Theme::DARK : Settings::Theme::LIGHT;
                    rebuildWanted = true;
                    return false;
                });

                // ---- 로그: 거르기와 지금까지의 줄 ----
                const bool shows[3] = { settings.showInfo, settings.showWarning, settings.showFailure };
                const LogLevel levels[3] = { LogLevel::INFO, LogLevel::WARNING, LogLevel::FAILURE };
                for (int i = 0; i < 3; ++i) {
                    logChecks[i]->setChecked(shows[i]);
                    logList->setShown(levels[i], shows[i]);
                    logChecks[i]->setEventHandler([this, i](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        const bool on = ev.value != 0;
                        const LogLevel lv[3] = { LogLevel::INFO, LogLevel::WARNING, LogLevel::FAILURE };
                        logList->setShown(lv[i], on);
                        (i == 0 ? settings.showInfo : i == 1 ? settings.showWarning : settings.showFailure) = on;
                        if (!headless) { layoutDirty = true; }
                        return false;
                    });
                }
                if (capture) {
                    // 캡처는 백엔드마다 같은 그림이어야 하므로 엔진 로그(백엔드 이름·레이어 경고 등) 대신 수준마다 견본 한 줄(콘솔에는 그대로 나감)
                    logList->append(LogLevel::INFO, "info: 정보 줄 C:\\Users\\demo\\project.yrproject");
                    logList->append(LogLevel::WARNING, "warning: 경고 줄 [tool] settings");
                    logList->append(LogLevel::FAILURE, "failure: 실패 줄 (BAD_JSON)");
                }
                else {
                    for (const LogBuffer::Line& l : history) { logList->append(l.level, l.text); }
                    if (gameLogList) {
                        for (const String& l : gameHistory) { gameLogList->append(LogLevel::INFO, l); }
                    }
                }

                // ---- 뷰포트: 크기가 바뀌면 장 보기·고르기·가림·겹그리기 패스 노드를 새로(보기가 기록, P8) ----
                // 입력(T3): 왼쪽 = 기즈모 끌기 또는 고르기(Alt = 궤도), 가운데 = 화면 이동, 오른쪽 = 날기(Alt = 거리), 휠 = 거리·날기 속도.
                viewport->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::RESIZE) {
                        if (!(ev.size.x >= 1) || !(ev.size.y >= 1)) { return false; }
                        const uint32_t pw = uint32_t(ev.size.x), ph = uint32_t(ev.size.y);
                        UniquePtr<PassGraph> old, old2d, oldPick, oldMask, oldOverlay;
                        PassGraph* n = view->resize(pw, ph, &old, &old2d);
                        if (!n) { return false; }
                        PassGraph* mask = maskPass.resize(pw, ph, &oldMask);
                        pickPass.resize(pw, ph, &oldPick);
                        PassGraph* top = overlay.resize(n->getPass(), mask ? mask->getPass() : RenderPass(), &oldOverlay);
                        if (top) { top->setPredecessor(1, view->last()); }
                        GfxGraph* last = top ? static_cast<GfxGraph*>(top) : static_cast<GfxGraph*>(view->last());
                        if (present) { present->setPredecessor(1, last); }
                        if (uiNode) { uiNode->setPredecessor(1, last); }
                        if (pickPhase == 1) { pickPhase = 0; }   // 복사 요청은 옛 노드와 함께 버림
                        viewport->setTexture(n->getPass().colorTarget(0));
                        for (UniquePtr<PassGraph>* o : { &old, &old2d, &oldPick, &oldMask, &oldOverlay }) {
                            if (*o) { retired.pushBack({ ticks + 4, std::move(*o) }); }
                        }
                        return false;
                    }
                    if (!doc || !doc->isOpen() || headless) { return false; }
                    const ui::Rect& vr = viewport->rect();
                    if (!(vr.width > 0) || !(vr.height > 0)) { return false; }
                    const float sx = float(viewport->pixelWidth()) / vr.width, sy = float(viewport->pixelHeight()) / vr.height;
                    const vec2 pixel((ev.pos.x - vr.x) * sx, (ev.pos.y - vr.y) * sy);
                    Window& w = Window::getMainWindow();
                    const bool alt = w.isKeyDown(Key::LEFT_ALT) || w.isKeyDown(Key::RIGHT_ALT);
                    // 2D 보기(spec-53 J2D-5): 가운데·Alt + 왼쪽 끌기 = 화면 이동, 휠 = 확대, 왼쪽 = 2D 기즈모·몸 끌기·고르기(CPU)
                    if (view2d) {
                        const bool ctrl2 = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL);
                        const bool shift2 = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                        if (ev.type == ui::EventType::POINTER_DOWN) {
                            if (viewDrag != ViewDrag::NONE) { return true; }
                            if (ev.pointer == -3 || (ev.pointer == -1 && alt)) { viewDrag = ViewDrag::PAN2D; }
                            else if (ev.pointer == -1) {
                                press2D(pixel, ctrl2, shift2, alt, nullptr);
                                if (viewDrag == ViewDrag::NONE) { return true; }
                            }
                            if (viewDrag == ViewDrag::NONE) { return false; }
                            dragPointer = ev.pointer;
                            dragLast = ev.pos;
                            return true;
                        }
                        if (ev.type == ui::EventType::POINTER_MOVE) {
                            if (viewDrag == ViewDrag::NONE) {
                                gizmo2d.hover = gizmo2dShown && view2dValid ? gizmo2d.hit(gizmoView2d, pixel) : Gizmo2DHandle::NONE;
                                return false;
                            }
                            if (ev.pointer != dragPointer) { return false; }
                            const float dx = (ev.pos.x - dragLast.x) * sx, dy = (ev.pos.y - dragLast.y) * sy;
                            dragLast = ev.pos;
                            if (viewDrag == ViewDrag::PAN2D) { camera2d.pan(dx, dy); }
                            else if (viewDrag == ViewDrag::GIZMO2D) { move2D(pixel, ctrl2); }
                            return true;
                        }
                        if ((ev.type == ui::EventType::POINTER_UP || ev.type == ui::EventType::POINTER_CANCEL) && viewDrag != ViewDrag::NONE && ev.pointer == dragPointer) {
                            if (viewDrag == ViewDrag::GIZMO2D) { release2D(); }
                            viewDrag = ViewDrag::NONE;
                            return true;
                        }
                        if (ev.type == ui::EventType::WHEEL) {
                            camera2d.zoomAt(ev.delta.y, pixel);
                            return true;
                        }
                        return false;
                    }
                    Ray3D ray;
                    const bool hasRay = viewValid && gizmoView.ray(vec2(pixel.x + 0.5f, pixel.y + 0.5f), &ray);
                    if (ev.type == ui::EventType::POINTER_DOWN) {
                        if (viewDrag != ViewDrag::NONE) { return true; }
                        if (ev.pointer == -1) {
                            if (alt && !stageCamera) { viewDrag = ViewDrag::ORBIT; }
                            else {
                                const GizmoHandle h = gizmoShown && hasRay ? gizmo.hit(gizmoView, ray) : GizmoHandle::NONE;
                                if (h != GizmoHandle::NONE && gizmo.beginDrag(h, gizmoView, ray)) {
                                    // 끌 노드들의 시작 지역 값과 부모 전역(부모 노드에 Transform 이 없으면 맨 위 — 놓기와 같음)
                                    gizmoNodes.clear();
                                    gizmoMoved = false;
                                    const Stage& s = doc->stage();
                                    for (const Selection::Node& sn : selection.nodes()) {
                                        const uint32_t k = s.findId(sn.first, sn.second);
                                        if (k == Stage::NONE || !s.nodeView(k).editable()) { continue; }
                                        const Stage::NodeView v = s.nodeView(k);
                                        const auto t = v.entity.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                                        if (!t || !t->transform) { continue; }
                                        GizmoNode g;
                                        g.id = v.id;
                                        g.start.position = t->transform->getLocalPosition();
                                        g.start.rotation = t->transform->getLocalRotation();
                                        g.start.scale = t->transform->getLocalScale();
                                        if (v.parent != Stage::NONE) {
                                            const auto pt = s.nodeView(v.parent).entity.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                                            if (pt && pt->transform) { g.parent = pt->transform->getGlobalTransform(); }
                                        }
                                        gizmoNodes.pushBack(g);
                                    }
                                    viewDrag = ViewDrag::GIZMO;
                                }
                                else {
                                    const bool ctrl = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL);
                                    const bool shift = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                                    pickAt(pixel.x, pixel.y, ctrl, shift, alt);
                                    return true;
                                }
                            }
                        }
                        else if (ev.pointer == -3 && !stageCamera) { viewDrag = ViewDrag::PAN; }
                        else if (ev.pointer == -2 && !stageCamera) { viewDrag = alt ? ViewDrag::DOLLY : ViewDrag::FLY; }
                        if (viewDrag == ViewDrag::NONE) { return false; }
                        dragPointer = ev.pointer;
                        dragLast = ev.pos;
                        return true;
                    }
                    if (ev.type == ui::EventType::POINTER_MOVE) {
                        if (viewDrag == ViewDrag::NONE) {
                            const GizmoHandle h = gizmoShown && hasRay ? gizmo.hit(gizmoView, ray) : GizmoHandle::NONE;
                            gizmo.hover = h;
                            return false;
                        }
                        if (ev.pointer != dragPointer) { return false; }
                        const float dx = (ev.pos.x - dragLast.x) * sx, dy = (ev.pos.y - dragLast.y) * sy;
                        dragLast = ev.pos;
                        if (viewDrag == ViewDrag::ORBIT) { camera.orbit(dx, dy); }
                        else if (viewDrag == ViewDrag::PAN) { camera.pan(dx, dy, camera.worldPerPixel(StageView::TOOL_FOV, float(viewport->pixelHeight()))); }
                        else if (viewDrag == ViewDrag::DOLLY) { camera.dolly(-dy * 0.02f); }
                        else if (viewDrag == ViewDrag::FLY) { camera.look(dx, dy); }
                        else if (viewDrag == ViewDrag::GIZMO && hasRay) {
                            // 시작부터의 변화를 노드마다 바로(살아 있는 부품 — 축 3), 놓을 때 한 명령으로
                            const bool ctrl = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL);
                            const GizmoDelta d = gizmo.drag(gizmoView, ray, ctrl ? &settings.snap : nullptr);
                            Stage& s = doc->stage();
                            for (const GizmoNode& g : gizmoNodes) {
                                const uint32_t k = s.findId(0, g.id);
                                if (k == Stage::NONE) { continue; }
                                const Gizmo::Local l = Gizmo::apply(g.start, g.parent, d);
                                StageValue p, r, c;
                                p.kind = r.kind = c.kind = StageValue::Kind::NUMBERS;
                                p.count = c.count = 3;
                                r.count = 4;
                                for (size_t i = 0; i < 3; ++i) {
                                    p.numbers[i] = double(l.position[i]);
                                    c.numbers[i] = double(l.scale[i]);
                                }
                                for (size_t i = 0; i < 4; ++i) { r.numbers[i] = double(l.rotation.entry[i]); }
                                s.setField(k, "Transform", "position", p, doc->registry(), doc->assets());
                                s.setField(k, "Transform", "rotation", r, doc->registry(), doc->assets());
                                s.setField(k, "Transform", "scale", c, doc->registry(), doc->assets());
                            }
                            gizmoMoved = true;
                        }
                        if (viewDrag != ViewDrag::GIZMO) { cameraDirty = true; }
                        return true;
                    }
                    if ((ev.type == ui::EventType::POINTER_UP || ev.type == ui::EventType::POINTER_CANCEL) && viewDrag != ViewDrag::NONE && ev.pointer == dragPointer) {
                        if (viewDrag == ViewDrag::GIZMO) {
                            // 끌기 한 번 = 명령 하나(바뀐 칸만, 노드 여럿이면 묶음 — T2 P4)
                            gizmo.endDrag();
                            Stage& s = doc->stage();
                            const char* what = gizmo.mode == GizmoMode::MOVE ? "gizmo move" : gizmo.mode == GizmoMode::ROTATE ? "gizmo rotate" : "gizmo scale";
                            auto group = makeUnique<GroupCommand>(what);
                            for (const GizmoNode& g : gizmoNodes) {
                                const uint32_t k = s.findId(0, g.id);
                                if (k == Stage::NONE || !gizmoMoved) { continue; }
                                const char* fields[3] = { "position", "rotation", "scale" };
                                for (int f = 0; f < 3; ++f) {
                                    StageValue before, after;
                                    before.kind = StageValue::Kind::NUMBERS;
                                    before.count = f == 1 ? 4 : 3;
                                    for (size_t i = 0; i < 4; ++i) {
                                        before.numbers[i] = double(f == 0 ? (i < 3 ? g.start.position[i] : 0.0f)
                                                                 : f == 1 ? g.start.rotation.entry[i] : (i < 3 ? g.start.scale[i] : 0.0f));
                                    }
                                    if (!s.getField(k, "Transform", fields[f], &after)) { continue; }
                                    bool same = after.kind == before.kind && after.count == before.count;
                                    for (size_t i = 0; same && i < before.count; ++i) { same = std::fabs(after.numbers[i] - before.numbers[i]) <= 1e-7; }
                                    if (!same) { group->commands.pushBack(makeUnique<SetFieldCommand>(g.id, "Transform", fields[f], before, after)); }
                                }
                            }
                            if (group->commands.size() == 1) { doc->history().push(std::move(group->commands[0])); }
                            else if (!group->commands.empty()) { doc->history().push(std::move(group)); }
                            gizmoNodes.clear();
                            inspectorDirty = true;
                        }
                        viewDrag = ViewDrag::NONE;
                        return true;
                    }
                    if (ev.type == ui::EventType::WHEEL && !stageCamera) {
                        if (viewDrag == ViewDrag::FLY) { camera.changeFlySpeed(ev.delta.y); }
                        else { camera.dolly(ev.delta.y); }
                        cameraDirty = true;
                        return true;
                    }
                    return false;
                });

                // ---- 뷰포트 막대(T3): 기즈모 꼴·월드/로컬·중심·스냅 값·보이기·장 카메라 ----
                {
                    const char* modeIds[3] = { "gizmo-move", "gizmo-rotate", "gizmo-scale" };
                    for (int i = 0; i < 3; ++i) {
                        if (ui::Element* b = root.find(modeIds[i])) {
                            b->setEventHandler([this, i](ui::Element&, const ui::Event& ev) {
                                if (ev.type == ui::EventType::CLICK && !gizmo.dragging()) { gizmo.mode = GizmoMode(i); }
                                return false;
                            });
                        }
                    }
                    if (ui::Element* b = root.find("gizmo-space")) {
                        b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CLICK || gizmo.dragging()) { return false; }
                            gizmo.space = gizmo.space == GizmoSpace::WORLD ? GizmoSpace::LOCAL : GizmoSpace::WORLD;
                            settings.gizmoSpace = gizmo.space;
                            if (!headless) { layoutDirty = true; }
                            return false;
                        });
                    }
                    if (ui::Element* b = root.find("gizmo-pivot")) {
                        b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CLICK || gizmo.dragging()) { return false; }
                            gizmo.pivot = gizmo.pivot == GizmoPivot::LAST ? GizmoPivot::CENTER : GizmoPivot::LAST;
                            settings.gizmoPivot = gizmo.pivot;
                            if (!headless) { layoutDirty = true; }
                            return false;
                        });
                    }
                    const char* snapIds[3] = { "snap-move", "snap-rotate", "snap-scale" };
                    float* snapValues[3] = { &settings.snap.move, &settings.snap.rotate, &settings.snap.scale };
                    for (int i = 0; i < 3; ++i) {
                        auto* nf = dynamic_cast<ui::NumberField*>(root.find(snapIds[i]));
                        if (!nf) { continue; }
                        nf->setValue(*snapValues[i]);
                        float* target = snapValues[i];
                        nf->setEventHandler([this, target](ui::Element& self, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE) { return false; }
                            const float v = static_cast<ui::NumberField&>(self).value();
                            if (v > 0.0f && std::isfinite(v)) {
                                *target = v;
                                if (!headless) { layoutDirty = true; }
                            }
                            return false;
                        });
                    }
                    const char* checkIds2[3] = { "show-grid", "show-icons", "stage-camera" };
                    bool* flags[3] = { &settings.showGrid, &settings.showIcons, &stageCamera };
                    for (int i = 0; i < 3; ++i) {
                        auto* c = dynamic_cast<ui::Check*>(root.find(checkIds2[i]));
                        if (!c) { continue; }
                        c->setChecked(*flags[i]);
                        bool* flag = flags[i];
                        const bool saved = i < 2;
                        c->setEventHandler([this, flag, saved](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE) { return false; }
                            *flag = ev.value != 0;
                            if (saved && !headless) { layoutDirty = true; }
                            if (!saved) { viewDrag = ViewDrag::NONE; }
                            return false;
                        });
                    }
                    // 2D 보기(spec-53 J2D-5)
                    if (auto* c = dynamic_cast<ui::Check*>(root.find("view-2d"))) {
                        c->setChecked(view2d);
                        c->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE) { return false; }
                            setView2D(ev.value != 0);
                            return false;
                        });
                    }
                    // 윤곽 색(테마의 viewport outline-color)
                    bool found = false;
                    float c[4];
                    if (ui::Values::parseColor(viewport->property("outline-color", &found), c) && found) {
                        for (int k = 0; k < 4; ++k) { outlineColor[k] = c[k]; }
                    }
                }

                // ---- 장 줄: 목록·경로·새 장·저장 ----
                stageList->setOptions({ "Open stage" });
                stageList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CHANGE || ev.value < 1 || size_t(ev.value) > stageFiles.size()) { return false; }
                    stageWanted = stageFiles[size_t(ev.value) - 1].clone();
                    stageCreate = false;
                    return false;
                });
                if (doc && doc->isOpen()) { stagePath->setProperty("text", doc->path()); }
                if (doc && hasProject) {
                    stageFiles = doc->listFiles(".yrstage");
                    Array<String> names{ "Open stage" };
                    for (const String& f : stageFiles) { names.pushBack(f.clone()); }
                    stageList->setOptions(names);
                    stageList->setSelected(0);
                }
                stagePath->setEventHandler([this](ui::Element& self, const ui::Event& ev) {
                    if (ev.type != ui::EventType::SUBMIT) { return false; }
                    stageWanted = String(static_cast<ui::TextField&>(self).text());
                    stageCreate = false;
                    return false;
                });
                if (ui::Element* b = root.find("stage-new")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        if (!hasProject) { LOGWARN("[tool] open a project first"); return false; }
                        String p(stagePath->text());
                        if (p.empty()) { p = "stages/new.yrstage"; }
                        if (p.size() < 8 || p.substr(p.size() - 8) != ".yrstage") { p += ".yrstage"; }
                        stageWanted = std::move(p);
                        stageCreate = true;
                        return false;
                    });
                }
                if (ui::Element* b = root.find("stage-save")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK || !doc) { return false; }
                        String error;
                        if (!doc->save(&error)) { LOGERROR("[tool] save", error); }
                        return false;
                    });
                }
                if (ui::Element* b = root.find("stage-consolidate")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK || !doc) { return false; }
                        consolidateWanted = true;
                        return false;
                    });
                }
                // 게임(spec-17 T5): Build(F7)·Run(F5)·Stop(Shift+F5) — 일은 gameTick 에서
                for (const char* id : { "game-build", "game-run", "game-stop" }) {
                    ui::Element* b = root.find(id);
                    if (!b) { continue; }
                    bool* wanted = id[5] == 'b' ? &buildWanted : id[5] == 'r' ? &runWanted : &stopWanted;
                    b->setEventHandler([wanted](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK) { *wanted = true; }
                        return false;
                    });
                }

                // ---- 내보내기 창(T8 P6): 대상·백엔드·Export·Cancel, 자리 대상은 감지 → Official page·Download → Run download ----
                exportTargetList = dynamic_cast<ui::Dropdown*>(root.find("export-target"));
                exportBackendList = dynamic_cast<ui::Dropdown*>(root.find("export-backend"));
                exportStatus = dynamic_cast<ui::Text*>(root.find("export-status"));
                exportCommand = dynamic_cast<ui::Text*>(root.find("export-command"));
                exportPanelDirty = true;
                if (exportTargetList) {
                    exportTargetList->setOptions({ "Windows", "Android", "Web" });
                    exportTargetList->setSelected(exportTargetIndex);
                    exportTargetList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        exportTargetIndex = uint32_t(ev.value);
                        downloadArmed = false;
                        exportPanelDirty = true;
                        return false;
                    });
                }
                if (exportBackendList) {
                    exportBackendList->setOptions({ "vulkan", "d3d12", "d3d11" });
                    const String b = exportBackendPick.empty() ? (hasProject && !project.exportBackend.empty() ? project.exportBackend.clone() : String(backendName())) : exportBackendPick.clone();
                    exportBackendList->setSelected(b == "d3d12" ? 1 : b == "d3d11" ? 2 : 0);
                    exportBackendList->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        const char* names[3] = { "vulkan", "d3d12", "d3d11" };
                        const size_t at = size_t(ev.value);
                        exportBackendPick = at < 3 ? names[at] : "vulkan";
                        return false;
                    });
                }
                for (const char* id : { "export-run", "export-cancel", "export-page", "export-download", "export-download-run" }) {
                    ui::Element* b = root.find(id);
                    if (!b) { continue; }
                    const char* which = id + 7;   // run·cancel·page·download·download-run(글자 상수 — 처리기가 쥠)
                    b->setEventHandler([this, which](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        const bool place = exportTargetIndex != 0;
                        const char* page = exportTargetIndex == 1 ? ExportTargets::ANDROID_PAGE : ExportTargets::WEB_PAGE;
                        const String& command = exportTargetIndex == 1 ? settings.downloadAndroid : settings.downloadWeb;
                        if (std::strcmp(which, "run") == 0) {
                            if (place) { noticeText = "Not implemented yet"; }
                            else { exportWanted = true; }
                        }
                        else if (std::strcmp(which, "cancel") == 0) {
                            if (exporting) {
                                exporter.cancel();
                                LOGWITH("[tool] export: cancel");
                            }
                        }
                        else if (!place) { noticeText = "Export: Windows needs no download"; }
                        else if (std::strcmp(which, "page") == 0) {
                            if (!ExportTargets::openPage(page)) { LOGERROR("[tool] export: cannot open", page); }
                        }
                        else if (std::strcmp(which, "download") == 0) {
                            // 명령줄을 먼저 보이고, 「Run download」를 눌러야 돎(몰래 받지 않음)
                            downloadArmed = true;
                            if (exportCommand) { exportCommand->setText("Run download runs: " + command); }
                        }
                        else if (!downloadArmed) { noticeText = "Download first shows the command line"; }
                        else if (downloadRunning) { LOGWARN("[tool] export: a download is running"); }
                        else {
                            String reason;
                            if (download.start("cmd.exe /d /c " + command, project.folder.empty() ? GameBuild::exeFolder() : project.folder.clone(), &reason)) {
                                downloadRunning = true;
                                downloadArmed = false;
                                LOGWITH("[tool] export: download", command);
                            }
                            else { LOGERROR("[tool] export: download", command, reason); }
                        }
                        return false;
                    });
                }

                // ---- 노드 트리: 고르기 → 인스펙터, Del·단추 → 빼기, 끌어 놓기 → 옮기기 ----
                tree->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) {
                        // Ctrl = 토글, Shift = 더하기, 그 밖에는 하나만(P3 — 트리는 primary 만 칠함)
                        const uint32_t item = tree->selected();
                        const Selection::Node n = item < treeNodes.size() ? Selection::Node(treeNodes[item]) : Selection::Node{ 0, 0 };
                        Window& w = Window::getMainWindow();
                        if (w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL)) { selection.toggle(n); }
                        else if (w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT)) { selection.add(n); }
                        else { selection.set(n); }
                        inspectorDirty = true;
                        return false;
                    }
                    if (ev.type == ui::EventType::KEY && ev.down && ev.key == Key::DEL && ev.target == tree) {
                        removeWanted = true;
                        return true;
                    }
                    // 오른 단추(R3): 노드면 Add child·Remove·Copy id(읽기만 노드는 앞 둘 끔), 빈 곳이면 Add node
                    if (ev.type == ui::EventType::CONTEXT && menu && doc && doc->isOpen()) {
                        const size_t item = ev.value < 0 ? size_t(-1) : size_t(ev.value);
                        menuNode = item < treeNodes.size();
                        menuId = menuNode ? treeNodes[item].second : 0;
                        if (menuNode) {
                            const uint32_t k = doc->stage().findId(treeNodes[item].first, treeNodes[item].second);
                            const bool editable = k != Stage::NONE && doc->stage().nodeView(k).editable();
                            menu->open(ev.pos, { "Add child", "Remove", "Copy id" });
                            menu->setItemEnabled(0, editable);
                            menu->setItemEnabled(1, editable);
                        }
                        else { menu->open(ev.pos, { "Add node" }); }
                        return true;
                    }
                    if (ev.type == ui::EventType::DROP && ev.place != ui::DropPlace::NONE && ev.dragSource == tree) {
                        char* end = nullptr;
                        const String p(ev.payload);
                        const unsigned long item = std::strtoul(p.cStr(), &end, 10);
                        if (!p.empty() && !*end) {
                            moveWanted = true;
                            moveSource = uint32_t(item);
                            moveTarget = ev.value < 0 ? -1 : int64_t(ev.value);
                            movePlace = ev.place;
                        }
                        return true;
                    }
                    return false;
                });
                if (menu) {
                    menu->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE || !doc || !doc->isOpen()) { return false; }
                        const int pick = int(ev.value);
                        if (!menuNode) {
                            // 빈 곳의 Add node: 맨 위 끝에(고름을 비워 addWanted 가 뿌리로)
                            selection.clear();
                            inspectorDirty = true;
                            addWanted = true;
                        }
                        else if (pick == 0) { addWanted = true; }   // 누른 노드가 이미 고른 것(트리가 CONTEXT 앞에 고름)
                        else if (pick == 1) { removeWanted = true; }
                        else if (pick == 2) {
                            char hex[17];
                            std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(menuId));
                            Window::getMainWindow().setClipboardText(hex);
                        }
                        return true;
                    });
                }
                if (ui::Element* b = root.find("node-add")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK && doc && doc->isOpen()) { addWanted = true; }
                        return false;
                    });
                }
                if (ui::Element* b = root.find("node-remove")) {
                    b->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type == ui::EventType::CLICK && doc && doc->isOpen()) { removeWanted = true; }
                        return false;
                    });
                }
                inspector.bind(root.find("inspector"), doc.get());
                treeDirty = inspectorDirty = true;
                return true;
            }

            /// 시작할 때 설정의 창 상태를 되살림: 보통 사각형이 어느 모니터에도 걸치지 않으면 주 모니터 작업 영역 가운데로,
            /// 그다음 전체 화면 창(보통 사각형이 가장 많이 겹치는 모니터) 또는 최대화.
            void restoreWindow() {
                Window& w = Window::getMainWindow();
                const Array<MonitorInfo> monitors = Window::monitors();
                int px = 0, py = 0, sw = 0, sh = 0;
                const bool known = w.getPosition(&px, &py);
                w.getSize(&sw, &sh);
                int index = Window::pickMonitor(monitors.data(), monitors.size(), px, py, sw, sh);
                if (known && index < 0 && !monitors.empty()) {
                    size_t primary = 0;
                    for (size_t i = 0; i < monitors.size(); ++i) {
                        if (monitors[i].primary) { primary = i; }
                    }
                    const MonitorInfo& m = monitors[primary];
                    w.setPosition(m.workX + (m.workWidth - sw) / 2, m.workY + (m.workHeight - sh) / 2);
                    index = int(primary);
                }
                if (settings.fullscreen && index >= 0) { w.enterFullscreenWindow(monitors[size_t(index)]); }
                else if (settings.maximized) { w.maximize(); }
            }

            /// 매 프레임 창 꼴: 전체 화면 창 단축키(F11), 제목 표시줄·가장자리 끌기, 설정의 창 상태. UI 에 입력을 주지 말아야 하면 true.
            bool windowFrame() {
                Window& w = Window::getMainWindow();
                const bool fullscreen = w.isFullscreenWindow(), maximized = w.isMaximized();
                titleBar->setMaximized(maximized || fullscreen);
                // 설정: 보통 사각형은 최소화·최대화·전체 화면 창이 아닐 때만 기록
                int px = 0, py = 0, sw = 0, sh = 0;
                const bool known = w.getPosition(&px, &py);
                w.getSize(&sw, &sh);
                if (!w.isHidden()) {
                    if (!fullscreen && !maximized && sw >= 200 && sh >= 150) {
                        settings.width = sw;
                        settings.height = sh;
                        settings.positioned = known;
                        settings.x = known ? px : 0;
                        settings.y = known ? py : 0;
                    }
                    settings.maximized = maximized;
                    settings.fullscreen = fullscreen;
                }
                if (w.isKeyDownNow(Key::F11)) {
                    // 들어갈 모니터: 창이 가장 많이 겹치는 것, 없으면 주 모니터, 없으면 첫 것
                    if (fullscreen) { w.exitFullscreenWindow(); }
                    else {
                        const Array<MonitorInfo> monitors = Window::monitors();
                        int m = w.monitorIndex();
                        for (size_t i = 0; m < 0 && i < monitors.size(); ++i) {
                            if (monitors[i].primary) { m = int(i); }
                        }
                        if (m < 0 && !monitors.empty()) { m = 0; }
                        if (m >= 0) { w.enterFullscreenWindow(monitors[size_t(m)]); }
                    }
                    drag.end();
                    restoreDragArmed = false;
                    return false;
                }
                const vec2 c = w.cursorPos();
                const int cx = px + int(std::floor(c.x)), cy = py + int(std::floor(c.y));
                const bool down = w.isKeyDown(MouseButton::LEFT);
                if (drag.active()) {
                    if (!down) {
                        drag.end();
                        return true;
                    }
                    const WindowDrag::Rect r = drag.update(cx, cy);
                    if (r.x != applied.x || r.y != applied.y || r.width != applied.width || r.height != applied.height) {
                        if (drag.mode() == WindowDrag::MOVE) { w.setPosition(r.x, r.y); }
                        else { w.setRect(r.x, r.y, r.width, r.height); }
                        applied = r;
                    }
                    return true;
                }
                if (restoreDragArmed) {
                    if (!down) {
                        restoreDragArmed = false;
                        return false;
                    }
                    if (std::abs(cx - armX) < 4 && std::abs(cy - armY) < 4) { return true; }
                    // 최대화를 되돌리고, 보통 크기의 창을 커서가 잡은 자리(가로 비율·세로 거리)가 그대로 오게 놓은 뒤 끌기
                    restoreDragArmed = false;
                    w.restore();
                    const WindowDrag::Rect r{ cx - int(armRatio * float(settings.width)), cy - armGrabY, settings.width, settings.height };
                    w.setRect(r.x, r.y, r.width, r.height);
                    drag.begin(WindowDrag::MOVE, cx, cy, r);
                    applied = r;
                    return true;
                }
                if (!w.isKeyDownNow(MouseButton::LEFT) || !known || fullscreen) { return false; }
                const uint8_t edge = maximized ? WindowDrag::NONE : WindowDrag::edgeAt(int(std::floor(c.x)), int(std::floor(c.y)), sw, sh, EDGE_BAND);
                if (edge != WindowDrag::NONE) {
                    applied = WindowDrag::Rect{ px, py, sw, sh };
                    drag.begin(edge, cx, cy, applied);
                    return true;
                }
                if (titleBar->partAt(c) != TitleBar::Part::CAPTION) { return false; }
                if (maximized) {
                    restoreDragArmed = true;
                    armX = cx;
                    armY = cy;
                    armRatio = sw > 0 ? c.x / float(sw) : 0.5f;
                    armGrabY = int(std::floor(c.y));
                    return true;
                }
                applied = WindowDrag::Rect{ px, py, sw, sh };
                drag.begin(WindowDrag::MOVE, cx, cy, applied);
                return true;
            }

            /// 게임 빌드 폴더(동적 꼴): <프로젝트>/build/game_<백엔드>_<형태>.
            String gameBuildFolder() const {
#ifdef NDEBUG
                const char* config = "release";
#else
                const char* config = "debug";
#endif
                return String((std::filesystem::u8path(project.folder.cStr()) / "build" / std::filesystem::u8path((String("game_") + backendName() + "_" + config).cStr())).u8string().c_str());
            }

            /// 게임 DLL 바꾸기를 시작합니다(P4): 장을 닫고 등록표를 빌트인만으로 — 옛 DLL 이 만든 엔티티·Manager 는 다음 수거 패스에서
            /// 떨어지므로 두 tick 뒤(gameTick)에 내리고 dll 을 올려(빈 글이면 내리기만) 등록표를 다시 짓고 장을 다시 엽니다.
            void gameSwap(const String& dll) {
                gameSwapDll = dll.clone();
                gameSwapStage = doc->isOpen() ? doc->path().clone() : String();
                inspector.show(0, 0);   // 옛 부품 칸을 비움(장을 다시 연 뒤 inspectorDirty 가 다시 지음)
                gizmo.endDrag();
                viewDrag = ViewDrag::NONE;
                doc->resetParts(nullptr);
                treeDirty = inspectorDirty = true;
                gameSwapping = true;
                gameSwapWait = game.loaded() ? 2 : 0;
            }

            /// 매 tick(spec-17 T5): 빌드 출력·결과, 게임 DLL 바꾸기, 게임 프로세스 출력, Build·Run·Stop 요청.
            void gameTick() {
                auto toGame = [this](String line) {
                    if (gameLogList) { gameLogList->append(LogLevel::INFO, line); }
                    gameHistory.pushBack(std::move(line));
                    if (gameHistory.size() > LogList::MAX_LINES) { gameHistory.popFront(); }
                };
                // ---- 빌드(P5): 출력은 로그 패널로 줄마다, 끝나면 내리기 → 올리기 ----
                gameLines.clear();
                const GameBuild::Result br = gameBuild.poll(&gameLines);
                for (const String& l : gameLines) { LOGWITH("[build]", l); }
                if (building && br != GameBuild::Result::RUNNING) {
                    building = false;
                    const char* name = br == GameBuild::Result::OK ? "ok" : br == GameBuild::Result::NO_VS ? "no_vs" : br == GameBuild::Result::VS_VERSION ? "vs_version" : "failed";
                    lastBuild = Json{ { "result", name }, { "detail", gameBuild.detail().cStr() }, { "at", Context::frameSN } };
                    if (br == GameBuild::Result::OK) {
                        LOGWITH("[tool] build ok", gameBuild.detail());
                        if (doc->isOpen() && doc->history().dirty()) {
                            gameBuiltDll = gameBuild.detail().clone();
                            buildArmed = true;
                            noticeText = "Unsaved changes: Build (F7) again saves the stage and reloads";
                        }
                        else {
                            noticeText.clear();
                            gameSwap(gameBuild.detail());
                        }
                    }
                    else if (br == GameBuild::Result::FAILED) {
                        LOGERROR("[tool] build failed:", gameBuild.detail());
                        noticeText = "Build failed (see log)";
                    }
                    else {
                        LOGERROR("[tool] build: Visual Studio with MSVC", GameBuild::engineMsvc(), "not found:", gameBuild.detail());
                        noticeText = "Visual Studio not found (set visualStudio in the tool settings)";
                    }
                }
                // ---- 게임 DLL 바꾸기(P4): 수거를 기다린 뒤 내리기 → 올리기 → 등록(편집 표식) → 장 다시 열기 ----
                if (gameSwapping) {
                    if (gameSwapWait > 0) { --gameSwapWait; }
                    else {
                        gameSwapping = false;
                        game.unload();
                        if (!gameSwapDll.empty()) {
                            String reason;
                            if (game.load(gameSwapDll, &reason)) { LOGWITH("[tool] game dll loaded", gameSwapDll, "engine version", game.abi()); }
                            else {
                                LOGERROR("[tool] game dll", gameSwapDll, reason);
                                noticeText = "Game DLL not loaded: " + reason;
                            }
                        }
                        if (!doc->resetParts(game.parts())) { LOGERROR("[tool] stage registry after the game dll swap"); }
                        loadScripts();   // 새 등록표에 해석 단위를 다시(장을 열기 전에)
                        if (!gameSwapStage.empty()) {
                            String error;
                            if (!doc->open(gameSwapStage, &error)) { LOGERROR("[tool] stage", gameSwapStage, error); }
                        }
                        treeDirty = inspectorDirty = true;
                    }
                }
                // ---- 게임 프로세스(P6): 출력은 Game 탭, 끝나면 그 프로세스의 게임 DLL 사본 폴더를 지움 ----
                gameLines.clear();
                gameRun.drain(&gameLines);
                for (String& l : gameLines) { toGame(std::move(l)); }
                int code = 0;
                if (gameRunning && gameRun.finished(&code)) {
                    gameRunning = false;
                    gameLines.clear();
                    gameRun.drain(&gameLines);
                    for (String& l : gameLines) { toGame(std::move(l)); }
                    toGame("[tool] game exited with " + String::number(code));
                    GameModule::removeTemp(gameRun.pid());
                }
                // ---- 요청 ----
                if (buildWanted) {
                    buildWanted = false;
#if defined(YR_ENGINE_DLL)
                    const bool dirty = doc->isOpen() && doc->history().dirty();
                    if (!hasProject) { LOGWARN("[tool] open a project first"); }
                    else if (project.build != Project::Build::DYNAMIC) {
                        noticeText = "Game DLL not loaded: the project builds static (open it with its ouroboros_<game> tool)";
                    }
                    else if (building || gameSwapping) { LOGWARN("[tool] a build is already running"); }
                    else if (dirty && !buildArmed) {
                        buildArmed = true;
                        noticeText = "Unsaved changes: Build (F7) again saves the stage and builds";
                    }
                    else {
                        String error;
                        if (dirty && !doc->save(&error)) { LOGERROR("[tool] save", error); }
                        else if (buildArmed && !gameBuiltDll.empty()) {
                            // 빌드는 끝났고 저장을 기다리던 DLL
                            buildArmed = false;
                            noticeText.clear();
                            gameSwap(gameBuiltDll);
                            gameBuiltDll.clear();
                        }
                        else {
                            buildArmed = false;
                            gameBuiltDll.clear();
                            GameBuild::Plan plan;
                            plan.code = project.codePath();
                            plan.build = gameBuildFolder();
                            plan.engineDir = GameBuild::exeFolder();
                            plan.backend = backendName();
#ifdef NDEBUG
                            plan.config = "Release";
#else
                            plan.config = "Debug";
#endif
                            plan.visualStudio = settings.visualStudio;
                            plan.project = String((std::filesystem::u8path(project.folder.cStr()) / Project::FILE_NAME).u8string().c_str());
                            if (gameBuild.start(plan)) {
                                building = true;
                                noticeText.clear();
                                lastBuild = Json{ { "result", "running" }, { "detail", "" }, { "at", Context::frameSN } };
                                LOGWITH("[tool] build", plan.code, "->", plan.build);
                            }
                        }
                    }
#else
                    noticeText = "Game DLL not loaded: this tool is static (build the tool with YERM_ENGINE_DLL)";
#endif
                }
                if (runWanted) {
                    runWanted = false;
                    String exe, error;
                    bool dynamicGame = false;
#if defined(YR_ENGINE_DLL)
                    dynamicGame = hasProject && project.build == Project::Build::DYNAMIC;
                    if (dynamicGame) { exe = String((std::filesystem::u8path(GameBuild::exeFolder().cStr()) / std::filesystem::u8path((String("yerm_host_") + backendName() + ".exe").cStr())).u8string().c_str()); }
#endif
                    if (!dynamicGame && hasProject) { exe = project.gameExePath(); }
                    if (!hasProject) { LOGWARN("[tool] open a project first"); }
                    else if (gameRunning) { LOGWARN("[tool] the game is running (Stop: Shift+F5)"); }
                    else if (!doc->isOpen()) { noticeText = "Run: open a stage first"; }
                    else if (exe.empty()) { noticeText = "Run: set gameExe in the project file"; }
                    else if (!doc->consolidate(&error)) { LOGERROR("[tool] consolidate", error); }   // 게임은 바탕만 읽음(T6 — 띄우기 전 정리)
                    else {
                        // 인자: 프로젝트·지금 장(동적 꼴은 올린 게임 DLL 도 — 호스트가 자기 사본으로 올림)
                        String command = "\"" + exe + "\" \"" + project.folder + "\" --stage \"" + doc->path() + "\"";
                        if (dynamicGame && game.loaded()) { command += " --game \"" + game.dll() + "\""; }
                        String reason;
                        if (gameRun.start(command, project.folder, &reason)) {
                            gameRunning = true;
                            noticeText.clear();
                            toGame("[tool] run " + command);
                        }
                        else {
                            LOGERROR("[tool] run", command, reason);
                            toGame("[tool] run failed: " + reason);
                        }
                    }
                }
                // ---- 내보내기(T8): 정리(T6, 이 스레드 — 장 문서를 씀) → 사슬(스레드) ----
                const bool exportCli = !gArgs.exportTarget.empty();
                auto exportLine = [this, exportCli](ExportChain::Step step, ExportChain::Result result, const String& detail, const char* error) {
                    if (exportDone) { exportSteps.pushBack(Json{ { "step", ExportChain::stepName(step) }, { "result", ExportChain::resultName(result) }, { "detail", detail.cStr() } }); }
                    if (!exportCli) { return; }
                    Json j = Json{ { "op", "export" }, { "step", ExportChain::stepName(step) }, { "result", ExportChain::resultName(result) }, { "detail", detail.cStr() } };
                    if (error) { j["error"] = error; }
                    ResultOut::write(j.dump());
                };
                if (exportWanted) {
                    exportWanted = false;
                    const String backend = !exportBackendAsked.empty() ? exportBackendAsked.clone() : !exportBackendPick.empty() ? exportBackendPick.clone()
                        : hasProject && !project.exportBackend.empty() ? project.exportBackend.clone() : String(backendName());
                    String error, stage;
                    const std::filesystem::path assetsDir = std::filesystem::u8path(hasProject ? project.assetsPath().cStr() : "");
                    if (hasProject) {
                        stage = project.firstStage.clone();
                        if (stage.empty() && doc->isOpen()) {
                            std::filesystem::path sp = std::filesystem::u8path(doc->path().cStr());
                            if (sp.is_absolute()) { sp = sp.lexically_relative(assetsDir); }
                            stage = String(sp.generic_u8string().c_str());
                        }
                        if (stage.empty() && exportCli) { stage = gArgs.stage.clone(); }
                    }
                    if (!hasProject) { error = "open a project first"; }
                    else if (exporting) { error = "an export is already running"; }
                    else if (backend != "vulkan" && backend != "d3d12" && backend != "d3d11") { error = "unknown backend " + backend; }
                    else if (stage.empty()) { error = "no first stage: set firstStage in the project file or open a stage"; }
                    else if (GameBuild::engineSource().empty()) { error = "this tool does not know its engine source (YR_ENGINE_SOURCE_ROOT)"; }
                    // 모든 장 정리(T6): 열린 장은 그 문서로, 저널이 있는 다른 장은 잠깐 쓰는 문서로(같은 씬에 놓였다가 곧 수거)
                    uint32_t consolidated = 0;
                    if (error.empty()) {
                        if (doc->isOpen() && doc->consolidate(&error)) { ++consolidated; }
                        for (const String& f : doc->listFiles(".yrstage")) {
                            if (!error.empty()) { break; }
                            const String abs((assetsDir / std::filesystem::u8path(f.cStr())).lexically_normal().u8string().c_str());
                            std::error_code ec;
                            if (!std::filesystem::exists(std::filesystem::u8path(StageJournal::pathFor(abs).cStr()), ec)) { continue; }
                            if (doc->isOpen() && std::filesystem::u8path(doc->journalPath().cStr()).lexically_normal() == std::filesystem::u8path(StageJournal::pathFor(abs).cStr()).lexically_normal()) { continue; }
                            UniquePtr<ScriptRuntime> scratchScripts;   // 해석 부품(장보다 오래 삶)
                            StageDoc scratch;
#if defined(YR_ENGINE_DLL)
                            const GameParts parts = game.parts();
#else
                            const GameParts parts = +[](StageRegistry& r) { yr::game::registerParts(r); yr::game::registerHardParts(r); };
#endif
                            String why;
                            if (!scratch.create(&view->scene(), &view->scene2d(), &view->sprite(), assets.get(), parts)) { why = "stage registry"; }
                            else {
                                scratch.setAssetsDir(project.assetsPath());
                                loadScriptsInto(scratch.registry(), &scratchScripts, false, &why);
                                if (why.empty() && scratch.open(f, &why) && scratch.consolidate(&why)) { ++consolidated; }
                            }
                            if (!why.empty()) { error = f + ": " + why; }
                        }
                    }
                    if (!error.empty()) {
                        LOGERROR("[tool] export:", error);
                        noticeText = "Export failed: " + error;
                        exportLine(ExportChain::Step::CONSOLIDATE, ExportChain::Result::FAILED, error, nullptr);
                        exportLine(ExportChain::Step::DONE, ExportChain::Result::FAILED, error, nullptr);
                        if (exportDone) {
                            Function<void(bool, Json, const String&)> d = std::move(exportDone);
                            exportDone = nullptr;
                            exportBackendAsked.clear();
                            d(false, Json(), "export failed at consolidate: " + error);
                        }
                        if (exportCli) {
                            exportFailed = true;
                            close();
                            return;
                        }
                    }
                    else {
                        exportLine(ExportChain::Step::CONSOLIDATE, ExportChain::Result::OK, String::number(consolidated) + " stage(s)", nullptr);
                        ExportChain::Plan plan;
                        plan.assets = project.assetsPath();
                        plan.source = project.sourcePath();
                        plan.code = project.codePath();
                        plan.exportDir = exportCli && !gArgs.exportOut.empty()
                            ? String(std::filesystem::absolute(std::filesystem::u8path(gArgs.exportOut.cStr())).lexically_normal().u8string().c_str())
                            : project.exportPath();
                        plan.name = project.name.clone();
                        plan.exeName = ExportChain::exeName(project.name);
                        plan.stage = stage.clone();
                        plan.backend = backend.clone();
                        plan.build = String((std::filesystem::u8path(project.folder.cStr()) / "build" / std::filesystem::u8path(("export-" + backend).cStr())).u8string().c_str());
                        plan.engineSource = GameBuild::engineSource();
                        plan.visualStudio = settings.visualStudio.clone();
                        plan.packSteps = project.packSteps.clone();
                        plan.modules = project.exportModules.clone();
                        plan.project = String((std::filesystem::u8path(project.folder.cStr()) / Project::FILE_NAME).u8string().c_str());
                        plan.scriptKey = settings.scriptKey.clone();
                        exportDirNow = plan.exportDir.clone();
                        exporter.start(plan);
                        exporting = true;
                        exportShownStep = ExportChain::Step::DONE;
                        LOGWITH("[tool] export", project.name, "windows-" + backend, "->", plan.exportDir, "stage", stage);
                    }
                }
                if (exporting) {
                    Array<String> lines;
                    Array<ExportChain::Event> events;
                    const ExportChain::Result r = exporter.poll(&lines, &events);
                    for (const String& l : lines) { LOGWITH(l); }
                    for (const ExportChain::Event& e : events) { exportLine(e.step, e.result, e.detail, nullptr); }
                    if (r == ExportChain::Result::RUNNING) {
                        if (exporter.step() != exportShownStep) {
                            exportShownStep = exporter.step();
                            noticeText = String("Export: ") + ExportChain::stepName(exportShownStep);
                        }
                    }
                    else {
                        exporting = false;
                        exportFailed = r != ExportChain::Result::OK;
                        const String last = events.empty() ? String() : events.back().detail.clone();
                        noticeText = r == ExportChain::Result::OK ? "Export: done " + last : r == ExportChain::Result::CANCELLED ? String("Export: cancelled") : "Export failed: " + last;
                        if (exportStatus) { exportStatus->setText(noticeText); }
                        if (exportDone) {
                            // op.export 의 답: 단계 줄 모두와 내보낸 폴더, 실패면 실패한 단계·까닭
                            Function<void(bool, Json, const String&)> d = std::move(exportDone);
                            exportDone = nullptr;
                            exportBackendAsked.clear();
                            const bool ok = r == ExportChain::Result::OK;
                            const char* at = events.empty() ? "?" : ExportChain::stepName(events.back().step);
                            for (size_t i = events.size(); i-- > 0;) {
                                if (events[i].result != ExportChain::Result::OK) { at = ExportChain::stepName(events[i].step); break; }
                            }
                            Json res = Json{ { "result", ExportChain::resultName(r) }, { "steps", std::move(exportSteps) }, { "exportDir", exportDirNow.cStr() } };
                            exportSteps = Json::array();
                            d(ok, std::move(res), ok ? String() : "export " + String(ExportChain::resultName(r)) + " at " + at + ": " + last);
                        }
                        if (exportCli) {
                            close();
                            return;
                        }
                    }
                }
                // 자리 대상의 감지·내려받기 출력(로그 패널)
                if (exportPanelDirty && exportStatus) {
                    exportPanelDirty = false;
                    if (exportCommand) { exportCommand->setText(""); }
                    if (exportTargetIndex == 0) { exportStatus->setText("Windows: one exe per backend into export/windows-<backend>"); }
                    else {
                        const ExportTargets::Found f = exportTargetIndex == 1 ? ExportTargets::android(ExportTargets::Probe::environment()) : ExportTargets::web(ExportTargets::Probe::environment());
                        exportStatus->setText(f.found ? "Not implemented yet (" + f.detail + ")" : f.detail + " - Official page or Download");
                    }
                }
                if (downloadRunning) {
                    Array<String> got;
                    download.drain(&got);
                    for (const String& l : got) { LOGWITH("[download]", l); }
                    int dcode = 0;
                    if (download.finished(&dcode)) {
                        downloadRunning = false;
                        got.clear();
                        download.drain(&got);
                        for (const String& l : got) { LOGWITH("[download]", l); }
                        LOGWITH("[tool] export: download exited with", dcode);
                        exportPanelDirty = true;
                    }
                }
                if (stopWanted) {
                    stopWanted = false;
                    if (gameRunning) {
                        gameRun.stop();
                        gameRunning = false;
                        gameLines.clear();
                        gameRun.drain(&gameLines);
                        for (String& l : gameLines) { toGame(std::move(l)); }
                        toGame("[tool] game stopped");
                        GameModule::removeTemp(gameRun.pid());
                    }
                }
            }

            /// 프로젝트를 열거나 만듭니다. 경로가 비면 폴더 고르기 대화상자부터(Q4 — 숨긴 툴은 알리고 그만), 취소면 NOT_FOUND 로 조용히.
            /// 실패는 로그와 알림 띠.
            /// 프로젝트의 해석 단위(mode interpreted)를 doc 의 지금 등록표에 싣습니다(spec-51 「JR 남은 것」 2). 앞 런타임은 버림 — 등록표를
            /// 새로 지은(resetParts) 뒤에 부릅니다. 권한은 프로젝트 파일의 정책(ScriptPolicy)이고 로컬 원본이라 signers 는 비움. 단위 폴더의
            /// .yrs(하위 폴더까지, '/' 상대 경로·바이트 차례 — Export·호스트와 같은 원본 해시). 못 실은 단위는 진단을 로그·알림에.
            /// 숨기지 않은 툴(설정 hotReload)은 단위 폴더마다 감시를 켬.
            void loadScripts() {
                scriptWatchers.clear();
                scriptsPending.clear();
                scripts.reset();
                if (!doc || !hasProject) { return; }
                loadScriptsInto(doc->registry(), &scripts, !headless && settings.hotReload, nullptr);
            }

            /// 해석 단위를 registry 에 싣는 한 길(loadScripts·내보내기 앞 장 정리의 임시 장). out 에 런타임(해석 단위가 없으면 빈 채),
            /// watch 면 단위 폴더 감시를 켬, failed 가 있으면 첫 실패 까닭을 적음. 해석 단위 수를 돌려줌.
            uint32_t loadScriptsInto(StageRegistry& registry, UniquePtr<ScriptRuntime>* out, bool watch, String* failed) {
                uint32_t total = 0, loaded = 0;
                UniquePtr<ScriptRuntime>& rt = *out;
                for (const Project::Unit& pu : project.units) {
                    if (!pu.interpreted) { continue; }
                    if (!rt) {
                        uint32_t moduleCount = 0;
                        const ScriptApiModule* const* modules = scriptApiModules(&moduleCount);
                        rt = makeUnique<ScriptRuntime>(registry, modules, moduleCount);
                    }
                    ++total;
                    ScriptPermissions perm = project.scriptPolicy.permissionsFor(pu.name.view());
                    perm.signers.clear();
                    ScriptUnit* u = rt->addUnit(pu.name.view(), perm);
                    const String folder((std::filesystem::u8path(project.folder.cStr()) / std::filesystem::u8path(pu.folder.cStr())).lexically_normal().u8string().c_str());
                    readScriptSources(folder, u);
                    if (rt->load(u)) { ++loaded; }
                    else {
                        for (const String& d : u->diagnostics()) { LOGERROR("[tool] script unit", pu.name, d); }
                        noticeText = "Script unit " + pu.name + " did not load (see log)";
                        if (failed && failed->empty()) { *failed = "script unit " + pu.name + " did not load"; }
                    }
                    if (watch) {
                        auto w = makeUnique<AssetWatcher>();
                        if (w->start(folder)) { scriptWatchers.pushBack(std::move(w)); }
                    }
                }
                if (total) { LOGWITH("[tool] script units loaded", loaded, "of", total); }
                return total;
            }

            /// 단위 폴더의 .yrs 를 unit 에 다시 담습니다(앞 원본은 비움).
            static void readScriptSources(const String& folder, ScriptUnit* u) {
                namespace fs = std::filesystem;
                std::error_code ec;
                const fs::path root = fs::u8path(folder.cStr());
                Array<String> rels;
                for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    if (it->is_regular_file(ec) && it->path().extension() == ".yrs") {
                        rels.pushBack(String(it->path().lexically_relative(root).generic_u8string().c_str()));
                    }
                }
                for (size_t i = 1; i < rels.size(); i++) {
                    for (size_t k = i; k > 0 && std::strcmp(rels[k].cStr(), rels[k - 1].cStr()) < 0; k--) { String t = std::move(rels[k]); rels[k] = std::move(rels[k - 1]); rels[k - 1] = std::move(t); }
                }
                u->clearSources();
                for (const String& rel : rels) {
                    std::ifstream in(root / fs::u8path(rel.cStr()), std::ios::binary);
                    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    u->addSource(rel.view(), StringView(text.data(), text.size()));
                }
            }

            /// 바뀐 .yrs(절대 경로 — 감시가 넘친 때는 단위 폴더)가 든 해석 단위를 다시 싣습니다(ScriptRuntime::reload — 산 부품 값은 칸 이름대로
            /// 옮김, 실패면 옛 판 그대로 + 알림). 등록 줄은 그대로라 장은 다시 놓지 않고 나무·인스펙터만 새로.
            void reloadScripts(const Array<String>& changed) {
                namespace fs = std::filesystem;
                for (uint32_t i = 0; i < scripts->unitCount(); i++) {
                    ScriptUnit* u = scripts->unitAt(i);
                    const Project::Unit* pu = nullptr;
                    for (const Project::Unit& c : project.units) { if (c.interpreted && c.name.view() == u->name()) { pu = &c; } }
                    if (!pu) { continue; }
                    const fs::path folder = (fs::u8path(project.folder.cStr()) / fs::u8path(pu->folder.cStr())).lexically_normal();
                    bool touched = false;
                    for (const String& f : changed) {
                        const fs::path rel = fs::u8path(f.cStr()).lexically_normal().lexically_relative(folder);
                        touched = touched || (!rel.empty() && *rel.begin() != "..");
                    }
                    if (!touched) { continue; }
                    readScriptSources(String(folder.u8string().c_str()), u);
                    const bool ok = u->loaded() ? scripts->reload(u) : scripts->load(u);
                    if (ok) {
                        LOGWITH("[tool] script unit reloaded", pu->name);
                        noticeText = "Script unit " + pu->name + " reloaded";
                    }
                    else {
                        for (const String& d : u->diagnostics()) { LOGERROR("[tool] script unit", pu->name, d); }
                        noticeText = "Script unit " + pu->name + " reload failed (see log)";
                    }
                    treeDirty = inspectorDirty = true;
                }
            }

            Project::Result openProject(const String& typed, bool create) {
                String path = typed.clone();

                if (path.empty()) {
                    if (headless) {
                        LOGWARN("[tool] project: no path");
                        return Project::Result::NOT_FOUND;
                    }
                    if (!Project::pickFolder(create ? "New project folder" : "Open project folder", &path)) { return Project::Result::NOT_FOUND; }
                }
                Project p;
                String detail;
                const Project::Result r = create ? Project::create(path, &p, &detail) : Project::open(path, &p, &detail);
                if (r != Project::Result::OK) {
                    LOGERROR("[tool] project:", create ? "create" : "open", path, "failed", Project::resultName(r), detail);
                    if (create) { noticeText = "New: could not create " + path + " (" + Project::resultName(r) + ")"; }
                    else if (r == Project::Result::NOT_FOUND) { noticeText = "Open: no " + String(Project::FILE_NAME) + " in " + path + " - New creates one"; }
                    else { noticeText = "Open failed: " + path + " (" + Project::resultName(r) + ")"; }
                    return r;
                }
                project = std::move(p);
                hasProject = true;
                settings.addRecent(project.folder);
                recentList->setOptions(settings.recent);
                recentList->setSelected(0);
                pathField->setProperty("text", project.folder);
                const String label = project.name + (project.build == Project::Build::DYNAMIC ? "  (dynamic)" : "  (static)");
                projectName->setText(label.size() && label[0] == '@' ? "@" + label : label.clone());

                LOGWITH("[tool] project opened", project.name, project.folder, "assets", project.assetsPath());
                if (doc) {
                    doc->setAssetsDir(project.assetsPath());
                    stageFiles = doc->listFiles(".yrstage");
                    Array<String> names{ "Open stage" };
                    for (const String& f : stageFiles) { names.pushBack(f.clone()); }
                    stageList->setOptions(names);
                    stageList->setSelected(0);
                }
                // 요청 경로는 이 프로젝트 안만(12-5), 열린 툴은 프로젝트마다 파이프(12-3a — 설정 "외부 연결 받기")
                if (requests) { requests->paths.setRoot(project.folder); }
                // 게임 코드(spec-17 T5 P7): 동적 꼴 툴 + dynamic 프로젝트면 지어 둔 게임 DLL 을 올림(없으면 알림 — 빌드는 사람이 누를 때만)
#if defined(YR_ENGINE_DLL)
                {
                    String dll;
                    if (project.build != Project::Build::DYNAMIC) {
                        noticeText = "Game DLL not loaded: the project builds static (open it with its ouroboros_<game> tool)";
                    }
                    else {
                        std::ifstream f(std::filesystem::u8path(gameBuildFolder().cStr()) / std::filesystem::u8path(("yerm_game_" + String(backendName()) + ".txt").cStr()));
                        std::string raw;
                        std::getline(f, raw);
                        dll = String(raw.data(), raw.size());
                        while (!dll.empty() && (dll.back() == '\r' || dll.back() == ' ')) { dll.popBack(); }
                        if (dll.empty()) { noticeText = "Game DLL not loaded: not built yet (Build F7)"; }
                    }
                    if (!dll.empty() || game.loaded()) { gameSwap(dll); }
                }
#else
                if (project.build == Project::Build::DYNAMIC) { noticeText = "Game DLL not loaded: this tool is static (build the tool with YERM_ENGINE_DLL)"; }
#endif
                // 해석 단위(spec-51 「JR 남은 것」 2): 게임 DLL 을 바꾸는 중이면 그 끝(gameTick)에서, 아니면 지금 — 앞 프로젝트의 해석 부품이
                // 등록표에 있으면 등록표를 새로 지은 뒤
                if (doc && !gameSwapping) {
                    if (scripts) {
#if defined(YR_ENGINE_DLL)
                        doc->resetParts(game.parts());
#else
                        doc->resetParts(+[](StageRegistry& r) { yr::game::registerParts(r); yr::game::registerHardParts(r); });
#endif
                        treeDirty = inspectorDirty = true;
                    }
                    loadScripts();
                }
                // 고쳐 쓰기(spec-17 T4): 숨기지 않은 툴이 그 프로젝트의 assets/ 를 봄(설정 hotReload)
                watcher.stop();
                if (!headless && settings.hotReload) { watcher.start(project.assetsPath()); }
                pipe.reset();
                clientKinds.clear();
                if (!headless && settings.externalAccept) {
                    pipe = makeUnique<PipeServer>();
                    if (!pipe->start(PipeServer::nameFor(project.folder), &queue)) { pipe.reset(); }
                }
                if (!headless) { layoutDirty = true; }
                return Project::Result::OK;
            }

            bool layoutDirty = false;

            void saveSettings() {
                // 배치를 UI 에서 읽어 둠(split·tabs 의 나무 그대로)
                if (dock->childCount() > 0) {
                    auto top = makeUnique<DockNode>();
                    Array<Pair<ui::Element*, DockNode*>> stack{ { dock->child(0), top.get() } };
                    bool ok = true;
                    while (ok && !stack.empty()) {
                        ui::Element* e = stack.back().first;
                        DockNode* n = stack.back().second;
                        stack.popBack();
                        bool found = false;
                        if (auto* s = dynamic_cast<ui::Split*>(e)) {
                            ui::Element* panes[2] = {};
                            uint32_t k = 0;
                            for (size_t i = 0; i < s->childCount() && k < 2; ++i) {
                                if (!s->child(i)->layered()) { panes[k++] = s->child(i); }
                            }
                            ok = k == 2;
                            if (!ok) { break; }
                            n->kind = DockNode::Kind::SPLIT;
                            n->column = s->property("direction", &found) == "column";
                            n->ratio = s->ratio();
                            n->first = makeUnique<DockNode>();
                            n->second = makeUnique<DockNode>();
                            stack.pushBack({ panes[1], n->second.get() });
                            stack.pushBack({ panes[0], n->first.get() });
                        }
                        else if (auto* t = dynamic_cast<ui::TabGroup*>(e)) {
                            n->kind = DockNode::Kind::TABS;
                            for (size_t i = 0; i < t->pageCount(); ++i) {
                                const StringView id = t->page(i)->id();
                                if (id.size() > 2 && id.substr(0, 2) == "p-") { n->panels.emplaceBack(id.substr(2)); }
                            }
                            n->selected = t->selected();
                            ok = !n->panels.empty();
                        }
                        else { ok = false; }
                    }
                    if (ok) { settings.layout = std::move(top); }
                }
                // 마지막 장(Q5): 열려 있는 장이 파일로 있을 때만(새로 만들고 저장하지 않은 장은 다음에 열 수 없으므로 앞 기록을 둠)
                if (hasProject && doc && doc->isOpen()) {
                    std::error_code ec;
                    if (std::filesystem::is_regular_file(std::filesystem::u8path(project.assetsPath().cStr()) / std::filesystem::u8path(doc->path().cStr()), ec)) {
                        settings.setLastStage(project.folder, doc->path());
                    }
                }
                if (gArgs.settings.empty()) { return; }
                if (!settings.save(gArgs.settings)) { LOGERROR("[tool] settings: cannot write", gArgs.settings); }
            }

        public:
            /// tick 끝에 설정을 씀(배치·거르기·최근 프로젝트가 바뀐 프레임에 한 번, 분할선을 끄는 동안은 놓을 때까지 미룸).
            void flushSettings() {
                if (!layoutDirty || headless) { return; }
                if (Window::getMainWindow().isKeyDown(MouseButton::LEFT)) { return; }
                layoutDirty = false;
                saveSettings();
            }
        };

        /// 설정 쓰기를 tick 의 끝(렌더 뒤)에 하는 작은 Updatee.
        class SettingsFlush final : public Updatee {
        public:
            explicit SettingsFlush(ToolApp* a) : Updatee(Duration::zero(), PRIORITY_RENDER + 1), app(a) {}
            ToolApp* app;
        private:
            void update(Duration) override { if (app) { app->flushSettings(); } }
        };
    }

    WindowCreationOptions Tool::windowOptions(int argc, char** argv) {
        Args& a = gArgs;
        bool settingsGiven = false;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            const bool hasValue = i + 1 < argc;
            if (s == "--keep-going" || s == "--attach" || s == "--mcp" || s == "--hidden") {
                (s == "--keep-going" ? a.keepGoing : s == "--attach" ? a.attach : s == "--mcp" ? a.mcp : a.hidden) = true;
                continue;
            }
            if (s == "--settings" || s == "--size" || s == "--capture" || s == "--frames" || s == "--stage" || s == "--select" || s == "--pick" || s == "--batch"
                || s == "--project" || s == "--export" || s == "--backend" || s == "--out") {
                if (!hasValue) {
                    a.error = s + " needs a value";
                    break;
                }
                String v = argv[++i];
                if (s == "--settings") {
                    a.settings = std::move(v);
                    settingsGiven = true;
                }
                else if (s == "--capture") { a.capture = std::move(v); }
                else if (s == "--batch") { a.batch = std::move(v); }
                else if (s == "--export") { a.exportTarget = std::move(v); }
                else if (s == "--backend") { a.exportBackend = std::move(v); }
                else if (s == "--out") { a.exportOut = std::move(v); }
                else if (s == "--project") {
                    if (!a.project.empty()) { a.error = "two project paths: " + a.project + ", " + v; }
                    else { a.project = std::move(v); }
                }
                else if (s == "--stage") { a.stage = std::move(v); }
                else if (s == "--select") { a.select = std::move(v); }
                else if (s == "--pick") {
                    unsigned x = 0, y = 0;
                    char tail = 0;
                    if (std::sscanf(v.cStr(), "%u,%u%c", &x, &y, &tail) != 2 || x > 8192 || y > 8192) { a.error = "bad --pick " + v; }
                    else {
                        a.pick = true;
                        a.pickX = x;
                        a.pickY = y;
                    }
                }
                else if (s == "--size") {
                    unsigned w = 0, h = 0;
                    char tail = 0;
                    if (std::sscanf(v.cStr(), "%ux%u%c", &w, &h, &tail) != 2 || w < 200 || h < 150 || w > 8192 || h > 8192) { a.error = "bad --size " + v; }
                    else {
                        a.width = w;
                        a.height = h;
                    }
                }
                else {
                    char* end = nullptr;
                    const long n = std::strtol(v.cStr(), &end, 10);
                    if (end == v.cStr() || *end || n < 1 || n > 1000) { a.error = "bad --frames " + v; }
                    else { a.frames = uint32_t(n); }
                }
            }
            else if (s.size() > 2 && s[0] == '-' && s[1] == '-') { a.error = "unknown option " + s; }
            else if (a.project.empty()) { a.project = s.clone(); }
            else { a.error = "two project paths: " + a.project + ", " + s; }
        }
        // CLI·MCP(T7): 결과는 stdout 한 줄씩, 로그는 stderr(엔진 로그가 stdout 으로 나가므로 돌림)
        const bool exporting = !a.exportTarget.empty();
        const bool cli = !a.batch.empty() || a.attach || a.mcp || exporting || !a.exportBackend.empty() || !a.exportOut.empty();
        if (cli) { ResultOut::redirect(); }
        if (a.error.empty()) {
            // 내보내기(T8 P6): 헤드리스만 — MCP·--attach·파이프·캡처와 함께 쓰지 않음
            if (exporting && (!a.batch.empty() || a.attach || a.mcp || !a.capture.empty())) { a.error = "--export runs alone (no --batch, --attach, --mcp, --capture)"; }
            else if (exporting && a.exportTarget != "windows" && a.exportTarget != "android" && a.exportTarget != "web") { a.error = "bad --export " + a.exportTarget + " (windows, android or web)"; }
            else if (!exporting && (!a.exportBackend.empty() || !a.exportOut.empty())) { a.error = "--backend and --out go with --export"; }
            else if (exporting && !a.exportBackend.empty() && a.exportBackend != "vulkan" && a.exportBackend != "d3d12" && a.exportBackend != "d3d11") { a.error = "bad --backend " + a.exportBackend; }
        }
        if (a.error.empty()) {
            if (a.attach && a.batch.empty()) { a.error = "--attach needs --batch <requests.jsonl | ->"; }
            else if (a.mcp && (!a.batch.empty() || a.attach || !a.capture.empty())) { a.error = "--mcp runs alone (no --batch, --attach, --capture)"; }
            else if (!a.batch.empty() && !a.capture.empty()) { a.error = "--batch and --capture do not go together (use op.capture)"; }
            else if (cli && a.project.empty()) { a.error = "--batch, --attach, --mcp and --export need --project <folder>"; }
        }
        if (cli && !a.error.empty()) {
            LOGERROR("[tool]", a.error);
            std::exit(2);
        }
        // 내보내기(T8 P6): 열린 툴이 이 프로젝트를 들고 있으면 거절(장 정리가 겹침 — 툴의 Export 창으로), 자리 대상은 감지만 하고 끝냄
        if (exporting) {
            auto line = [](const char* step, const char* result, const String& detail, const char* error) {
                Json j = Json{ { "op", "export" }, { "step", step }, { "result", result }, { "detail", detail.cStr() } };
                if (error) { j["error"] = error; }
                ResultOut::write(j.dump());
            };
            Project p;
            String detail;
            const Project::Result pr = Project::open(a.project, &p, &detail);
            if (pr != Project::Result::OK) {
                LOGERROR("[tool] project:", a.project, Project::resultName(pr), detail);
                std::exit(2);
            }
            PipeClient client;
            if (client.connect(PipeServer::nameFor(p.folder), 300)) {
                const String why = "the project is open in the tool: export from its Export window";
                LOGERROR("[tool] --export:", why);
                line("consolidate", "failed", why, "project_open");
                line("done", "failed", why, "project_open");
                std::exit(1);
            }
            if (a.exportTarget != "windows") {
                const ExportTargets::Found f = a.exportTarget == "android" ? ExportTargets::android(ExportTargets::Probe::environment()) : ExportTargets::web(ExportTargets::Probe::environment());
                const String why = "not implemented yet: " + a.exportTarget + " (" + f.detail + ")";
                LOGERROR("[tool] --export:", why);
                line("done", "failed", why, f.found ? "not_implemented" : "tools_missing");
                std::exit(1);
            }
        }
        // 열린 툴에 붙는 꼴(--attach, 툴이 떠 있는 --mcp): 창·GPU 없이 파이프로만 말하고 끝냄
        if (a.attach || a.mcp) {
            Project p;
            String detail;
            const Project::Result pr = Project::open(a.project, &p, &detail);
            if (pr != Project::Result::OK) {
                LOGERROR("[tool] project:", a.project, Project::resultName(pr), detail);
                std::exit(2);
            }
            const DeepCopyString pipeName = PipeServer::nameFor(p.folder);
            PipeClient client;
            const bool connected = client.connect(pipeName, 2000);
            if (a.attach) {
                if (!connected) {
                    LOGERROR("[tool] --attach: no tool is open for", p.folder, "(pipe", pipeName, ") - start the tool, or run --batch without --attach");
                    std::exit(3);
                }
                Array<String> lines;
                String line;
                if (a.batch == "-") {
                    while (ResultOut::readLine(&line)) { lines.pushBack(std::move(line)); }
                }
                else {
                    std::ifstream f(std::filesystem::u8path(a.batch.cStr()), std::ios::binary);
                    if (!f) {
                        LOGERROR("[tool] cannot read --batch", a.batch);
                        std::exit(2);
                    }
                    std::string raw;
                    while (std::getline(f, raw)) {
                        if (!raw.empty() && raw.back() == '\r') { raw.pop_back(); }
                        lines.pushBack(String(raw.data(), raw.size()));
                    }
                }
                uint32_t failures = 0;
                for (const String& l : lines) {
                    if (l.findFirstNotOf(" \t") == String::NPOS) { continue; }
                    String reply;
                    if (!client.call(l, &reply)) {
                        LOGERROR("[tool] --attach: the tool went away");
                        std::exit(2);
                    }
                    ResultOut::write(reply);
                    const Json j = Json::parse(reply.data(), reply.size());
                    if (!j.isObject() || !j.contains("ok") || j["ok"] != true) {
                        ++failures;
                        if (!a.keepGoing) { break; }
                    }
                }
                std::exit(failures ? 1 : 0);
            }
            if (connected) {
                LOGWITH("[tool] mcp: bridging stdio to the open tool", pipeName);
                McpBridge bridge([&client, pipeName](const String& request, String* reply) {
                    // 툴이 다시 떴으면 한 번 다시 붙음
                    return client.call(request, reply) || (client.connect(pipeName, 2000) && client.call(request, reply));
                });
                std::exit(bridge.runStdio());
            }
        }
        if (!settingsGiven) { a.settings = Settings::defaultPath(); }
        gSettings = makeUnique<Settings>();
        gSettingsIssues.clear();
        if (!a.settings.empty()) { gSettings->load(a.settings, &gSettingsIssues); }   // 틀린 칸은 기본값(이유는 start 뒤 로그로)

        WindowCreationOptions o;
        const bool capture = !a.capture.empty();
        o.hidden = capture || cli || a.hidden;
        o.width = int(a.width ? a.width : capture || cli ? 1280u : uint32_t(gSettings->width));
        o.height = int(a.height ? a.height : capture || cli ? 720u : uint32_t(gSettings->height));
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "Ouroboros");
        // 자체 제목 표시줄(spec-18 Y): 테두리 없이 만들고 설정의 자리에 둠(어느 모니터에도 걸치지 않으면 첫 tick 에 옮김)
        o.decorated = false;
        o.positioned = !capture && !cli && gSettings->positioned;
        o.x = gSettings->x;
        o.y = gSettings->y;
        return o;
    }

    void Tool::start(int, char**) {
        if (!gSettings) { gSettings = makeUnique<Settings>(); }
        ToolApp* app = new ToolApp();   // 끝낼 때 스스로 지움
        // 설정 쓰기는 렌더 뒤에(배치가 이번 프레임의 입력을 다 받은 뒤). ToolApp 이 먼저 지워지므로 끝낼 때 함께 지웁니다.
        SettingsFlush* flush = new SettingsFlush(app);
        Context::callOnTerminate([flush] { delete flush; }, 0);
    }

    bool Tool::interactive() { return gArgs.capture.empty() && gArgs.batch.empty() && !gArgs.mcp && gArgs.exportTarget.empty(); }

    int Tool::exitCode() {
        LOGWITH("[tool] debug alerts", debugAlertCount());
        return gExit;
    }
}
