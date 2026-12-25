// uiwindow 블록(spec-63 DW): 앱 안의 UI 창. 단계마다 검사를 쌓습니다.
// DW1(스크롤 막대·끌기 포인터): 가짜 포인터로 막대를 끌고 눌러 위치를 셈과 견주고, 마지막 그림에서 손으로 센 픽셀을 봅니다.
//   cover   행이 누름을 먹는 slider 이고 막대가 그 위에 겹침 — 막대 자리는 막대가, 바로 옆은 slider 가 받음
//   padded  막대가 padding 에 듦, 마우스 끌기 스크롤(drag-pointer 기본 all)
//   fits    넘치지 않음(내용 = 보기) — 막대 없음, 그 자리의 누름은 행에게
//   off     scrollbar="false" — 넘쳐도 없음
//   touch   drag-pointer="touch" — 마우스 끌기는 그대로, 터치 끌기와 마우스 막대 끌기는 됨, 막대를 끄는 동안 다른 포인터는 무시, 내용이 줄면 끝으로 맞춤
//   styled  scrollbar-color·scrollbar-width·scroll-y, 오른 단추는 막대를 잡지 않음, 끈 성분은 막대도 안 움직임
//   turned  180° 돌림 — 막대가 왼쪽, 화면에서 위로 끌면 내려감
// DW2(크기 한계·떠 있는 창): 손으로 센 사각형·자리와 견줍니다.
//   flow·box  비중 나누기가 최대·최소에 걸림(먼저 굳는 쪽이 다른 두 너비), 최소 > 최대, 내용·채움의 한계
//   desk      창 둘(몸은 누름을 먹는 slider 를 든 scroll)과 그 뒤의 창 아닌 표식 — 눌러 앞으로, 제목 줄 끌기, 부모 안으로 자르기, 부모가
//             줄었다 넓어질 때, 누름·휠이 새지 않음, 내용에 맞춘 높이가 부모를 넘으면 스크롤
// DW3(크기 조절·접기·닫기·상태): desk 의 셋째 창 win-c(앞 검사 동안은 숨김) — 변·모서리 끌기, 한계와 부모 안, 터치 모서리, 커서, 단추, 상태 넣고 꺼내기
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
            "  <panel id=\"desk\" width=\"400\" height=\"100\" margin=\"250 0 0 20\" background=\"#101010\">\n"
            "    <window id=\"win-a\" title=\"A\" resizable=\"false\" collapsible=\"false\" width=\"120\" height=\"60\" margin=\"10 0 0 10\" background=\"#c04040\">\n"
            "      <scroll width=\"fill\" height=\"fill\"><slider id=\"body-a\" width=\"fill\" height=\"100\"/></scroll>\n"
            "    </window>\n"
            "    <window id=\"win-b\" title=\"B\" resizable=\"false\" collapsible=\"false\" width=\"120\" height=\"60\" margin=\"20 0 0 80\" background=\"#4040c0\">\n"
            "      <scroll id=\"scroll-b\" width=\"fill\" height=\"fill\"><slider id=\"body-b\" width=\"fill\" height=\"100\"/></scroll>\n"
            "    </window>\n"
            "    <window id=\"win-c\" title=\"C\" closable=\"true\" visible=\"false\" width=\"100\" height=\"60\" min-width=\"40\" margin=\"10 0 0 240\" background=\"#c000c0\">\n"
            "      <panel id=\"body-c\" width=\"fill\" height=\"fill\" background=\"#c0c000\"/>\n"
            "    </window>\n"
            "    <panel id=\"mark\" width=\"10\" height=\"10\" margin=\"30 0 0 90\" background=\"#ffff00\" hit=\"none\"/>\n"
            "  </panel>\n"
            "  <panel id=\"flow\" width=\"170\" height=\"20\" margin=\"250 0 0 440\" layout=\"row\">\n"
            "    <panel id=\"f1\" width=\"fill\" max-width=\"20\" height=\"20\" background=\"#ff0000\"/>\n"
            "    <panel id=\"f2\" width=\"fill\" height=\"20\" background=\"#00ff00\"/>\n"
            "    <panel id=\"f3\" width=\"fill 2\" min-width=\"100\" height=\"20\" background=\"#0000ff\"/>\n"
            "  </panel>\n"
            "  <panel id=\"box\" width=\"180\" height=\"60\" margin=\"280 0 0 440\">\n"
            "    <panel id=\"crossed\" width=\"50\" min-width=\"80\" max-width=\"60\" height=\"10\"/>\n"
            "    <panel id=\"fitted\" width=\"fit\" max-width=\"40\" height=\"fit\" min-height=\"15\"><panel width=\"100\" height=\"5\"/></panel>\n"
            "    <panel id=\"centred\" width=\"fill\" max-width=\"60\" height=\"10\" anchor=\"bottom\"/>\n"
            "  </panel>\n"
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
            { "window A title bar", 40, 265, 32, 128, 32 },
            { "window A", 40, 300, 192, 64, 64 },
            { "window B title bar", 170, 278, 32, 128, 32 },
            { "window B over A", 110, 300, 64, 64, 192 },
            { "sibling over windows", 115, 285, 255, 255, 0 },
            { "desk", 390, 300, 16, 16, 16 },
            { "window C body", 300, 300, 192, 192, 0 },
            { "window C collapse button", 329, 261, 255, 0, 0 },
            { "window C close button", 345, 261, 0, 0, 255 },
            { "fill at max", 459, 260, 255, 0, 0 },
            { "fill between", 461, 260, 0, 255, 0 },
            { "fill at min", 481, 260, 0, 0, 255 },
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
                if (!scrollChecks() || !limitChecks() || !windowChecks() || !resizeChecks()) { return false; }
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

            /// DW2 크기 한계. 사각형은 UI 단위(배율 1).
            bool limitChecks() {
                ui::Element* e[7] = {};
                const char* const ids[7] = { "flow", "f1", "f2", "f3", "crossed", "fitted", "centred" };
                for (int i = 0; i < 7; ++i) {
                    e[i] = root.find(ids[i]);
                    if (!e[i]) { YR_LOG("[uiwindow] no %s\n", ids[i]); return false; }
                }
                uint32_t fails = 0;
                auto want = [&](const char* what, const ui::Element* x, float left, float top, float width, float height) {
                    const ui::Rect& r = x->rect();
                    if (r.x != left || r.y != top || r.width != width || r.height != height) {
                        YR_LOG("[uiwindow] %s got %.2f %.2f %.2f %.2f want %.2f %.2f %.2f %.2f\n", what, r.x, r.y, r.width, r.height, left, top, width, height);
                        ++fails;
                    }
                };
                // 170: 42.5·42.5·85 → 줄인 양이 커 f1 을 20 으로 굳힘 → 150 을 1:2 로
                want("170 f1", e[1], 440, 250, 20, 20);
                want("170 f2", e[2], 460, 250, 50, 20);
                want("170 f3", e[3], 510, 250, 100, 20);
                // 140: 35·35·70 → 늘린 양이 커 f3 을 100 으로 굳힘 → 40 을 1:1 로
                e[0]->setProperty("width", "140");
                root.update();
                want("140 f1", e[1], 440, 250, 20, 20);
                want("140 f2", e[2], 460, 250, 20, 20);
                want("140 f3", e[3], 480, 250, 100, 20);
                want("min over max", e[4], 440, 280, 80, 10);
                want("fit", e[5], 440, 280, 40, 15);
                want("fill", e[6], 500, 330, 60, 10);
                YR_LOG("[uiwindow] limit checks 9, failed %u\n", fails);
                return fails == 0;
            }

            /// DW2 떠 있는 창. desk 는 (20, 250) 의 400 × 100 이고 배율은 1.
            bool windowChecks() {
                ui::Element* desk = root.find("desk");
                ui::FloatingWindow* a = dynamic_cast<ui::FloatingWindow*>(root.find("win-a"));
                ui::FloatingWindow* b = dynamic_cast<ui::FloatingWindow*>(root.find("win-b"));
                ui::ScrollList* scrollB = dynamic_cast<ui::ScrollList*>(root.find("scroll-b"));
                ui::Element *bodyA = root.find("body-a"), *bodyB = root.find("body-b");
                if (!desk || !a || !b || !scrollB || !bodyA || !bodyB) { YR_LOG("[uiwindow] windows\n"); return false; }
                for (ui::FloatingWindow* w : { a, b }) {
                    if (w->childCount() != 2 || !w->child(0)->hasClass("window-bar")) { YR_LOG("[uiwindow] no title bar\n"); return false; }
                    w->child(0)->setProperty("height", "16");
                    w->child(0)->setProperty("background", "#208020");
                }
                root.update();
                uint32_t fails = 0, checks = 0;
                auto want = [&](const char* what, float got, float expected) {
                    ++checks;
                    if (!(std::abs(got - expected) < 0.01f)) {
                        YR_LOG("[uiwindow] %s got %.3f want %.3f\n", what, got, expected);
                        ++fails;
                    }
                };
                auto at = [&](const char* what, const ui::FloatingWindow* w, float x, float y) {
                    want(what, w->position().x, x);
                    want(what, w->position().y, y);
                };
                auto press = [&](vec2 p) {
                    root.pointerDown(-1, p);
                    root.pointerUp(-1, p);
                };
                uint32_t downA = 0, downB = 0, leaked = 0, changes = 0;
                bodyA->setEventHandler([&](ui::Element&, const ui::Event& ev) { downA += ev.type == ui::EventType::POINTER_DOWN; return false; });
                bodyB->setEventHandler([&](ui::Element&, const ui::Event& ev) { downB += ev.type == ui::EventType::POINTER_DOWN; return false; });
                desk->setEventHandler([&](ui::Element&, const ui::Event& ev) {
                    leaked += ev.type == ui::EventType::POINTER_DOWN || ev.type == ui::EventType::POINTER_MOVE || ev.type == ui::EventType::WHEEL;
                    changes += ev.type == ui::EventType::CHANGE && ev.target == a;
                    return false;
                });
                at("start A", a, 10, 10);
                at("start B", b, 80, 20);

                // 겹친 자리: 처음은 뒤에 적은 B, A 의 몸(누름을 먹는 slider)을 누르면 A
                press(vec2{ 110, 300 });
                want("overlap: B first", float(downB), 1);
                press(vec2{ 40, 300 });
                press(vec2{ 110, 300 });
                want("overlap: A after press", float(downA), 2);
                want("overlap: B covered", float(downB), 1);
                want("tree order", desk->child(0) == a && desk->child(1) == b ? 1.0f : 0.0f, 1);

                // 제목 줄 끌기: 다시 놓지 않고(rect 그대로) 자리만
                root.pointerDown(-1, vec2{ 40, 265 });
                want("dragging class", a->child(0)->hasClass("dragging") ? 1.0f : 0.0f, 1);
                root.pointerMove(-1, vec2{ 70, 275 });
                at("drag", a, 40, 20);
                want("drag keeps rect", a->rect().x, 30);
                root.pointerMove(-1, vec2{ -500, -500 });
                at("drag past top left", a, 0, 0);
                root.pointerMove(-1, vec2{ 900, 900 });
                at("drag past bottom right", a, 280, 40);
                want("change while dragging", float(changes), 0);
                root.pointerUp(-1, vec2{ 900, 900 });
                want("change", float(changes), 1);
                want("dragging class off", a->child(0)->hasClass("dragging") ? 1.0f : 0.0f, 0);
                root.update();
                at("after update", a, 280, 40);
                press(vec2{ 310, 295 });
                want("press without moving", float(changes), 1);

                // 부모가 줄면 자리를 밀고 크기를 줄임, 넓어지면 되돌아옴
                desk->setProperty("width", "200");
                root.update();
                at("narrow", a, 80, 40);
                want("narrow width", a->rect().width, 120);
                desk->setProperty("width", "100");
                root.update();
                at("narrower", a, 0, 40);
                want("narrower width", a->rect().width, 100);
                a->setProperty("min-width", "110");
                root.update();
                want("min width kept", a->rect().width, 110);
                at("min width at left", a, 0, 40);
                desk->setProperty("width", "400");
                root.update();
                at("wide again", a, 280, 40);
                want("wide again width", a->rect().width, 120);

                // 창 위의 휠·누름은 밖으로 새지 않고, 창 밖은 그대로
                root.wheel(vec2{ 310, 295 }, vec2{ 0, -1 });
                want("nothing leaked", float(leaked), 0);
                root.wheel(vec2{ 280, 340 }, vec2{ 0, -1 });
                want("outside passes", float(leaked), 1);

                a->setProperty("movable", "false");
                root.pointerDown(-1, vec2{ 310, 295 });
                root.pointerMove(-1, vec2{ 200, 295 });
                root.pointerUp(-1, vec2{ 200, 295 });
                root.update();
                at("not movable", a, 280, 40);
                a->setProperty("movable", "true");

                // 내용에 맞춘 높이(16 + 100)가 부모(100)를 넘으면 줄이고 몸이 스크롤
                b->setProperty("height", "fit");
                root.update();
                want("fit height", b->rect().height, 100);
                want("fit scroll", scrollB->maxScroll(), 16);
                at("fit pushed up", b, 80, 0);
                b->setProperty("height", "60");
                root.update();
                at("fixed again", b, 80, 20);

                a->setPosition(vec2{ -50, 1000 });
                at("setPosition clamps", a, 0, 40);
                a->setPosition(vec2{ 10, 10 });
                b->bringToFront();
                want("no change from code", float(changes), 1);
                press(vec2{ 110, 300 });
                want("bringToFront", float(downB), 2);
                bodyA->setEventHandler(ui::Element::EventHandler());
                bodyB->setEventHandler(ui::Element::EventHandler());
                desk->setEventHandler(ui::Element::EventHandler());
                YR_LOG("[uiwindow] window checks %u, failed %u\n", checks, fails);
                return fails == 0;
            }

            /// DW3 크기 조절·접기·닫기·상태. win-c 는 desk 안 (240, 10) 의 100 × 60(대상 좌표 260, 260 부터).
            bool resizeChecks() {
                ui::Element *desk = root.find("desk"), *body = root.find("body-c");
                ui::FloatingWindow* c = dynamic_cast<ui::FloatingWindow*>(root.find("win-c"));
                if (!desk || !body || !c) { YR_LOG("[uiwindow] window C\n"); return false; }
                c->setProperty("visible", "true");
                root.update();
                root.update();   // 제목 줄은 첫 놓기 뒤에 생김
                if (c->childCount() != 2 || c->child(0)->childCount() != 3) { YR_LOG("[uiwindow] C title bar\n"); return false; }
                ui::Element *bar = c->child(0), *fold = bar->child(1), *shut = bar->child(2);
                bar->setProperty("height", "16");
                for (ui::Element* b : { fold, shut }) {
                    b->setProperty("width", "16");
                    b->setProperty("height", "16");
                }
                fold->setProperty("background", "#ff0000");
                shut->setProperty("background", "#0000ff");
                root.update();
                uint32_t fails = 0, checks = 0;
                auto want = [&](const char* what, float got, float expected) {
                    ++checks;
                    if (!(std::abs(got - expected) < 0.01f)) {
                        YR_LOG("[uiwindow] %s got %.3f want %.3f\n", what, got, expected);
                        ++fails;
                    }
                };
                auto box = [&](const char* what, float x, float y, float width, float height) {
                    root.update();
                    want(what, c->position().x, x);
                    want(what, c->position().y, y);
                    want(what, c->rect().width, width);
                    want(what, c->rect().height, height);
                };
                auto cursor = [&](const char* what, vec2 p, CursorShape shape) {
                    root.pointerMove(-1, p);
                    want(what, float(root.wantedCursor()), float(shape));
                };
                // 단추 가운데(놓인 자리 + 창이 옮긴 만큼)
                auto press = [&](const ui::Element* b) {
                    const vec2 p{ b->rect().x + 8 + c->position().x + 20 - c->rect().x, b->rect().y + 8 + c->position().y + 250 - c->rect().y };
                    root.pointerDown(-1, p);
                    root.pointerUp(-1, p);
                };
                uint32_t changes = 0, closes = 0;
                c->setEventHandler([&](ui::Element&, const ui::Event& ev) {
                    changes += ev.type == ui::EventType::CHANGE;
                    closes += ev.type == ui::EventType::CLOSE;
                    return false;
                });
                box("start C", 240, 10, 100, 60);
                cursor("cursor right", vec2{ 358, 290 }, CursorShape::RESIZE_EW);
                cursor("cursor top", vec2{ 300, 262 }, CursorShape::RESIZE_NS);
                cursor("cursor bottom right", vec2{ 358, 318 }, CursorShape::RESIZE_NWSE);
                cursor("cursor bottom left", vec2{ 262, 318 }, CursorShape::RESIZE_NESW);
                cursor("cursor body", vec2{ 300, 300 }, CursorShape::ARROW);

                // 오른 변: 너비만, 높이는 배치대로 남음
                root.pointerDown(-1, vec2{ 358, 290 });
                want("resizing class", c->hasClass("resizing") ? 1.0f : 0.0f, 1);
                root.pointerMove(-1, vec2{ 378, 300 });
                box("right edge", 240, 10, 120, 60);
                want("change while resizing", float(changes), 0);
                root.pointerUp(-1, vec2{ 378, 300 });
                want("change after resizing", float(changes), 1);
                want("resizing class off", c->hasClass("resizing") ? 1.0f : 0.0f, 0);
                want("only width set", c->state().size.y, 0);

                // 오른 아래 모서리: 부모 끝까지만
                root.pointerDown(-1, vec2{ 378, 318 });
                root.pointerMove(-1, vec2{ 900, 900 });
                box("corner to parent end", 240, 10, 160, 90);
                root.pointerUp(-1, vec2{ 900, 900 });

                // 왼 변: 오른 끝(400)은 그대로, 최소와 부모 왼쪽까지
                root.pointerDown(-1, vec2{ 262, 300 });
                root.pointerMove(-1, vec2{ 900, 300 });
                box("left edge to min", 360, 10, 40, 90);
                root.pointerMove(-1, vec2{ -900, 300 });
                box("left edge to parent", 0, 10, 400, 90);
                root.pointerMove(-1, vec2{ 302, 300 });
                box("left edge", 280, 10, 120, 90);
                root.pointerUp(-1, vec2{ 302, 300 });
                want("three resizes", float(changes), 3);

                // 터치는 아래 모서리 16 칸, 마우스는 같은 자리에서 손잡이가 아님(변에서 10)
                root.pointerDown(-1, vec2{ 410, 340 });
                want("mouse inside corner", c->hasClass("resizing") ? 1.0f : 0.0f, 0);
                root.pointerUp(-1, vec2{ 410, 340 });
                root.pointerDown(0, vec2{ 410, 340 });
                root.pointerMove(0, vec2{ 400, 330 });
                box("touch corner", 280, 10, 110, 80);
                root.pointerUp(0, vec2{ 400, 330 });
                root.pointerDown(0, vec2{ 400, 290 });
                want("touch beside edge", c->hasClass("resizing") ? 1.0f : 0.0f, 0);
                root.pointerUp(0, vec2{ 400, 290 });

                // 부모가 줄면 줄지만 정한 크기는 기억
                desk->setProperty("width", "80");
                box("narrow desk", 0, 10, 80, 80);
                desk->setProperty("width", "400");
                box("wide desk", 280, 10, 110, 80);

                // 접기: 제목 줄만, 너비 손잡이만
                changes = 0;
                press(fold);
                box("collapsed", 280, 10, 110, 16);
                want("collapse change", float(changes), 1);
                want("collapsed body", body->layout().visible ? 1.0f : 0.0f, 0);
                want("collapsed bar", bar->layout().visible ? 1.0f : 0.0f, 1);
                cursor("collapsed bottom", vec2{ 340, 274 }, CursorShape::ARROW);
                cursor("collapsed right", vec2{ 408, 270 }, CursorShape::RESIZE_EW);
                press(fold);
                box("expanded", 280, 10, 110, 80);
                want("expanded body", body->layout().visible ? 1.0f : 0.0f, 1);
                want("expand change", float(changes), 2);

                // 닫기: 이벤트만
                press(shut);
                want("close", float(closes), 1);
                want("close leaves the window", c->layout().visible ? 1.0f : 0.0f, 1);

                // 상태: 꺼내고, 배치대로로 되돌리고, 다시 넣음
                c->setCollapsed(true);
                const ui::WindowState saved = c->state();
                c->setState(ui::WindowState());
                box("default state", 240, 10, 100, 60);
                c->setState(saved);
                box("saved state", 280, 10, 110, 16);
                c->setCollapsed(false);
                box("saved size", 280, 10, 110, 80);
                want("no change from code", float(changes), 2);

                c->setProperty("resizable", "false");
                cursor("not resizable", vec2{ 408, 300 }, CursorShape::ARROW);
                c->setProperty("resizable", "true");
                c->setState(ui::WindowState());
                box("end C", 240, 10, 100, 60);
                root.pointerLeave(-1);
                c->setEventHandler(ui::Element::EventHandler());
                YR_LOG("[uiwindow] resize checks %u, failed %u\n", checks, fails);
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
