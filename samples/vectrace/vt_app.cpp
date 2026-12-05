#include "vt_app.h"
#include "vectrace_yrpack.h"
#include "yr_vectrace.h"

#include "../../src/core/yr_algorithm.h"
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
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

// 벡터 트레이스 앱(spec-43 VT2). 한 Updatee(렌더 트리거 앞)가 입력·UI·다시 따기·미리보기를 맞추고, 화면 노드의 기록(2D 장면 → UI)을 맡습니다.
//
// 미리보기: 따 낸 윤곽을 flatten(원본 픽셀 0.1 안)으로 펴서 PolygonBatch 하나에 넣습니다 — 맨 앞에 그림 크기의 흰 바탕, 그다음 윤곽을
//   넓이 큰 차례로(바깥은 검정, 구멍은 흰색 — 안에 든 것이 늘 뒤에 와서 덮음). 묶음은 다각형 하나라도 삼각화에 실패하면 통째로 실패하므로
//   윤곽마다 먼저 삼각화해 보고, 실패한 윤곽은 같은 문턱의 계단 다각형(curve = LINE 으로 다시 딴 같은 번호 윤곽)을 붉은 색으로 대신 넣습니다
//   (그것도 실패하면 뺌). 둘 다 상태 줄에 셉니다.
// 좌표: 장면의 월드 = 원본 픽셀, 카메라가 확대·옮김(화면 = 월드 × zoom + offset, 패스 픽셀). UI 루트는 안전 영역(패스 픽셀로 비율 맞춤).
// 원본 보기: 원본 RGBA 텍스처를 스프라이트로 미리보기 위에 덮음(끄면 스프라이트 0 개).

namespace yr::vt {

    namespace {
        struct Args {
            int width = 1280, height = 800;
            bool hidden = false;
            uint32_t frames = 0;   // 0 = 손으로 닫을 때까지
            String input;          // --input
            float smooth = -1.0f;  // --smooth(음수면 UI 처음 값)
            String error;
        };
        Args gArgs;
        int gExit = 0;

        constexpr float FLATTEN_TOLERANCE = 0.1f;            // 원본 픽셀
        constexpr uint32_t COLOR_INK = 0xFF000000u;           // 0xAABBGGRR
        constexpr uint32_t COLOR_PAPER = 0xFFFFFFFFu;
        constexpr uint32_t COLOR_STAIRS = 0xFF2020C0u;        // 계단으로 대신한 윤곽(붉은 색)
        constexpr uint32_t COLOR_STAIRS_HOLE = 0xFFD0D0F0u;   // 그 구멍(옅은 붉은 색)
        constexpr float CLEAR_GRAY = 0.30f;

        class VtApp final : public Updatee, public PassRecorder {
        public:
            VtApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                Context::callOnTerminate([this] {
                    release();
                    delete this;
                });
            }

