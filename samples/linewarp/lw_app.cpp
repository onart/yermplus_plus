#include "lw_app.h"
#include "linewarp_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/scene/yr_line_fill_gpu.h"
#include "../../src/scene/yr_line_warp_blend.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

// 선 비틀기 앱(SI-H4). 한 Updatee(렌더 트리거 앞)가 입력·UI·획·노드 입력을 맞추고, 화면 노드의 기록(2D 장면 → UI)을 맡습니다.
//
// 보기: 장면의 월드 = 원본 픽셀. 칸 셋을 가로로 — A(0, 0) | B | 결과(사이 그림 상자 = 두 원본 크기의 lerp(t) — 노드는 두 원본의 큰 크기로 고정하고 상자만 잘라 보임). 카메라가 확대·옮김
//   (화면 = 월드 × zoom + offset, 패스 픽셀).
// 획: A·B 칸에서 왼쪽 끌기로 그린 폴리라인(그 원본의 픽셀 좌표). k 번째 A 획과 k 번째 B 획이 짝이고 짝이 없는 획은 회색(쓰지 않음).
//   짝마다 두 획을 호 길이로 같은 수의 점으로 다시 찍어(PAIR_STEP 픽셀 안팎) 사이 그림의 선 = lerp(A 점, B 점, t), 값 = (A 점, B 점) 으로
//   LineFill 에 넣습니다. 두 획이 모두 닫혔으면 닫힌 선. 「테두리 고정」이면 원본 테두리(1 픽셀 안)끼리도 짝으로 넣음.
//   (최종 꼴은 커널도 그림으로 들어감 — 사용자 2026-12-06. 지금은 획만이고, 획 → 선 바꾸기는 buildFill 한 곳.)
// 노드: 화면 노드 ← (키 PRE_KEY) LineWarpBlend ← LineFill. 결과 칸 스프라이트가 LineWarpBlend::output 을 읽음.
// 접힘: 입력이 바뀐 다음 프레임에 장을 읽어 와 lineWarpCountFolds 와 같은 식으로 픽셀마다 가려(A 빨강·B 파랑·둘 다 자주) 결과 칸 위에 덮음.

namespace yr::lw {

    namespace {
        struct Args {
            int width = 1600, height = 900;
            bool hidden = false;
            uint32_t frames = 0;
            String a, b;
            float t = -1.0f;
            bool sweep = false;    // --sweep: 프레임마다 t 를 0.01 씩 오감(끌기 흉내) — 재기
            String error;
        };
        Args gArgs;
        int gExit = 0;

        constexpr float CLEAR_GRAY = 0.22f;
        constexpr float PAIR_STEP = 1.5f;          // 짝 획을 다시 찍는 간격(원본 픽셀, 두 획 중 긴 쪽 기준)
        constexpr uint32_t PAIR_MAX_POINTS = 2048;
        constexpr float STROKE_SAMPLE_PX = 2.0f;    // 그리는 동안 점을 더하는 화면 거리
        constexpr float CLOSE_PX = 10.0f;           // 끝이 처음과 이 화면 거리 안이면 닫힌 획
        constexpr int PRE_KEY = -16;                 // 화면 노드의 선행 키(보기 키 0 보다 앞)
        constexpr uint32_t PALETTE[8] = { 0xFF3070FFu, 0xFF40D040u, 0xFFFF9030u, 0xFF20E0F0u, 0xFFF050E0u, 0xFFFFE060u, 0xFF8080FFu, 0xFF60FFC0u };
        constexpr uint32_t COLOR_UNPAIRED = 0xFF909090u;
        constexpr uint32_t COLOR_LIVE = 0xFFFFFFFFu;

        struct Stroke {
            Array<vec2> points;
            bool closed = false;
        };

        float lengthOf(const Stroke& s, bool closed) {
            float len = 0.0f;
            const uint32_t n = uint32_t(s.points.size());
            for (uint32_t i = 1; i < n + (closed ? 1u : 0u); ++i) {
                const vec2 a = s.points[i - 1], b = s.points[i % n];
                len += std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
            }
            return len;
        }

        /// 호 길이로 count 점(closed 면 닫는 선분까지 count 등분, 아니면 양 끝 포함)을 out 에 붙입니다.
        void resample(const Stroke& s, bool closed, uint32_t count, Array<vec2>* out) {
            const uint32_t n = uint32_t(s.points.size());
            const float total = lengthOf(s, closed);
            if (n == 0) { return; }
            if (n == 1 || total <= 0.0f) {
                for (uint32_t i = 0; i < count; ++i) { out->pushBack(s.points[0]); }
                return;
            }
            const uint32_t segs = n - 1 + (closed ? 1u : 0u);
            uint32_t seg = 0;
            float segStart = 0.0f;
            for (uint32_t i = 0; i < count; ++i) {
                const float target = closed ? total * float(i) / float(count) : total * float(i) / float(count - 1);
                for (;;) {
                    const vec2 a = s.points[seg], b = s.points[(seg + 1) % n];
                    const float l = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
                    if (target <= segStart + l || seg + 1 >= segs) {
                        const float f = l > 0.0f ? (target - segStart) / l : 0.0f;
                        const float c = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                        out->pushBack(vec2(a.x + (b.x - a.x) * c, a.y + (b.y - a.y) * c));
                        break;
                    }
                    segStart += l;
                    ++seg;
                }
            }
        }

        class LwApp final : public Updatee, public PassRecorder {
        public:
            LwApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                gApp = this;
                Context::callOnTerminate([this] {
                    release();
                    gApp = nullptr;
                    delete this;
                });
            }

