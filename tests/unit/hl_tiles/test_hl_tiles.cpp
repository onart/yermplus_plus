// 2D 높이 라이팅 HLa(spec-32)의 CPU 몫 단위 시험. GPU 없음 — src/scene/yr_light2d_tiles.cpp 와 헤더의 인라인만 짓습니다.
// 본 것:
//   타일 목록(detail::LightTiles2D::build): 무작위 원 묶음을 단순 전수 검사(타일 사각과 원의 최단 거리 ≤ 반지름)와 대조, 목록이 원 번호
//     오름차순, 격자 밖 원·음수·유한하지 않은 반지름은 빠짐, 빈 격자.
//   그림자 배분(detail::ShadowAtlas2D::allocate, HLe): 예산 안이면 배율 1·원 해상도, 넘치면 합 ≤ 예산이고 s 를 조금 키우면 넘음(가장 큰 s),
//     최소 아래로 안 내림, 최소로도 넘치면 중요도 낮은 것·같으면 뒤 차례부터 끔, 같은 입력이면 같은 출력.
//   여유 띠 오프셋(detail::heightMarginOffset): 화면 + 2 × round(화면 × m) 크기에서 round(화면 × m) 가 나옴, 0 띠.
//   광원 setter·등록 기록은 엔진 씬과 함께 돌아야 해(가짜 백엔드가 yr_scene.cpp 를 다 못 덮음) gpu/hl_lit 의 setup 검사가 봅니다.
#include "../../../src/scene/yr_light2d.h"
#include "../../../src/core/yr_algorithm.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

namespace {
    uint64_t sumCells(const detail::ShadowAtlas2D::Result* r, uint32_t n) {
        uint64_t s = 0;
        for (uint32_t i = 0; i < n; ++i) { s += uint64_t(r[i].angles) * r[i].dists; }
        return s;
    }

    void allocation() {
        using A = detail::ShadowAtlas2D;
        const A::Request req[5] = { { 2000, 640, 5.0f }, { 900, 300, 1.0f }, { 600, 200, 3.0f }, { 40, 20, 2.0f }, { 1200, 400, 1.0f } };
        A::Result out[5], again[5];
        uint64_t full = 0;
        for (const auto& r : req) { full += uint64_t(r.angles) * r.dists; }
        // 예산 안
        float s = A::allocate(req, 5, uint32_t(full), 64, 32, out);
        bool same = s == 1.0f;
        for (uint32_t i = 0; i < 5; ++i) { same = same && out[i].angles == req[i].angles && out[i].dists == req[i].dists; }
        expect(same, "예산 안: 배율 1·원 해상도");
        // 넘침: 배율로
        const uint32_t budget = 1000000;
        s = A::allocate(req, 5, budget, 64, 32, out);
        bool okMin = true, even = true;
        for (uint32_t i = 0; i < 5; ++i) {
            okMin = okMin && out[i].angles >= yr::min(64u, req[i].angles) && out[i].dists >= yr::min(32u, req[i].dists) && out[i].angles <= req[i].angles;
            even = even && (out[i].dists & 1u) == 0;
        }
        expect(s < 1.0f && s > 0.0f && sumCells(out, 5) <= budget, "넘침: 합 ≤ 예산, 0 < s < 1");
        expect(okMin && even, "최소 아래로 안 내림·칸 짝수");
        // 가장 큰 s: s 를 1% 키워 같은 규칙으로 세면 넘음
        {
            const float s2 = s * 1.01f;
            uint64_t sum = 0;
            for (uint32_t i = 0; i < 5; ++i) {
                uint32_t a = yr::min(yr::max(uint32_t(std::ceil(float(req[i].angles) * s2)), yr::min(64u, req[i].angles)), req[i].angles);
                uint32_t d = yr::max(uint32_t(std::ceil(float(req[i].dists) * s2)), yr::min(32u, req[i].dists));
                d += d & 1u;
                d = yr::min(d, req[i].dists + (req[i].dists & 1u));
                sum += uint64_t(a) * d;
            }
            expect(sum > budget, "가장 큰 s(조금 키우면 넘음)");
        }
        expect(A::allocate(req, 5, budget, 64, 32, again) == s && std::memcmp(out, again, sizeof(out)) == 0, "결정적");
        // 최소로도 넘침: 최소 합 = 64·32 ×4 + 40·20 = 8992 → 예산 6000 이면 중요도 낮은 것부터(1.0 둘 중 뒤 차례 4 → 1 ...) 끔
        s = A::allocate(req, 5, 6000, 64, 32, out);
        expect(out[4].angles == 0 && out[1].angles == 0 && out[0].angles > 0 && out[2].angles > 0 && out[3].angles > 0 && sumCells(out, 5) <= 6000,
               "최소로도 넘침: 중요도 낮은 것(같으면 뒤 차례)부터 끔");
        std::printf("allocation: s %.4f\n", double(s));
    }
}

int main() {
    tiles();
    margin();
    allocation();
    if (failures) { std::printf("hl_tiles: %d failure(s)\n", failures); return 1; }
    std::printf("hl_tiles: ok\n");
    return 0;
}
