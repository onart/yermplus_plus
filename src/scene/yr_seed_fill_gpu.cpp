// 산재 시드 보간 GPU 판(spec-47 SI) — yr_seed_fill_gpu.h 머리말.
#include "yr_seed_fill_gpu.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/seed_fill_init_comp_yrsh.h"
#include "scene/seed_fill_init_mask_comp_yrsh.h"
#include "scene/seed_fill_jfa_comp_yrsh.h"
#include "scene/seed_fill_gather_comp_yrsh.h"
#include "scene/seed_fill_resolve_comp_yrsh.h"
#include "scene/seed_fill_conv_init_comp_yrsh.h"
#include "scene/seed_fill_conv_init_mask_comp_yrsh.h"
#include "scene/seed_fill_conv_values_comp_yrsh.h"
#include "scene/seed_fill_pull_comp_yrsh.h"
#include "scene/seed_fill_push_comp_yrsh.h"
#include "scene/seed_fill_gauss_h_comp_yrsh.h"
#include "scene/seed_fill_gauss_v_comp_yrsh.h"
#include "scene/seed_fill_conv_out_comp_yrsh.h"

#include <cmath>

namespace yr {
    SeedFill::SeedFill() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("seedfill");
    }

    SeedFill::~SeedFill() = default;

    bool SeedFill::create(SeedFillMethod method) {
        if (isCreated()) {
            if (method != fillMethod) { YR_DEBUG_ALERT("SeedFill::create: 다른 방식으로 이미 만듦", static_cast<uint32_t>(method)); return false; }
            return true;
        }
        if (method != SeedFillMethod::TOPK_JFA && method != SeedFillMethod::NEIGHBOR_GATHER && method != SeedFillMethod::NORMALIZED_CONV) {
            YR_DEBUG_ALERT("SeedFill::create: GPU 방식이 아님(TOPK_JFA·NEIGHBOR_GATHER·NORMALIZED_CONV)", static_cast<uint32_t>(method));
            return false;
        }
        if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) { return false; }
        if (method == SeedFillMethod::NORMALIZED_CONV) {
            ShaderModuleCreationOptions o0{ seed_fill_conv_init_comp_yrsh, seed_fill_conv_init_comp_yrsh_size };
            ShaderModule m0 = Graphics::createShaderModule(o0);
            ShaderModuleCreationOptions o1{ seed_fill_conv_init_mask_comp_yrsh, seed_fill_conv_init_mask_comp_yrsh_size };
            ShaderModule m1 = m0 ? Graphics::createShaderModule(o1) : ShaderModule();
            ShaderModuleCreationOptions o2{ seed_fill_pull_comp_yrsh, seed_fill_pull_comp_yrsh_size };
            ShaderModule m2 = m1 ? Graphics::createShaderModule(o2) : ShaderModule();
            ShaderModuleCreationOptions o3{ seed_fill_push_comp_yrsh, seed_fill_push_comp_yrsh_size };
            ShaderModule m3 = m2 ? Graphics::createShaderModule(o3) : ShaderModule();
            ShaderModuleCreationOptions o4{ seed_fill_gauss_h_comp_yrsh, seed_fill_gauss_h_comp_yrsh_size };
            ShaderModule m4 = m3 ? Graphics::createShaderModule(o4) : ShaderModule();
            ShaderModuleCreationOptions o5{ seed_fill_gauss_v_comp_yrsh, seed_fill_gauss_v_comp_yrsh_size };
            ShaderModule m5 = m4 ? Graphics::createShaderModule(o5) : ShaderModule();
            ShaderModuleCreationOptions o6{ seed_fill_conv_out_comp_yrsh, seed_fill_conv_out_comp_yrsh_size };
            ShaderModule m6 = m5 ? Graphics::createShaderModule(o6) : ShaderModule();
            ShaderModuleCreationOptions o7{ seed_fill_conv_values_comp_yrsh, seed_fill_conv_values_comp_yrsh_size };
            ShaderModule m7 = m6 ? Graphics::createShaderModule(o7) : ShaderModule();
            ComputePipelineCreationOptions cp;
            cp.computeShader = &m0;
            ComputePipeline p0 = m7 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m1;
            ComputePipeline p1 = p0 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m2;
            ComputePipeline p2 = p1 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m3;
            ComputePipeline p3 = p2 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m4;
            ComputePipeline p4 = p3 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m5;
            ComputePipeline p5 = p4 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m6;
            ComputePipeline p6 = p5 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &m7;
            ComputePipeline p7 = p6 ? Graphics::createComputePipeline(cp) : ComputePipeline();
            if (!p7) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("SeedFill::create: 컴퓨트 셰이더·파이프라인(NORMALIZED_CONV)", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
            convInitShader = m0; convInitMaskShader = m1; pullShader = m2; pushShader = m3; gaussHShader = m4; gaussVShader = m5; convOutShader = m6; convValuesShader = m7;
            convInitPipeline = p0; convInitMaskPipeline = p1; pullPipeline = p2; pushPipeline = p3; gaussHPipeline = p4; gaussVPipeline = p5; convOutPipeline = p6; convValuesPipeline = p7;
            fillMethod = method;
            created = true;
            return true;
        }
        const bool gather = method == SeedFillMethod::NEIGHBOR_GATHER;
        ShaderModuleCreationOptions io{ seed_fill_init_comp_yrsh, seed_fill_init_comp_yrsh_size };
        ShaderModule madeInit = Graphics::createShaderModule(io);
        ShaderModuleCreationOptions mo{ seed_fill_init_mask_comp_yrsh, seed_fill_init_mask_comp_yrsh_size };
        ShaderModule madeInitMask = madeInit ? Graphics::createShaderModule(mo) : ShaderModule();
        ShaderModuleCreationOptions jo{ seed_fill_jfa_comp_yrsh, seed_fill_jfa_comp_yrsh_size };
        ShaderModule madeJfa = madeInitMask ? Graphics::createShaderModule(jo) : ShaderModule();
        ShaderModuleCreationOptions go{ seed_fill_gather_comp_yrsh, seed_fill_gather_comp_yrsh_size };
        ShaderModule madeGather = (madeJfa && gather) ? Graphics::createShaderModule(go) : ShaderModule();
        ShaderModuleCreationOptions ro{ seed_fill_resolve_comp_yrsh, seed_fill_resolve_comp_yrsh_size };
        ShaderModule madeResolve = (madeJfa && (!gather || madeGather)) ? Graphics::createShaderModule(ro) : ShaderModule();
        ComputePipelineCreationOptions cp;
        cp.computeShader = &madeInit;
        ComputePipeline madeInitPipe = madeResolve ? Graphics::createComputePipeline(cp) : ComputePipeline();
        cp.computeShader = &madeInitMask;
        ComputePipeline madeInitMaskPipe = madeInitPipe ? Graphics::createComputePipeline(cp) : ComputePipeline();
        cp.computeShader = &madeJfa;
        ComputePipeline madeJfaPipe = madeInitMaskPipe ? Graphics::createComputePipeline(cp) : ComputePipeline();
        cp.computeShader = &madeGather;
        ComputePipeline madeGatherPipe = (madeJfaPipe && gather) ? Graphics::createComputePipeline(cp) : ComputePipeline();
        cp.computeShader = &madeResolve;
        ComputePipeline madeResolvePipe = (madeJfaPipe && (!gather || madeGatherPipe)) ? Graphics::createComputePipeline(cp) : ComputePipeline();
        if (!madeResolvePipe) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("SeedFill::create: 컴퓨트 셰이더·파이프라인", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        initShader = madeInit;
        initMaskShader = madeInitMask;
        jfaShader = madeJfa;
        gatherShader = madeGather;
        resolveShader = madeResolve;
        initPipeline = madeInitPipe;
        initMaskPipeline = madeInitMaskPipe;
        jfaPipeline = madeJfaPipe;
        gatherPipeline = madeGatherPipe;
        resolvePipeline = madeResolvePipe;
        fillMethod = method;
        created = true;
        return true;
    }

    bool SeedFill::setSource(const SeedFillSource& source, const SeedFillParams& params) {
        if (!isCreated()) { YR_DEBUG_ALERT("SeedFill::setSource: 만들기 전"); return false; }
        running = false;
        if (!source.pixels || !*source.pixels) {
            initSource = initMask = initTarget = gatherWrite = resolvePixels = resolveResult = ShaderResourceSet();
            jfaRead[0] = jfaRead[1] = jfaWrite[0] = jfaWrite[1] = ShaderResourceSet();
            gatherRead[0] = gatherRead[1] = resolveList[0] = resolveList[1] = ShaderResourceSet();
            convInitPixels = convInitValues = convInitInfo = convInitMask = pullValues = pullInfo = pushValues = pushInfo = ShaderResourceSet();
            gaussHValues = gaussHInfo = gaussHSum = gaussVSum = gaussVInfo = gaussVResult = ShaderResourceSet();
            convValuesPixels = convValuesValues = convValuesInfo = ShaderResourceSet();
            outValues = outInfo = outResult = ShaderResourceSet();
            lists[0] = lists[1] = gathered = result = pyramidValues = pyramidInfo = gaussSum = StorageBuffer();
            width = height = k = jfaCap = stepCount = levelCount = 0;
            return true;
        }
        if (source.width == 0 || source.height == 0 || source.width > MAX_SIDE || source.height > MAX_SIDE
            || (source.mask && !*source.mask) || (!source.mask && source.maskChannel > 3) || !std::isfinite(source.maskThreshold)
            || params.k == 0 || params.k > SeedFillParams::MAX_K || !(params.fallbackRadiusScale > 1.0f) || !std::isfinite(params.fallbackRadiusScale)
            || (params.jfaPasses != SeedFillJfaPasses::JFA && params.jfaPasses != SeedFillJfaPasses::JFA_PLUS_1
                && params.jfaPasses != SeedFillJfaPasses::ONE_PLUS_JFA && params.jfaPasses != SeedFillJfaPasses::JFA_PLUS_2)
            || (params.kernel != SeedFillKernel::GAUSSIAN && params.kernel != SeedFillKernel::FRANKE_LITTLE && params.kernel != SeedFillKernel::PULL_PUSH)
            || !(params.sigmaScale > 0.0f) || !std::isfinite(params.sigmaScale) || !(params.radiusScale > 0.0f) || !std::isfinite(params.radiusScale)
            || !(params.minWeight >= 0.0f) || !std::isfinite(params.minWeight)) {
            YR_DEBUG_ALERT("SeedFill::setSource: 입력·매개변수가 맞지 않음", source.width, source.height, params.k);
            return false;
        }
        const uint64_t pixelCount = uint64_t(source.width) * source.height;
        if (fillMethod == SeedFillMethod::NORMALIZED_CONV) {
            // 수준: 0 = 원본 크기, 위로 반씩(올림) 1×1 까지. 값·정보는 수준을 이어 붙인 버퍼 하나씩.
            uint32_t lw = source.width, lh = source.height, total = 0, levels = 0;
            uint32_t ws[MAX_LEVELS], hs[MAX_LEVELS], offs[MAX_LEVELS];
            for (;;) {
                ws[levels] = lw; hs[levels] = lh; offs[levels] = total;
                total += lw * lh;
                ++levels;
                if (lw == 1 && lh == 1) { break; }
                lw = (lw + 1) / 2;
                lh = (lh + 1) / 2;
            }
            const uint64_t pyramidBytes = uint64_t(total) * 16;
            const GfxLimits& limits = Graphics::limits();
            if (pyramidBytes > limits.maxStorageBufferBinding || pyramidBytes > UINT32_MAX) {
                YR_DEBUG_ALERT("SeedFill::setSource: 피라미드가 장치 한도를 넘음", static_cast<unsigned long long>(pyramidBytes),
                               static_cast<unsigned long long>(limits.maxStorageBufferBinding));
                return false;
            }
            convInitPixels = convInitValues = convInitInfo = convInitMask = pullValues = pullInfo = pushValues = pushInfo = ShaderResourceSet();
            gaussHValues = gaussHInfo = gaussHSum = gaussVSum = gaussVInfo = gaussVResult = ShaderResourceSet();
            convValuesPixels = convValuesValues = convValuesInfo = ShaderResourceSet();
            outValues = outInfo = outResult = ShaderResourceSet();
            const bool same = result && source.width == width && source.height == height;
            if (!same) {
                pyramidValues = pyramidInfo = gaussSum = result = StorageBuffer();
                width = height = levelCount = 0;
                StorageBufferCreationOptions bo;
                bo.writable = true;
                bo.fixed = true;
                bo.size = uint32_t(pyramidBytes);
                pyramidValues = Graphics::createStorageBuffer(bo);
                pyramidInfo = pyramidValues ? Graphics::createStorageBuffer(bo) : StorageBuffer();
                bo.size = uint32_t(pixelCount * 16);
                gaussSum = pyramidInfo ? Graphics::createStorageBuffer(bo) : StorageBuffer();
                result = gaussSum ? Graphics::createStorageBuffer(bo) : StorageBuffer();
                if (!result) {
                    pyramidValues = pyramidInfo = gaussSum = StorageBuffer();
                    return false;
                }
                width = source.width;
                height = source.height;
                levelCount = levels;
                for (uint32_t i = 0; i < levels; ++i) { levelWidth[i] = ws[i]; levelHeight[i] = hs[i]; levelOffset[i] = offs[i]; }
            }
            fillParams = params;
            k = params.k;
            maskBuffer = source.mask != nullptr;
            maskChannel = source.maskChannel;
            maskThreshold = source.maskThreshold;
            // 세트: 셰이더마다 자리 배치가 달라 셰이더별로 만듦.
            ShaderResourceSetCreationOptions s;
            const StorageBuffer* one[1] = { source.pixels };
            s.storageBuffers = one;
            s.storageBufferCount = 1;
            bool initSets = false;
            if (maskBuffer) {
                // 따로 준 마스크: 정보만(마스크·정보) → 값(픽셀·값·정보) 두 패스(WebGPU 세트 셋 한도, seed_fill_conv_init_main.glsl)
                s.shader = &convInitMaskShader;
                one[0] = source.mask; s.set = 0; convInitMask = Graphics::createShaderResourceSet(s);
                one[0] = &pyramidInfo; s.set = 1; convInitInfo = Graphics::createShaderResourceSet(s);
                s.shader = &convValuesShader;
                one[0] = source.pixels; s.set = 0; convValuesPixels = Graphics::createShaderResourceSet(s);
                one[0] = &pyramidValues; s.set = 1; convValuesValues = Graphics::createShaderResourceSet(s);
                one[0] = &pyramidInfo; s.set = 2; convValuesInfo = Graphics::createShaderResourceSet(s);
                initSets = convInitMask && convInitInfo && convValuesPixels && convValuesValues && convValuesInfo;
            }
            else {
                s.shader = &convInitShader;
                one[0] = source.pixels; s.set = 0; convInitPixels = Graphics::createShaderResourceSet(s);
                one[0] = &pyramidValues; s.set = 1; convInitValues = Graphics::createShaderResourceSet(s);
                one[0] = &pyramidInfo; s.set = 2; convInitInfo = Graphics::createShaderResourceSet(s);
                initSets = convInitPixels && convInitValues && convInitInfo;
            }
            s.shader = &pullShader;
            one[0] = &pyramidValues; s.set = 0; pullValues = Graphics::createShaderResourceSet(s);
            one[0] = &pyramidInfo; s.set = 1; pullInfo = Graphics::createShaderResourceSet(s);
            s.shader = &pushShader;
            one[0] = &pyramidValues; s.set = 0; pushValues = Graphics::createShaderResourceSet(s);
            one[0] = &pyramidInfo; s.set = 1; pushInfo = Graphics::createShaderResourceSet(s);
            s.shader = &gaussHShader;
            one[0] = &pyramidValues; s.set = 0; gaussHValues = Graphics::createShaderResourceSet(s);
            one[0] = &pyramidInfo; s.set = 1; gaussHInfo = Graphics::createShaderResourceSet(s);
            one[0] = &gaussSum; s.set = 2; gaussHSum = Graphics::createShaderResourceSet(s);
            s.shader = &gaussVShader;
            one[0] = &gaussSum; s.set = 0; gaussVSum = Graphics::createShaderResourceSet(s);
            one[0] = &pyramidInfo; s.set = 1; gaussVInfo = Graphics::createShaderResourceSet(s);
            one[0] = &result; s.set = 2; gaussVResult = Graphics::createShaderResourceSet(s);
            s.shader = &convOutShader;
            one[0] = &pyramidValues; s.set = 0; outValues = Graphics::createShaderResourceSet(s);
            one[0] = &pyramidInfo; s.set = 1; outInfo = Graphics::createShaderResourceSet(s);
            one[0] = &result; s.set = 2; outResult = Graphics::createShaderResourceSet(s);
            if (!initSets || !pullValues || !pullInfo || !pushValues || !pushInfo
                || !gaussHValues || !gaussHInfo || !gaussHSum || !gaussVSum || !gaussVInfo || !gaussVResult || !outValues || !outInfo || !outResult) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("SeedFill::setSource: 세트(NORMALIZED_CONV)", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            stepCount = 0;
            running = true;
            return true;
        }
        const bool gather = fillMethod == SeedFillMethod::NEIGHBOR_GATHER;
        const uint32_t cap = gather ? 1u : params.k + 1;
        const uint64_t listBytes = pixelCount * cap * 4;
        const uint64_t gatherBytes = gather ? pixelCount * (params.k + 1) * 4 : 0;
        const uint64_t resultBytes = pixelCount * 16;
        const GfxLimits& limits = Graphics::limits();
        uint64_t largest = listBytes > resultBytes ? listBytes : resultBytes;
        largest = largest > gatherBytes ? largest : gatherBytes;
        if (largest > limits.maxStorageBufferBinding || largest > UINT32_MAX) {
            YR_DEBUG_ALERT("SeedFill::setSource: 버퍼가 장치 한도를 넘음", static_cast<unsigned long long>(largest),
                           static_cast<unsigned long long>(limits.maxStorageBufferBinding));
            return false;
        }

        // 크기·칸이 바뀌면 버퍼를 새로(앞 세트가 옛 버퍼를 쥐므로 세트부터 놓음).
        initSource = initMask = initTarget = gatherWrite = resolvePixels = resolveResult = ShaderResourceSet();
        jfaRead[0] = jfaRead[1] = jfaWrite[0] = jfaWrite[1] = ShaderResourceSet();
        gatherRead[0] = gatherRead[1] = resolveList[0] = resolveList[1] = ShaderResourceSet();
        const bool sameSize = result && source.width == width && source.height == height && params.k == k;
        if (!sameSize) {
            lists[0] = lists[1] = gathered = result = StorageBuffer();
            width = height = k = jfaCap = 0;
            StorageBufferCreationOptions bo;
            bo.writable = true;
            bo.fixed = true;
            bo.size = uint32_t(listBytes);
            lists[0] = Graphics::createStorageBuffer(bo);
            lists[1] = lists[0] ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            bo.size = uint32_t(gatherBytes);
            gathered = (lists[1] && gather) ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            bo.size = uint32_t(resultBytes);
            result = (lists[1] && (!gather || gathered)) ? Graphics::createStorageBuffer(bo) : StorageBuffer();
            if (!result) {
                lists[0] = lists[1] = gathered = StorageBuffer();
                return false;
            }
            width = source.width;
            height = source.height;
            k = params.k;
            jfaCap = cap;
        }
        fillParams = params;
        maskBuffer = source.mask != nullptr;
        maskChannel = source.maskChannel;
        maskThreshold = source.maskThreshold;

        // 세트
        ShaderResourceSetCreationOptions s;
        const StorageBuffer* one[1] = { source.pixels };
        s.shader = maskBuffer ? &initMaskShader : &initShader;
        s.set = 0;
        s.storageBuffers = one;
        s.storageBufferCount = 1;
        initSource = Graphics::createShaderResourceSet(s);
        bool ok = static_cast<bool>(initSource);
        if (ok && maskBuffer) {
            one[0] = source.mask;
            s.set = 2;
            initMask = Graphics::createShaderResourceSet(s);
            ok = static_cast<bool>(initMask);
        }
        one[0] = &lists[0];
        s.set = 1;
        initTarget = ok ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
        ok = ok && static_cast<bool>(initTarget);
        for (uint32_t i = 0; i < 2 && ok; ++i) {
            one[0] = &lists[i];
            s.shader = &jfaShader;
            s.set = 0;
            jfaRead[i] = Graphics::createShaderResourceSet(s);
            s.set = 1;
            jfaWrite[i] = jfaRead[i] ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
            ok = static_cast<bool>(jfaWrite[i]);
            if (ok && gather) {
                s.shader = &gatherShader;
                s.set = 0;
                gatherRead[i] = Graphics::createShaderResourceSet(s);
                ok = static_cast<bool>(gatherRead[i]);
            }
            if (ok && !gather) {
                s.shader = &resolveShader;
                s.set = 1;
                resolveList[i] = Graphics::createShaderResourceSet(s);
                ok = static_cast<bool>(resolveList[i]);
            }
        }
        if (ok && gather) {
            one[0] = &gathered;
            s.shader = &gatherShader;
            s.set = 1;
            gatherWrite = Graphics::createShaderResourceSet(s);
            s.shader = &resolveShader;
            resolveList[0] = gatherWrite ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
            ok = static_cast<bool>(resolveList[0]);
        }
        if (ok) {
            one[0] = source.pixels;
            s.shader = &resolveShader;
            s.set = 0;
            resolvePixels = Graphics::createShaderResourceSet(s);
            one[0] = &result;
            s.set = 2;
            resolveResult = resolvePixels ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
            ok = static_cast<bool>(resolveResult);
        }
        if (!ok) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("SeedFill::setSource: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }

        // JFA 단계 폭: 2^⌈log2 max⌉ / 2 부터 1 까지, 앞뒤 덧 단계(SeedFillJfaPasses).
        stepCount = 0;
        if (params.jfaPasses == SeedFillJfaPasses::ONE_PLUS_JFA) { steps[stepCount++] = 1; }
        uint32_t span = 1;
        const uint32_t side = width > height ? width : height;
        while (span < side) { span <<= 1; }
        for (uint32_t w = span >> 1; w >= 1; w >>= 1) { steps[stepCount++] = w; }
        if (params.jfaPasses == SeedFillJfaPasses::JFA_PLUS_1) { steps[stepCount++] = 1; }
        if (params.jfaPasses == SeedFillJfaPasses::JFA_PLUS_2) { steps[stepCount++] = 2; steps[stepCount++] = 1; }
        running = true;
        return true;
    }

    uint64_t SeedFill::memorySize() const noexcept {
        if (!result) { return 0; }
        const uint64_t pixelCount = uint64_t(width) * height;
        if (fillMethod == SeedFillMethod::NORMALIZED_CONV) {
            const uint64_t total = uint64_t(levelOffset[levelCount - 1]) + 1;
            return total * 16 * 2 + pixelCount * 16 * 2;
        }
        uint64_t bytes = pixelCount * jfaCap * 4 * 2 + pixelCount * 16;
        if (fillMethod == SeedFillMethod::NEIGHBOR_GATHER) { bytes += pixelCount * (k + 1) * 4; }
        return bytes;
    }

    void SeedFill::record(ComputePass& pass) {
        if (!running) { return; }
        const uint32_t gx = (width + 7) / 8, gy = (height + 7) / 8;
        if (fillMethod == SeedFillMethod::NORMALIZED_CONV) {
            struct InfoPush { int32_t info[4]; float param[4]; };
            struct LevelPush { int32_t size[4]; int32_t offset[4]; };
            struct OutPush { int32_t info[4]; float param[4]; float fallback[4]; };
            const int32_t top = int32_t(levelOffset[levelCount - 1]);
            const InfoPush initPush{ { int32_t(width), int32_t(height), 0, int32_t(maskChannel) }, { maskThreshold, 0.0f, 0.0f, 0.0f } };
            if (maskBuffer) {
                pass.bindPipeline(convInitMaskPipeline);
                pass.bindSet(0, convInitMask);
                pass.bindSet(1, convInitInfo);
                pass.push(&initPush, sizeof(initPush));
                pass.dispatch(gx, gy);
                pass.memoryBarrier();
                pass.bindPipeline(convValuesPipeline);
                pass.bindSet(0, convValuesPixels);
                pass.bindSet(1, convValuesValues);
                pass.bindSet(2, convValuesInfo);
                pass.push(&initPush, sizeof(initPush));
                pass.dispatch(gx, gy);
            }
            else {
                pass.bindPipeline(convInitPipeline);
                pass.bindSet(0, convInitPixels);
                pass.bindSet(1, convInitValues);
                pass.bindSet(2, convInitInfo);
                pass.push(&initPush, sizeof(initPush));
                pass.dispatch(gx, gy);
            }
            // pull: 수준 l − 1 → l
            pass.bindPipeline(pullPipeline);
            pass.bindSet(0, pullValues);
            pass.bindSet(1, pullInfo);
            for (uint32_t l = 1; l < levelCount; ++l) {
                pass.memoryBarrier();
                const LevelPush lp{ { int32_t(levelWidth[l]), int32_t(levelHeight[l]), int32_t(levelWidth[l - 1]), int32_t(levelHeight[l - 1]) },
                                    { int32_t(levelOffset[l - 1]), int32_t(levelOffset[l]), 0, 0 } };
                pass.push(&lp, sizeof(lp));
                pass.dispatch((levelWidth[l] + 7) / 8, (levelHeight[l] + 7) / 8);
            }
            // push: 수준 l + 1 → l(위에서 아래로)
            pass.bindPipeline(pushPipeline);
            pass.bindSet(0, pushValues);
            pass.bindSet(1, pushInfo);
            for (uint32_t l = levelCount - 1; l-- > 0;) {
                pass.memoryBarrier();
                const LevelPush lp{ { int32_t(levelWidth[l]), int32_t(levelHeight[l]), int32_t(levelWidth[l + 1]), int32_t(levelHeight[l + 1]) },
                                    { int32_t(levelOffset[l]), int32_t(levelOffset[l + 1]), 0, 0 } };
                pass.push(&lp, sizeof(lp));
                pass.dispatch((levelWidth[l] + 7) / 8, (levelHeight[l] + 7) / 8);
            }
            pass.memoryBarrier();
            const float* dv = fillParams.defaultValue;
            const int32_t mode = fillParams.kernel == SeedFillKernel::FRANKE_LITTLE ? 1 : 0;
            const OutPush op{ { int32_t(width), int32_t(height), top, mode }, { fillParams.radiusScale, 0.0f, 0.0f, 0.0f }, { dv[0], dv[1], dv[2], dv[3] } };
            // 마무리(PULL_PUSH·FRANKE_LITTLE), GAUSSIAN 은 바탕(pull-push 결과 — 세로 패스가 가중이 넉넉한 곳만 덮어씀)
            pass.bindPipeline(convOutPipeline);
            pass.bindSet(0, outValues);
            pass.bindSet(1, outInfo);
            pass.bindSet(2, outResult);
            pass.push(&op, sizeof(op));
            pass.dispatch(gx, gy);
            if (fillParams.kernel == SeedFillKernel::GAUSSIAN) {
                const InfoPush hp{ { int32_t(width), int32_t(height), top, 0 }, { fillParams.sigmaScale, 0.0f, 0.0f, 0.0f } };
                pass.bindPipeline(gaussHPipeline);
                pass.bindSet(0, gaussHValues);
                pass.bindSet(1, gaussHInfo);
                pass.bindSet(2, gaussHSum);
                pass.push(&hp, sizeof(hp));
                pass.dispatch(gx, gy);
                pass.memoryBarrier();
                const InfoPush vp{ { int32_t(width), int32_t(height), top, 0 }, { fillParams.sigmaScale, fillParams.minWeight, 0.0f, 0.0f } };
                pass.bindPipeline(gaussVPipeline);
                pass.bindSet(0, gaussVSum);
                pass.bindSet(1, gaussVInfo);
                pass.bindSet(2, gaussVResult);
                pass.push(&vp, sizeof(vp));
                pass.dispatch(gx, gy);
            }
            return;
        }
        struct InitPush { int32_t info[4]; float param[4]; };
        const InitPush initPush{ { int32_t(width), int32_t(height), int32_t(jfaCap), int32_t(maskChannel) }, { maskThreshold, 0.0f, 0.0f, 0.0f } };
        pass.bindPipeline(maskBuffer ? initMaskPipeline : initPipeline);
        pass.bindSet(0, initSource);
        pass.bindSet(1, initTarget);
        if (maskBuffer) { pass.bindSet(2, initMask); }
        pass.push(&initPush, sizeof(initPush));
        pass.dispatch(gx, gy);
        // JFA 단계: lists[cur] 를 읽어 lists[1 − cur] 에.
        uint32_t cur = 0;
        pass.bindPipeline(jfaPipeline);
        for (uint32_t i = 0; i < stepCount; ++i) {
            pass.memoryBarrier();
            const int32_t push[4] = { int32_t(width), int32_t(height), int32_t(jfaCap), int32_t(steps[i]) };
            pass.bindSet(0, jfaRead[cur]);
            pass.bindSet(1, jfaWrite[1 - cur]);
            pass.push(push, sizeof(push));
            pass.dispatch(gx, gy);
            cur = 1 - cur;
        }
        const bool gather = fillMethod == SeedFillMethod::NEIGHBOR_GATHER;
        if (gather) {
            pass.memoryBarrier();
            const int32_t push[4] = { int32_t(width), int32_t(height), int32_t(k + 1), 0 };
            pass.bindPipeline(gatherPipeline);
            pass.bindSet(0, gatherRead[cur]);
            pass.bindSet(1, gatherWrite);
            pass.push(push, sizeof(push));
            pass.dispatch(gx, gy);
        }
        pass.memoryBarrier();
        struct ResolvePush { int32_t info[4]; float param[4]; float fallback[4]; };
        const float* dv = fillParams.defaultValue;
        const ResolvePush resolvePush{ { int32_t(width), int32_t(height), int32_t(k + 1), int32_t(k) }, { fillParams.fallbackRadiusScale, 0.0f, 0.0f, 0.0f },
                                       { dv[0], dv[1], dv[2], dv[3] } };
        pass.bindPipeline(resolvePipeline);
        pass.bindSet(0, resolvePixels);
        pass.bindSet(1, gather ? resolveList[0] : resolveList[cur]);
        pass.bindSet(2, resolveResult);
        pass.push(&resolvePush, sizeof(resolvePush));
        pass.dispatch(gx, gy);
    }
}