        private:
            static LwApp* gApp;
            // ---- 애셋·UI ----
            UniquePtr<AssetManager> assets;
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Element* mainPanel = nullptr;
            ui::Element* side = nullptr;
            ui::Element* viewBox = nullptr;
            ui::Text* nameText = nullptr;
            ui::Text* statusText = nullptr;
            ui::Slider* tSlider = nullptr;
            ui::Slider* cyclesSlider = nullptr;
            ui::Check* borderCheck = nullptr;
            ui::Check* strokesCheck = nullptr;
            ui::Check* foldsCheck = nullptr;
            // ---- 장면 ----
            UniquePtr<PresentGraph> present;
            SpritePipeline pipe;
            Sampler nearest;
            /// 칸 넷: 원본 A·B, 결과, 접힘 덮개. 머티리얼·묶음·항목 하나씩.
            enum Pane : uint32_t { P_A, P_B, P_RESULT, P_FOLDS, P_COUNT };
            SpriteMaterial paneMat[P_COUNT];
            SpriteBatch paneBatch[P_COUNT];
            RenderItem2D<> paneItem[P_COUNT];
            bool paneAdded[P_COUNT] = {};
            PolylineMaterial lineMat;
            PolylineBatch lineBatch;
            RenderItem2D<> lineItem;
            bool lineAdded = false;
            Scene2D<> scene;
            View2D view;
            Transform2D<> cameraT;
            bool viewAdded = false;
            // ---- 원본·획 ----
            struct Image {
                Array<uint8_t> rgba;
                uint32_t width = 0, height = 0;
                Texture texture;
                String name;
            };
            Image image[2];
            Array<Stroke> strokes[2];
            Stroke live;
            int liveSide = -1;   // 그리는 중인 칸(0 = A, 1 = B), 아니면 −1
            // ---- 노드 ----
            LineFill fill;
            LineWarpBlend warp;
            Array<LineFillVertex> vertices;
            Array<LineFillLine> lines;
            uint32_t canvasWidth = 0, canvasHeight = 0;   // 노드 크기 = 두 원본의 큰 너비·높이(t 로 바뀌지 않음 — 버퍼를 다시 만들지 않게)
            uint32_t boxWidth = 0, boxHeight = 0;         // 사이 그림 상자 = 두 원본 크기의 lerp(t) — 결과 칸·접힘은 이 안만
            uint32_t pairCount = 0;
            const detail::GfxObject* shownOutput = nullptr;
            bool fillDirty = true, overlayDirty = true;
            // ---- 접힘 ----
            uint32_t runFrames = 0;        // 남은 「채우기·섞기를 돌릴」 프레임 수(입력이 바뀌면 1 — 그 밖에는 앞 결과를 그대로 보임)
            bool foldDue = false;          // 입력이 바뀐 뒤 장 읽기를 아직 요청하지 않음
            uint32_t recordCount = 0;      // 화면 패스를 기록한 횟수(그래프가 돈 횟수)
            uint32_t recordAtBuild = 0;    // 입력을 바꿀 때의 recordCount — 이보다 커야(바꾼 입력으로 한 번 돈 뒤) 장을 읽음
            uint32_t generation = 0;       // 입력이 바뀔 때마다 +1(늦게 온 읽기를 버림)
            uint32_t readGeneration = 0;
            bool readPending = false;
            uint32_t foldsA = 0, foldsB = 0;
            bool foldsKnown = false;
            Texture foldTexture;
            Array<uint8_t> foldPixels;
            // ---- 보기·입력 ----
            float zoom = 1.0f;
            vec2 offset{ 0, 0 };
            bool fitMode = true;
            ui::Rect lastViewRect{};
            bool panning = false;
            vec2 panLast{ 0, 0 };
            TimePoint lastRightPress{};
            bool rightPressedBefore = false;
            // 터치(웹·android): 첫 손가락 A, 둘째 B. A 가 원본 칸에서 시작하면 획, 아니면 옮기기. B 가 오면 그리던 획을 버리고 벌리기 확대.
            int64_t touchA = -1, touchB = -1;
            vec2 touchLastA{ 0, 0 }, touchLastB{ 0, 0 };
            bool touchDrawing = false;
            TimePoint lastTap{};
            bool tappedBefore = false;
            bool portrait = false, portraitKnown = false;
            // ---- 진행 ----
            bool ready = false;
            bool failed = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;
            String note;
            // ---- 재기(상태 줄·끝 로그): 프레임 사이 간격·update·buildFill·buildOverlay·접힘 셈(ms) — 합·최대·횟수 ----
            enum Stat : uint32_t { S_INTERVAL, S_UPDATE, S_FILL, S_OVERLAY, S_FOLDS, S_COUNT };
            double statSum[S_COUNT] = {}, statMax[S_COUNT] = {};
            uint32_t statCount[S_COUNT] = {};
            double intervalEma = 0.0, updateEma = 0.0;
            TimePoint lastUpdate{};
            bool hadUpdate = false;
            void addStat(Stat k, double ms) {
                statSum[k] += ms;
                statMax[k] = ms > statMax[k] ? ms : statMax[k];
                ++statCount[k];
            }
            static double msSince(const TimePoint& t0) { return double((TimePoint::now() - t0).nanoseconds()) / 1e6; }

