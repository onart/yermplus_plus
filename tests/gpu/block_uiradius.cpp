// uiradius 블록(앱 요청 E28·E29): UI 성분의 radius·border-width·border-color 를 루트 → 그리기 목록 → UI 렌더러로 그리고 CPU 기준과 비교합니다.
// 장면(지움 (16, 24, 40), 640×360): 반경 하나·넷, 알약(짧은 변의 반을 넘는 반경), 넘친 네 반경의 비율 줄이기, 테두리 + 배경, 테두리만,
//   반투명 배경·테두리, 반경 없는 테두리, 돌린 것, 부모 클립에 잘린 것, 투명도 + 배율, 사각형보다 두꺼운 테두리, 소수 자리에 놓인 것,
//   색 없는 테두리(그리지 않음), 틀린 반경(값 둘 — 기본값 0).
//   게이지(E29): 바탕을 따르는 채움 50%·1%(최소 너비)·0%(없음)·100%(padding 만큼 뺀 반경), fill-radius 0·네 값, 원 손잡이, 값 0 의 슬라이더.
// 기준: 픽셀마다 8×8 점이 도형 안·테두리 안인지를 원과 사각형으로 가려 덮임을 셉니다(셰이더의 거리 식을 쓰지 않음).
// 검사: 경계에서 떨어진 픽셀은 성분 차 TOLERANCE, 경계 픽셀은 EDGE_TOLERANCE(거리 한 폭의 덮임과 넓이의 차), 단색뿐이라 그리기 한 번.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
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
        const uint8_t CLEAR[3] = { 16, 24, 40 };

        const char* const DOC_TEXT =
            "<ui reference=\"640 360\">\n"
            "  <box id=\"one\" width=\"100\" height=\"60\" margin=\"20 0 0 20\" background=\"#40c080\" radius=\"12\"/>\n"
            "  <box id=\"four\" width=\"100\" height=\"60\" margin=\"20 0 0 140\" background=\"#c08040\" radius=\"24 0 12 4\"/>\n"
            "  <box id=\"pill\" width=\"100\" height=\"30\" margin=\"20 0 0 260\" background=\"#ffffff\" radius=\"999\"/>\n"
            "  <box id=\"ratio\" width=\"100\" height=\"30\" margin=\"60 0 0 260\" background=\"#ff40ff\" radius=\"40 20 0 10\"/>\n"
            "  <box id=\"framed\" width=\"100\" height=\"60\" margin=\"20 0 0 380\" background=\"#2040ff\" radius=\"14\" border-width=\"4\" border-color=\"#ffffff\"/>\n"
            "  <box id=\"line\" width=\"100\" height=\"60\" margin=\"20 0 0 500\" radius=\"10\" border-width=\"1\" border-color=\"#ffcc00\"/>\n"
            "  <box id=\"glass\" width=\"100\" height=\"60\" margin=\"110 0 0 20\" background=\"#ff8000a0\" radius=\"16\" border-width=\"6\" border-color=\"#ffffff80\"/>\n"
            "  <box id=\"square\" width=\"100\" height=\"60\" margin=\"110 0 0 140\" background=\"#408080\" border-width=\"3\" border-color=\"#e0e040\"/>\n"
            "  <box id=\"turned\" width=\"100\" height=\"60\" margin=\"110 0 0 280\" background=\"#803030\" radius=\"18 6 18 0\" border-width=\"5\" border-color=\"#30ff90\" rotation=\"30\"/>\n"
            "  <box id=\"clipper\" width=\"100\" height=\"60\" margin=\"110 0 0 420\" clip=\"true\">\n"
            "    <box id=\"clipped\" width=\"60\" height=\"60\" margin=\"20 0 0 70\" background=\"#d0d0ff\" radius=\"20\"/>\n"
            "  </box>\n"
            "  <box id=\"faded\" width=\"80\" height=\"50\" margin=\"240 0 0 50\" background=\"#ff2020\" radius=\"12\" border-width=\"4\" border-color=\"#20ff20\" opacity=\"0.5\" scale=\"1.5\"/>\n"
            "  <box id=\"thick\" width=\"60\" height=\"40\" margin=\"230 0 0 200\" background=\"#ff0000\" radius=\"10\" border-width=\"40\" border-color=\"#00a0ff\"/>\n"
            "  <box id=\"between\" width=\"61.3\" height=\"40.7\" margin=\"230.25 0 0 300.5\" background=\"#a0ff40\" radius=\"9\" border-width=\"2.5\" border-color=\"#402080\"/>\n"
            "  <box id=\"colorless\" width=\"60\" height=\"40\" margin=\"230 0 0 400\" background=\"#808080\" radius=\"8\" border-width=\"5\"/>\n"
            "  <box id=\"wrong\" width=\"60\" height=\"40\" margin=\"230 0 0 500\" background=\"#8080c0\" radius=\"8 4\"/>\n"
            "  <progress id=\"half\" width=\"100\" height=\"20\" margin=\"310 0 0 160\" background=\"#303030\" fill-color=\"#40a0ff\" radius=\"999\" value=\"0.5\"/>\n"
            "  <progress id=\"sliver\" width=\"100\" height=\"20\" margin=\"310 0 0 270\" background=\"#303030\" fill-color=\"#40a0ff\" radius=\"999\" value=\"0.01\"/>\n"
            "  <progress id=\"empty\" width=\"100\" height=\"20\" margin=\"310 0 0 380\" background=\"#303030\" fill-color=\"#40a0ff\" radius=\"999\" value=\"0\"/>\n"
            "  <progress id=\"padded\" width=\"100\" height=\"20\" margin=\"310 0 0 490\" background=\"#303030\" fill-color=\"#40a0ff\" radius=\"8\" padding=\"4\" value=\"1\"/>\n"
            "  <progress id=\"flat\" width=\"100\" height=\"20\" margin=\"335 0 0 160\" background=\"#303030\" fill-color=\"#40a0ff\" radius=\"6\" fill-radius=\"0\" value=\"0.3\"/>\n"
            "  <progress id=\"own\" width=\"100\" height=\"20\" margin=\"335 0 0 270\" background=\"#303030\" fill-color=\"#40a0ff\" fill-radius=\"6 0 0 6\" value=\"0.4\"/>\n"
            "  <slider id=\"knob\" width=\"100\" height=\"20\" margin=\"335 0 0 380\" background=\"#303030\" fill-color=\"#40a0ff\" thumb-color=\"#ffe060\" radius=\"999\" thumb-radius=\"999\" value=\"0.25\"/>\n"
            "  <slider id=\"start\" width=\"100\" height=\"20\" margin=\"335 0 0 490\" background=\"#303030\" fill-color=\"#40a0ff\" thumb-color=\"#ffe060\" radius=\"999\" thumb-radius=\"3\" thumb-width=\"6\" value=\"0\"/>\n"
            "</ui>\n";

        /// 기준 값(문서와 같은 차례). 색은 #rrggbbaa, 반경은 왼쪽 위부터 시계 방향(줄이기 전).
        struct Shape {
            const char* id;
            uint32_t fill, border;
            float radius[4];
            float borderWidth;
            float rotation, scale, opacity;
            bool clipped;
            /// 게이지의 채움·손잡이: 성분 사각형 안의 (x, y, 너비, 높이). 너비 0 이면 성분 사각형 그대로.
            float box[4] = { 0, 0, 0, 0 };
        };
        const Shape SHAPES[] = {
            { "one", 0x40c080ffu, 0, { 12, 12, 12, 12 }, 0, 0, 1, 1, false },
            { "four", 0xc08040ffu, 0, { 24, 0, 12, 4 }, 0, 0, 1, 1, false },
            { "pill", 0xffffffffu, 0, { 15, 15, 15, 15 }, 0, 0, 1, 1, false },
            { "ratio", 0xff40ffffu, 0, { 15, 7.5f, 0, 3.75f }, 0, 0, 1, 1, false },
            { "framed", 0x2040ffffu, 0xffffffffu, { 14, 14, 14, 14 }, 4, 0, 1, 1, false },
            { "line", 0, 0xffcc00ffu, { 10, 10, 10, 10 }, 1, 0, 1, 1, false },
            { "glass", 0xff8000a0u, 0xffffff80u, { 16, 16, 16, 16 }, 6, 0, 1, 1, false },
            { "square", 0x408080ffu, 0xe0e040ffu, { 0, 0, 0, 0 }, 3, 0, 1, 1, false },
            { "turned", 0x803030ffu, 0x30ff90ffu, { 18, 6, 18, 0 }, 5, 30, 1, 1, false },
            { "clipped", 0xd0d0ffffu, 0, { 20, 20, 20, 20 }, 0, 0, 1, 1, true },
            { "faded", 0xff2020ffu, 0x20ff20ffu, { 12, 12, 12, 12 }, 4, 0, 1.5f, 0.5f, false },
            { "thick", 0xff0000ffu, 0x00a0ffffu, { 10, 10, 10, 10 }, 40, 0, 1, 1, false },
            { "between", 0xa0ff40ffu, 0x402080ffu, { 9, 9, 9, 9 }, 2.5f, 0, 1, 1, false },
            { "colorless", 0x808080ffu, 0, { 8, 8, 8, 8 }, 0, 0, 1, 1, false },
            { "wrong", 0x8080c0ffu, 0, { 0, 0, 0, 0 }, 0, 0, 1, 1, false },
            // 게이지(E29): 바탕 → 채움 → 손잡이. empty·start 는 값이 min 이라 채움 없음.
            { "half", 0x303030ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false },
            { "half", 0x40a0ffffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false, { 0, 0, 50, 20 } },
            { "sliver", 0x303030ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false },
            { "sliver", 0x40a0ffffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false, { 0, 0, 20, 20 } },
            { "empty", 0x303030ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false },
            { "padded", 0x303030ffu, 0, { 8, 8, 8, 8 }, 0, 0, 1, 1, false },
            { "padded", 0x40a0ffffu, 0, { 4, 4, 4, 4 }, 0, 0, 1, 1, false, { 4, 4, 92, 12 } },
            { "flat", 0x303030ffu, 0, { 6, 6, 6, 6 }, 0, 0, 1, 1, false },
            { "flat", 0x40a0ffffu, 0, { 0, 0, 0, 0 }, 0, 0, 1, 1, false, { 0, 0, 30, 20 } },
            { "own", 0x303030ffu, 0, { 0, 0, 0, 0 }, 0, 0, 1, 1, false },
            { "own", 0x40a0ffffu, 0, { 6, 0, 0, 6 }, 0, 0, 1, 1, false, { 0, 0, 40, 20 } },
            { "knob", 0x303030ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false },
            { "knob", 0x40a0ffffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false, { 0, 0, 30, 20 } },
            { "knob", 0xffe060ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false, { 20, 0, 20, 20 } },
            { "start", 0x303030ffu, 0, { 10, 10, 10, 10 }, 0, 0, 1, 1, false },
            { "start", 0xffe060ffu, 0, { 3, 3, 3, 3 }, 0, 0, 1, 1, false, { 0, 0, 6, 20 } },
        };
        constexpr uint32_t SHAPE_COUNT = uint32_t(sizeof(SHAPES) / sizeof(SHAPES[0]));

        class UiRadiusBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr int TOLERANCE = 1;
            static constexpr int EDGE_TOLERANCE = 32;
            static constexpr int SUB = 8;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~UiRadiusBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                if (pass.width() != 640 || pass.height() != 360) { YR_LOG("[uiradius] size must be 640x360\n"); return false; }
                if (!renderer.create()) { YR_LOG("[uiradius] renderer\n"); return false; }
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[uiradius] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, 640, 360 });
                clipper = root.find("clipper");
                if (!clipper) { YR_LOG("[uiradius] no clipper\n"); return false; }
                for (uint32_t i = 0; i < SHAPE_COUNT; ++i) {
                    elements[i] = root.find(SHAPES[i].id);
                    if (!elements[i]) { YR_LOG("[uiradius] no %s\n", SHAPES[i].id); return false; }
                }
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
                    YR_LOG("[uiradius] f%u readback %u\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t inside = 0, edges = 0, fails = 0;
                int maxFlat = 0, maxEdge = 0;
                const char* worst = "-";
                for (int y = 0; y < 360; ++y) {
                    for (int x = 0; x < 640; ++x) {
                        float c[3] = { float(CLEAR[0]), float(CLEAR[1]), float(CLEAR[2]) };
                        bool edge = false;
                        const char* what = "clear";
                        for (uint32_t i = 0; i < SHAPE_COUNT; ++i) {
                            if (cover(i, float(x), float(y), c, edge)) { what = SHAPES[i].id; }
                        }
                        const uint8_t* p = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                        int diff = 0;
                        for (int k = 0; k < 3; ++k) { diff = yr::max(diff, std::abs(int(p[k]) - int(std::lround(c[k])))); }
                        if (edge) {
                            ++edges;
                            if (diff > maxEdge) { maxEdge = diff; worst = what; }
                        }
                        else {
                            maxFlat = yr::max(maxFlat, diff);
                            inside += what[0] != 'c' || what[1] != 'l' || what[2] != 'e';
                        }
                        if (diff > (edge ? EDGE_TOLERANCE : TOLERANCE)) {
                            if (fails < 12) {
                                YR_LOG("[uiradius] f%u %s%s (%d,%d) got %u %u %u want %.0f %.0f %.0f\n", frame, what, edge ? " edge" : "", x, y,
                                       p[0], p[1], p[2], c[0], c[1], c[2]);
                            }
                            ++fails;
                        }
                    }
                }
                if (list.runCount() != 1 || renderer.lastDrawCount() != 1) {
                    YR_LOG("[uiradius] f%u runs %u draws %u want 1\n", frame, list.runCount(), renderer.lastDrawCount());
                    ++fails;
                }
                YR_LOG("[uiradius] f%u inside %u edge %u, max diff flat %d edge %d (%s), failed %u, items %u\n", frame, inside, edges, maxFlat, maxEdge,
                       worst, fails, list.itemCount());
                return fails == 0 && inside > 0 && edges > 0;
            }

        private:
            /// 지역 점이 (w × h) 둥근 사각형 안인가: 네 귀퉁이 정사각형에서는 원, 그 밖은 사각형.
            static bool within(float x, float y, float w, float h, const float* r) {
                if (x < 0 || y < 0 || x > w || y > h) { return false; }
                const float cx[4] = { r[0], w - r[1], w - r[2], r[3] }, cy[4] = { r[0], r[1], h - r[2], h - r[3] };
                const bool corner[4] = { x < cx[0] && y < cy[0], x > cx[1] && y < cy[1], x > cx[2] && y > cy[2], x < cx[3] && y > cy[3] };
                for (int k = 0; k < 4; ++k) {
                    if (corner[k] && (x - cx[k]) * (x - cx[k]) + (y - cy[k]) * (y - cy[k]) > r[k] * r[k]) { return false; }
                }
                return true;
            }

            /// 픽셀 (x, y) 에 도형 i 를 덮어 칠합니다. 닿았으면 true, 경계가 이 픽셀 가까이(1 픽셀) 지나면 edge.
            bool cover(uint32_t i, float x, float y, float* c, bool& edge) const {
                const Shape& s = SHAPES[i];
                ui::Rect r = elements[i]->rect();
                if (s.box[2] > 0) { r = ui::Rect{ r.x + s.box[0], r.y + s.box[1], s.box[2], s.box[3] }; }
                const float mx = r.x + r.width * 0.5f, my = r.y + r.height * 0.5f;
                const float reach = (r.width + r.height) * 0.5f * s.scale + 2.0f;
                if (std::abs(x - mx) > reach || std::abs(y - my) > reach) { return false; }
                if (s.clipped) {   // 클립 상자는 픽셀에 맞음
                    const ui::Rect& k = clipper->rect();
                    if (x < k.x || y < k.y || x >= k.x + k.width || y >= k.y + k.height) { return false; }
                }
                const float a = s.rotation * 3.14159265f / 180.0f, cs = std::cos(a) / s.scale, sn = std::sin(a) / s.scale;
                const float b = s.borderWidth, iw = r.width - b * 2, ih = r.height - b * 2;
                float inner[4];
                for (int k = 0; k < 4; ++k) { inner[k] = yr::max(s.radius[k] - b, 0.0f); }
                // 0 밖, 1 테두리, 2 속
                auto classify = [&](float sx, float sy) {
                    const float dx = sx - mx, dy = sy - my;
                    const float lx = cs * dx + sn * dy + r.width * 0.5f, ly = -sn * dx + cs * dy + r.height * 0.5f;
                    if (!within(lx, ly, r.width, r.height, s.radius)) { return 0; }
                    if (b <= 0) { return 2; }
                    return iw > 0 && ih > 0 && within(lx - b, ly - b, iw, ih, inner) ? 2 : 1;
                };
                const int center = classify(x + 0.5f, y + 0.5f);
                bool near = false;
                for (int j = 0; j < 25 && !near; ++j) { near = classify(x + 0.5f + float(j % 5 - 2) * 0.55f, y + 0.5f + float(j / 5 - 2) * 0.55f) != center; }
                float count[3] = { 0, 0, 0 };
                if (near) {
                    edge = true;
                    for (int j = 0; j < SUB * SUB; ++j) { count[classify(x + (float(j % SUB) + 0.5f) / SUB, y + (float(j / SUB) + 0.5f) / SUB)] += 1.0f / (SUB * SUB); }
                }
                else { count[center] = 1; }
                if (count[1] + count[2] <= 0) { return false; }
                const float fa = std::round(float(s.fill & 255u) * s.opacity) / 255.0f, ba = std::round(float(s.border & 255u) * s.opacity) / 255.0f;
                for (int k = 0; k < 3; ++k) {
                    const float fill = float((s.fill >> (24 - 8 * k)) & 255u) * fa + c[k] * (1 - fa);
                    const float border = float((s.border >> (24 - 8 * k)) & 255u) * ba + fill * (1 - ba);
                    c[k] = c[k] * count[0] + border * count[1] + fill * count[2];
                }
                return true;
            }

            bool loadDocument() {
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    static Array<uint8_t> pack;
                    const char* path = "ur/menu";
                    const size_t size = std::strlen(DOC_TEXT);
                    String chars("ur", 3);   // 묶음 이름 "ur" + NUL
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
                        YR_LOG("[uiradius] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                assets.order<ui::Document>("ur/menu", &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[uiradius] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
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
            ui::Element* clipper = nullptr;
            ui::Element* elements[SHAPE_COUNT] = {};
        };
    }

    GpuTestBlock* createUiRadiusBlock() { return new UiRadiusBlock(); }
}
