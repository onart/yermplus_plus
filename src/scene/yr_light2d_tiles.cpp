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

    float detail::ShadowAtlas2D::allocate(const Request* in, uint32_t count, uint32_t budget, uint32_t minA, uint32_t minD, Result* out) {
        Array<uint8_t> live;
        live.resize(count);
        auto lowA = [&](uint32_t i) { return yr::min(minA, in[i].angles); };
        auto lowD = [&](uint32_t i) { uint32_t d = yr::min(minD, in[i].dists); return d + (d & 1u); };
        auto atScale = [&](uint32_t i, float s, uint32_t* a, uint32_t* d) {
            *a = yr::max(uint32_t(std::ceil(float(in[i].angles) * s)), lowA(i));
            uint32_t dd = yr::max(uint32_t(std::ceil(float(in[i].dists) * s)), lowD(i));
            dd += dd & 1u;
            *d = yr::min(dd, in[i].dists + (in[i].dists & 1u));
            *a = yr::min(*a, in[i].angles);
        };
        auto total = [&](float s) {
            uint64_t sum = 0;
            for (uint32_t i = 0; i < count; ++i) {
                if (!live[i]) { continue; }
                uint32_t a, d;
                atScale(i, s, &a, &d);
                sum += uint64_t(a) * d;
            }
            return sum;
        };
        for (uint32_t i = 0; i < count; ++i) { live[i] = 1; }
        // 2. 최소로도 넘치면 중요도 낮은 것부터(같으면 뒤 차례부터) 끔.
        uint64_t minSum = 0;
        for (uint32_t i = 0; i < count; ++i) { minSum += uint64_t(lowA(i)) * lowD(i); }
        while (minSum > budget) {
            uint32_t victim = UINT32_MAX;
            for (uint32_t i = 0; i < count; ++i) {
                if (!live[i]) { continue; }
                if (victim == UINT32_MAX || in[i].importance < in[victim].importance ||
                    (in[i].importance == in[victim].importance && i > victim)) { victim = i; }
            }
            if (victim == UINT32_MAX) { break; }
            live[victim] = 0;
            minSum -= uint64_t(lowA(victim)) * lowD(victim);
        }
        // 3. 공통 배율.
        float s = 1.0f;
        if (total(1.0f) > budget) {
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 32; ++it) {
                const float mid = 0.5f * (lo + hi);
                if (total(mid) <= budget) { lo = mid; } else { hi = mid; }
            }
            s = lo;
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (!live[i]) { out[i] = { 0, 0 }; continue; }
            atScale(i, s, &out[i].angles, &out[i].dists);
        }
        return s;
    }
}