            void fail(const char* what) {
                LOGERROR("[linewarp] setup failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                if (present) {
                    present->setRecorder(nullptr);
                    present->setPredecessor(PRE_KEY, nullptr);
                }
                if (viewAdded && present) { view.removeTarget(present.get()); }
                viewAdded = false;
                present.reset();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(linewarp_yrpack, linewarp_yrpack_size)) {
                    LOGERROR("[linewarp] attachAssetPack reason", unsigned(lastAssetReason()));
                    fail("pack");
                    return false;
                }
                assets = makeUnique<AssetManager>(0u);
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("lw/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                        LOGERROR("[linewarp] ui document result", unsigned(slot.result()), "detail", slot.detail());
                        fail("ui document");
                        return false;
                    }
                    document = slot.ref();
                }
                if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                input.add(&root);
                mainPanel = root.find("main");
                side = root.find("side");
                viewBox = root.find("view");
                nameText = dynamic_cast<ui::Text*>(root.find("name"));
                statusText = dynamic_cast<ui::Text*>(root.find("status"));
                tSlider = dynamic_cast<ui::Slider*>(root.find("t"));
                cyclesSlider = dynamic_cast<ui::Slider*>(root.find("cycles"));
                borderCheck = dynamic_cast<ui::Check*>(root.find("border"));
                strokesCheck = dynamic_cast<ui::Check*>(root.find("strokes"));
                foldsCheck = dynamic_cast<ui::Check*>(root.find("folds"));
                if (!(mainPanel && side && viewBox && nameText && statusText && tSlider && cyclesSlider && borderCheck && strokesCheck && foldsCheck)) {
                    fail("ui elements");
                    return false;
                }
                if (gArgs.t >= 0.0f) { tSlider->setValue(gArgs.t); }
                ui::Element::EventHandler refill = [this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { fillDirty = true; }
                    return false;
                };
                tSlider->setEventHandler(refill);
                cyclesSlider->setEventHandler(refill);
                borderCheck->setEventHandler(refill);
                strokesCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { overlayDirty = true; }
                    return false;
                });
                foldsCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { placeFolds(); }
                    return false;
                });
                const char* const openIds[2] = { "open-a", "open-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(openIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        Window::getMainWindow().requestOpenFile("png;jpg;jpeg;bmp;gif;tga;psd", [this, s](const uint8_t* data, size_t size, const char* name) {
                            if (!data) { return; }
                            loadImage(s, data, size, name);
                        });
                        return true;
                    });
                }
                const char* const undoIds[2] = { "undo-a", "undo-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(undoIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        if (!strokes[s].empty()) { strokes[s].popBack(); }
                        fillDirty = true;
                        return true;
                    });
                }
                root.find("clear")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    strokes[0].clear();
                    strokes[1].clear();
                    fillDirty = true;
                    return true;
                });

                // 2D 장면: 칸 스프라이트 넷(원본 둘·결과·접힘 덮개) 위에 획.
                if (!pipe.create()) { fail("sprite pipeline"); return false; }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!nearest) { fail("sampler"); return false; }
                for (uint32_t p = 0; p < P_COUNT; ++p) {
                    if (!paneMat[p].create(pipe, SpriteMode::BLENDED)) { fail("pane material"); return false; }
                    paneItem[p].setMaterial(&paneMat[p]);
                    paneItem[p].setSortPriority(p == P_FOLDS ? 1 : 0);
                }
                if (!lineMat.create(pipe)) { fail("line material"); return false; }
                lineItem.setMaterial(&lineMat);
                lineItem.setSortPriority(2);
                view.camera.attachTo(&cameraT);
                if (!view.addScene(&scene)) { fail("view scene"); return false; }
                if (!fill.create()) { fail("LineFill (COMPUTE·STORAGE_BUFFER)"); return false; }
                if (!warp.create()) { fail("LineWarpBlend"); return false; }
                warp.setPredecessor(0, &fill);

                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");
                RenderPassCreationOptions po;
                po.color[0].clear[0] = po.color[0].clear[1] = po.color[0].clear[2] = CLEAR_GRAY;
                po.color[0].clear[3] = 1.0f;
                present->setPassOptions(po);
                if (!view.addTarget(present.get(), 0, &pipe.pass(), 1)) { fail("view target"); return false; }
                viewAdded = true;
                // 섞기(← 채우기) 노드는 입력이 바뀐 프레임에만 화면 노드의 선행으로 걸음(update 의 runFrames).
                present->setRecorder(this);
                LOGWITH("[linewarp] ready backend", backendName());
                return true;
            }

            // ---------------------------------------------------------------- 원본

            /// 만든 무늬(파일 없이 시작): A = 바둑판 + 빨간 원, B = 다른 크기 바둑판 + 초록 사각.
            void makeDefault(int s) {
                Image& im = image[s];
                im.width = s == 0 ? 256 : 224;
                im.height = s == 0 ? 256 : 288;
                im.rgba = Array<uint8_t>(size_t(im.width) * im.height * 4);
                for (uint32_t y = 0; y < im.height; ++y) for (uint32_t x = 0; x < im.width; ++x) {
                    uint8_t* p = &im.rgba[(size_t(y) * im.width + x) * 4];
                    const bool check = (((x / 16) + (y / 16)) & 1u) != 0;
                    if (s == 0) {
                        const float dx = float(x) - 128.0f, dy = float(y) - 120.0f;
                        const bool disc = dx * dx + dy * dy < 60.0f * 60.0f;
                        p[0] = disc ? 230 : (check ? 220 : 60);
                        p[1] = disc ? 40 : (check ? 220 : 60);
                        p[2] = disc ? 40 : (check ? 220 : 90);
                    }
                    else {
                        const bool box = x > 50 && x < 170 && y > 100 && y < 200;
                        p[0] = box ? 40 : (check ? 240 : 40);
                        p[1] = box ? 200 : (check ? 210 : 60);
                        p[2] = box ? 60 : (check ? 60 : 160);
                    }
                    p[3] = 255;
                }
                im.name = s == 0 ? "무늬 A" : "무늬 B";
                uploadImage(s);
            }

            void loadImage(int s, const uint8_t* data, size_t size, const char* name) {
                int w = 0, h = 0, comp = 0;
                stbi_uc* px = size <= size_t(0x7FFFFFFF) ? stbi_load_from_memory(data, int(size), &w, &h, &comp, 4) : nullptr;
                if (!px) {
                    LOGERROR("[linewarp] cannot decode", name, "bytes", uint64_t(size));
                    note = String("그림을 읽지 못함: ") + name;
                    return;
                }
                if (w > 4096 || h > 4096) {
                    stbi_image_free(px);
                    note = "그림이 너무 큼(4096 넘음)";
                    return;
                }
                Image& im = image[s];
                im.width = uint32_t(w);
                im.height = uint32_t(h);
                im.rgba.resize(size_t(w) * size_t(h) * 4);
                std::memcpy(im.rgba.data(), px, im.rgba.size());
                stbi_image_free(px);
                im.name = name && *name ? name : (s == 0 ? "A" : "B");
                note = String();
                uploadImage(s);
                LOGWITH("[linewarp] opened", s == 0 ? "A" : "B", im.name, im.width, im.height);
            }

            void uploadImage(int s) {
                Image& im = image[s];
                TextureCreationOptions to;
                to.width = im.width;
                to.height = im.height;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = im.rgba.data();
                to.defaultSampler = nearest;
                im.texture = Graphics::createTexture(to);
                if (!im.texture || !paneMat[s].setTexture(&im.texture, &nearest)) {
                    LOGERROR("[linewarp] source texture", im.width, im.height, "reason", unsigned(Graphics::lastReason()));
                }
                fillDirty = true;
                fitMode = true;
                nameText->setText(String("A: ") + image[0].name.view() + "  " + String::number(image[0].width) + "x" + String::number(image[0].height) +
                                  "\nB: " + image[1].name.view() + "  " + String::number(image[1].width) + "x" + String::number(image[1].height));
            }

            /// 칸의 월드 원점(A·B·결과).
            vec2 paneOrigin(uint32_t p) const {
                const float gap = gapWorld();
                if (p == P_A) { return vec2(0, 0); }
                if (p == P_B) { return vec2(float(image[0].width) + gap, 0); }
                return vec2(float(image[0].width) + gap + float(image[1].width) + gap, 0);
            }

            float gapWorld() const {
                const uint32_t m = image[0].width > image[1].width ? image[0].width : image[1].width;
                const float g = 0.06f * float(m);
                return g < 8.0f ? 8.0f : g;
            }

            /// 칸 스프라이트. 결과·접힘 칸은 캔버스의 왼쪽 위 상자(w × h)만 잘라 보임(uv).
            void placeSprite(uint32_t p, uint32_t w, uint32_t h, bool draw) {
                Sprite s;
                s.position = paneOrigin(p == P_FOLDS ? uint32_t(P_RESULT) : p);
                s.size = vec2(float(w), float(h));
                if ((p == P_RESULT || p == P_FOLDS) && canvasWidth > 0 && canvasHeight > 0) {
                    s.uv = vec4(0, 0, float(w) / float(canvasWidth), float(h) / float(canvasHeight));
                }
                if (!paneBatch[p].update(&s, draw ? 1u : 0u)) { LOGERROR("[linewarp] pane sprite", p); return; }
                paneBatch[p].apply(&paneItem[p]);
                if (draw && !paneAdded[p]) {
                    paneAdded[p] = scene.add(&paneItem[p]);
                    if (!paneAdded[p]) { LOGERROR("[linewarp] scene add (pane)", p); }
                }
            }

            void placeFolds() {
                placeSprite(P_FOLDS, boxWidth, boxHeight, foldsCheck->checked() && foldsKnown && foldTexture);
            }

            // ---------------------------------------------------------------- 획 → 선 → 노드

            /// 짝 획 → LineFill 입력(머리말 「획」), 그리고 LineWarpBlend 입력. 결과 스프라이트도 맞춤.
            void buildFill() {
                fillDirty = false;
                const float t = tSlider->value();
                // 캔버스(노드 크기)는 두 원본의 큰 너비·높이로 고정 — t 를 끌 때마다 LineFill 버퍼·섞기 패스를 다시 만들면 프레임마다 수십 ms(Debug).
                // 보이는 것은 사이 그림 상자(lerp 크기)만: 상자 밖 띠는 노이만 상수 연장이라 뜻이 없고 접힘으로 잡힘.
                canvasWidth = image[0].width > image[1].width ? image[0].width : image[1].width;
                canvasHeight = image[0].height > image[1].height ? image[0].height : image[1].height;
                const float bw = float(image[0].width) + (float(image[1].width) - float(image[0].width)) * t;
                const float bh = float(image[0].height) + (float(image[1].height) - float(image[0].height)) * t;
                boxWidth = uint32_t(std::lround(bw)) < 2 ? 2u : uint32_t(std::lround(bw));
                boxHeight = uint32_t(std::lround(bh)) < 2 ? 2u : uint32_t(std::lround(bh));
                boxWidth = boxWidth > canvasWidth ? canvasWidth : boxWidth;
                boxHeight = boxHeight > canvasHeight ? canvasHeight : boxHeight;
                vertices.clear();
                lines.clear();
                pairCount = uint32_t(strokes[0].size() < strokes[1].size() ? strokes[0].size() : strokes[1].size());
                Array<vec2> pa, pb;
                for (uint32_t k = 0; k < pairCount; ++k) {
                    const Stroke& a = strokes[0][k];
                    const Stroke& b = strokes[1][k];
                    const bool closed = a.closed && b.closed;
                    const float la = lengthOf(a, closed), lb = lengthOf(b, closed);
                    const float longer = la > lb ? la : lb;
                    uint32_t count = uint32_t(longer / PAIR_STEP) + 2;
                    count = count > PAIR_MAX_POINTS ? PAIR_MAX_POINTS : count;
                    pa.clear();
                    pb.clear();
                    resample(a, closed, count, &pa);
                    resample(b, closed, count, &pb);
                    LineFillLine line;
                    line.first = uint32_t(vertices.size());
                    line.count = count;
                    line.closed = closed;
                    for (uint32_t i = 0; i < count; ++i) {
                        LineFillVertex v;
                        v.x = pa[i].x + (pb[i].x - pa[i].x) * t;
                        v.y = pa[i].y + (pb[i].y - pa[i].y) * t;
                        v.value[0] = pa[i].x;
                        v.value[1] = pa[i].y;
                        v.value[2] = pb[i].x;
                        v.value[3] = pb[i].y;
                        vertices.pushBack(v);
                    }
                    lines.pushBack(line);
                }
                if (borderCheck->checked()) {
                    // 원본 테두리(1 픽셀 안) 귀퉁이끼리 짝.
                    LineFillLine line;
                    line.first = uint32_t(vertices.size());
                    line.count = 4;
                    line.closed = true;
                    const float ax[4] = { 1.0f, float(image[0].width) - 1.0f, float(image[0].width) - 1.0f, 1.0f };
                    const float ay[4] = { 1.0f, 1.0f, float(image[0].height) - 1.0f, float(image[0].height) - 1.0f };
                    const float bx[4] = { 1.0f, float(image[1].width) - 1.0f, float(image[1].width) - 1.0f, 1.0f };
                    const float by[4] = { 1.0f, 1.0f, float(image[1].height) - 1.0f, float(image[1].height) - 1.0f };
                    for (int j = 0; j < 4; ++j) {
                        LineFillVertex v;
                        v.x = ax[j] + (bx[j] - ax[j]) * t;
                        v.y = ay[j] + (by[j] - ay[j]) * t;
                        v.value[0] = ax[j];
                        v.value[1] = ay[j];
                        v.value[2] = bx[j];
                        v.value[3] = by[j];
                        vertices.pushBack(v);
                    }
                    lines.pushBack(line);
                }
                LineFillInput in;
                in.width = canvasWidth;
                in.height = canvasHeight;
                in.channels = 4;
                in.vertices = vertices.data();
                in.vertexCount = uint32_t(vertices.size());
                in.lines = lines.data();
                in.lineCount = uint32_t(lines.size());
                LineFillParams params;
                params.cycles = uint32_t(std::lround(cyclesSlider->value()));
                // 선이 없으면 장 = 기본값(그림 가운데를 가리킴).
                params.defaultValue[0] = 0.5f * float(image[0].width);
                params.defaultValue[1] = 0.5f * float(image[0].height);
                params.defaultValue[2] = 0.5f * float(image[1].width);
                params.defaultValue[3] = 0.5f * float(image[1].height);
                if (!fill.setInput(in, params)) {
                    LOGERROR("[linewarp] LineFill setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    note = "채우기 입력 실패";
                    return;
                }
                LineWarpBlendInput wi;
                wi.field = fill.output();
                wi.width = canvasWidth;
                wi.height = canvasHeight;
                wi.a = image[0].texture;
                wi.b = image[1].texture;
                wi.format = TextureFormat::RGBA8_UNORM;   // 원본을 UNORM 으로 올려 그대로 보임(선형·sRGB 를 가리지 않음)
                const LineWarpBlendInput& old = warp.getInput();
                if (old.field.get() != wi.field.get() || old.a.get() != wi.a.get() || old.b.get() != wi.b.get() || old.width != wi.width || old.height != wi.height) {
                    if (!warp.setInput(wi)) {
                        LOGERROR("[linewarp] LineWarpBlend setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        note = "섞기 입력 실패";
                        return;
                    }
                }
                warp.setBlend(t);
                if (warp.output().get() != shownOutput) {
                    shownOutput = warp.output().get();
                    if (!paneMat[P_RESULT].setTexture(&warp.output(), &nearest)) { LOGERROR("[linewarp] result texture"); }
                }
                placeSprite(P_A, image[0].width, image[0].height, true);
                placeSprite(P_B, image[1].width, image[1].height, true);
                placeSprite(P_RESULT, boxWidth, boxHeight, true);
                ++generation;
                foldDue = true;
                recordAtBuild = recordCount;
                runFrames = 1;
                foldsKnown = false;
                placeFolds();
                overlayDirty = true;
            }

            // ---------------------------------------------------------------- 접힘

            void requestFolds() {
                if (readPending || !fill.output()) { return; }
                readPending = true;
                readGeneration = generation;
                Graphics::readback(fill.output(), 0, uint64_t(canvasWidth) * canvasHeight * 16, onField, nullptr);
            }

            static void onField(const ReadbackResult& rr, void*) {
                LwApp* self = gApp;
                if (!self) { return; }
                self->readPending = false;
                const uint32_t w = self->canvasWidth, h = self->canvasHeight;
                const size_t n = size_t(w) * h;
                if (self->readGeneration != self->generation) { return; }   // 그새 바뀜: buildFill 이 다시 걸어 둠
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    LOGERROR("[linewarp] field readback", unsigned(rr.result), uint64_t(rr.size));
                    return;
                }
                const float* f = static_cast<const float*>(rr.data);
                const TimePoint tFold = TimePoint::now();
                // 사이 그림 상자 안만: lineWarpCountFolds 와 같은 식(앞 차분 det ≤ 0)으로 세고, 덮개는 A 빨강·B 파랑·둘 다 자주, 나머지 투명.
                const uint32_t bw = self->boxWidth, bh = self->boxHeight;
                self->foldsA = self->foldsB = 0;
                self->foldPixels.resize(n * 4);
                std::memset(self->foldPixels.data(), 0, n * 4);
                for (uint32_t y = 0; y + 1 < bh; ++y) for (uint32_t x = 0; x + 1 < bw; ++x) {
                    const float* c = f + (size_t(y) * w + x) * 4;
                    const float* r = c + 4;
                    const float* d = c + size_t(w) * 4;
                    bool fold[2];
                    for (int k = 0; k < 2; ++k) {
                        const float ux = r[2 * k] - c[2 * k], vx = r[2 * k + 1] - c[2 * k + 1];
                        const float uy = d[2 * k] - c[2 * k], vy = d[2 * k + 1] - c[2 * k + 1];
                        fold[k] = ux * vy - uy * vx <= 0.0f;
                    }
                    self->foldsA += fold[0] ? 1u : 0u;
                    self->foldsB += fold[1] ? 1u : 0u;
                    if (!fold[0] && !fold[1]) { continue; }
                    uint8_t* p = &self->foldPixels[(size_t(y) * w + x) * 4];
                    p[0] = fold[0] ? 255 : 40;
                    p[1] = 30;
                    p[2] = fold[1] ? 255 : 40;
                    p[3] = 170;
                }
                TextureCreationOptions to;
                to.width = w;
                to.height = h;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = self->foldPixels.data();
                to.defaultSampler = self->nearest;
                self->foldTexture = Graphics::createTexture(to);
                if (!self->foldTexture || !self->paneMat[P_FOLDS].setTexture(&self->foldTexture, &self->nearest)) {
                    LOGERROR("[linewarp] fold texture", w, h);
                    return;
                }
                self->foldsKnown = true;
                self->placeFolds();
                self->addStat(S_FOLDS, msSince(tFold));
            }

            // ---------------------------------------------------------------- 획 그리기(덮개)

            void buildOverlay() {
                overlayDirty = false;
                Array<vec2> pts;
                struct Range { uint32_t first, count; uint32_t color; bool closed; };
                Array<Range> ranges;
                for (int s = 0; s < 2; ++s) {
                    const vec2 o = paneOrigin(uint32_t(s));
                    for (uint32_t k = 0; k < strokes[s].size(); ++k) {
                        const Stroke& st = strokes[s][k];
                        const uint32_t first = uint32_t(pts.size());
                        for (const vec2& p : st.points) { pts.pushBack(vec2(p.x + o.x, p.y + o.y)); }
                        ranges.pushBack({ first, uint32_t(st.points.size()), k < pairCount ? PALETTE[k % 8] : COLOR_UNPAIRED, st.closed });
                    }
                }
                if (liveSide >= 0 && live.points.size() >= 2) {
                    const vec2 o = paneOrigin(uint32_t(liveSide));
                    const uint32_t first = uint32_t(pts.size());
                    for (const vec2& p : live.points) { pts.pushBack(vec2(p.x + o.x, p.y + o.y)); }
                    ranges.pushBack({ first, uint32_t(live.points.size()), COLOR_LIVE, false });
                }
                if (strokesCheck->checked()) {
                    // 결과 칸: 사이 그림의 선(짝마다 LineFill 에 넣은 그대로).
                    const vec2 o = paneOrigin(P_RESULT);
                    for (uint32_t k = 0; k < pairCount && k < lines.size(); ++k) {
                        const LineFillLine& l = lines[k];
                        const uint32_t first = uint32_t(pts.size());
                        for (uint32_t i = 0; i < l.count; ++i) { pts.pushBack(vec2(vertices[l.first + i].x + o.x, vertices[l.first + i].y + o.y)); }
                        ranges.pushBack({ first, l.count, PALETTE[k % 8], l.closed });
                    }
                }
                Array<Polyline> polys;
                for (const Range& r : ranges) {
                    if (r.count < 2) { continue; }
                    Polyline pl;
                    pl.points = pts.data() + r.first;
                    pl.count = r.count;
                    pl.width = 2.0f;
                    pl.pixelWidth = true;
                    pl.color = r.color;
                    pl.join = LineJoin::ROUND;
                    pl.cap = LineCap::ROUND;
                    pl.closed = r.closed;
                    polys.pushBack(pl);
                }
                if (!lineBatch.update(polys.data(), uint32_t(polys.size()))) { LOGERROR("[linewarp] polylines", uint32_t(polys.size())); return; }
                lineBatch.apply(&lineItem);
                if (!polys.empty() && !lineAdded) {
                    lineAdded = scene.add(&lineItem);
                    if (!lineAdded) { LOGERROR("[linewarp] scene add (lines)"); }
                }
            }

            /// 보기 획 한 짝(만든 무늬용): A 의 빨간 원 둘레 ↔ B 의 초록 사각 둘레(닫힘), A 위 가로 획 ↔ B 위 비스듬한 획.
            void addDemoStrokes() {
                Stroke a, b;
                a.closed = b.closed = true;
                for (uint32_t i = 0; i < 48; ++i) {
                    const float ang = 6.2831853f * float(i) / 48.0f;
                    a.points.pushBack(vec2(128.0f + 60.0f * std::cos(ang), 120.0f + 60.0f * std::sin(ang)));
                }
                const vec2 box[4] = { vec2(170, 150), vec2(170, 200), vec2(50, 200), vec2(50, 100) };
                b.points.pushBack(vec2(170, 100));
                for (int j = 0; j < 4; ++j) { b.points.pushBack(box[j]); }
                strokes[0].pushBack(static_cast<Stroke&&>(a));
                strokes[1].pushBack(static_cast<Stroke&&>(b));
                Stroke c, d;
                c.points.pushBack(vec2(30, 230));
                c.points.pushBack(vec2(226, 230));
                d.points.pushBack(vec2(20, 270));
                d.points.pushBack(vec2(200, 240));
                strokes[0].pushBack(static_cast<Stroke&&>(c));
                strokes[1].pushBack(static_cast<Stroke&&>(d));
            }

            // ---------------------------------------------------------------- 보기·입력

            void placeCamera() {
                const ui::Rect r = viewBox->rect();
                if (r.width <= 1 || r.height <= 1 || canvasWidth == 0) { return; }
                lastViewRect = r;
                if (fitMode) {
                    const vec2 o = paneOrigin(P_RESULT);
                    const float worldW = o.x + float(canvasWidth);
                    const float worldH = float(canvasHeight > image[0].height ? (canvasHeight > image[1].height ? canvasHeight : image[1].height) : image[0].height);
                    const float zx = r.width / worldW, zy = r.height / worldH;
                    zoom = 0.95f * (zx < zy ? zx : zy);
                    offset = vec2(r.x + 0.5f * (r.width - zoom * worldW), r.y + 0.5f * (r.height - zoom * worldH));
                }
                cameraT.setLocalScale(vec2(1.0f / zoom, 1.0f / zoom));
                cameraT.setLocalPosition(vec2(-offset.x / zoom, -offset.y / zoom));
            }

            bool inView(const vec2& p) const {
                const ui::Rect& r = lastViewRect;
                return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
            }

            vec2 toWorld(const vec2& screen) const { return vec2((screen.x - offset.x) / zoom, (screen.y - offset.y) / zoom); }

            /// 월드 점이 든 원본 칸(0 = A, 1 = B, 아니면 −1)과 그 칸의 픽셀 좌표.
            int paneAt(const vec2& world, vec2* local) const {
                for (int s = 0; s < 2; ++s) {
                    const vec2 o = paneOrigin(uint32_t(s));
                    const vec2 l(world.x - o.x, world.y - o.y);
                    if (l.x >= 0 && l.y >= 0 && l.x <= float(image[s].width) && l.y <= float(image[s].height)) {
                        *local = l;
                        return s;
                    }
                }
                return -1;
            }

            void zoomAt(const vec2& at, float factor) {
                float z = zoom * factor;
                z = z < 0.02f ? 0.02f : (z > 64.0f ? 64.0f : z);
                const float k = z / zoom;
                offset = vec2(at.x - (at.x - offset.x) * k, at.y - (at.y - offset.y) * k);
                zoom = z;
                fitMode = false;
            }

            /// 화면 점 cur 에서 획을 시작합니다(원본 칸 안일 때만 — 아니면 false).
            bool beginStroke(const vec2& cur) {
                vec2 local;
                const int s = paneAt(toWorld(cur), &local);
                if (s < 0) { return false; }
                liveSide = s;
                live.points.clear();
                live.closed = false;
                live.points.pushBack(local);
                return true;
            }

            /// 그리는 획에 화면 점 cur 를 잇습니다(칸 밖은 칸 가장자리로 붙임, 화면 STROKE_SAMPLE_PX 간격).
            void extendStroke(const vec2& cur) {
                const vec2 o = paneOrigin(uint32_t(liveSide));
                const vec2 wp = toWorld(cur);
                vec2 local(wp.x - o.x, wp.y - o.y);
                local.x = local.x < 0 ? 0 : (local.x > float(image[liveSide].width) ? float(image[liveSide].width) : local.x);
                local.y = local.y < 0 ? 0 : (local.y > float(image[liveSide].height) ? float(image[liveSide].height) : local.y);
                const vec2 last = live.points[live.points.size() - 1];
                const float d = std::sqrt((local.x - last.x) * (local.x - last.x) + (local.y - last.y) * (local.y - last.y));
                if (d * zoom >= STROKE_SAMPLE_PX) {
                    live.points.pushBack(local);
                    overlayDirty = true;
                }
            }

            /// 그리던 획을 끝냅니다. keep 이면 점이 둘 이상일 때 획 목록에 넣고(끝이 처음과 CLOSE_PX 안이면 닫힌 획), 아니면 버립니다.
            void endStroke(bool keep) {
                if (keep && live.points.size() >= 2) {
                    const vec2 a = live.points[0], b = live.points[live.points.size() - 1];
                    const float gap = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)) * zoom;
                    if (live.points.size() >= 4 && gap < CLOSE_PX) {
                        live.points.popBack();
                        live.closed = true;
                    }
                    strokes[liveSide].pushBack(static_cast<Stroke&&>(live));
                    live = Stroke();
                    fillDirty = true;
                }
                live.points.clear();
                liveSide = -1;
                overlayDirty = true;
            }

            /// 터치. 손가락이 하나라도 눌려 있으면 true(그 프레임은 마우스를 보지 않음).
            /// 한 손가락: 원본 칸에서 시작하면 획, 아니면 옮기기. 두 손가락: 그리던 획을 버리고 벌리기 확대(가운데 따라 옮김).
            /// 원본 칸 밖을 두 번 두드림 = 맞춤.
            bool touchInput(Window& w, float k) {
                const Touch* ta = nullptr;
                const Touch* tb = nullptr;
                int pressed = 0;
                for (const Touch& t : w.touches()) {
                    if (!t.isPressed()) { continue; }
                    ++pressed;
                    if (t.id == touchA) { ta = &t; }
                    else if (t.id == touchB) { tb = &t; }
                }
                if (pressed == 0) {
                    if (touchDrawing) {
                        endStroke(true);
                        touchDrawing = false;
                    }
                    touchA = touchB = -1;
                    return false;
                }
                for (const Touch& t : w.touches()) {
                    if (!t.isPressedNow()) { continue; }
                    const vec2 p(t.pos.x * k, t.pos.y * k);
                    if (!ta) {
                        if (!inView(p)) { continue; }
                        ta = &t;
                        touchA = t.id;
                        touchLastA = p;
                        touchDrawing = beginStroke(p);
                        if (!touchDrawing) {
                            const TimePoint now = TimePoint::now();
                            if (tappedBefore && now - lastTap < Duration::ms(350)) { fitMode = true; }
                            tappedBefore = true;
                            lastTap = now;
                        }
                    }
                    else if (!tb && t.id != touchA) {
                        tb = &t;
                        touchB = t.id;
                        touchLastB = p;
                        if (touchDrawing) {
                            endStroke(false);
                            touchDrawing = false;
                        }
                    }
                }
                if (ta && tb) {
                    const vec2 a(ta->pos.x * k, ta->pos.y * k), b(tb->pos.x * k, tb->pos.y * k);
                    const float d0 = std::sqrt((touchLastA.x - touchLastB.x) * (touchLastA.x - touchLastB.x) + (touchLastA.y - touchLastB.y) * (touchLastA.y - touchLastB.y));
                    const float d1 = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
                    const vec2 m0((touchLastA.x + touchLastB.x) * 0.5f, (touchLastA.y + touchLastB.y) * 0.5f);
                    const vec2 m1((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
                    offset = vec2(offset.x + m1.x - m0.x, offset.y + m1.y - m0.y);
                    if (d0 > 1.0f && d1 > 1.0f) { zoomAt(m1, d1 / d0); }
                    fitMode = false;
                    touchLastA = a;
                    touchLastB = b;
                }
                else if (ta) {
                    const vec2 a(ta->pos.x * k, ta->pos.y * k);
                    if (touchDrawing) { extendStroke(a); }
                    else if (a.x != touchLastA.x || a.y != touchLastA.y) {
                        offset = vec2(offset.x + a.x - touchLastA.x, offset.y + a.y - touchLastA.y);
                        fitMode = false;
                    }
                    touchLastA = a;
                }
                if (!ta) {
                    touchA = -1;
                    if (touchDrawing) {   // 첫 손가락만 뗌(둘째는 남음) — 획은 둘째가 오면서 이미 버렸으니 여기 오는 건 A 가 혼자 뗀 경우뿐
                        endStroke(true);
                        touchDrawing = false;
                    }
                }
                if (!tb) { touchB = -1; }
                return true;
            }

            void viewInput(Window& w, float k) {
                if (touchInput(w, k)) { return; }
                const vec2 cur(w.cursorPos().x * k, w.cursorPos().y * k);
                // 왼쪽: 획 그리기(A·B 칸 안에서 시작).
                if (w.isKeyDownNow(MouseButton::LEFT) && inView(cur)) { beginStroke(cur); }
                if (liveSide >= 0 && !touchDrawing) {
                    extendStroke(cur);
                    if (!w.isKeyDown(MouseButton::LEFT)) { endStroke(true); }
                }
                // 오른쪽·가운데: 옮기기, 오른쪽 두 번 누름 = 맞춤.
                const bool panDown = w.isKeyDownNow(MouseButton::RIGHT) || w.isKeyDownNow(MouseButton::MIDDLE);
                if (panDown && inView(cur)) {
                    panning = true;
                    panLast = cur;
                    if (w.isKeyDownNow(MouseButton::RIGHT)) {
                        const TimePoint now = TimePoint::now();
                        if (rightPressedBefore && now - lastRightPress < Duration::ms(350)) { fitMode = true; }
                        rightPressedBefore = true;
                        lastRightPress = now;
                    }
                }
                if (panning && (w.isKeyDown(MouseButton::RIGHT) || w.isKeyDown(MouseButton::MIDDLE))) {
                    if (cur.x != panLast.x || cur.y != panLast.y) {
                        offset = vec2(offset.x + cur.x - panLast.x, offset.y + cur.y - panLast.y);
                        fitMode = false;
                    }
                    panLast = cur;
                }
                if (!w.isKeyDown(MouseButton::RIGHT) && !w.isKeyDown(MouseButton::MIDDLE)) { panning = false; }
                const vec2 wheel = w.scroll();
                if (wheel.y != 0 && inView(cur)) { zoomAt(cur, std::pow(1.15f, wheel.y)); }
            }

            void updateStatus() {
                char line[256];
                const size_t pixels = size_t(boxWidth) * boxHeight;
                if (foldsKnown && pixels > 0) {
                    std::snprintf(line, sizeof(line), "A 획 %u · B 획 %u · 짝 %u · 꼭짓점 %u\n상자 %ux%u · 사이클 %u\n접힘 A %u (%.2f%%) · B %u (%.2f%%)",
                                  unsigned(strokes[0].size()), unsigned(strokes[1].size()), pairCount, unsigned(vertices.size()), boxWidth, boxHeight,
                                  unsigned(std::lround(cyclesSlider->value())), foldsA, 100.0 * double(foldsA) / double(pixels), foldsB, 100.0 * double(foldsB) / double(pixels));
                }
                else {
                    std::snprintf(line, sizeof(line), "A 획 %u · B 획 %u · 짝 %u · 꼭짓점 %u\n상자 %ux%u · 사이클 %u\n접힘 세는 중",
                                  unsigned(strokes[0].size()), unsigned(strokes[1].size()), pairCount, unsigned(vertices.size()), boxWidth, boxHeight,
                                  unsigned(std::lround(cyclesSlider->value())));
                }
                String s = line;
                {
                    char perf[96];
                    std::snprintf(perf, sizeof(perf), "\n프레임 %.1f ms · update %.1f ms", intervalEma, updateEma);
                    s += perf;
                }
                if (!note.empty()) {
                    s += "\n";
                    s += note.view();
                }
                statusText->setText(s.view());
            }

            static bool readFile(const char* path, Array<uint8_t>* bytes) {
                FILE* f = std::fopen(path, "rb");
                if (!f) { return false; }
                for (;;) {
                    const size_t at = bytes->size();
                    bytes->resize(at + 65536);
                    const size_t got = std::fread(bytes->data() + at, 1, 65536, f);
                    bytes->resize(at + got);
                    if (got == 0) { break; }
                }
                std::fclose(f);
                return !bytes->empty();
            }

            static const char* baseName(const char* path) {
                const char* name = path;
                for (const char* c = path; *c; ++c) {
                    if (*c == '/' || *c == '\\') { name = c + 1; }
                }
                return name;
            }

            // ---------------------------------------------------------------- 매 프레임

            void update(Duration) override {
                if (failed) { return; }
                const TimePoint updateStart = TimePoint::now();
                if (hadUpdate && ready && frame > 2) {
                    const double iv = double((updateStart - lastUpdate).nanoseconds()) / 1e6;
                    addStat(S_INTERVAL, iv);
                    intervalEma = intervalEma == 0.0 ? iv : intervalEma * 0.9 + iv * 0.1;
                }
                lastUpdate = updateStart;
                hadUpdate = true;
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[linewarp]", gArgs.error);
                        gExit = 1;
                        failed = true;
                        w.close();
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }
                    if (!setup()) { return; }
                    ready = true;
                    const String* paths[2] = { &gArgs.a, &gArgs.b };
                    bool anyFile = false;
                    for (int s = 0; s < 2; ++s) {
                        if (paths[s]->empty()) { makeDefault(s); continue; }
                        anyFile = true;
                        Array<uint8_t> bytes;
                        if (!readFile(paths[s]->cStr(), &bytes)) {
                            LOGERROR("[linewarp] cannot read", paths[s]->cStr());
                            gExit = 1;
                            makeDefault(s);
                            continue;
                        }
                        loadImage(s, bytes.data(), bytes.size(), baseName(paths[s]->cStr()));
                        if (!image[s].texture) { makeDefault(s); }
                    }
                    if (!anyFile) { addDemoStrokes(); }
                }
                uint32_t pw = recordWidth, ph = recordHeight;
                int ww = 0, wh = 0;
                w.getSize(&ww, &wh);
                if (pw == 0 || ph == 0) {
                    pw = uint32_t(ww > 0 ? ww : 0);
                    ph = uint32_t(wh > 0 ? wh : 0);
                }
                if (pw == 0 || ph == 0 || ww <= 0 || wh <= 0) { return; }
                const float k = float(pw) / float(ww);
                // PC: 끌어다 놓은 파일은 놓은 자리(B 칸 위면 B, 아니면 A)에.
                {
                    Array<String> dropped;
                    w.takeDroppedFiles(&dropped);
                    if (!dropped.empty()) {
                        const String& path = dropped[dropped.size() - 1];
                        vec2 local;
                        const vec2 cur(w.cursorPos().x * k, w.cursorPos().y * k);
                        const int s = paneAt(toWorld(cur), &local) == 1 ? 1 : 0;
                        Array<uint8_t> bytes;
                        if (readFile(path.cStr(), &bytes)) { loadImage(s, bytes.data(), bytes.size(), baseName(path.cStr())); }
                        else { LOGERROR("[linewarp] cannot read dropped", path); }
                    }
                }
                // 배치: 세로가 길면 조절 판을 위로(벡터 트레이스 앱과 같은 꼴). UI 배율은 짧은 변 UI_SHORT_SIDE 픽셀마다 1(1 ~ 4, 0.25 단위로 내림) —
                // android 는 손가락·눈 거리라 400(벡터 트레이스 앱과 같은 값), PC·웹은 600.
                {
                    const bool tall = ph > pw;
                    if (!portraitKnown || tall != portrait) {
                        portrait = tall;
                        portraitKnown = true;
                        mainPanel->setProperty("layout", tall ? "column" : "row");
                        side->setProperty("width", tall ? "fill" : "300");
                        side->setProperty("height", tall ? "fit" : "fill");
                    }
                    const float shortSide = float(pw < ph ? pw : ph);
#if defined(YR_PLATFORM_ANDROID)
                    constexpr float UI_SHORT_SIDE = 400.0f;
#else
                    constexpr float UI_SHORT_SIDE = 600.0f;
#endif
                    float scale = std::floor(shortSide / UI_SHORT_SIDE * 4.0f) / 4.0f;
                    scale = scale < 1.0f ? 1.0f : (scale > 4.0f ? 4.0f : scale);
                    if (scale != root.scale()) { root.setScale(scale); }
                    int sx = 0, sy = 0, sw = 0, sh = 0;
                    w.getSafeArea(&sx, &sy, &sw, &sh);
                    if (sw > 0 && sh > 0) {
                        const float ky = float(ph) / float(wh);
                        root.setTarget(ui::Rect{ float(sx) * k, float(sy) * ky, float(sw) * k, float(sh) * ky });
                    }
                    else { root.setTarget(ui::Rect{ 0, 0, float(pw), float(ph) }); }
                }
                root.update();
                input.feed(w);
                root.update();
                viewInput(w, k);
                if (gArgs.sweep && ready) {
                    const uint32_t i = frame % 200;
                    tSlider->setValue(0.01f * float(i < 100 ? i : 200 - i));
                    fillDirty = true;
                }
                if (fillDirty) {
                    const TimePoint tf = TimePoint::now();
                    buildFill();
                    addStat(S_FILL, msSince(tf));
                }
                if (overlayDirty) {
                    const TimePoint to = TimePoint::now();
                    buildOverlay();
                    addStat(S_OVERLAY, msSince(to));
                }
                // 입력이 바뀐 프레임에만 채우기·섞기를 돌림(가만히 있으면 GPU 를 쓰지 않음 — 결과 버퍼·텍스처는 남음). 화면이 아직 준비되지
                // 않아 기록하지 못한 프레임은 세지 않음(recordCount 가 늘 때까지 걸어 둠).
                if (runFrames > 0 && recordCount > recordAtBuild) { runFrames = 0; }
                present->setPredecessor(PRE_KEY, runFrames > 0 ? static_cast<ExecGraph*>(&warp) : nullptr);
                // 바꾼 입력으로 그래프가 한 번 돈 뒤에 장을 읽음(처음 몇 프레임은 화면이 준비되지 않아 그래프가 돌지 않음).
                if (foldDue && !readPending && recordCount > recordAtBuild) {
                    foldDue = false;
                    requestFolds();
                }
                updateStatus();
                placeCamera();
                root.buildDrawList(&list);
                ++frame;
                {
                    const double u = msSince(updateStart);
                    addStat(S_UPDATE, u);
                    updateEma = updateEma == 0.0 ? u : updateEma * 0.9 + u * 0.1;
                }
                if (gArgs.frames > 0 && frame >= gArgs.frames) {
                    const char* const names[S_COUNT] = { "interval", "update", "buildFill", "buildOverlay", "folds" };
                    for (uint32_t k = 0; k < S_COUNT; ++k) {
                        LOGWITH("[linewarp] stat", names[k], "n", statCount[k], "avg ms", statCount[k] ? statSum[k] / double(statCount[k]) : 0.0, "max ms", statMax[k]);
                    }
                    LOGWITH("[linewarp] frames", frame, "backend", backendName(), "box", boxWidth, boxHeight, "pairs", pairCount,
                            "vertices", uint32_t(vertices.size()), "folds known", foldsKnown, "A", foldsA, "B", foldsB, "alerts", debugAlertCount());
                    w.close();
                }
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                ++recordCount;
                view.record(pass);
                renderer.record(pass, list);
            }
        };

        LwApp* LwApp::gApp = nullptr;
    }

    WindowCreationOptions LineWarpApp::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; }
            else if (s == "--size" && i + 1 < argc) {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(argv[++i], "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + argv[i]; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--frames" && i + 1 < argc) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(argv[++i], &end, 10);
                if (end == argv[i] || *end || n == 0 || n > 1000000) { a.error = String("bad --frames ") + argv[i]; }
                else { a.frames = uint32_t(n); }
            }
            else if (s == "--a" && i + 1 < argc) { a.a = argv[++i]; }
            else if (s == "--b" && i + 1 < argc) { a.b = argv[++i]; }
            else if (s == "--sweep") { a.sweep = true; }
            else if (s == "--t" && i + 1 < argc) {
                char* end = nullptr;
                const double v = std::strtod(argv[++i], &end);
                if (end == argv[i] || *end || !(v >= 0.0 && v <= 1.0)) { a.error = String("bad --t ") + argv[i]; }
                else { a.t = float(v); }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "linewarp (%s)", backendName());
        return o;
    }

    void LineWarpApp::start(int, char**) {
        new LwApp();   // 끝낼 때 스스로 지움
    }

    int LineWarpApp::exitCode() {
        LOGWITH("[linewarp] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
