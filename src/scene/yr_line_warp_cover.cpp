// 비틀어 섞기 덮개(spec-47b MK1·MK2) — yr_line_warp_cover.h 머리말.
#include "yr_line_warp_cover.h"
#include "yr_warp_kernel.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/line_warp_cover_clear_comp_yrsh.h"
#include "scene/line_warp_cover_cross_comp_yrsh.h"
#include "scene/line_warp_cover_scan_comp_yrsh.h"
#include "scene/line_warp_cover_jacobian_comp_yrsh.h"
#include "scene/line_warp_cover_blur_comp_yrsh.h"

#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        // 셰이더 push 상수(line_warp_cover_*.comp 의 Push 와 같은 배치, 64 바이트).
        struct CoverPush {
            int32_t a[4];
            int32_t b[4];
            float c[4];
            float d[4];
        };
        constexpr uint32_t SEGMENT_WORDS = 8;
        constexpr uint32_t MAX_SEGMENTS = 1u << 20;
    }

    LineWarpCover::LineWarpCover() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("line_warp_cover");
    }

    LineWarpCover::~LineWarpCover() = default;

    bool LineWarpCover::create() {
        if (isCreated()) { return true; }
        if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) { return false; }
        const uint8_t* const code[5] = { line_warp_cover_clear_comp_yrsh, line_warp_cover_cross_comp_yrsh, line_warp_cover_scan_comp_yrsh,
                                         line_warp_cover_jacobian_comp_yrsh, line_warp_cover_blur_comp_yrsh };
        const size_t size[5] = { line_warp_cover_clear_comp_yrsh_size, line_warp_cover_cross_comp_yrsh_size, line_warp_cover_scan_comp_yrsh_size,
                                 line_warp_cover_jacobian_comp_yrsh_size, line_warp_cover_blur_comp_yrsh_size };
        ShaderModule modules[5];
        ComputePipeline pipelines[5];
        bool ok = true;
        for (int i = 0; i < 5 && ok; ++i) {
            ShaderModuleCreationOptions so{ code[i], size[i] };
            modules[i] = Graphics::createShaderModule(so);
            ComputePipelineCreationOptions cp;
            cp.computeShader = &modules[i];
            pipelines[i] = modules[i] ? Graphics::createComputePipeline(cp) : ComputePipeline();
            ok = static_cast<bool>(pipelines[i]);
        }
        if (!ok) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LineWarpCover::create: 컴퓨트 셰이더·파이프라인", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        clearShader = modules[0]; crossShader = modules[1]; scanShader = modules[2];
        clearPipeline = pipelines[0]; crossPipeline = pipelines[1]; scanPipeline = pipelines[2];
        jacobianShader = modules[3]; blurShader = modules[4];
        jacobianPipeline = pipelines[3]; blurPipeline = pipelines[4];
        created = true;
        return true;
    }

    bool LineWarpCover::setInput(const LineWarpCoverInput& in) {
        if (!isCreated()) { YR_DEBUG_ALERT("LineWarpCover::setInput: 만들기 전"); return false; }
        running = false;
        if (in.width == 0 || in.height == 0) {
            clearCover = crossSegments = crossCover = scanCover = ShaderResourceSet();
            jacobianField = jacobianCover = jacobianParams = blurCover = blurParams = ShaderResourceSet();
            cover = segments = slotParams = field = StorageBuffer();
            width = height = segmentCapacity = segmentCount = slots = 0;
            return true;
        }
        bool ok = in.width <= 65535u && in.height <= 65535u && (in.vertexCount == 0 || in.vertices) && (in.lineCount == 0 || in.lines)
                  && in.regionCount <= MAX_REGIONS && (in.regionCount == 0 || in.regions);
        for (uint32_t l = 0; l < in.lineCount && ok; ++l) { ok = uint64_t(in.lines[l].first) + in.lines[l].count <= in.vertexCount; }
        for (uint32_t r = 0; r < in.regionCount && ok; ++r) { ok = uint64_t(in.regions[r].firstLine) + in.regions[r].lineCount <= in.lineCount; }
        for (uint32_t v = 0; v < in.vertexCount && ok; ++v) { ok = std::isfinite(in.vertices[v].x) && std::isfinite(in.vertices[v].y); }
        ok = ok && (in.flatCount == 0 || in.flats) && (!in.field || (in.slots >= 1 && in.slots <= MAX_SLOTS)) && in.baseSlot < int32_t(MAX_SLOTS);
        for (uint32_t f = 0; f < in.flatCount && ok; ++f) { ok = in.flats[f].line < in.lineCount && in.flats[f].slot < MAX_SLOTS; }
        for (uint32_t s = 0; s < in.slots && in.field && ok; ++s) {
            ok = (!in.threshold || (std::isfinite(in.threshold[s]) && in.threshold[s] >= 0.0f)) && (!in.blur || (std::isfinite(in.blur[s]) && in.blur[s] >= 0.0f));
        }
        if (!ok) {
            YR_DEBUG_ALERT("LineWarpCover::setInput: 입력이 맞지 않음", in.width, in.height, in.regionCount);
            return false;
        }

        // 선분 표: 영역마다 경계 고리(면 0, 비트 = 영역), 그다음 납작 폐선(면 1·2, 비트 = 칸)을 닫힌 것으로(가로 선분은 행을 가로지르지 않아 뺌).
        // 고리 k: k < 영역 고리 수면 영역 고리, 아니면 납작 폐선.
        staging.clear();
        uint32_t count = 0;
        uint32_t regionLoops = 0;
        for (uint32_t r = 0; r < in.regionCount; ++r) { regionLoops += in.regions[r].lineCount; }
        uint32_t region = 0, regionLine = 0;
        for (uint32_t k = 0; k < regionLoops + in.flatCount; ++k) {
            uint32_t l = 0, bitIndex = 0, plane = 0;
            if (k < regionLoops) {
                while (regionLine >= in.regions[region].lineCount) { ++region; regionLine = 0; }
                l = in.regions[region].firstLine + regionLine;
                bitIndex = region;
                ++regionLine;
            }
            else {
                const LineWarpCoverFlat& flat = in.flats[k - regionLoops];
                l = flat.line;
                bitIndex = flat.slot;
                plane = flat.flatA ? 1u : 2u;
            }
            {
                const LineFillLine& line = in.lines[l];
                if (line.count < 2) { continue; }
                for (uint32_t s = 0; s < line.count; ++s) {
                    const LineFillVertex& va = in.vertices[line.first + s];
                    const LineFillVertex& vb = in.vertices[line.first + (s + 1) % line.count];
                    if (va.y == vb.y) { continue; }
                    if (count >= MAX_SEGMENTS) {
                        YR_DEBUG_ALERT("LineWarpCover::setInput: 선분이 너무 많음", count);
                        return false;
                    }
                    const float ends[4] = { va.x, va.y, vb.x, vb.y };
                    uint32_t row[SEGMENT_WORDS] = { 0, 0, 0, 0, bitIndex, plane, 0, 0 };
                    std::memcpy(row, ends, sizeof(ends));
                    for (uint32_t i = 0; i < SEGMENT_WORDS; ++i) { staging.pushBack(row[i]); }
                    ++count;
                }
            }
        }

        const uint64_t coverBytes = uint64_t(in.width) * in.height * 4 * PLANES;
        if (coverBytes > Graphics::limits().maxStorageBufferBinding || coverBytes > UINT32_MAX) {
            YR_DEBUG_ALERT("LineWarpCover::setInput: 덮개가 장치 한도를 넘음", static_cast<unsigned long long>(coverBytes));
            return false;
        }
        if (!cover || in.width != width || in.height != height) {
            clearCover = crossCover = scanCover = jacobianCover = blurCover = jacobianField = ShaderResourceSet();
            cover = field = StorageBuffer();
            width = height = 0;
            StorageBufferCreationOptions bo;
            bo.writable = true;
            bo.fixed = true;
            bo.size = uint32_t(coverBytes);
            cover = Graphics::createStorageBuffer(bo);
            if (!cover) { return false; }
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { &cover };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            s.shader = &clearShader; s.set = 0; clearCover = Graphics::createShaderResourceSet(s);
            s.shader = &crossShader; s.set = 1; crossCover = Graphics::createShaderResourceSet(s);
            s.shader = &scanShader; s.set = 0; scanCover = Graphics::createShaderResourceSet(s);
            s.shader = &jacobianShader; s.set = 1; jacobianCover = Graphics::createShaderResourceSet(s);
            s.shader = &blurShader; s.set = 0; blurCover = Graphics::createShaderResourceSet(s);
            if (!clearCover || !crossCover || !scanCover || !jacobianCover || !blurCover) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineWarpCover::setInput: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                cover = StorageBuffer();
                return false;
            }
            width = in.width;
            height = in.height;
        }
        if (count > segmentCapacity || !segments) {
            uint32_t cap = segmentCapacity * 2;
            cap = cap > count ? cap : count;
            cap = cap > 64 ? cap : 64;
            crossSegments = ShaderResourceSet();
            segments = StorageBuffer();
            segmentCapacity = 0;
            StorageBufferCreationOptions bo;
            bo.size = cap * SEGMENT_WORDS * 4;
            bo.fixed = false;
            segments = Graphics::createStorageBuffer(bo);
            if (!segments) { return false; }
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { &segments };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            s.shader = &crossShader; s.set = 0; crossSegments = Graphics::createShaderResourceSet(s);
            if (!crossSegments) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineWarpCover::setInput: 선분 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                segments = StorageBuffer();
                return false;
            }
            segmentCapacity = cap;
        }
        if (count > 0 && !segments.update(staging.data(), 0, 0, count * SEGMENT_WORDS * 4)) { return false; }
        segmentCount = count;

        // 믿음(머리말 「믿음」): 칸 매개변수(처음 한 번 만듦) + 장 세트(장 핸들이 바뀌면).
        if (!slotParams) {
            StorageBufferCreationOptions bo;
            bo.size = MAX_SLOTS * 16;
            bo.fixed = false;
            slotParams = Graphics::createStorageBuffer(bo);
            if (!slotParams) { return false; }
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { &slotParams };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            s.shader = &jacobianShader; s.set = 2; jacobianParams = Graphics::createShaderResourceSet(s);
            s.shader = &blurShader; s.set = 1; blurParams = Graphics::createShaderResourceSet(s);
            if (!jacobianParams || !blurParams) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineWarpCover::setInput: 칸 매개변수 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                slotParams = StorageBuffer();
                return false;
            }
        }
        if (in.field.get() != field.get() || (in.field && !jacobianField)) {
            jacobianField = ShaderResourceSet();
            field = in.field;
            if (field) {
                ShaderResourceSetCreationOptions s;
                const StorageBuffer* one[1] = { &field };
                s.storageBuffers = one;
                s.storageBufferCount = 1;
                s.shader = &jacobianShader; s.set = 0; jacobianField = Graphics::createShaderResourceSet(s);
                if (!jacobianField) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineWarpCover::setInput: 장 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                    field = StorageBuffer();
                    return false;
                }
            }
        }
        slots = field ? in.slots : 0;
        baseSlot = in.baseSlot;
        if (slots > 0) {
            float params[MAX_SLOTS * 4] = {};
            for (uint32_t s = 0; s < slots; ++s) {
                params[s * 4] = in.threshold ? in.threshold[s] : DEFAULT_THRESHOLD;
                params[s * 4 + 1] = in.blur ? in.blur[s] : DEFAULT_BLUR;
            }
            if (!slotParams.update(params, 0, 0, slots * 16)) { return false; }
        }
        running = true;
        return true;
    }

    uint64_t LineWarpCover::memorySize() const noexcept {
        if (!cover) { return 0; }
        return uint64_t(width) * height * 4 * PLANES + uint64_t(segmentCapacity) * SEGMENT_WORDS * 4 + (slotParams ? MAX_SLOTS * 16 : 0);
    }

    void LineWarpCover::record(ComputePass& pass) {
        if (!running) { return; }
        CoverPush p{};
        p.a[0] = int32_t(width); p.a[1] = int32_t(height);
        pass.bindPipeline(clearPipeline);
        pass.bindSet(0, clearCover);
        pass.push(&p, sizeof(p));
        pass.dispatch((width + 7) / 8, (height + 7) / 8);
        if (segmentCount > 0) {
            pass.memoryBarrier();
            p.a[2] = int32_t(segmentCount);
            pass.bindPipeline(crossPipeline);
            pass.bindSet(0, crossSegments);
            pass.bindSet(1, crossCover);
            pass.push(&p, sizeof(p));
            pass.dispatch((segmentCount + 63) / 64, 1);
            pass.memoryBarrier();
            pass.bindPipeline(scanPipeline);
            pass.bindSet(0, scanCover);
            pass.push(&p, sizeof(p));
            pass.dispatch((height + 63) / 64, 1);
        }
        if (slots == 0) { return; }
        // 믿음: 야코비안 → 가로 흐림(면 3·4 → 5·6) → 세로 흐림(5·6 → 3·4).
        CoverPush q{};
        q.a[0] = int32_t(width); q.a[1] = int32_t(height); q.a[2] = baseSlot; q.a[3] = int32_t(slots);
        pass.memoryBarrier();
        pass.bindPipeline(jacobianPipeline);
        pass.bindSet(0, jacobianField);
        pass.bindSet(1, jacobianCover);
        pass.bindSet(2, jacobianParams);
        pass.push(&q, sizeof(q));
        pass.dispatch((width + 7) / 8, (height + 7) / 8);
        pass.bindPipeline(blurPipeline);
        pass.bindSet(0, blurCover);
        pass.bindSet(1, blurParams);
        for (int32_t direction = 0; direction < 2; ++direction) {
            pass.memoryBarrier();
            q.b[0] = direction;
            pass.push(&q, sizeof(q));
            pass.dispatch((width + 7) / 8, (height + 7) / 8);
        }
    }

    bool lineWarpBuild(const WarpKernel& kernel, uint32_t keyA, uint32_t keyB, float t, LineWarpBuild* out) {
        out->vertices.clear();
        out->lines.clear();
        out->units.clear();
        out->coverRegions.clear();
        out->flats.clear();
        out->threshold.clear();
        out->blur.clear();
        out->baseSlot = -1;
        const uint32_t keys = uint32_t(kernel.keys.size());
        if (keyA >= keys || keyB >= keys || keyA == keyB || !(t >= 0.0f && t <= 1.0f) || kernel.regions.size() > LineWarpCover::MAX_REGIONS) {
            YR_DEBUG_ALERT("lineWarpBuild: 키·t·영역 수가 맞지 않음", keyA, keyB, uint32_t(kernel.regions.size()));
            return false;
        }
        const uint32_t unitTotal = uint32_t(kernel.regions.size()) + (kernel.hasOuter ? 1u : 0u);
        for (uint32_t u = 0; u < unitTotal; ++u) {
            const bool outer = u == kernel.regions.size();
            const WarpKernelRegion& region = outer ? kernel.outer : kernel.regions[u];
            LineFillUnit unit;
            unit.firstLine = uint32_t(out->lines.size());
            // 두 번 훑음: BOUNDARY 먼저(덮개 영역), 그다음 나머지.
            uint32_t boundaries = 0;
            for (int pass = 0; pass < 2; ++pass) {
                for (uint32_t l = region.firstLine; l < region.firstLine + region.lineCount; ++l) {
                    const WarpKernelLine& kl = kernel.lines[l];
                    if ((kl.role == WarpKernelRole::BOUNDARY) != (pass == 0)) { continue; }
                    LineFillLine line;
                    line.first = uint32_t(out->vertices.size());
                    line.count = kl.count;
                    line.closed = kl.closed;
                    for (uint32_t i = 0; i < kl.count; ++i) {
                        const float* pt = &kernel.points[size_t(kl.firstPoint + i) * keys * 2];
                        const float ax = pt[keyA * 2], ay = pt[keyA * 2 + 1], bx = pt[keyB * 2], by = pt[keyB * 2 + 1];
                        LineFillVertex v;
                        v.x = ax + (bx - ax) * t;
                        v.y = ay + (by - ay) * t;
                        v.value[0] = ax;
                        v.value[1] = ay;
                        v.value[2] = bx;
                        v.value[3] = by;
                        out->vertices.pushBack(v);
                    }
                    // 넓이 없음 짝 폐선(머리말 「납작」): 활성 키 둘 중 하나만 납작할 때.
                    const bool flatA = ((kl.flatKeys >> keyA) & 1u) != 0u, flatB = ((kl.flatKeys >> keyB) & 1u) != 0u;
                    if (flatA != flatB && kl.count >= 3) {
                        LineWarpCoverFlat flat;
                        flat.line = uint32_t(out->lines.size());
                        flat.slot = u;
                        flat.flatA = flatA;
                        out->flats.pushBack(flat);
                    }
                    out->lines.pushBack(line);
                    if (pass == 0) { ++boundaries; }
                }
            }
            unit.lineCount = uint32_t(out->lines.size()) - unit.firstLine;
            out->units.pushBack(unit);
            const float th = region.blend.threshold >= 0.0f ? region.blend.threshold
                           : kernel.blend.threshold >= 0.0f ? kernel.blend.threshold : LineWarpCover::DEFAULT_THRESHOLD;
            const float bl = region.blend.blur >= 0.0f ? region.blend.blur : kernel.blend.blur >= 0.0f ? kernel.blend.blur : LineWarpCover::DEFAULT_BLUR;
            out->threshold.pushBack(th);
            out->blur.pushBack(bl);
            if (outer) { out->baseSlot = int32_t(u); }
            else {
                LineFillUnit cover;
                cover.firstLine = unit.firstLine;
                cover.lineCount = boundaries;
                out->coverRegions.pushBack(cover);
            }
        }
        return true;
    }
}
