#include "yr_cluster.h"

#include "../core/yr_log.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>

namespace yr {

    namespace {
        // 경계 여유(머리말 "보수성"): ndc 단위, 깊이는 상대.
        constexpr float NDC_MARGIN = 1e-4f;
        constexpr float DEPTH_MARGIN = 1e-4f;
        // 구·평면 거리의 부동소수 여유(구 중심 크기·반지름에 비례).
        constexpr float DISTANCE_MARGIN = 1e-5f;
    }

    bool LightClusterBuilder::setGrid(uint32_t columns, uint32_t rows, uint32_t slices, float scaleX, float scaleY, float depthNear, float depthFar) {
        if (columns == 0 || rows == 0 || slices == 0 || uint64_t(columns) * rows * slices > MAX_CLUSTERS) {
            YR_DEBUG_ALERT("LightClusterBuilder::setGrid: 격자 수가 잘못됨", columns, rows, slices);
            return false;
        }
        if (!(scaleX > float(columns - 1) && scaleX <= float(columns)) || !(scaleY > float(rows - 1) && scaleY <= float(rows))) {
            YR_DEBUG_ALERT("LightClusterBuilder::setGrid: 타일 배율이 (수 - 1, 수] 밖", scaleX, scaleY);
            return false;
        }
        if (!(depthNear > 0.0f) || !(depthFar > depthNear) || !std::isfinite(depthFar)) {
            YR_DEBUG_ALERT("LightClusterBuilder::setGrid: 깊이 범위가 잘못됨", depthNear, depthFar);
            return false;
        }
        nx = columns; ny = rows; nz = slices;
        sx = scaleX; sy = scaleY;
        zNear = depthNear; zFar = depthFar;
        gridSet = true;
        dirty = true;
        return true;
    }

    bool LightClusterBuilder::setProjection(const cmat4& proj) {
        for (int i = 0; i < 16; ++i) {
            if (!std::isfinite(proj.entry[i])) { YR_DEBUG_ALERT("LightClusterBuilder::setProjection: 유한하지 않은 성분", i); return false; }
        }
        // 경계 평면 (rowX − X·rowW) 의 xyz 가 어느 X 에서도 0 이 아니어야 합니다. 0 이 되는 것은 rowX(rowY) 의 xyz 가 0 이거나
        // rowW 의 xyz 와 평행할 때뿐이라 그것을 봅니다.
        const float rx[3] = { proj.entry[0], proj.entry[4], proj.entry[8] };
        const float ry[3] = { proj.entry[1], proj.entry[5], proj.entry[9] };
        const float rw[3] = { proj.entry[3], proj.entry[7], proj.entry[11] };
        const auto crossLength = [](const float* a, const float* b) {
            const float cx = a[1] * b[2] - a[2] * b[1], cy = a[2] * b[0] - a[0] * b[2], cz = a[0] * b[1] - a[1] * b[0];
            return std::sqrt(cx * cx + cy * cy + cz * cz);
        };
        const float lx = std::sqrt(rx[0] * rx[0] + rx[1] * rx[1] + rx[2] * rx[2]);
        const float ly = std::sqrt(ry[0] * ry[0] + ry[1] * ry[1] + ry[2] * ry[2]);
        const float lw = std::sqrt(rw[0] * rw[0] + rw[1] * rw[1] + rw[2] * rw[2]);
        const bool degenerateX = lx == 0.0f || (lw > 0.0f && crossLength(rx, rw) <= 1e-6f * lx * lw);
        const bool degenerateY = ly == 0.0f || (lw > 0.0f && crossLength(ry, rw) <= 1e-6f * ly * lw);
        if (degenerateX || degenerateY) { YR_DEBUG_ALERT("LightClusterBuilder::setProjection: 경계 평면이 퇴화함"); return false; }
        projection = proj;
        projectionSet = true;
        dirty = true;
        return true;
    }

