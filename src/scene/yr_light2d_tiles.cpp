// 2D 타일 광원 목록(detail::LightTiles2D, yr_light2d.h). 그래픽스에 기대지 않는 CPU 몫이라 따로 둡니다(unit/hl_tiles 가 이 파일만 짓고 봄).
#include "yr_light2d.h"
#include "../core/yr_algorithm.h"

#include <cmath>

namespace yr {
    // ================================================================ LightTiles2D

    uint32_t detail::LightTiles2D::build(const Circle* circles, uint32_t count, uint32_t tile, uint32_t columns, uint32_t rows, Array<uint32_t>* out) {
        out->clear();
        if (columns == 0 || rows == 0 || tile == 0) { return 0; }
        const uint32_t tileCount = columns * rows;
        counts.resize(tileCount);
        yr::fill(counts.begin(), counts.end(), 0u);
        pairs.clear();
        const float t = float(tile);
        for (uint32_t i = 0; i < count; ++i) {
            const Circle& c = circles[i];
            if (!(c.r >= 0.0f) || !std::isfinite(c.r) || !std::isfinite(c.x) || !std::isfinite(c.y)) { continue; }
            // 감싸는 사각의 타일 범위(격자 밖은 자름).
            const float x0 = std::floor((c.x - c.r) / t), x1 = std::floor((c.x + c.r) / t);
            const float y0 = std::floor((c.y - c.r) / t), y1 = std::floor((c.y + c.r) / t);
            if (x1 < 0.0f || y1 < 0.0f || x0 >= float(columns) || y0 >= float(rows)) { continue; }
            const uint32_t cx0 = uint32_t(yr::max(x0, 0.0f)), cx1 = uint32_t(yr::min(x1, float(columns - 1)));
            const uint32_t cy0 = uint32_t(yr::max(y0, 0.0f)), cy1 = uint32_t(yr::min(y1, float(rows - 1)));
            const float r2 = c.r * c.r;
            for (uint32_t y = cy0; y <= cy1; ++y) {
                const float ty0 = float(y) * t, ty1 = ty0 + t;
                const float dy = c.y < ty0 ? ty0 - c.y : c.y > ty1 ? c.y - ty1 : 0.0f;
                for (uint32_t x = cx0; x <= cx1; ++x) {
                    const float tx0 = float(x) * t, tx1 = tx0 + t;
                    const float dx = c.x < tx0 ? tx0 - c.x : c.x > tx1 ? c.x - tx1 : 0.0f;
                    if (dx * dx + dy * dy > r2) { continue; }
                    const uint32_t k = y * columns + x;
                    ++counts[k];
                    pairs.pushBack(k);
                    pairs.pushBack(i);
                }
            }
        }
        // 타일 표(시작, 개수) + 목록. 쌍은 원 번호 순서로 들어왔으므로 타일마다 오름차순입니다.
        const uint32_t listStart = tileCount * 2;
        out->resize(listStart + uint32_t(pairs.size() / 2));
        uint32_t* w = out->data();
        uint32_t start = 0;
        for (uint32_t k = 0; k < tileCount; ++k) {
            w[k * 2] = start;
            w[k * 2 + 1] = 0;
            start += counts[k];
        }
        for (size_t p = 0; p < pairs.size(); p += 2) {
            const uint32_t k = pairs[p];
            w[listStart + w[k * 2] + w[k * 2 + 1]] = pairs[p + 1];
            ++w[k * 2 + 1];
        }
        return uint32_t(out->size());
    }
}
