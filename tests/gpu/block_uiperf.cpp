// uiperf 블록(spec-08a P3, 규칙 17): 성분 1천·1만 개 UI 의 재기·놓기, 그리기 목록 만들기, 그리기 호출 수, 기록 시간을 CPU 시계로 잽니다.
// 통과 기준 없는 실측입니다. 성분 수는 YR_UIPERF_COUNT(기본 10000, 1000 이나 10000 등 아무 수).
// 문서(블록이 지어 메모리 팩으로 붙임): 줄(row, clip) R 개 × 칸 C 개의 상자(잎 R × C ≈ 성분 수). 잎마다 배경색이 다르고 7 번째마다
//   아틀라스 그림(ui 블록과 같은 텍스처, icon 구획)이 배경 위에 있어 텍스처가 바뀌는 자리(줄 나눔)가 생깁니다.
// 단계(프레임은 1 부터, 각 단계 앞 WARM 프레임은 빼고 셈):
//   1 ~ 40     그대로: update·buildDrawList 가 할 일 없음(목록 재사용), 기록은 올리기 없이 그리기만 — 묶음 켬
//   41 ~ 80    매 프레임 대상 크기를 1 픽셀 바꿔 전부 다시 재기·놓기 → 목록 다시 만들기 → 기록(올리기 포함) — 묶음 켬
//   81 ~ 120   41 ~ 80 과 같고 묶음 끔(항목마다 그리기 한 번)
// 찍을 프레임은 120 뒤 하나(예 --frames 121). 결과는 끝(passed)에 YR_LOG 로 냅니다(android 는 logcat 태그 yerm):
//   update(재기·놓기)·buildDrawList·record(Renderer::record, 그리기 호출을 기록하는 CPU 시간)의 중앙값·최소(ms), 항목·줄·그리기 수, tick 간격.
#include "yr_gputest.h"
#include "yr_gputest_ui_yrpack.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 40;
        constexpr uint32_t WARM = 5;

        double median(Array<double> v) {
            if (v.empty()) { return 0; }
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }
        double minimum(const Array<double>& v) { return v.empty() ? 0 : *std::min_element(v.begin(), v.end()); }

        class UiPerfBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~UiPerfBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                width = float(pass.width());
                height = float(pass.height());
                if (!renderer.create()) { YR_LOG("[uiperf] renderer\n"); return false; }
                const char* countText = std::getenv("YR_UIPERF_COUNT");
                const long requested = countText ? std::strtol(countText, nullptr, 10) : 10000;
                count = uint32_t(std::clamp(requested, 1L, 200000L));
                // 줄 R × 칸 C: 칸이 줄의 약 2 배(가로 화면).
                cols = std::max(1u, uint32_t(std::lround(std::sqrt(double(count) * 2.0))));
                rows = (count + cols - 1) / cols;
                if (!loadDocument()) { return false; }
                if (root.build(document) != ui::Root::Result::OK) { YR_LOG("[uiperf] build\n"); return false; }
                root.setTarget(ui::Rect{ 0, 0, width, height });
                target.setRecorder(this);
                YR_LOG("[uiperf] %ux%u, leaves %u (%u rows x %u), backend record on the tick thread\n", pass.width(), pass.height(), rows * cols, rows, cols);
                return true;
            }

            void update(uint32_t frame) override {
                const auto now = std::chrono::steady_clock::now();
                const uint32_t phase = (frame - 1) / PHASE;   // 0 그대로, 1 다시 놓기(묶음), 2 다시 놓기(묶음 끔), 3 끝
                const bool counted = phase < 3 && (frame - 1) % PHASE >= WARM;
                if (counted && frame > 1) { ticks[phase].pushBack(std::chrono::duration<double, std::milli>(now - last).count()); }
                last = now;
                if (phase >= 3) { return; }
                renderer.setBatching(phase != 2);
                if (phase > 0) { root.setTarget(ui::Rect{ 0, 0, width - float(frame & 1), height }); }

                const auto t0 = std::chrono::steady_clock::now();
                root.update();
                const auto t1 = std::chrono::steady_clock::now();
                root.buildDrawList(&list);
                const auto t2 = std::chrono::steady_clock::now();
                recording = counted;
                if (counted) {
                    updateMs[phase].pushBack(std::chrono::duration<double, std::milli>(t1 - t0).count());
                    buildMs[phase].pushBack(std::chrono::duration<double, std::milli>(t2 - t1).count());
                    items[phase] = list.itemCount();
                    runs[phase] = list.runCount();
                }
                currentPhase = phase;
            }

            void record(RenderPass& pass) override {
                const auto t0 = std::chrono::steady_clock::now();
                renderer.record(pass, list);
                const auto t1 = std::chrono::steady_clock::now();
                if (recording && currentPhase < 3) {
                    recordMs[currentPhase].pushBack(std::chrono::duration<double, std::milli>(t1 - t0).count());
                    draws[currentPhase] = renderer.lastDrawCount();
                }
            }

            bool passed() const override {
                const char* names[3] = { "static (reuse)", "relayout, batched", "relayout, per item" };
                for (int p = 0; p < 3; ++p) {
                    YR_LOG("[uiperf] %-18s update %.3f/%.3f  build %.3f/%.3f  record %.3f/%.3f ms (median/min)  items %u runs %u draws %u  tick %.3f/%.3f ms\n",
                        names[p], median(updateMs[p].clone()), minimum(updateMs[p]), median(buildMs[p].clone()), minimum(buildMs[p]), median(recordMs[p].clone()), minimum(recordMs[p]),
                        items[p], runs[p], draws[p], median(ticks[p].clone()), minimum(ticks[p]));
                }
                return true;
            }

        private:
            bool loadDocument() {
                static bool embedAttached = false;   // 팩은 떼지 않으므로 한 번만(ui 블록과 같은 팩)
                if (!embedAttached) {
                    if (!attachAssetPack(yr_gputest_ui_yrpack, yr_gputest_ui_yrpack_size)) {
                        YR_LOG("[uiperf] attachAssetPack embed (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    embedAttached = true;
                }
                // 문서: 줄마다 clip, 잎마다 배경(색이 다름), 7 번째 잎마다 그림.
                String doc = "<ui>\n<box width=\"fill\" height=\"fill\" layout=\"column\">\n";
                const float cellW = std::max(1.0f, std::floor(width / float(cols))), cellH = std::max(1.0f, std::floor(height / float(rows)));
                char buf[256];
                uint32_t leaf = 0;
                for (uint32_t r = 0; r < rows; ++r) {
                    std::snprintf(buf, sizeof(buf), "<box layout=\"row\" clip=\"true\" height=\"%.0f\">\n", cellH);
                    doc += buf;
                    for (uint32_t c = 0; c < cols && leaf < rows * cols; ++c, ++leaf) {
                        const uint32_t rgb = (leaf * 2654435761u) & 0xFFFFFFu;
                        std::snprintf(buf, sizeof(buf), "<box width=\"%.0f\" height=\"fill\" margin=\"0.5\" background=\"#%06x\"%s/>\n", cellW - 1, rgb,
                            leaf % 7 == 6 ? " image=\"up/atlas#icon\"" : "");
                        doc += buf;
                    }
                    doc += "</box>\n";
                }
                doc += "</box>\n</ui>\n";
                static const char* const ATLAS_TEXT =
                    "<atlas texture=\"u/atlas.tex\">\n"
                    "  <region name=\"icon\" rect=\"32 0 16 16\"/>\n"
                    "</atlas>\n";
                // 묶음 "up"(성분 수마다 다른 문서라 경로에 수를 넣음), 압축 안 함 영역 하나. 팩은 떼지 않으므로 프로그램 끝까지 둡니다.
                static Array<Array<uint8_t>> packs;
                packs.emplaceBack();
                Array<uint8_t>& pack = packs.back();
                std::snprintf(buf, sizeof(buf), "up/doc%u", count);
                const String docPath = buf;
                const char* paths[2] = { docPath.cStr(), "up/atlas" };
                const AssetType types[2] = { AssetType::UI_DOCUMENT, AssetType::UI_ATLAS };
                const String texts[2] = { doc.clone(), ATLAS_TEXT };
                String chars("up", 3);   // 묶음 이름 "up" + NUL
                uint32_t pathAt[2];
                for (int i = 0; i < 2; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.pushBack('\0'); }
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 2 * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                const size_t raw = texts[0].size() + texts[1].size();
                pack.assign(dataAt + raw, 0);
                PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack.size(), 1, 1, 2, uint32_t(chars.size()) };
                PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = sizeof(h);
                std::memcpy(pack.data(), &h, sizeof(h));
                std::memcpy(pack.data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                std::memcpy(pack.data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                uint64_t off = 0;
                for (int i = 0; i < 2; ++i) {
                    const PackEntry e{ types[i], pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, texts[i].size() };
                    std::memcpy(pack.data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack.data() + dataAt + off, texts[i].data(), texts[i].size());
                    off += texts[i].size();
                }
                std::memcpy(pack.data() + at, chars.data(), chars.size());
                if (!attachAssetPack(pack.data(), pack.size())) {
                    YR_LOG("[uiperf] attachAssetPack text (reason %u)\n", unsigned(lastAssetReason()));
                    return false;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<Texture>();
                assets.addLoader<ui::Atlas>();
                assets.addLoader<ui::StyleSheet>();
                assets.addLoader<ui::Document>();
                AssetReceipt<ui::Document> slot;
                const auto t0 = std::chrono::steady_clock::now();
                assets.order<ui::Document>(docPath.cStr(), &slot);
                assets.wait(slot.order());
                if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                    YR_LOG("[uiperf] document: result %u detail %u\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                const auto t1 = std::chrono::steady_clock::now();
                document = slot.ref();
                YR_LOG("[uiperf] document %zu bytes loaded in %.1f ms\n", doc.size(), std::chrono::duration<double, std::milli>(t1 - t0).count());
                return true;
            }

            PassGraph* node = nullptr;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Root root;
            AssetRef<ui::Document> document;
            float width = 0, height = 0;
            uint32_t count = 0, rows = 0, cols = 0;
            uint32_t currentPhase = 0;
            bool recording = false;
            std::chrono::steady_clock::time_point last;
            Array<double> updateMs[3], buildMs[3], recordMs[3], ticks[3];
            uint32_t items[3] = {}, runs[3] = {}, draws[3] = {};
        };
    }

    GpuTestBlock* createUiPerfBlock() { return new UiPerfBlock(); }
}
