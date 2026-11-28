// 2D 높이 라이팅 HLa(spec-32)의 CPU 몫 단위 시험. GPU 없음 — src/scene/yr_light2d_tiles.cpp 와 헤더의 인라인만 짓습니다.
// 본 것:
//   타일 목록(detail::LightTiles2D::build): 무작위 원 묶음을 단순 전수 검사(타일 사각과 원의 최단 거리 ≤ 반지름)와 대조, 목록이 원 번호
//     오름차순, 격자 밖 원·음수·유한하지 않은 반지름은 빠짐, 빈 격자.
//   여유 띠 오프셋(detail::heightMarginOffset): 화면 + 2 × round(화면 × m) 크기에서 round(화면 × m) 가 나옴, 0 띠.
//   광원 setter·등록 기록은 엔진 씬과 함께 돌아야 해(가짜 백엔드가 yr_scene.cpp 를 다 못 덮음) gpu/hl_lit 의 setup 검사가 봅니다.
#include "../../../src/scene/yr_light2d.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b, float e = 1e-5f) { return std::fabs(a - b) <= e; }

    uint32_t rng = 12345u;
    float frand(float lo, float hi) {
        rng = rng * 1664525u + 1013904223u;
        return lo + (hi - lo) * float(rng >> 8) / float(1u << 24);
    }

    void tiles() {
        detail::LightTiles2D t;
        Array<uint32_t> out;
        // 빈 격자
        const detail::LightTiles2D::Circle one[1] = { { 10, 10, 5 } };
        expect(t.build(one, 1, 16, 0, 4, &out) == 0 && out.empty(), "빈 격자");

        const uint32_t TILE = 16, COLS = 13, ROWS = 9;   // 208 × 144(끝 열·행이 덜 찬 화면이라도 격자는 이것)
        detail::LightTiles2D::Circle cs[64];
        for (uint32_t i = 0; i < 60; ++i) { cs[i] = { frand(-60, 270), frand(-60, 200), frand(0, 80) }; }
        cs[60] = { 100, 100, -1 };                 // 음수: 빠짐
        cs[61] = { 100, 100, INFINITY };           // 무한: 빠짐
        cs[62] = { -500, -500, 10 };               // 격자 밖
        cs[63] = { 50, 50, 0 };                    // 반지름 0: 점이 든 타일(경계면 이웃도)
        const uint32_t n = t.build(cs, 64, TILE, COLS, ROWS, &out);
        expect(n == out.size() && n >= COLS * ROWS * 2, "단어 수");
        bool same = true, sorted = true, bounded = true;
        uint32_t total = 0;
        for (uint32_t y = 0; y < ROWS; ++y) {
            for (uint32_t x = 0; x < COLS; ++x) {
                const uint32_t k = y * COLS + x;
                const uint32_t start = out[k * 2], count = out[k * 2 + 1];
                if (COLS * ROWS * 2 + start + count > n) { bounded = false; continue; }
                const uint32_t* list = out.data() + COLS * ROWS * 2 + start;
                for (uint32_t j = 1; j < count; ++j) { if (list[j - 1] >= list[j]) { sorted = false; } }
                // 전수 검사
                uint32_t want = 0;
                for (uint32_t i = 0; i < 64; ++i) {
                    const auto& c = cs[i];
                    if (!(c.r >= 0.0f) || !std::isfinite(c.r)) { continue; }
                    const float x0 = float(x * TILE), x1 = x0 + TILE, y0 = float(y * TILE), y1 = y0 + TILE;
                    const float dx = c.x < x0 ? x0 - c.x : c.x > x1 ? c.x - x1 : 0.0f;
                    const float dy = c.y < y0 ? y0 - c.y : c.y > y1 ? c.y - y1 : 0.0f;
                    if (dx * dx + dy * dy > c.r * c.r) { continue; }
                    bool found = false;
                    for (uint32_t j = 0; j < count; ++j) { if (list[j] == i) { found = true; } }
                    if (!found) { same = false; }
                    ++want;
                }
                if (want != count) { same = false; }
                total += count;
                for (uint32_t j = 0; j < count; ++j) { if (list[j] >= 60 && list[j] != 63) { same = false; } }
            }
        }
        expect(bounded, "표가 목록 안");
        expect(sorted, "목록 오름차순");
        expect(same, "전수 검사와 같음(빠질 것 빠짐)");
        expect(total == n - COLS * ROWS * 2, "목록 길이");
        std::printf("tiles: %u words, %u entries\n", n, total);
    }

    void margin() {
        expect(detail::heightMarginOffset(800, 0.125f) == 80 && detail::heightMarginOffset(450, 0.125f) == 45, "640×360 + 띠 → 80·45");
        for (uint32_t s : { 320u, 333u, 640u, 1280u, 1920u, 1080u, 7u }) {
            const uint32_t m = uint32_t(std::lround(double(s) * 0.125));
            if (detail::heightMarginOffset(s + 2 * m, 0.125f) != m) { std::printf("  margin %u → %u (want %u)\n", s, detail::heightMarginOffset(s + 2 * m, 0.125f), m); expect(false, "띠 왕복"); }
        }
        expect(detail::heightMarginOffset(640, 0.0f) == 0 && detail::heightMarginOffset(640, -1.0f) == 0, "띠 0");
    }

}

int main() {
    tiles();
    margin();
    if (failures) { std::printf("hl_tiles: %d failure(s)\n", failures); return 1; }
    std::printf("hl_tiles: ok\n");
    return 0;
}