        private:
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
            ui::Element* details = nullptr;
            ui::Text* nameText = nullptr;
            ui::Text* statusText = nullptr;
            ui::Slider* smoothSlider = nullptr;
            ui::Check* originalCheck = nullptr;
            ui::Check* invertCheck = nullptr;
            ui::Dropdown* curveDrop = nullptr;
            /// 세부 값 줄: 「직접」 체크와 슬라이더(체크를 끄면 그 값은 자동, 슬라이더는 꺼짐).
            enum Detail : uint32_t { D_THRESHOLD, D_MIN_AREA, D_FIT, D_CORNER, D_PASSES, D_COUNT };
            ui::Check* detailOn[D_COUNT] = {};
            ui::Slider* detailSlider[D_COUNT] = {};
            bool portrait = false;
            bool portraitKnown = false;
            // ---- 장면 ----
            UniquePtr<PresentGraph> present;
            SpritePipeline pipe;
            PolygonMaterial polyMat;
            SpriteMaterial spriteMat;
            PolygonBatch shapes;
            SpriteBatch originalBatch;
            RenderItem2D<> shapeItem, originalItem;
            Scene2D<> scene;
            View2D view;
            Transform2D<> cameraT;
            bool viewAdded = false;
            /// 항목은 경계가 생긴 뒤에야 장면에 넣을 수 있어(빈 AABB 는 거절) 처음 기하를 줄 때 넣습니다.
            bool shapeAdded = false, originalAdded = false;
            Texture sourceTexture;
            Sampler nearest;
            // ---- 그림·따기 ----
            Array<uint8_t> rgba;
            uint32_t imageWidth = 0, imageHeight = 0;
            String imageName;   // 표시 이름(확장자 뺀 것은 저장 이름에)
            VectorTracer tracer;
            TraceResult result;
            TraceResult stairs;
            bool stairsValid = false;
            bool traced = false;
            bool dirty = false;
            TraceParams lastParams;
            double traceMs = 0;
            Array<TracePoint> flat, stairFlat;
            Array<uint32_t> ends, stairEnds;
            Array<vec2> points;                 // 다각형 꼭짓점(모든 윤곽을 이어 둠 — 다각형은 그 안을 가리킴)
            Array<Polygon> polygons;
            Array<uint32_t> order;              // 윤곽 번호(넓이 큰 차례)
            Array<uint32_t> triWork, triOut;    // 삼각화 시험
            uint32_t fallbackCount = 0, skippedCount = 0;
            String saveNote;                    // 마지막 저장 결과(상태 줄)
            // ---- 보기·입력 ----
            float zoom = 1.0f;
            vec2 offset{ 0, 0 };
            bool fitMode = true;
            ui::Rect lastViewRect{};
            bool dragging = false;
            vec2 dragLast{ 0, 0 };
            TimePoint lastPress{};
            bool pressedBefore = false;
            int64_t touchA = -1, touchB = -1;
            vec2 touchLastA{ 0, 0 }, touchLastB{ 0, 0 };
            // ---- 진행 ----
            bool ready = false;
            bool failed = false;
            bool originalShown = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;

