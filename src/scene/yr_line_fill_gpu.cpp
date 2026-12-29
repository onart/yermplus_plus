// 선 입력 조화 채우기 GPU 판(SI-H2·H3) — yr_line_fill_gpu.h 머리말.
#include "yr_line_fill_gpu.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/line_fill_clear_comp_yrsh.h"
#include "scene/line_fill_cut_comp_yrsh.h"
#include "scene/line_fill_assemble_comp_yrsh.h"
#include "scene/line_fill_smooth_comp_yrsh.h"
#include "scene/line_fill_restrict_comp_yrsh.h"
#include "scene/line_fill_prolong_comp_yrsh.h"
#include "scene/line_fill_coarse_comp_yrsh.h"
#include "scene/line_fill_weights_comp_yrsh.h"
#include "scene/line_fill_galerkin_comp_yrsh.h"
#include "scene/line_fill_small_comp_yrsh.h"
#include "scene/line_fill_copy_comp_yrsh.h"

#include <cmath>

namespace yr {
    namespace {
        // 셰이더 push 상수(line_fill_*.comp 의 Push 와 같은 배치, 64 바이트).
        struct LineFillPush {
            int32_t a[4];
            int32_t b[4];
            float c[4];
            float d[4];
        };
        constexpr uint32_t SEGMENT_FLOATS = 16;
    }