    uint32_t LightClusterBuilder::clusterIndex(const vec4& v) const {
        if (!isReady()) { return 0; }
        const float* e = projection.entry;
        const float w = e[3] * v.x + e[7] * v.y + e[11] * v.z + e[15];
        const float ndcX = (e[0] * v.x + e[4] * v.y + e[8] * v.z + e[12]) / w;
        const float ndcY = (e[1] * v.x + e[5] * v.y + e[9] * v.z + e[13]) / w;
        const float a = float(nz) / std::log(zFar / zNear), b = -std::log(zNear) * a;
        float fx = std::floor((ndcX * 0.5f + 0.5f) * sx);
        float fy = std::floor((ndcY * 0.5f + 0.5f) * sy);
        float fz = std::floor(std::log(std::max(v.z, FLT_MIN)) * a + b);
        // NaN 은 0 으로(비교가 거짓).
        fx = fx >= 0.0f ? std::min(fx, float(nx - 1)) : 0.0f;
        fy = fy >= 0.0f ? std::min(fy, float(ny - 1)) : 0.0f;
        fz = fz >= 0.0f ? std::min(fz, float(nz - 1)) : 0.0f;
        return (uint32_t(fz) * ny + uint32_t(fy)) * nx + uint32_t(fx);
    }

    void LightClusterBuilder::prepare() {
        dirty = false;
        const float* e = projection.entry;
        const float rx[4] = { e[0], e[4], e[8], e[12] };
        const float ry[4] = { e[1], e[5], e[9], e[13] };
        const float rw[4] = { e[3], e[7], e[11], e[15] };

        // 경계 평면: ndc X 의 경계는 (row − X·rowW)·v = 0, 앞쪽(+)이 X 보다 큰 쪽(w > 0 에서). xyz 길이로 정규화합니다.
        const auto makePlane = [&](const float* row, float X) {
            Plane p{ row[0] - X * rw[0], row[1] - X * rw[1], row[2] - X * rw[2], row[3] - X * rw[3] };
            const float len = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            p.x /= len; p.y /= len; p.z /= len; p.w /= len;
            return p;
        };
        columnLo.assign(nx + 1, Plane{});
        columnHi.assign(nx + 1, Plane{});
        for (uint32_t b = 1; b < nx; ++b) {
            const float X = 2.0f * float(b) / sx - 1.0f;
            columnLo[b] = makePlane(rx, X - NDC_MARGIN);
            columnHi[b] = makePlane(rx, X + NDC_MARGIN);
        }
        rowLo.assign(ny + 1, Plane{});
        rowHi.assign(ny + 1, Plane{});
        for (uint32_t b = 1; b < ny; ++b) {
            const float Y = 2.0f * float(b) / sy - 1.0f;
            rowLo[b] = makePlane(ry, Y - NDC_MARGIN);
            rowHi[b] = makePlane(ry, Y + NDC_MARGIN);
        }

        // 조각 깊이 판. 경계 z_k = near · (far / near)^(k / 수).
        const float inf = std::numeric_limits<float>::infinity();
        sliceLo.assign(nz, -inf);
        sliceHi.assign(nz, inf);
        const double ratio = double(zFar) / double(zNear);
        for (uint32_t k = 1; k < nz; ++k) {
            const double z = double(zNear) * std::pow(ratio, double(k) / double(nz));
            sliceLo[k] = float(z * (1.0 - DEPTH_MARGIN));
            sliceHi[k - 1] = float(z * (1.0 + DEPTH_MARGIN));
        }

        // 클러스터를 감싸는 구(스폿 원뿔 시험용). 투영의 w 행이 xy 를 보지 않고(원근: w = k·z, 직교: w = 상수) 판 안에서 w > 0 이면
        // 깊이 z 를 고정한 단면의 꼭짓점이 z 에 대해 일차라 클러스터는 꼭짓점 8 개의 볼록 껍질입니다. 아니면(일반 행렬) 무한으로 둡니다.
        // 바깥 열·행은 ndc ±(1 + 여유)까지입니다(픽셀은 뷰포트 안에만 있음).
        bounds.assign(size_t(nx) * ny * nz, vec4(0.0f, 0.0f, 0.0f, inf));
        const bool wOnlyZ = rw[0] == 0.0f && rw[1] == 0.0f;
        for (uint32_t k = 1; k + 1 < nz; ++k) {
            if (!wOnlyZ) { break; }
            const double zs[2] = { sliceLo[k], sliceHi[k] };
            bool positive = true;
            for (double z : zs) { positive = positive && rw[2] * z + rw[3] > 0.0; }
            if (!positive) { continue; }
            for (uint32_t j = 0; j < ny; ++j) {
                const double ys[2] = { j == 0 ? -1.0 - NDC_MARGIN : 2.0 * j / sy - 1.0 - NDC_MARGIN,
                                       j + 1 == ny ? 1.0 + NDC_MARGIN : 2.0 * (j + 1) / sy - 1.0 + NDC_MARGIN };
                for (uint32_t i = 0; i < nx; ++i) {
                    const double xs[2] = { i == 0 ? -1.0 - NDC_MARGIN : 2.0 * i / sx - 1.0 - NDC_MARGIN,
                                           i + 1 == nx ? 1.0 + NDC_MARGIN : 2.0 * (i + 1) / sx - 1.0 + NDC_MARGIN };
                    double corner[8][3];
                    bool ok = true;
                    int c = 0;
                    for (double z : zs) {
                        for (double Y : ys) {
                            for (double X : xs) {
                                // (rx − X·rw)·(x, y, z, 1) = 0, (ry − Y·rw)·(x, y, z, 1) = 0 을 x·y 로 풉니다(rw 의 xy 는 0).
                                const double a00 = rx[0], a01 = rx[1], a10 = ry[0], a11 = ry[1];
                                const double wz = rw[2] * z + rw[3];
                                const double b0 = X * wz - rx[2] * z - rx[3];
                                const double b1 = Y * wz - ry[2] * z - ry[3];
                                const double det = a00 * a11 - a01 * a10;
                                if (std::fabs(det) < 1e-30) { ok = false; break; }
                                corner[c][0] = (b0 * a11 - a01 * b1) / det;
                                corner[c][1] = (a00 * b1 - b0 * a10) / det;
                                corner[c][2] = z;
                                ++c;
                            }
                            if (!ok) { break; }
                        }
                        if (!ok) { break; }
                    }
                    if (!ok) { continue; }
                    double lo[3] = { corner[0][0], corner[0][1], corner[0][2] }, hi[3] = { lo[0], lo[1], lo[2] };
                    for (int q = 1; q < 8; ++q) {
                        for (int d = 0; d < 3; ++d) { lo[d] = std::min(lo[d], corner[q][d]); hi[d] = std::max(hi[d], corner[q][d]); }
                    }
                    const double m[3] = { (lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5, (lo[2] + hi[2]) * 0.5 };
                    double r2 = 0.0;
                    for (int q = 0; q < 8; ++q) {
                        const double dx = corner[q][0] - m[0], dy = corner[q][1] - m[1], dz = corner[q][2] - m[2];
                        r2 = std::max(r2, dx * dx + dy * dy + dz * dz);
                    }
                    bounds[(size_t(k) * ny + j) * nx + i] = vec4(float(m[0]), float(m[1]), float(m[2]), float(std::sqrt(r2) * (1.0 + 1e-5)) + 1e-6f);
                }
            }
        }
    }

    uint32_t LightClusterBuilder::build(const cmat4& view, const SceneLightData* lights, uint32_t count, uint32_t clusterMax, std::vector<uint32_t>* out) {
        SceneClusterHeader h{};
        if (!isReady() || clusterMax == 0) {
            YR_DEBUG_ALERT("LightClusterBuilder::build: 준비 전이거나 클러스터 상한이 0", isReady(), clusterMax);
            count = 0;
        }
        if (isReady() && dirty) { prepare(); }
        const uint32_t clusters = isReady() ? nx * ny * nz : 0;
        if (isReady()) {
            const float* e = projection.entry;
            const float a = float(nz) / std::log(zFar / zNear);
            h.grid = uvec4(nx, ny, nz, count);
            h.scale = vec4(sx, sy, a, -std::log(zNear) * a);
            h.rowX = vec4(e[0], e[4], e[8], e[12]);
            h.rowY = vec4(e[1], e[5], e[9], e[13]);
            h.rowW = vec4(e[3], e[7], e[11], e[15]);
        }

        // 1. (클러스터, 빛) 쌍을 받은 순서로 모읍니다. 클러스터마다 clusterMax 개까지.
        counts.assign(clusters, 0);
        pairs.clear();
        const float* v = view.entry;
        for (uint32_t li = 0; li < count; ++li) {
            const SceneLightData& d = lights[li];
            const uint32_t type = d.directionType.w == float(static_cast<uint32_t>(LightType::POINT)) ? 1u
                : d.directionType.w == float(static_cast<uint32_t>(LightType::SPOT)) ? 2u : 0u;
            const float range = d.positionRange.w;
            if (type == 0 || !(range > 0.0f) || !std::isfinite(range)) { continue; }   // 방향광·잘못된 범위
            const float px = d.positionRange.x, py = d.positionRange.y, pz = d.positionRange.z;
            const vec4 apex(v[0] * px + v[4] * py + v[8] * pz + v[12], v[1] * px + v[5] * py + v[9] * pz + v[13],
                            v[2] * px + v[6] * py + v[10] * pz + v[14], 0.0f);
            const float dx = d.directionType.x, dy = d.directionType.y, dz = d.directionType.z;
            const vec4 axis(v[0] * dx + v[4] * dy + v[8] * dz, v[1] * dx + v[5] * dy + v[9] * dz, v[2] * dx + v[6] * dy + v[10] * dz, 0.0f);
            // 구: 점광은 범위 구, 스폿은 원뿔을 감싼 구(씬의 컬링 구와 같은 식, yr_scene.cpp writeLight).
            float cx = apex.x, cy = apex.y, cz = apex.z, r = range;
            const float cosOuter = d.spot.y;
            const bool cone = type == 2 && cosOuter > 0.0f;
            const float sinOuter = std::sqrt(std::max(0.0f, 1.0f - cosOuter * cosOuter));
            if (type == 2) {
                float t;
                if (cosOuter >= 0.70710678f) { t = range / (2.0f * cosOuter); r = t; }
                else { t = range * cosOuter; r = range * sinOuter; }
                cx += axis.x * t; cy += axis.y * t; cz += axis.z * t;
            }
            if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) || !std::isfinite(r)) { continue; }

            // 조각 범위: 구의 깊이 끝을 식으로 고르고 하나씩 넓힌 뒤 판마다 확인합니다.
            const float a = h.scale.z, b = h.scale.w;
            const auto sliceOf = [&](float z) {
                const float f = std::floor(std::log(std::max(z, FLT_MIN)) * a + b);
                return f >= 0.0f ? uint32_t(std::min(f, float(nz - 1))) : 0u;
            };
            const uint32_t k0 = sliceOf(cz - r) > 0 ? sliceOf(cz - r) - 1 : 0;
            const uint32_t k1 = std::min(sliceOf(cz + r) + 1, nz - 1);
            for (uint32_t k = k0; k <= k1; ++k) {
                // 판으로 자른 구: 중심 깊이가 판 밖이면 가까운 판 면 위의 원을 담는 구(반지름 √(r² − 거리²)).
                const float zc = std::min(std::max(cz, sliceLo[k]), sliceHi[k]);
                const float gap = zc - cz;
                const float r2 = r * r - gap * gap;
                if (r2 < 0.0f) { continue; }
                const float rk = std::sqrt(r2);
                const float margin = DISTANCE_MARGIN * (std::fabs(cx) + std::fabs(cy) + std::fabs(zc) + r);
                const float rr = rk + margin;
                passColumns.clear();
                for (uint32_t i = 0; i < nx; ++i) {
                    if (i > 0) {
                        const Plane& p = columnLo[i];
                        if (p.x * cx + p.y * cy + p.z * zc + p.w < -rr) { continue; }
                    }
                    if (i + 1 < nx) {
                        const Plane& p = columnHi[i + 1];
                        if (p.x * cx + p.y * cy + p.z * zc + p.w > rr) { continue; }
                    }
                    passColumns.push_back(i);
                }
                if (passColumns.empty()) { continue; }
                passRows.clear();
                for (uint32_t j = 0; j < ny; ++j) {
                    if (j > 0) {
                        const Plane& p = rowLo[j];
                        if (p.x * cx + p.y * cy + p.z * zc + p.w < -rr) { continue; }
                    }
                    if (j + 1 < ny) {
                        const Plane& p = rowHi[j + 1];
                        if (p.x * cx + p.y * cy + p.z * zc + p.w > rr) { continue; }
                    }
                    passRows.push_back(j);
                }
                for (uint32_t j : passRows) {
                    for (uint32_t i : passColumns) {
                        const uint32_t c = (k * ny + j) * nx + i;
                        if (counts[c] >= clusterMax) { continue; }
                        if (cone) {
                            // 원뿔 대 클러스터 구(Wronski 2016): 축에 수직인 가장 가까운 거리, 앞(범위 너머)·뒤(꼭짓점 뒤).
                            const vec4& s = bounds[c];
                            if (std::isfinite(s.w)) {
                                const float vx = s.x - apex.x, vy = s.y - apex.y, vz = s.z - apex.z;
                                const float lenSq = vx * vx + vy * vy + vz * vz;
                                const float along = vx * axis.x + vy * axis.y + vz * axis.z;
                                const float closest = cosOuter * std::sqrt(std::max(lenSq - along * along, 0.0f)) - along * sinOuter;
                                const float sr = s.w + DISTANCE_MARGIN * (std::sqrt(lenSq) + s.w + range);
                                if (closest > sr || along > sr + range || along < -sr) { continue; }
                            }
                        }
                        ++counts[c];
                        pairs.push_back(c);
                        pairs.push_back(li);
                    }
                }
            }
        }

        // 2. 칸: 머리 + words(빛 배열, 클러스터 표, 번호 목록).
        const uint32_t lightWords = count * 16, tableWords = clusters * 2, indexWords = static_cast<uint32_t>(pairs.size() / 2);
        h.offsets = uvec4(0, lightWords, lightWords + tableWords, lightWords + tableWords + indexWords);
        out->resize(HEADER_WORDS + h.offsets.w);
        uint32_t* o = out->data();
        std::memcpy(o, &h, sizeof(h));
        uint32_t* words = o + HEADER_WORDS;
        if (count > 0) { std::memcpy(words, lights, sizeof(SceneLightData) * count); }
        uint32_t* table = words + h.offsets.y;
        uint32_t start = 0;
        for (uint32_t c = 0; c < clusters; ++c) {
            table[c * 2] = start;
            table[c * 2 + 1] = 0;   // 아래에서 채우며 셈
            start += counts[c];
        }
        uint32_t* list = words + h.offsets.z;
        for (size_t p = 0; p < pairs.size(); p += 2) {
            const uint32_t c = pairs[p];
            list[table[c * 2] + table[c * 2 + 1]++] = pairs[p + 1];
        }
        return HEADER_WORDS + h.offsets.w;
    }
}