            void fail(const char* what) {
                LOGERROR("[vectrace] setup failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                if (present) { present->setRecorder(nullptr); }
                if (viewAdded && present) { view.removeTarget(present.get()); }
                viewAdded = false;
                present.reset();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(vectrace_yrpack, vectrace_yrpack_size)) {
                    LOGERROR("[vectrace] attachAssetPack reason", unsigned(lastAssetReason()));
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
                    assets->order<ui::Document>("vt/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                        LOGERROR("[vectrace] ui document result", unsigned(slot.result()), "detail", slot.detail());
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
                details = root.find("details");
                nameText = dynamic_cast<ui::Text*>(root.find("name"));
                statusText = dynamic_cast<ui::Text*>(root.find("status"));
                smoothSlider = dynamic_cast<ui::Slider*>(root.find("smooth"));
                originalCheck = dynamic_cast<ui::Check*>(root.find("original"));
                invertCheck = dynamic_cast<ui::Check*>(root.find("invert"));
                curveDrop = dynamic_cast<ui::Dropdown*>(root.find("curve"));
                ui::Check* detailCheck = dynamic_cast<ui::Check*>(root.find("detail"));
                const char* const onIds[D_COUNT] = { "threshold-on", "min-area-on", "fit-on", "corner-on", "passes-on" };
                const char* const sliderIds[D_COUNT] = { "threshold", "min-area", "fit", "corner", "passes" };
                bool found = mainPanel && side && viewBox && details && nameText && statusText && smoothSlider && originalCheck && invertCheck && curveDrop && detailCheck;
                for (uint32_t d = 0; d < D_COUNT; ++d) {
                    detailOn[d] = dynamic_cast<ui::Check*>(root.find(onIds[d]));
                    detailSlider[d] = dynamic_cast<ui::Slider*>(root.find(sliderIds[d]));
                    found = found && detailOn[d] && detailSlider[d];
                }
                if (!found) { fail("ui elements"); return false; }
                if (gArgs.smooth >= 0.0f) { smoothSlider->setValue(gArgs.smooth); }

                // 이벤트: 값이 바뀌면 다음 update 에서 다시 땀(드래그 중 여러 번 와도 프레임에 한 번).
                ui::Element::EventHandler retrace = [this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { dirty = true; }
                    return false;
                };
                smoothSlider->setEventHandler(retrace);
                invertCheck->setEventHandler(retrace);
                curveDrop->setEventHandler(retrace);
                for (uint32_t d = 0; d < D_COUNT; ++d) {
                    detailSlider[d]->setEventHandler(retrace);
                    ui::Slider* slider = detailSlider[d];
                    detailOn[d]->setEventHandler([this, slider](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        slider->setProperty("enabled", ev.value != 0 ? "true" : "false");
                        dirty = true;
                        return false;
                    });
                }
                detailCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { details->setProperty("visible", ev.value != 0 ? "true" : "false"); }
                    return false;
                });
                originalCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { showOriginal(ev.value != 0); }
                    return false;
                });
                root.find("open")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    Window::getMainWindow().requestOpenFile("png;jpg;jpeg;bmp;gif;tga;psd", [this](const uint8_t* data, size_t size, const char* name) {
                        if (!data) {
                            LOGWITH("[vectrace] open cancelled");
                            return;
                        }
                        loadImage(data, size, name);
                    });
                    return true;
                });
                root.find("save-svg")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    saveSvg();
                    return true;
                });
                root.find("save-png")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    savePng();
                    return true;
                });

                // 2D 장면: 다각형(바탕·윤곽) 위에 원본 스프라이트.
                if (!pipe.create()) { fail("sprite pipeline"); return false; }
                if (!polyMat.create(pipe) || !spriteMat.create(pipe, SpriteMode::BLENDED)) { fail("materials"); return false; }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!nearest) { fail("sampler"); return false; }
                shapeItem.setMaterial(&polyMat);
                shapeItem.setSortPriority(0);
                originalItem.setMaterial(&spriteMat);
                originalItem.setSortPriority(1);
                view.camera.attachTo(&cameraT);
                if (!view.addScene(&scene)) { fail("view scene"); return false; }

                // 화면: 보기가 화면 노드에 그리고(addTarget 이 기록 콜백을 보기로 둠) 기록은 이것이 맡아 장면 뒤 UI 를 그립니다.
                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");
                RenderPassCreationOptions po;
                po.color[0].clear[0] = po.color[0].clear[1] = po.color[0].clear[2] = CLEAR_GRAY;
                po.color[0].clear[3] = 1.0f;
                present->setPassOptions(po);
                if (!view.addTarget(present.get(), 0, &pipe.pass(), 1)) { fail("view target"); return false; }
                viewAdded = true;
                present->setRecorder(this);
                LOGWITH("[vectrace] ready backend", backendName());
                return true;
            }

            // ---------------------------------------------------------------- 그림·따기

            void loadImage(const uint8_t* data, size_t size, const char* name) {
                int w = 0, h = 0, comp = 0;
                stbi_uc* px = size <= size_t(0x7FFFFFFF) ? stbi_load_from_memory(data, int(size), &w, &h, &comp, 4) : nullptr;
                if (!px) {
                    LOGERROR("[vectrace] cannot decode", name, "bytes", uint64_t(size));
                    saveNote = String("그림을 읽지 못함: ") + name;
                    updateStatus();
                    return;
                }
                imageWidth = uint32_t(w);
                imageHeight = uint32_t(h);
                rgba.resize(size_t(w) * size_t(h) * 4);
                std::memcpy(rgba.data(), px, rgba.size());
                stbi_image_free(px);
                imageName = name && *name ? name : "trace";
                saveNote = String();
                {
                    TextureCreationOptions to;
                    to.width = imageWidth;
                    to.height = imageHeight;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.data = rgba.data();
                    to.defaultSampler = nearest;
                    sourceTexture = Graphics::createTexture(to);
                    if (!sourceTexture || !spriteMat.setTexture(&sourceTexture, &nearest)) {
                        LOGERROR("[vectrace] source texture", imageWidth, imageHeight, "reason", unsigned(Graphics::lastReason()));
                    }
                }
                nameText->setText(String(imageName.view()) + "  " + String::number(imageWidth) + "x" + String::number(imageHeight));
                traced = false;
                dirty = true;
                fitMode = true;
                showOriginal(originalShown);
                LOGWITH("[vectrace] opened", imageName, imageWidth, imageHeight);
            }

            TraceParams readParams() const {
                TraceParams p;
                p.smooth = smoothSlider->value();
                p.invert = invertCheck->checked();
                const uint32_t c = curveDrop->selected();
                p.curve = c == 1 ? SegmentKind::QUAD : (c == 2 ? SegmentKind::LINE : SegmentKind::CUBIC);
                if (detailOn[D_THRESHOLD]->checked()) { p.threshold = int32_t(std::lround(detailSlider[D_THRESHOLD]->value())); }
                if (detailOn[D_MIN_AREA]->checked()) { p.minArea = int32_t(std::lround(detailSlider[D_MIN_AREA]->value())); }
                if (detailOn[D_FIT]->checked()) { p.fitTolerance = detailSlider[D_FIT]->value(); }
                if (detailOn[D_CORNER]->checked()) { p.cornerAngle = detailSlider[D_CORNER]->value(); }
                if (detailOn[D_PASSES]->checked()) { p.smoothPasses = int32_t(std::lround(detailSlider[D_PASSES]->value())); }
                return p;
            }

            void retrace() {
                dirty = false;
                if (rgba.empty()) { return; }
                const TraceParams p = readParams();
                if (traced && std::memcmp(&p, &lastParams, sizeof(p)) == 0) { return; }
                const TimePoint t0 = TimePoint::now();
                if (!tracer.trace(rgba.data(), imageWidth, imageHeight, p, &result)) {
                    LOGERROR("[vectrace] trace failed", imageWidth, imageHeight);
                    traced = false;
                    saveNote = "따기 실패";
                    updateStatus();
                    return;
                }
                traceMs = double((TimePoint::now() - t0).nanoseconds()) / 1e6;
                lastParams = p;
                traced = true;
                stairsValid = false;
                buildPreview();
                updateStatus();
            }

            void buildPreview() {
                result.flatten(FLATTEN_TOLERANCE, &flat, &ends);
                const uint32_t n = uint32_t(result.contours.size());
                order.clear();
                for (uint32_t i = 0; i < n; ++i) { order.pushBack(i); }
                const TraceResult* res = &result;
                yr::sort(order.begin(), order.end(), [res](uint32_t a, uint32_t b) {
                    const double x = std::fabs(res->contours[a].area), y = std::fabs(res->contours[b].area);
                    return x > y || (x == y && a < b);
                });
                // 꼭짓점을 먼저 다 모은 뒤(points 가 자라며 옮겨질 수 있음) 다각형이 가리키게 합니다. 자리: [첫 꼭짓점, 수, 색].
                points.clear();
                struct Pending { uint32_t first, count, color; };
                Array<Pending> pending;
                points.pushBack(vec2(0, 0));
                points.pushBack(vec2(float(imageWidth), 0));
                points.pushBack(vec2(float(imageWidth), float(imageHeight)));
                points.pushBack(vec2(0, float(imageHeight)));
                pending.pushBack({ 0u, 4u, COLOR_PAPER });
                fallbackCount = 0;
                skippedCount = 0;
                for (uint32_t k = 0; k < n; ++k) {
                    const uint32_t ci = order[k];
                    const bool hole = result.contours[ci].hole;
                    const uint32_t b0 = ci == 0 ? 0 : ends[ci - 1];
                    const uint32_t b1 = ends[ci];
                    const uint32_t first = uint32_t(points.size());
                    for (uint32_t i = b0; i < b1; ++i) { points.pushBack(vec2(flat[i].x, flat[i].y)); }
                    triOut.clear();
                    if (detail::triangulatePolygon(points.data() + first, b1 - b0, 0, triOut, triWork)) {
                        pending.pushBack({ first, b1 - b0, hole ? COLOR_PAPER : COLOR_INK });
                        continue;
                    }
                    // 삼각화 실패(펴서 생긴 자기 교차 등): 같은 문턱의 계단 다각형으로.
                    points.resize(first);
                    if (!stairsValid) {
                        TraceParams sp = lastParams;
                        sp.curve = SegmentKind::LINE;
                        stairsValid = tracer.trace(rgba.data(), imageWidth, imageHeight, sp, &stairs) && stairs.contours.size() == result.contours.size();
                        if (stairsValid) { stairs.flatten(FLATTEN_TOLERANCE, &stairFlat, &stairEnds); }
                        // 다음 윤곽들도 같은 결과를 씀(lastParams 가 바뀌면 retrace 가 지움).
                    }
                    if (stairsValid) {
                        const uint32_t s0 = ci == 0 ? 0 : stairEnds[ci - 1];
                        const uint32_t s1 = stairEnds[ci];
                        for (uint32_t i = s0; i < s1; ++i) { points.pushBack(vec2(stairFlat[i].x, stairFlat[i].y)); }
                        triOut.clear();
                        if (detail::triangulatePolygon(points.data() + first, s1 - s0, 0, triOut, triWork)) {
                            pending.pushBack({ first, s1 - s0, hole ? COLOR_STAIRS_HOLE : COLOR_STAIRS });
                            ++fallbackCount;
                            continue;
                        }
                        points.resize(first);
                    }
                    ++skippedCount;
                }
                polygons.clear();
                for (const Pending& q : pending) {
                    Polygon pg;
                    pg.points = points.data() + q.first;
                    pg.count = q.count;
                    pg.color = q.color;
                    polygons.pushBack(pg);
                }
                if (!shapes.update(polygons.data(), uint32_t(polygons.size()))) {
                    LOGERROR("[vectrace] polygon batch update failed", uint32_t(polygons.size()));
                    return;
                }
                shapes.apply(&shapeItem);
                if (!shapeAdded) {
                    shapeAdded = scene.add(&shapeItem);
                    if (!shapeAdded) { LOGERROR("[vectrace] scene add (shapes)"); }
                }
                if (fallbackCount || skippedCount) { LOGWITH("[vectrace] preview: stairs", fallbackCount, "skipped", skippedCount); }
            }

            void showOriginal(bool on) {
                originalShown = on;
                Sprite s;
                s.position = vec2(0, 0);
                s.size = vec2(float(imageWidth), float(imageHeight));
                const bool draw = on && sourceTexture && imageWidth && imageHeight;
                if (!originalBatch.update(&s, draw ? 1u : 0u)) { LOGERROR("[vectrace] original sprite"); return; }
                originalBatch.apply(&originalItem);
                if (draw && !originalAdded) {
                    originalAdded = scene.add(&originalItem);
                    if (!originalAdded) { LOGERROR("[vectrace] scene add (original)"); }
                }
            }

            void updateStatus() {
                char line[256];
                if (!traced) {
                    std::snprintf(line, sizeof(line), "%s", rgba.empty() ? "" : "따는 중");
                }
                else {
                    uint32_t holes = 0;
                    size_t segs = 0;
                    for (const TraceContour& c : result.contours) {
                        holes += c.hole ? 1u : 0u;
                        segs += c.segments.size();
                    }
                    std::snprintf(line, sizeof(line), "문턱 %d · 윤곽 %u(구멍 %u) · 구간 %u · %.0f ms", int(result.threshold), unsigned(result.contours.size()), holes,
                                  unsigned(segs), traceMs);
                }
                String s = line;
                if (traced && (fallbackCount || skippedCount)) {
                    char extra[96];
                    std::snprintf(extra, sizeof(extra), "\n미리보기: 계단으로 대신 %u · 뺌 %u", fallbackCount, skippedCount);
                    s += extra;
                }
                if (!saveNote.empty()) {
                    s += "\n";
                    s += saveNote.view();
                }
                statusText->setText(s.view());
            }

            String baseName() const {
                size_t dot = imageName.size();
                for (size_t i = 0; i < imageName.size(); ++i) {
                    if (imageName[i] == '.') { dot = i; }
                }
                return dot > 0 ? imageName.substr(0, dot) : String("trace");
            }

            void saveSvg() {
                if (!traced) { saveNote = "저장할 결과가 없음"; updateStatus(); return; }
                String svg;
                result.writeSvg(&svg);
                const String name = baseName() + ".svg";
                Window::getMainWindow().requestSaveFile(name.cStr(), "image/svg+xml", reinterpret_cast<const uint8_t*>(svg.data()), svg.size(), [this](bool saved) {
                    saveNote = saved ? "SVG 저장함" : "SVG 저장 안 함";
                    LOGWITH("[vectrace] save svg", saved);
                    updateStatus();
                });
            }

            void savePng() {
                if (!traced) { saveNote = "저장할 결과가 없음"; updateStatus(); return; }
                Array<uint8_t> cov;
                if (!result.rasterize(imageWidth, imageHeight, &cov)) { saveNote = "PNG 래스터 실패"; updateStatus(); return; }
                // 검정 + 알파(덮인 면적) — CLI 의 --png 와 같은 꼴.
                Array<uint8_t> px;
                px.resize(cov.size() * 4, uint8_t(0));
                for (size_t i = 0; i < cov.size(); ++i) { px[i * 4 + 3] = cov[i]; }
                Array<uint8_t> png;
                const int ok = stbi_write_png_to_func([](void* ctx, void* data, int size) {
                    Array<uint8_t>* out = static_cast<Array<uint8_t>*>(ctx);
                    const uint8_t* b = static_cast<const uint8_t*>(data);
                    for (int i = 0; i < size; ++i) { out->pushBack(b[i]); }
                }, &png, int(imageWidth), int(imageHeight), 4, px.data(), int(imageWidth) * 4);
                if (!ok) { saveNote = "PNG 만들기 실패"; updateStatus(); return; }
                const String name = baseName() + ".png";
                Window::getMainWindow().requestSaveFile(name.cStr(), "image/png", png.data(), png.size(), [this](bool saved) {
                    saveNote = saved ? "PNG 저장함" : "PNG 저장 안 함";
                    LOGWITH("[vectrace] save png", saved);
                    updateStatus();
                });
            }

            // ---------------------------------------------------------------- 보기·입력

            /// 미리보기 자리(패스 픽셀)와 확대·옮김을 카메라에 둡니다. 맞춤 모드면 자리에 맞게 다시 맞춤.
            void placeCamera() {
                const ui::Rect r = viewBox->rect();
                if (r.width <= 1 || r.height <= 1 || imageWidth == 0 || imageHeight == 0) { return; }
                lastViewRect = r;
                if (fitMode) {
                    const float zx = r.width / float(imageWidth), zy = r.height / float(imageHeight);
                    zoom = 0.95f * (zx < zy ? zx : zy);
                    offset = vec2(r.x + 0.5f * (r.width - zoom * float(imageWidth)), r.y + 0.5f * (r.height - zoom * float(imageHeight)));
                }
                // 화면 = (월드 − p) / s 이므로 s = 1 / zoom, p = −offset / zoom.
                cameraT.setLocalScale(vec2(1.0f / zoom, 1.0f / zoom));
                cameraT.setLocalPosition(vec2(-offset.x / zoom, -offset.y / zoom));
            }

            bool inView(const vec2& p) const {
                const ui::Rect& r = lastViewRect;
                return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
            }

            void zoomAt(const vec2& at, float factor) {
                float z = zoom * factor;
                z = z < 0.02f ? 0.02f : (z > 64.0f ? 64.0f : z);
                const float k = z / zoom;
                offset = vec2(at.x - (at.x - offset.x) * k, at.y - (at.y - offset.y) * k);
                zoom = z;
                fitMode = false;
            }

            /// 창 입력(창 픽셀 × k = 패스 픽셀)으로 옮기기·확대. 누름이 미리보기 자리에서 시작했을 때만.
            void viewInput(Window& w, float k) {
                // 터치: 한 손가락 = 옮기기, 두 손가락 = 벌리기 확대(가운데 따라 옮김), 두 번 두드림 = 맞춤.
                const Touch* ta = nullptr;
                const Touch* tb = nullptr;
                int pressed = 0;
                for (const Touch& t : w.touches()) {
                    if (!t.isPressed()) { continue; }
                    ++pressed;
                    if (t.id == touchA) { ta = &t; }
                    else if (t.id == touchB) { tb = &t; }
                }
                if (pressed > 0) {
                    for (const Touch& t : w.touches()) {
                        if (!t.isPressedNow()) { continue; }
                        const vec2 p(t.pos.x * k, t.pos.y * k);
                        if (!inView(p)) { continue; }
                        if (!ta) {
                            ta = &t;
                            touchA = t.id;
                            touchLastA = p;
                            const TimePoint now = TimePoint::now();
                            if (pressedBefore && now - lastPress < Duration::ms(350)) { fitMode = true; }
                            pressedBefore = true;
                            lastPress = now;
                        }
                        else if (!tb && t.id != touchA) {
                            tb = &t;
                            touchB = t.id;
                            touchLastB = p;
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
                        if (a.x != touchLastA.x || a.y != touchLastA.y) {
                            offset = vec2(offset.x + a.x - touchLastA.x, offset.y + a.y - touchLastA.y);
                            fitMode = false;
                        }
                        touchLastA = a;
                    }
                    if (!ta) { touchA = -1; }
                    if (!tb) { touchB = -1; }
                    return;
                }
                touchA = touchB = -1;
                // 마우스: 왼쪽 끌기 = 옮기기, 휠 = 확대(커서 자리 고정), 두 번 누름 = 맞춤.
                const vec2 cur(w.cursorPos().x * k, w.cursorPos().y * k);
                if (w.isKeyDownNow(MouseButton::LEFT) && inView(cur)) {
                    dragging = true;
                    dragLast = cur;
                    const TimePoint now = TimePoint::now();
                    if (pressedBefore && now - lastPress < Duration::ms(350)) { fitMode = true; }
                    pressedBefore = true;
                    lastPress = now;
                }
                if (dragging && w.isKeyDown(MouseButton::LEFT)) {
                    if (cur.x != dragLast.x || cur.y != dragLast.y) {
                        offset = vec2(offset.x + cur.x - dragLast.x, offset.y + cur.y - dragLast.y);
                        fitMode = false;
                    }
                    dragLast = cur;
                }
                if (!w.isKeyDown(MouseButton::LEFT)) { dragging = false; }
                const vec2 wheel = w.scroll();
                if (wheel.y != 0 && inView(cur)) { zoomAt(cur, std::pow(1.15f, wheel.y)); }
            }

            // ---------------------------------------------------------------- 매 프레임

            void update(Duration) override {
                if (failed) { return; }
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[vectrace]", gArgs.error);
                        gExit = 1;
                        failed = true;
                        w.close();
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }
                    if (!setup()) { return; }
                    ready = true;
                    if (!gArgs.input.empty()) {
                        FILE* f = std::fopen(gArgs.input.cStr(), "rb");
                        Array<uint8_t> bytes;
                        if (f) {
                            uint8_t buf[65536];
                            size_t got = 0;
                            while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                                const size_t at = bytes.size();
                                bytes.resize(at + got);
                                std::memcpy(bytes.data() + at, buf, got);
                            }
                            std::fclose(f);
                        }
                        if (bytes.empty()) {
                            LOGERROR("[vectrace] cannot read --input", gArgs.input);
                            gExit = 1;
                        }
                        else {
                            const char* name = gArgs.input.cStr();
                            for (const char* c = name; *c; ++c) {
                                if (*c == '/' || *c == '\\') { name = c + 1; }
                            }
                            loadImage(bytes.data(), bytes.size(), name);
                        }
                    }
                }
                // PC: 끌어다 놓은 파일은 마지막 것을 엶.
                {
                    Array<String> dropped;
                    w.takeDroppedFiles(&dropped);
                    if (!dropped.empty()) {
                        const String& path = dropped[dropped.size() - 1];
                        FILE* f = std::fopen(path.cStr(), "rb");
                        Array<uint8_t> bytes;
                        if (f) {
                            uint8_t buf[65536];
                            size_t got = 0;
                            while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                                const size_t at = bytes.size();
                                bytes.resize(at + got);
                                std::memcpy(bytes.data() + at, buf, got);
                            }
                            std::fclose(f);
                        }
                        const char* name = path.cStr();
                        for (const char* c = name; *c; ++c) {
                            if (*c == '/' || *c == '\\') { name = c + 1; }
                        }
                        if (!bytes.empty()) { loadImage(bytes.data(), bytes.size(), name); }
                        else { LOGERROR("[vectrace] cannot read dropped", path); }
                    }
                }
                // 크기: 화면 패스를 한 번 그린 뒤엔 그 크기, 그 전엔 창 크기.
                uint32_t pw = recordWidth, ph = recordHeight;
                int ww = 0, wh = 0;
                w.getSize(&ww, &wh);
                if (pw == 0 || ph == 0) {
                    pw = uint32_t(ww > 0 ? ww : 0);
                    ph = uint32_t(wh > 0 ? wh : 0);
                }
                if (pw == 0 || ph == 0 || ww <= 0 || wh <= 0) { return; }
                const float k = float(pw) / float(ww);
                // 배치: 세로가 길면 판을 위로. UI 배율은 짧은 변 UI_SHORT_SIDE 픽셀마다 1(1 ~ 4, 0.25 단위로 내림) — android 는 손가락·눈 거리라
                // 400(S23 1440 → 3.5, 글자 49 = 구운 비트맵 크기, 사용자 2026-12-05 「UI 가 너무 작음」 → 「조금만 더」), PC 는 600.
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
                if (dirty) { retrace(); }
                viewInput(w, k);
                placeCamera();
                root.buildDrawList(&list);
                ++frame;
                if (gArgs.frames > 0 && frame >= gArgs.frames) {
                    const ui::Rect r = viewBox->rect();
                    LOGWITH("[vectrace] frames", frame, "backend", backendName(), "traced", traced, "contours", uint32_t(result.contours.size()),
                            "polygons", uint32_t(polygons.size()), "stairs", fallbackCount, "skipped", skippedCount,
                            "view", r.x, r.y, r.width, r.height, "zoom", zoom, "alerts", debugAlertCount());
                    if (!gArgs.input.empty() && !traced) { gExit = 1; }
                    w.close();
                }
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                view.record(pass);
                renderer.record(pass, list);
            }
        };
    }

    WindowCreationOptions VectorTraceApp::windowOptions(int argc, char** argv) {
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
            else if (s == "--input" && i + 1 < argc) { a.input = argv[++i]; }
            else if (s == "--smooth" && i + 1 < argc) {
                char* end = nullptr;
                const double v = std::strtod(argv[++i], &end);
                if (end == argv[i] || *end || !(v >= 0.0 && v <= 1.0)) { a.error = String("bad --smooth ") + argv[i]; }
                else { a.smooth = float(v); }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "vectrace (%s)", backendName());
        return o;
    }

    void VectorTraceApp::start(int, char**) {
        new VtApp();   // 끝낼 때 스스로 지움
    }

    int VectorTraceApp::exitCode() {
        LOGWITH("[vectrace] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
