// uiwindow 블록(spec-63 DW): 앱 안의 UI 창. 단계마다 검사를 쌓습니다.
// DW1(스크롤 막대·끌기 포인터): 가짜 포인터로 막대를 끌고 눌러 위치를 셈과 견주고, 마지막 그림에서 손으로 센 픽셀을 봅니다.
//   cover   행이 누름을 먹는 slider 이고 막대가 그 위에 겹침 — 막대 자리는 막대가, 바로 옆은 slider 가 받음
//   padded  막대가 padding 에 듦, 마우스 끌기 스크롤(drag-pointer 기본 all)
//   fits    넘치지 않음(내용 = 보기) — 막대 없음, 그 자리의 누름은 행에게
//   off     scrollbar="false" — 넘쳐도 없음
//   touch   drag-pointer="touch" — 마우스 끌기는 그대로, 터치 끌기와 마우스 막대 끌기는 됨, 막대를 끄는 동안 다른 포인터는 무시, 내용이 줄면 끝으로 맞춤
//   styled  scrollbar-color·scrollbar-width·scroll-y, 오른 단추는 막대를 잡지 않음, 끈 성분은 막대도 안 움직임
//   turned  180° 돌림 — 막대가 왼쪽, 화면에서 위로 끌면 내려감
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const char* const DOC_TEXT =
            "<ui reference=\"640 360\">\n"
            "  <scroll id=\"cover\" width=\"200\" height=\"100\" margin=\"20 0 0 20\">\n"
            "    <slider id=\"knob\" width=\"fill\" height=\"60\" value=\"0.5\" background=\"#204060\"/>\n"
            "    <slider id=\"knob2\" width=\"fill\" height=\"60\" value=\"0.5\" background=\"#204060\"/>\n"
            "    <slider id=\"knob3\" width=\"fill\" height=\"60\" value=\"0.5\" background=\"#204060\"/>\n"
            "    <slider id=\"knob4\" width=\"fill\" height=\"60\" value=\"0.5\" background=\"#204060\"/>\n"
            "    <slider id=\"knob5\" width=\"fill\" height=\"60\" value=\"0.5\" background=\"#204060\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"padded\" width=\"200\" height=\"100\" margin=\"20 0 0 240\" padding=\"10\" background=\"#303030\">\n"
            "    <panel width=\"fill\" height=\"300\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"fits\" width=\"80\" height=\"100\" margin=\"20 0 0 460\">\n"
            "    <panel id=\"fits-row\" width=\"fill\" height=\"100\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"off\" width=\"80\" height=\"100\" margin=\"20 0 0 550\" scrollbar=\"false\">\n"
            "    <panel id=\"off-row\" width=\"fill\" height=\"300\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"touch\" width=\"200\" height=\"100\" margin=\"140 0 0 20\" drag-pointer=\"touch\">\n"
            "    <panel width=\"fill\" height=\"300\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"styled\" width=\"200\" height=\"100\" margin=\"140 0 0 240\" scrollbar-color=\"#ff0000\" scrollbar-width=\"10\" scroll-y=\"50\">\n"
            "    <panel width=\"fill\" height=\"300\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "  <scroll id=\"turned\" width=\"100\" height=\"100\" margin=\"140 0 0 460\" rotation=\"180\">\n"
            "    <panel width=\"fill\" height=\"300\" background=\"#804020\"/>\n"
            "  </scroll>\n"
            "</ui>\n";

        /// 마지막 그림에서 볼 픽셀. 막대 기본색 #FFFFFF60 은 바탕 c 를 c × 159/255 + 96 으로 만듭니다.
        struct Probe {
            const char* what;
            int x, y;
            int r, g, b;
        };
        const Probe PROBES[] = {
            { "cover thumb", 217, 100, 116, 136, 156 },
            { "cover track", 217, 50, 32, 64, 96 },
            { "cover beside", 212, 100, 32, 64, 96 },
            { "padded thumb", 437, 45, 126, 126, 126 },
            { "padded track", 437, 80, 48, 48, 48 },
            { "padded row", 425, 45, 128, 64, 32 },
            { "fits edge", 537, 70, 128, 64, 32 },
            { "off edge", 627, 30, 128, 64, 32 },
            { "touch thumb", 217, 205, 176, 136, 116 },
            { "touch track", 217, 150, 128, 64, 32 },
            { "styled thumb", 435, 170, 255, 0, 0 },
            { "styled track", 435, 210, 128, 64, 32 },
            { "styled beside", 428, 170, 128, 64, 32 },
            { "turned thumb", 463, 190, 176, 136, 116 },
            { "turned track", 463, 150, 128, 64, 32 },
            { "turned right", 557, 190, 128, 64, 32 },
        };

        class UiWindowBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 1;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 16.0f / 255.0f;
                po.color[0].clear[1] = 24.0f / 255.0f;
                po.color[0].clear[2] = 40.0f / 255.0f;
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~UiWindowBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[uiwindow] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[uiwindow] renderer\n"); return false; }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[uiwindow] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                root.update();
                if (!scrollChecks()) { return false; }
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t) override {
                root.update();
                root.buildDrawList(&list);
            }

            void record(RenderPass& pass) override { renderer.record(pass, list); }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[uiwindow] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0;
                for (const Probe& s : PROBES) {
                    const uint8_t* p = px + size_t(s.y) * img.rowBytes + size_t(s.x) * 4;
                    if (std::abs(int(p[0]) - s.r) > TOLERANCE || std::abs(int(p[1]) - s.g) > TOLERANCE || std::abs(int(p[2]) - s.b) > TOLERANCE) {
                        YR_LOG("[uiwindow] f%u %s (%d,%d) got %u %u %u want %d %d %d\n", frame, s.what, s.x, s.y, p[0], p[1], p[2], s.r, s.g, s.b);
                        ++fails;
                    }
                }
                YR_LOG("[uiwindow] f%u pixels %u, failed %u\n", frame, uint32_t(sizeof(PROBES) / sizeof(PROBES[0])), fails);
                return fails == 0;
            }

        private:
            /// DW1. 위치는 UI 단위(배율 1), 내용 300·보기 100 이면 가장 큰 위치 200·엄지 33.33·움직일 길이 66.67.
            bool scrollChecks() {
                ui::ScrollList* s[7] = {};
                const char* const ids[7] = { "cover", "padded", "fits", "off", "touch", "styled", "turned" };
                for (int i = 0; i < 7; ++i) {
                    s[i] = dynamic_cast<ui::ScrollList*>(root.find(ids[i]));
                    if (!s[i]) { YR_LOG("[uiwindow] no %s\n", ids[i]); return false; }
                }
                ui::ScrollList *cover = s[0], *padded = s[1], *fits = s[2], *off = s[3], *touch = s[4], *styled = s[5], *turned = s[6];
                ui::Slider* knobs[5] = {};
                for (int i = 0; i < 5; ++i) { knobs[i] = dynamic_cast<ui::Slider*>(cover->child(size_t(i))); }
                uint32_t fails = 0, checks = 0;
                auto want = [&](const char* what, float got, float expected) {
                    ++checks;
                    if (!(std::abs(got - expected) < 0.01f)) {
                        YR_LOG("[uiwindow] %s got %.3f want %.3f\n", what, got, expected);
                        ++fails;
                    }
                };
                auto drag = [&](int64_t pointer, vec2 from, vec2 to) {
                    root.pointerDown(pointer, from);
                    root.pointerMove(pointer, to);
                    root.pointerUp(pointer, to);
                };
                uint32_t changes = 0;
                float last = -1;
                cover->setEventHandler([&](ui::Element& self, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE && ev.target == &self) {
                        ++changes;
                        last = ev.value;
                    }
                    return false;
                });
                want("max", cover->maxScroll(), 200);

                // 엄지 잡고 끌기: 잡은 자리가 그대로 따라오고 밑의 slider 는 모름
                drag(-1, vec2{ 217, 30 }, vec2{ 217, 30 + 100.0f / 3.0f });
                want("thumb drag", cover->scroll(), 100);
                want("thumb drag changes", float(changes), 1);
                want("thumb drag event", last, 100);
                root.pointerMove(-1, vec2{ 217, 25 });
                want("after release", cover->scroll(), 100);
                // 빈 자리 누름: 엄지 가운데가 그 자리로
                drag(-1, vec2{ 217, 100 }, vec2{ 217, 100 });
                want("track press", cover->scroll(), 190);
                // 끌다가 상자 밖으로 나가도 이어지고 끝에서 잘림
                root.pointerDown(-1, vec2{ 217, 100 });
                root.pointerMove(-1, vec2{ 400, 350 });
                want("drag past end", cover->scroll(), 200);
                root.pointerMove(-1, vec2{ 217, 100 });
                want("drag back", cover->scroll(), 190);
                root.pointerUp(-1, vec2{ 217, 100 });
                for (int i = 0; i < 5; ++i) { want("slider under the bar", knobs[i] ? knobs[i]->value() : -1.0f, 0.5f); }
                // 막대 바로 옆은 slider 것
                drag(-1, vec2{ 213, 100 }, vec2{ 213, 100 });
                want("slider beside the bar", knobs[4] ? knobs[4]->value() : -1.0f, 1.0f);
                want("scroll after the slider", cover->scroll(), 190);
                cover->setEventHandler(ui::Element::EventHandler());

                // 기본 all: 마우스 끌기
                drag(-1, vec2{ 300, 60 }, vec2{ 300, 50 });
                want("mouse drag", padded->scroll(), 10);

                // 막대가 없으면 그 자리는 행 것
                uint32_t downs = 0;
                for (const char* id : { "fits-row", "off-row" }) {
                    ui::Element* row = root.find(id);
                    if (!row) { YR_LOG("[uiwindow] no %s\n", id); return false; }
                    row->setEventHandler([&](ui::Element& self, const ui::Event& ev) {
                        downs += ev.type == ui::EventType::POINTER_DOWN && ev.target == &self;
                        return false;
                    });
                }
                drag(-1, vec2{ 537, 100 }, vec2{ 537, 100 });
                drag(-1, vec2{ 627, 100 }, vec2{ 627, 100 });
                want("rows without a bar", float(downs), 2);
                for (const char* id : { "fits-row", "off-row" }) { root.find(id)->setEventHandler(ui::Element::EventHandler()); }
                want("fits", fits->scroll(), 0);
                want("off", off->scroll(), 0);

                // 터치만: 마우스 끌기는 그대로, 터치는 밈, 막대는 마우스도
                drag(-1, vec2{ 100, 200 }, vec2{ 100, 150 });
                want("touch: mouse drag", touch->scroll(), 0);
                drag(3, vec2{ 100, 200 }, vec2{ 100, 150 });
                want("touch: touch drag", touch->scroll(), 50);
                root.pointerDown(-1, vec2{ 217, 160 });
                root.pointerDown(5, vec2{ 100, 200 });
                root.pointerMove(5, vec2{ 100, 150 });
                want("touch: second pointer", touch->scroll(), 50);
                root.pointerMove(-1, vec2{ 217, 160 + 100.0f / 3.0f });
                want("touch: mouse bar", touch->scroll(), 150);
                root.pointerUp(5, vec2{ 100, 150 });
                root.pointerUp(-1, vec2{ 217, 160 + 100.0f / 3.0f });
                want("touch: released", touch->scroll(), 150);

                // 숨겼다 보이면 위치 그대로, 내용이 줄면 끝으로(다시 늘어도 그 자리)
                touch->setProperty("visible", "false");
                root.update();
                touch->setProperty("visible", "true");
                root.update();
                want("hidden and shown", touch->scroll(), 150);
                touch->child(0)->setProperty("height", "150");
                root.update();
                want("content shrank", touch->scroll(), 50);
                touch->child(0)->setProperty("height", "300");
                root.update();
                want("content grew", touch->scroll(), 50);
                touch->setScroll(150);

                // 오른 단추는 막대를 잡지 않음(내용 끌기로 위로 감), 끈 성분은 그대로
                drag(-2, vec2{ 435, 160 }, vec2{ 435, 180 });
                want("right button", styled->scroll(), 30);
                styled->setScroll(50);
                styled->setProperty("enabled", "false");
                root.update();
                drag(-1, vec2{ 435, 160 }, vec2{ 435, 200 });
                want("disabled", styled->scroll(), 50);
                styled->setProperty("enabled", "true");
                root.update();
                want("scroll-y kept", styled->scroll(), 50);

                // 돌린 것: 막대는 왼쪽, 엄지는 아래에서 시작
                drag(-1, vec2{ 463, 225 }, vec2{ 463, 225 - 100.0f / 3.0f });
                want("turned", turned->scroll(), 100);

                YR_LOG("[uiwindow] scroll checks %u, failed %u\n", checks, fails);
                return fails == 0;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    const char* path = "uw/menu";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("uw", 3);   // 묶음 이름 "uw" + NUL
                    const uint32_t pathAt = uint32_t(chars.size());
                    chars.append(path);
                    chars.pushBack('\0');
                    const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + sizeof(PackEntry) + chars.size();
                    const size_t dataAt = (tables + 7) & ~size_t(7);
                    pack.assign(dataAt + size, 0);
                    PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 1, uint32_t(chars.size()) };
                    PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                    PackRegion rg{ PackCodec::NONE, 0, dataAt, size, size };
                    const PackEntry e{ AssetType::UI_DOCUMENT, pathAt, uint32_t(std::strlen(path)), 0, 0, size };
                    size_t at = 0;
                    std::memcpy(pack.data() + at, &h, sizeof(h)); at += sizeof(h);
                    std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                    std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                    std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack.data() + at, chars.data(), chars.size());
                    std::memcpy(pack.data() + dataAt, DOC_TEXT, size);
                    if (!attachAssetPack(pack.data(), pack.size())) {
                        YR_LOG("[uiwindow] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                assets.order<ui::Document>("uw/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[uiwindow] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                document = slot.ref();
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            AssetRef<ui::Document> document;
        };
    }

    GpuTestBlock* createUiWindowBlock() { return new UiWindowBlock(); }
}