    LineFill::LineFill() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("linefill");
    }

    LineFill::~LineFill() = default;

    bool LineFill::create() {
        if (isCreated()) { return true; }
        if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) { return false; }
        const uint8_t* const code[11] = { line_fill_clear_comp_yrsh, line_fill_cut_comp_yrsh, line_fill_assemble_comp_yrsh, line_fill_smooth_comp_yrsh,
                                          line_fill_restrict_comp_yrsh, line_fill_prolong_comp_yrsh, line_fill_coarse_comp_yrsh, line_fill_copy_comp_yrsh,
                                          line_fill_weights_comp_yrsh, line_fill_galerkin_comp_yrsh, line_fill_small_comp_yrsh };
        const size_t size[11] = { line_fill_clear_comp_yrsh_size, line_fill_cut_comp_yrsh_size, line_fill_assemble_comp_yrsh_size, line_fill_smooth_comp_yrsh_size,
                                  line_fill_restrict_comp_yrsh_size, line_fill_prolong_comp_yrsh_size, line_fill_coarse_comp_yrsh_size, line_fill_copy_comp_yrsh_size,
                                  line_fill_weights_comp_yrsh_size, line_fill_galerkin_comp_yrsh_size, line_fill_small_comp_yrsh_size };
        ShaderModule modules[11];
        ComputePipeline pipelines[11];
        bool ok = true;
        for (int i = 0; i < 11 && ok; ++i) {
            ShaderModuleCreationOptions so{ code[i], size[i] };
            modules[i] = Graphics::createShaderModule(so);
            ComputePipelineCreationOptions cp;
            cp.computeShader = &modules[i];
            pipelines[i] = modules[i] ? Graphics::createComputePipeline(cp) : ComputePipeline();
            ok = static_cast<bool>(pipelines[i]);
        }
        if (!ok) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LineFill::create: 컴퓨트 셰이더·파이프라인", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        clearShader = modules[0]; cutShader = modules[1]; assembleShader = modules[2]; smoothShader = modules[3];
        restrictShader = modules[4]; prolongShader = modules[5]; coarseShader = modules[6]; copyShader = modules[7];
        clearPipeline = pipelines[0]; cutPipeline = pipelines[1]; assemblePipeline = pipelines[2]; smoothPipeline = pipelines[3];
        restrictPipeline = pipelines[4]; prolongPipeline = pipelines[5]; coarsePipeline = pipelines[6]; copyPipeline = pipelines[7];
        weightsShader = modules[8]; galerkinShader = modules[9];
        weightsPipeline = pipelines[8]; galerkinPipeline = pipelines[9];
        smallShader = modules[10]; smallPipeline = pipelines[10];
        created = true;
        return true;
    }

    bool LineFill::setInput(const LineFillInput& in, const LineFillParams& params, const LineFillUnit* units, uint32_t unitCount) {
        if (!isCreated()) { YR_DEBUG_ALERT("LineFill::setInput: 만들기 전"); return false; }
        const bool wasRunning = running;
        const uint32_t wasSlots = slots;
        running = false;
        if (in.width == 0 || in.height == 0) {
            clearKeys = cutSegments = cutKeys = assembleSegments = assembleKeys = assembleCoeff = ShaderResourceSet();
            smoothCoeff = smoothSolution = restrictCoeff = restrictSolution = prolongSolution = coarseCoeff = coarseSolution = ShaderResourceSet();
            copySolution = copyResult = copyBackResult = copyBackSolution = ShaderResourceSet();
            weightsCoeff = weightsOut = galerkinCoeff = galerkinWeights = restrictWeights = prolongWeights = smallCoeff = smallSolution = smallWeights = ShaderResourceSet();
            segments = keys = coeff = solution = weights = result = StorageBuffer();
            width = height = levels = totalPixels = totalKeys = segmentCapacity = segmentCount = slots = 0;
            previousValid = false;
            return true;
        }
        // 입력 검사(lineFillRasterize 와 같은 조건 + GPU 매개변수).
        bool ok = in.width <= 65535u && in.height <= 65535u && in.channels >= 1 && in.channels <= LineFillVertex::MAX_CHANNELS
                  && (in.vertexCount == 0 || in.vertices) && (in.lineCount == 0 || in.lines)
                  && params.endTaper >= 0.0f && std::isfinite(params.endTaper)
                  && params.cycles <= MAX_CYCLES && params.smoothSteps >= 1 && params.smoothSteps <= MAX_SMOOTH_STEPS
                  && (params.start == LineFillStart::COARSE || params.start == LineFillStart::PREVIOUS);
        for (uint32_t c = 0; c < LineFillVertex::MAX_CHANNELS && ok; ++c) { ok = std::isfinite(params.defaultValue[c]); }
        for (uint32_t l = 0; l < in.lineCount && ok; ++l) { ok = uint64_t(in.lines[l].first) + in.lines[l].count <= in.vertexCount; }
        ok = ok && unitCount <= MAX_UNITS && (unitCount == 0 || units);
        for (uint32_t u = 0; u < unitCount && ok; ++u) { ok = uint64_t(units[u].firstLine) + units[u].lineCount <= in.lineCount; }
        for (uint32_t v = 0; v < in.vertexCount && ok; ++v) {
            const LineFillVertex& p = in.vertices[v];
            ok = std::isfinite(p.x) && std::isfinite(p.y);
            for (uint32_t c = 0; c < in.channels && ok; ++c) { ok = std::isfinite(p.value[c]); }
        }
        if (!ok) {
            YR_DEBUG_ALERT("LineFill::setInput: 입력·매개변수가 맞지 않음", in.width, in.height, params.cycles);
            return false;
        }

        // 단위마다(머리말 「단위」) 선분 표 + 세기 > 0 인 잘림이 수준 0 에 있는지(lineFillRasterize 의 교차 훑기와 같은 식, 하나 찾으면 그만 훑음).
        const uint32_t W = in.width, H = in.height;
        const uint32_t unitTotal = unitCount == 0 ? 1u : unitCount;
        float unitCenter[MAX_UNITS][LineFillVertex::MAX_CHANNELS] = {};
        bool unitCut[MAX_UNITS] = {};
        uint32_t segFirst[MAX_UNITS] = {}, segCount[MAX_UNITS] = {};
        staging.clear();
        uint32_t count = 0;
        for (uint32_t u = 0; u < unitTotal; ++u) {
            const uint32_t lineBegin = unitCount == 0 ? 0u : units[u].firstLine;
            const uint32_t lineEnd = unitCount == 0 ? in.lineCount : units[u].firstLine + units[u].lineCount;
            // 중심(머리말 「중심」): 이 단위의 선에 쓰이는 꼭짓점 값의 채널마다 평균.
            double sum[LineFillVertex::MAX_CHANNELS] = { 0.0, 0.0, 0.0, 0.0 };
            uint32_t used = 0;
            for (uint32_t l = lineBegin; l < lineEnd; ++l) {
                const LineFillLine& line = in.lines[l];
                if (line.count < 2) { continue; }
                for (uint32_t j = 0; j < line.count; ++j) {
                    for (uint32_t c = 0; c < in.channels; ++c) { sum[c] += double(in.vertices[line.first + j].value[c]); }
                }
                used += line.count;
            }
            float* const m = unitCenter[u];
            for (uint32_t c = 0; c < in.channels && used > 0; ++c) { m[c] = float(sum[c] / double(used)); }
            segFirst[u] = count;
            bool anyCut = false;
            for (uint32_t l = lineBegin; l < lineEnd; ++l) {
                const LineFillLine& line = in.lines[l];
                if (line.count < 2) { continue; }
                const uint32_t segs = line.closed ? line.count : line.count - 1;
                double total = 0.0;
                for (uint32_t s = 0; s < segs; ++s) {
                    const LineFillVertex& va = in.vertices[line.first + s];
                    const LineFillVertex& vb = in.vertices[line.first + (s + 1) % line.count];
                    total += std::sqrt((double(vb.x) - va.x) * (double(vb.x) - va.x) + (double(vb.y) - va.y) * (double(vb.y) - va.y));
                }
                double arc = 0.0;
                for (uint32_t s = 0; s < segs; ++s) {
                    const LineFillVertex& va = in.vertices[line.first + s];
                    const LineFillVertex& vb = in.vertices[line.first + (s + 1) % line.count];
                    const double len = std::sqrt((double(vb.x) - va.x) * (double(vb.x) - va.x) + (double(vb.y) - va.y) * (double(vb.y) - va.y));
                    if (len > 0.0) {
                        if (count >= MAX_SEGMENTS) {
                            YR_DEBUG_ALERT("LineFill::setInput: 선분이 너무 많음", count);
                            return false;
                        }
                        const float row[SEGMENT_FLOATS] = { va.x, va.y, vb.x, vb.y, float(arc), float(len), float(total), line.closed ? 1.0f : 0.0f,
                                                            in.channels > 0 ? va.value[0] - m[0] : 0.0f, in.channels > 1 ? va.value[1] - m[1] : 0.0f,
                                                            in.channels > 2 ? va.value[2] - m[2] : 0.0f, in.channels > 3 ? va.value[3] - m[3] : 0.0f,
                                                            in.channels > 0 ? vb.value[0] - m[0] : 0.0f, in.channels > 1 ? vb.value[1] - m[1] : 0.0f,
                                                            in.channels > 2 ? vb.value[2] - m[2] : 0.0f, in.channels > 3 ? vb.value[3] - m[3] : 0.0f };
                        for (uint32_t i = 0; i < SEGMENT_FLOATS; ++i) { staging.pushBack(row[i]); }
                        ++count;
                        for (int axis = 0; axis < 2 && !anyCut; ++axis) {
                            const double aFix = axis == 0 ? double(va.y) : double(va.x);
                            const double bFix = axis == 0 ? double(vb.y) : double(vb.x);
                            const double aMove = axis == 0 ? double(va.x) : double(va.y);
                            const double bMove = axis == 0 ? double(vb.x) : double(vb.y);
                            const uint32_t fixCount = axis == 0 ? H : W;
                            const uint32_t moveCount = axis == 0 ? W : H;
                            if (bFix == aFix || moveCount < 2) { continue; }
                            double first = std::ceil((aFix < bFix ? aFix : bFix) - 0.5);
                            double last = std::floor((aFix < bFix ? bFix : aFix) - 0.5);
                            if (first < 0.0) { first = 0.0; }
                            if (last > double(fixCount) - 1.0) { last = double(fixCount) - 1.0; }
                            for (double f = first; f <= last && !anyCut; f += 1.0) {
                                const double t = (f + 0.5 - aFix) / (bFix - aFix);
                                if (t < 0.0 || t > 1.0) { continue; }
                                const double cell = std::floor(aMove + t * (bMove - aMove) - 0.5);
                                if (cell < 0.0 || cell > double(moveCount) - 2.0) { continue; }
                                double beta = 1.0;
                                if (!line.closed && params.endTaper > 0.0f) {
                                    const double sArc = arc + t * len;
                                    beta = (sArc < total - sArc ? sArc : total - sArc) / double(params.endTaper);
                                }
                                anyCut = beta > 0.0;
                            }
                        }
                    }
                    arc += len;
                }
            }
            segCount[u] = count - segFirst[u];
            unitCut[u] = anyCut;
        }

        // 수준(정점 중심 — 거친 점 I = 고운 점 2I): (n + 1) / 2 씩 너비·높이가 모두 3 이하가 될 때까지. 잘림 열쇠는 수준 0 만.
        uint32_t lw = W, lh = H, n = 0, pixels = 0;
        const uint32_t keyWords = 2 * (W - 1) * H + 2 * W * (H - 1);
        uint32_t ws[MAX_LEVELS], hs[MAX_LEVELS], po[MAX_LEVELS];
        for (;;) {
            ws[n] = lw; hs[n] = lh; po[n] = pixels;
            pixels += lw * lh;
            ++n;
            if (lw <= 3 && lh <= 3) { break; }
            lw = (lw + 1) / 2;
            lh = (lh + 1) / 2;
        }
        const uint64_t coeffBytes = uint64_t(pixels) * 64;
        const uint64_t keyBytes = uint64_t(keyWords > 0 ? keyWords : 1) * 4;
        const GfxLimits& limits = Graphics::limits();
        if (coeffBytes > limits.maxStorageBufferBinding || coeffBytes > UINT32_MAX || keyBytes > limits.maxStorageBufferBinding) {
            YR_DEBUG_ALERT("LineFill::setInput: 버퍼가 장치 한도를 넘음", static_cast<unsigned long long>(coeffBytes),
                           static_cast<unsigned long long>(limits.maxStorageBufferBinding));
            return false;
        }
        const bool sameSize = result && W == width && H == height && unitTotal == wasSlots;
        if (!sameSize) {
            clearKeys = cutKeys = assembleKeys = assembleCoeff = ShaderResourceSet();
            smoothCoeff = smoothSolution = restrictCoeff = restrictSolution = prolongSolution = coarseCoeff = coarseSolution = ShaderResourceSet();
            copySolution = copyResult = copyBackResult = copyBackSolution = ShaderResourceSet();
            weightsCoeff = weightsOut = galerkinCoeff = galerkinWeights = restrictWeights = prolongWeights = smallCoeff = smallSolution = smallWeights = ShaderResourceSet();
            keys = coeff = solution = weights = result = StorageBuffer();
            width = height = levels = 0;
            previousValid = false;
            StorageBufferCreationOptions bo;
            bo.writable = true;
            bo.fixed = true;
            bo.size = uint32_t(keyBytes);
            keys = Graphics::createStorageBuffer(bo);
            bo.size = uint32_t(coeffBytes);
            coeff = keys ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            bo.size = uint32_t(uint64_t(pixels) * 16);
            solution = coeff ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            weights = solution ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            const uint64_t resultBytes = uint64_t(W) * H * 16 * unitTotal;
            if (resultBytes > limits.maxStorageBufferBinding || resultBytes > UINT32_MAX) {
                YR_DEBUG_ALERT("LineFill::setInput: 결과 칸이 장치 한도를 넘음", unitTotal, static_cast<unsigned long long>(resultBytes));
                keys = coeff = solution = weights = StorageBuffer();
                return false;
            }
            bo.size = uint32_t(resultBytes);
            result = weights ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            if (!result) {
                keys = coeff = solution = weights = StorageBuffer();
                return false;
            }
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { &keys };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            s.shader = &clearShader; s.set = 0; one[0] = &keys; clearKeys = Graphics::createShaderResourceSet(s);
            s.shader = &cutShader; s.set = 1; cutKeys = Graphics::createShaderResourceSet(s);
            s.shader = &assembleShader; s.set = 1; assembleKeys = Graphics::createShaderResourceSet(s);
            s.set = 2; one[0] = &coeff; assembleCoeff = Graphics::createShaderResourceSet(s);
            s.shader = &smoothShader; s.set = 0; smoothCoeff = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &solution; smoothSolution = Graphics::createShaderResourceSet(s);
            s.shader = &restrictShader; s.set = 0; one[0] = &coeff; restrictCoeff = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &solution; restrictSolution = Graphics::createShaderResourceSet(s);
            s.shader = &prolongShader; s.set = 0; prolongSolution = Graphics::createShaderResourceSet(s);
            s.shader = &coarseShader; s.set = 0; one[0] = &coeff; coarseCoeff = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &solution; coarseSolution = Graphics::createShaderResourceSet(s);
            s.shader = &copyShader; s.set = 0; copySolution = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &result; copyResult = Graphics::createShaderResourceSet(s);
            s.set = 0; copyBackResult = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &solution; copyBackSolution = Graphics::createShaderResourceSet(s);
            s.shader = &weightsShader; s.set = 0; one[0] = &coeff; weightsCoeff = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &weights; weightsOut = Graphics::createShaderResourceSet(s);
            s.shader = &galerkinShader; s.set = 0; one[0] = &coeff; galerkinCoeff = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &weights; galerkinWeights = Graphics::createShaderResourceSet(s);
            s.shader = &restrictShader; s.set = 2; restrictWeights = Graphics::createShaderResourceSet(s);
            s.shader = &prolongShader; s.set = 1; prolongWeights = Graphics::createShaderResourceSet(s);
            s.shader = &smallShader; s.set = 2; smallWeights = Graphics::createShaderResourceSet(s);
            s.set = 1; one[0] = &solution; smallSolution = Graphics::createShaderResourceSet(s);
            s.set = 0; one[0] = &coeff; smallCoeff = Graphics::createShaderResourceSet(s);
            if (!clearKeys || !cutKeys || !assembleKeys || !assembleCoeff || !smoothCoeff || !smoothSolution || !restrictCoeff || !restrictSolution
                || !prolongSolution || !coarseCoeff || !coarseSolution || !copySolution || !copyResult || !copyBackResult || !copyBackSolution || !weightsCoeff || !weightsOut || !galerkinCoeff
                || !galerkinWeights || !restrictWeights || !prolongWeights || !smallCoeff || !smallSolution || !smallWeights) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineFill::setInput: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                result = StorageBuffer();
                return false;
            }
            width = W;
            height = H;
            slots = unitTotal;
            levels = n;
            totalPixels = pixels;
            totalKeys = keyWords;
            for (uint32_t i = 0; i < n; ++i) { levelWidth[i] = ws[i]; levelHeight[i] = hs[i]; pixelOffset[i] = po[i]; }
            smallLevel = n - 1;
            for (uint32_t i = n; i-- > 1;) {
                if (ws[i] * hs[i] <= SMALL_PIXELS) { smallLevel = i; }
            }
        }
        else { previousValid = wasRunning; }

        // 선분 버퍼: 용량이 모자라면 새로(자르기·짜기 세트도).
        if (count > segmentCapacity || !segments) {
            uint32_t cap = segmentCapacity * 2;
            cap = cap > count ? cap : count;
            cap = cap > 64 ? cap : 64;
            cap = cap < MAX_SEGMENTS ? cap : MAX_SEGMENTS;
            cutSegments = assembleSegments = ShaderResourceSet();
            segments = StorageBuffer();
            segmentCapacity = 0;
            StorageBufferCreationOptions bo;
            bo.size = cap * SEGMENT_FLOATS * 4;
            bo.fixed = false;
            segments = Graphics::createStorageBuffer(bo);
            if (!segments) { return false; }
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { &segments };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            s.shader = &cutShader; s.set = 0; cutSegments = Graphics::createShaderResourceSet(s);
            s.shader = &assembleShader; s.set = 0; assembleSegments = Graphics::createShaderResourceSet(s);
            if (!cutSegments || !assembleSegments) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("LineFill::setInput: 선분 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                segments = StorageBuffer();
                return false;
            }
            segmentCapacity = cap;
        }
        if (count > 0 && !segments.update(staging.data(), 0, 0, count * SEGMENT_FLOATS * 4)) { return false; }
        segmentCount = count;
        fillParams = params;
        for (uint32_t u = 0; u < unitTotal; ++u) {
            for (uint32_t c = 0; c < LineFillVertex::MAX_CHANNELS; ++c) { center[u][c] = unitCenter[u][c]; }
            constrained[u] = unitCut[u];
            unitSegmentFirst[u] = segFirst[u];
            unitSegmentCount[u] = segCount[u];
        }
        running = true;
        return true;
    }

    uint64_t LineFill::memorySize() const noexcept {
        if (!result) { return 0; }
        return uint64_t(totalPixels) * (64 + 16 + 16) + uint64_t(totalKeys > 0 ? totalKeys : 1) * 4 + uint64_t(width) * height * 16 * slots
               + uint64_t(segmentCapacity) * SEGMENT_FLOATS * 4;
    }

    void LineFill::record(ComputePass& pass) {
        if (!running) { return; }
        const uint32_t restored = detail::deviceRestoreCount();
        if (restores != restored) {   // 디바이스를 되살림(spec-62): 앞 프레임 해가 없음
            restores = restored;
            previousValid = false;
        }
        const float* dv = fillParams.defaultValue;
        // 단위마다 차례로(머리말 「단위」) — 앞 단위의 결과 칸 쓰기와 다음 단위의 열쇠 비우기 사이는 장벽.
        for (uint32_t unit = 0; unit < slots; ++unit) {
            const int32_t slotOffset = int32_t(unit * width * height);
            LineFillPush p{};
            if (unit > 0) { pass.memoryBarrier(); }
            if (!constrained[unit]) {
                // 선이 그림의 변을 세기 > 0 으로 자르지 않음: 기본값만.
                p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 1;
                p.b[0] = slotOffset;
                for (int c = 0; c < 4; ++c) { p.d[c] = dv[c]; }
                pass.bindPipeline(copyPipeline);
                pass.bindSet(0, copySolution);
                pass.bindSet(1, copyResult);
                pass.push(&p, sizeof(p));
                pass.dispatch((width + 7) / 8, (height + 7) / 8);
                continue;
            }
            const uint32_t segmentFirst = unitSegmentFirst[unit], segmentsHere = unitSegmentCount[unit];
            const float* const uc = center[unit];
            const uint32_t last = levels - 1;
            // 1. 수준 0 열쇠 비우기 → 자르기(선분마다) → 짜기(픽셀마다 5 점 계수·우변).
            p = LineFillPush{};
            p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 0;
            pass.bindPipeline(clearPipeline);
            pass.bindSet(0, clearKeys);
            pass.push(&p, sizeof(p));
            pass.dispatch((width + 7) / 8, (height + 7) / 8);
            pass.memoryBarrier();
            if (segmentsHere > 0) {
                p = LineFillPush{};
                p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 0; p.a[3] = int32_t(segmentsHere);
                p.b[0] = int32_t(segmentFirst);
                p.c[0] = 1.0f;
                pass.bindPipeline(cutPipeline);
                pass.bindSet(0, cutSegments);
                pass.bindSet(1, cutKeys);
                pass.push(&p, sizeof(p));
                pass.dispatch((segmentsHere + 63) / 64, 1);
                pass.memoryBarrier();
            }
            p = LineFillPush{};
            p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 0; p.a[3] = 0;
            p.c[0] = 1.0f;
            p.c[1] = fillParams.endTaper;
            for (int c = 0; c < 4; ++c) { p.d[c] = dv[c]; }
            pass.bindPipeline(assemblePipeline);
            pass.bindSet(0, assembleSegments);
            pass.bindSet(1, assembleKeys);
            pass.bindSet(2, assembleCoeff);
            pass.push(&p, sizeof(p));
            pass.dispatch((width + 7) / 8, (height + 7) / 8);

            // 2. 거친 수준 차리기: 수준마다 넘김 무게(BoxMG) → 거친 연산자 Pᵀ·A·P.
            for (uint32_t l = 0; l < last; ++l) {
                pass.memoryBarrier();
                p = LineFillPush{};
                p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(pixelOffset[l]);
                p.b[0] = int32_t(levelWidth[l + 1]); p.b[1] = int32_t(levelHeight[l + 1]);
                pass.bindPipeline(weightsPipeline);
                pass.bindSet(0, weightsCoeff);
                pass.bindSet(1, weightsOut);
                pass.push(&p, sizeof(p));
                pass.dispatch((levelWidth[l] + 7) / 8, (levelHeight[l] + 7) / 8);
                pass.memoryBarrier();
                p.b[2] = int32_t(pixelOffset[l + 1]);
                pass.bindPipeline(galerkinPipeline);
                pass.bindSet(0, galerkinCoeff);
                pass.bindSet(1, galerkinWeights);
                pass.push(&p, sizeof(p));
                pass.dispatch((levelWidth[l + 1] + 7) / 8, (levelHeight[l + 1] + 7) / 8);
            }

            // 3. 첫 추정.
            const uint32_t small = smallLevel;
            const bool fromPrevious = fillParams.start == LineFillStart::PREVIOUS && previousValid;
            if (fromPrevious) {
                // 앞 프레임 결과(중심을 더한 값)에서 이번 중심을 빼 수준 0 해로(머리말 「중심」).
                pass.memoryBarrier();
                p = LineFillPush{};
                p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 0;
                p.b[1] = slotOffset;
                for (int c = 0; c < 4; ++c) { p.d[c] = -uc[c]; }
                pass.bindPipeline(copyPipeline);
                pass.bindSet(0, copyBackResult);
                pass.bindSet(1, copyBackSolution);
                pass.push(&p, sizeof(p));
                pass.dispatch((width + 7) / 8, (height + 7) / 8);
            }
            else {
                if (levels == 1) {
                    // 한 수준(3×3 이하): 가장 거친 수준 풀이가 곧 첫 추정.
                    pass.memoryBarrier();
                    p = LineFillPush{};
                    p.a[0] = int32_t(levelWidth[0]); p.a[1] = int32_t(levelHeight[0]); p.a[2] = 0; p.a[3] = int32_t(COARSE_SWEEPS);
                    p.b[0] = 1;
                    pass.bindPipeline(coarsePipeline);
                    pass.bindSet(0, coarseCoeff);
                    pass.bindSet(1, coarseSolution);
                    pass.push(&p, sizeof(p));
                    pass.dispatch(1, 1);
                }
                else {
                    // FMG: 우변을 작은 수준 묶음까지 내림 → 묶음이 가장 거친 수준까지 내려 풀고 올라옴 → 수준마다 올려 놓고 GS.
                    for (uint32_t l = 0; l < small; ++l) {
                        pass.memoryBarrier();
                        p = LineFillPush{};
                        p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(pixelOffset[l]);
                        p.b[0] = int32_t(levelWidth[l + 1]); p.b[1] = int32_t(levelHeight[l + 1]); p.b[2] = int32_t(pixelOffset[l + 1]); p.b[3] = 1;
                        p.c[0] = l > 0 ? 1.0f : 0.0f;
                        pass.bindPipeline(restrictPipeline);
                        pass.bindSet(0, restrictCoeff);
                        pass.bindSet(1, restrictSolution);
                        pass.bindSet(2, restrictWeights);
                        pass.push(&p, sizeof(p));
                        pass.dispatch((levelWidth[l + 1] + 7) / 8, (levelHeight[l + 1] + 7) / 8);
                    }
                    pass.memoryBarrier();
                    p = LineFillPush{};
                    p.a[0] = int32_t(levelWidth[small]); p.a[1] = int32_t(levelHeight[small]); p.a[2] = int32_t(pixelOffset[small]); p.a[3] = 1;
                    p.b[0] = int32_t(COARSE_SMOOTH_STEPS); p.b[1] = int32_t(COARSE_SWEEPS); p.b[2] = int32_t(START_SWEEPS);
                    pass.bindPipeline(smallPipeline);
                    pass.bindSet(0, smallCoeff);
                    pass.bindSet(1, smallSolution);
                    pass.bindSet(2, smallWeights);
                    pass.push(&p, sizeof(p));
                    pass.dispatch(1, 1);
                    for (uint32_t l = small; l-- > 0;) {
                        pass.memoryBarrier();
                        p = LineFillPush{};
                        p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(pixelOffset[l + 1]);
                        p.b[0] = int32_t(levelWidth[l + 1]); p.b[1] = int32_t(levelHeight[l + 1]); p.b[2] = 1; p.b[3] = int32_t(pixelOffset[l]);
                        pass.bindPipeline(prolongPipeline);
                        pass.bindSet(0, prolongSolution);
                        pass.bindSet(1, prolongWeights);
                        pass.push(&p, sizeof(p));
                        pass.dispatch((levelWidth[l] + 7) / 8, (levelHeight[l] + 7) / 8);
                        const uint32_t colors = l == 0 ? 2 : 4;
                        pass.bindPipeline(smoothPipeline);
                        pass.bindSet(0, smoothCoeff);
                        pass.bindSet(1, smoothSolution);
                        for (uint32_t k = 0; k < START_SWEEPS * colors; ++k) {
                            pass.memoryBarrier();
                            p = LineFillPush{};
                            p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(k % colors);
                            p.b[1] = l > 0 ? 1 : 0;
                            pass.push(&p, sizeof(p));
                            pass.dispatch(((levelWidth[l] + 1) / 2 + 7) / 8, ((l == 0 ? levelHeight[l] : (levelHeight[l] + 1) / 2) + 7) / 8);
                        }
                    }
                }
            }

            // 4. V 사이클(대칭: 올라올 때 색 차례를 거꾸로). 수준 small 부터 아래는 묶음 셰이더 하나.
            for (uint32_t cycle = 0; cycle < fillParams.cycles; ++cycle) {
                if (levels == 1) {
                    // 한 수준(3×3 이하): 가장 거친 수준 풀이가 곧 풀이.
                    pass.memoryBarrier();
                    p = LineFillPush{};
                    p.a[0] = int32_t(levelWidth[0]); p.a[1] = int32_t(levelHeight[0]); p.a[2] = 0; p.a[3] = int32_t(COARSE_SWEEPS);
                    pass.bindPipeline(coarsePipeline);
                    pass.bindSet(0, coarseCoeff);
                    pass.bindSet(1, coarseSolution);
                    pass.push(&p, sizeof(p));
                    pass.dispatch(1, 1);
                    continue;
                }
                // 내려감: 수준 l 에서 GS(수준 0 은 지금 해에서, 거친 수준은 0 에서) → 무게 잔차를 l + 1 의 우변으로.
                for (uint32_t l = 0; l < small; ++l) {
                    const uint32_t colors = l == 0 ? 2 : 4;
                    const uint32_t steps = l == 0 ? fillParams.smoothSteps : COARSE_SMOOTH_STEPS;
                    pass.bindPipeline(smoothPipeline);
                    pass.bindSet(0, smoothCoeff);
                    pass.bindSet(1, smoothSolution);
                    for (uint32_t k = 0; k < steps * colors; ++k) {
                        pass.memoryBarrier();
                        p = LineFillPush{};
                        p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(k % colors);
                        p.b[0] = (l > 0 && k < colors) ? 1 : 0;
                        p.b[1] = l > 0 ? 1 : 0;
                        pass.push(&p, sizeof(p));
                        pass.dispatch(((levelWidth[l] + 1) / 2 + 7) / 8, ((l == 0 ? levelHeight[l] : (levelHeight[l] + 1) / 2) + 7) / 8);
                    }
                    pass.memoryBarrier();
                    p = LineFillPush{};
                    p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(pixelOffset[l]);
                    p.b[0] = int32_t(levelWidth[l + 1]); p.b[1] = int32_t(levelHeight[l + 1]); p.b[2] = int32_t(pixelOffset[l + 1]); p.b[3] = 0;
                    p.c[0] = l > 0 ? 1.0f : 0.0f;
                    p.c[1] = l == 0 ? 1.0f : 0.0f;   // 수준 0 GS 가 검은 칸으로 끝남 → 검은 칸 잔차 0
                    pass.bindPipeline(restrictPipeline);
                    pass.bindSet(0, restrictCoeff);
                    pass.bindSet(1, restrictSolution);
                    pass.bindSet(2, restrictWeights);
                    pass.push(&p, sizeof(p));
                    pass.dispatch((levelWidth[l + 1] + 7) / 8, (levelHeight[l + 1] + 7) / 8);
                }
                // 작은 수준 묶음: 수준 small 부터 가장 거친 수준까지 V 사이클 아랫부분(해 0 에서).
                pass.memoryBarrier();
                p = LineFillPush{};
                p.a[0] = int32_t(levelWidth[small]); p.a[1] = int32_t(levelHeight[small]); p.a[2] = int32_t(pixelOffset[small]); p.a[3] = 0;
                p.b[0] = int32_t(COARSE_SMOOTH_STEPS); p.b[1] = int32_t(COARSE_SWEEPS); p.b[2] = int32_t(START_SWEEPS);
                pass.bindPipeline(smallPipeline);
                pass.bindSet(0, smallCoeff);
                pass.bindSet(1, smallSolution);
                pass.bindSet(2, smallWeights);
                pass.push(&p, sizeof(p));
                pass.dispatch(1, 1);
                // 올라옴: 거친 해를 넘김 무게로 더한 뒤 GS(색 거꾸로).
                for (uint32_t l = small; l-- > 0;) {
                    pass.memoryBarrier();
                    p = LineFillPush{};
                    p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]); p.a[3] = int32_t(pixelOffset[l + 1]);
                    p.b[0] = int32_t(levelWidth[l + 1]); p.b[1] = int32_t(levelHeight[l + 1]); p.b[2] = 0; p.b[3] = int32_t(pixelOffset[l]);
                    pass.bindPipeline(prolongPipeline);
                    pass.bindSet(0, prolongSolution);
                    pass.bindSet(1, prolongWeights);
                    pass.push(&p, sizeof(p));
                    pass.dispatch((levelWidth[l] + 7) / 8, (levelHeight[l] + 7) / 8);
                    const uint32_t colors = l == 0 ? 2 : 4;
                    const uint32_t steps = l == 0 ? fillParams.smoothSteps : COARSE_SMOOTH_STEPS;
                    pass.bindPipeline(smoothPipeline);
                    pass.bindSet(0, smoothCoeff);
                    pass.bindSet(1, smoothSolution);
                    for (uint32_t k = 0; k < steps * colors; ++k) {
                        pass.memoryBarrier();
                        p = LineFillPush{};
                        p.a[0] = int32_t(levelWidth[l]); p.a[1] = int32_t(levelHeight[l]); p.a[2] = int32_t(pixelOffset[l]);
                        p.a[3] = int32_t(colors - 1 - k % colors);
                        p.b[1] = l > 0 ? 1 : 0;
                        pass.push(&p, sizeof(p));
                        pass.dispatch(((levelWidth[l] + 1) / 2 + 7) / 8, ((l == 0 ? levelHeight[l] : (levelHeight[l] + 1) / 2) + 7) / 8);
                    }
                }
            }

            // 5. 결과로 옮김(중심을 더함).
            pass.memoryBarrier();
            p = LineFillPush{};
            p.a[0] = int32_t(width); p.a[1] = int32_t(height); p.a[2] = 0;
            p.b[0] = slotOffset;
            for (int c = 0; c < 4; ++c) { p.d[c] = uc[c]; }
            pass.bindPipeline(copyPipeline);
            pass.bindSet(0, copySolution);
            pass.bindSet(1, copyResult);
            pass.push(&p, sizeof(p));
            pass.dispatch((width + 7) / 8, (height + 7) / 8);
        }
    }
}
