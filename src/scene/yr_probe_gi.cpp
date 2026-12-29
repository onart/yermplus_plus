#include "yr_probe_gi.h"
#include "yr_lit.h"
#include "yr_scene.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/probe_border_comp_yrsh.h"
#include "scene/probe_place_comp_yrsh.h"
#include "scene/probe_select_comp_yrsh.h"
#include "scene/probe_trace_comp_yrsh.h"
#include "scene/probe_shade_comp_yrsh.h"
#include "scene/probe_volume_select_comp_yrsh.h"
#include "scene/probe_volume_shade_comp_yrsh.h"
#include "scene/deferred_lighting_vert_yrsh.h"
#include "scene/deferred_probe_frag_yrsh.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include "../core/yr_array.h"

namespace yr {
    namespace {
        /// ProbeParams(probe_layout.glsl, std140).
        struct alignas(16) ProbeParamsData {
            uint32_t grid[4];
            float atlas[4];
            float blend[4];
            float clipmap[4][4];
            float clipmapInfo[4];
        };
        static_assert(sizeof(ProbeParamsData) == 128, "ProbeParams 는 128B");

        /// YrProbeRecord(probe_layout.glsl).
        struct ProbeRecordData {
            float positionValid[4];
            float normal[4];
        };
        static_assert(sizeof(ProbeRecordData) == 32, "YrProbeRecord 는 32B");

        constexpr uint32_t LEVEL_MAX = 4;
        constexpr uint32_t FOCUS_MAX = 8;      // probe_tracer.glsl YR_PROBE_FOCUS_MAX
        constexpr uint32_t RAY_MAX = 256;      // probe_tracer.glsl YR_PROBE_RAY_MAX
        constexpr uint32_t SELECT_LIST = 4;    // probe_tracer.glsl YR_PROBE_SELECT_LIST
        constexpr uint32_t RAY_BYTES = 32;     // YrProbeRay·YrProbeHit
        constexpr uint32_t GROUP_MAX = 65535;  // 디스패치 축 한도(모든 백엔드의 최소)
        constexpr uint32_t YR_VOLUME_STATE = 4; // probe_tracer.glsl YR_PROBE_VOLUME_STATE
        /// 고르기 버퍼·부피 단어 버퍼 끝의 간접 디스패치 인자 단어 수(spec-34 IBe 소급 ①): 표면 셋(광선·셰이딩·추적), 부피 넷(광선·셰이딩·적용·추적).
        constexpr uint32_t SELECT_ARGS_WORDS = 9;
        constexpr uint32_t VOLUME_ARGS_WORDS = 12;

        /// ProbeFrame(probe_tracer.glsl, std140).
        struct alignas(16) ProbeFrameData {
            uint32_t counts[4];
            uint32_t flags[4];
            uint32_t source[4];
            float knobs[4];
            float extra[4];
            float focus[FOCUS_MAX * 3][4];
            float directions[RAY_MAX][4];
            // ---- 부피(RT3c) ----
            uint32_t volume[4];
            uint32_t volumeSource[4];
            uint32_t volumeRays[4];
            float volumeKnobs[4];
            float frustum[4][4];
            int32_t centerCells[LEVEL_MAX][4];
            int32_t ringBase[LEVEL_MAX][4];
            int32_t previousCells[LEVEL_MAX][4];
            int32_t previousRing[LEVEL_MAX][4];
            float levelSize[4];
            float ambientSky[4];
            float ambientGround[4];
            float volumeDirections[RAY_MAX][4];
        };
        static_assert(sizeof(ProbeFrameData) == 80 + FOCUS_MAX * 48 + RAY_MAX * 16 + 64 + 64 + LEVEL_MAX * 64 + 48 + RAY_MAX * 16, "ProbeFrame");

        /// splitmix64(결정적 씨앗 → 64비트).
        uint64_t mixBits(uint64_t x) {
            x += 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            return x ^ (x >> 31);
        }
    }

    ProbeGI::ProbeGI() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("probe_gi");   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
    }

    ProbeGI::~ProbeGI() {
        if (view) { view->setProbeGI(nullptr); }
    }

    bool ProbeGI::create(const ProbeGIOptions& o) {
        if (o.directions < 2 || o.directions > 16 || o.clipmapCells < 4 || o.clipmapCells > 64 || (o.clipmapCells & 1u)
            || o.clipmapLevels < 1 || o.clipmapLevels > LEVEL_MAX || !(o.clipmapFirstCell > 0.0f) || !std::isfinite(o.clipmapFirstCell)
            || static_cast<uint32_t>(o.tracer) > static_cast<uint32_t>(ProbeTracer::EXTERNAL)) {
            YR_DEBUG_ALERT("ProbeGI::create: 옵션이 범위 밖", o.directions, o.clipmapCells, o.clipmapLevels);
            return false;
        }
        if (isCreated() && o.directions == options.directions && o.clipmapCells == options.clipmapCells
            && o.clipmapLevels == options.clipmapLevels && o.clipmapFirstCell == options.clipmapFirstCell && o.tracer == options.tracer) { return true; }
        if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_TEXTURE_TYPE);
            return false;
        }
        Texture made[12];
        const uint32_t n = o.clipmapCells;
        for (uint32_t i = 0; i < o.clipmapLevels * 3; ++i) {
            TextureCreationOptions t;
            t.type = TextureType::TEXTURE_3D;
            t.format = TextureFormat::RGBA16_FLOAT;
            t.width = t.height = t.depth = n;
            t.storage = true;   // 데이터 없이 0 으로 시작(첫 부피 실행이 모든 칸에 첫 값을 씀 — 머리말 "부피"). 디바이스를 되살려도 0
            made[i] = Graphics::createTexture(t);
            if (!made[i]) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI::create: 클립맵 텍스처", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
        }
        UniformBufferCreationOptions uo;
        uo.size = sizeof(ProbeParamsData);
        UniformBuffer madeParams = Graphics::createUniformBuffer(uo);
        SamplerCreationOptions so;
        so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
        Sampler madeSampler = Graphics::createSampler(so);
        SamplerCreationOptions lo;
        lo.addressU = lo.addressV = lo.addressW = AddressMode::REPEAT;   // 클립맵 고리 주소(probe_sample.glsl)
        Sampler madeLinear = Graphics::createSampler(lo);
        ShaderModuleCreationOptions mo{ probe_border_comp_yrsh, probe_border_comp_yrsh_size };
        ShaderModule madeShader = Graphics::createShaderModule(mo);
        ComputePipeline madePipeline;
        if (madeShader) {
            ComputePipelineCreationOptions cp;
            cp.computeShader = &madeShader;
            madePipeline = Graphics::createComputePipeline(cp);
        }
        if (!madeParams || !madeSampler || !madeLinear || !madePipeline) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI::create: 셰이더·버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        // 추적 실행(머리말 "실행")의 단계(표면 넷 + 부피 둘): RAY_QUERY 백엔드만(셰이더가 Vulkan·D3D12 에만 구워짐). 없으면 게시만 하는 노드.
        ShaderModule madeStages[STAGE_COUNT];
        ComputePipeline madeStagePipelines[STAGE_COUNT];
        UniformBuffer madeFrame;
        if (Graphics::supports(GfxFeature::RAY_QUERY)) {
            const ShaderModuleCreationOptions stageSources[STAGE_COUNT] = {
                { probe_place_comp_yrsh, probe_place_comp_yrsh_size }, { probe_select_comp_yrsh, probe_select_comp_yrsh_size },
                { probe_trace_comp_yrsh, probe_trace_comp_yrsh_size }, { probe_shade_comp_yrsh, probe_shade_comp_yrsh_size },
                { probe_volume_select_comp_yrsh, probe_volume_select_comp_yrsh_size }, { probe_volume_shade_comp_yrsh, probe_volume_shade_comp_yrsh_size } };
            for (uint32_t s = 0; s < STAGE_COUNT; ++s) {
                madeStages[s] = Graphics::createShaderModule(stageSources[s]);
                if (madeStages[s]) {
                    ComputePipelineCreationOptions cp;
                    cp.computeShader = &madeStages[s];
                    madeStagePipelines[s] = Graphics::createComputePipeline(cp);
                }
                if (!madeStagePipelines[s]) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI::create: 추적 단계 셰이더", s, static_cast<uint32_t>(Graphics::lastResult())); }
                    return false;
                }
            }
            UniformBufferCreationOptions fo;
            fo.size = sizeof(ProbeFrameData);
            fo.fixed = false;
            madeFrame = Graphics::createUniformBuffer(fo);
            if (!madeFrame) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI::create: 프레임 버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
        }
        const bool directionsChanged = o.directions != options.directions;
        options = o;
        for (uint32_t i = 0; i < 12; ++i) { clipmap[i] = made[i]; }
        params = madeParams;
        pointSampler = madeSampler;
        linearSampler = madeLinear;
        borderShader = madeShader;
        borderPipeline = madePipeline;
        for (uint32_t s = 0; s < STAGE_COUNT; ++s) {
            shaders[s] = madeStages[s];
            pipelines[s] = madeStagePipelines[s];
            stageSets[s][0] = stageSets[s][1] = ShaderResourceSet();
        }
        computeView = ShaderResourceSet();
        frameBuffer = madeFrame;
        for (const detail::GfxObject*& h : traceHandles) { h = nullptr; }
        borderSets[0] = borderSets[1] = ShaderResourceSet();
        if (directionsChanged) { fittedTile = 0; }   // 아틀라스 칸 크기가 바뀜
        for (vec3& c : centers) { c = vec3(0.0f); }
        volumeWords = volumeStaging = StorageBuffer();   // 칸 수가 바뀔 수 있음 → fitTrace 가 다시 잡음
        volumeCapacity = 0;
        volumeSlots = 0;
        volumeFresh = true;
        fitSurface();
        return true;
    }

    bool ProbeGI::setInput(const ProbeGIInput& in) {
        if (in.depth && in.normal && (in.depth.width() != in.normal.width() || in.depth.height() != in.normal.height())) {
            YR_DEBUG_ALERT("ProbeGI::setInput: 깊이와 법선의 크기가 다름");
            return false;
        }
        if (static_cast<uint32_t>(in.encoding) > static_cast<uint32_t>(ProbeNormalEncoding::GBUFFER)) {
            YR_DEBUG_ALERT("ProbeGI::setInput: 부호화가 열거형 밖", static_cast<uint32_t>(in.encoding));
            return false;
        }
        input = in;
        fitSurface();   // 접근자 핸들이 바로 생김(윗단이 자기 노드의 세트를 만들 수 있게)
        return true;
    }

    bool ProbeGI::setBudget(const ProbeGIBudget& b) {
        if (b.tileSize == 0 || !(b.blendThreshold > 0.0f) || !(b.depthThreshold > 0.0f) || !(b.normalPower >= 0.0f)
            || !std::isfinite(b.blendThreshold) || !std::isfinite(b.depthThreshold) || !std::isfinite(b.normalPower)
            || !(b.updateFraction > 0.0f && b.updateFraction <= 1.0f) || b.raysPerProbe == 0 || b.raysPerProbe > RAY_MAX
            || !(b.hysteresis >= 0.0f && b.hysteresis < 1.0f) || !(b.reprojectDepth > 0.0f) || !std::isfinite(b.reprojectDepth)
            || !(b.reprojectNormal >= -1.0f && b.reprojectNormal <= 1.0f) || !(b.adaptiveThreshold > 0.0f) || !std::isfinite(b.adaptiveThreshold)
            || !(b.rayOffset >= 0.0f) || !std::isfinite(b.rayOffset) || !(b.rayLength > 0.0f) || !std::isfinite(b.rayLength)
            || !(b.volumeUpdateFraction >= 0.0f && b.volumeUpdateFraction <= 1.0f) || b.volumeRaysPerCell == 0 || b.volumeRaysPerCell > RAY_MAX
            || !(b.volumeHysteresis >= 0.0f && b.volumeHysteresis < 1.0f) || !(b.frustumMargin >= 0.0f) || !std::isfinite(b.frustumMargin)
            || !(b.outerBandRate >= 0.0f && b.outerBandRate <= 1.0f)) {
            YR_DEBUG_ALERT("ProbeGI::setBudget: 손잡이가 범위 밖", b.tileSize, b.raysPerProbe);
            return false;
        }
        budget = b;
        fitSurface();
        return true;
    }

    bool ProbeGI::setAccel(SceneAccelBuilder* builder) {
        if (builder && !Graphics::supports(GfxFeature::RAY_QUERY)) {
            YR_DEBUG_ALERT("ProbeGI::setAccel: RAY_QUERY 가 없는 백엔드");
            return false;
        }
        if (builder && builder->getGeometryAccess() != SceneGeometryAccess::POOL) {
            YR_DEBUG_ALERT("ProbeGI::setAccel: 빌더의 기하 접근이 POOL 이 아님(SceneAccelBuilder::setGeometryAccess)");
            return false;
        }
        accel = builder;
        return true;
    }

    bool ProbeGI::requestFocus(const ProbeFocusRequest& r) {
        const bool finite = std::isfinite(r.a.x) && std::isfinite(r.a.y) && std::isfinite(r.a.z) && std::isfinite(r.b.x) && std::isfinite(r.b.y)
            && std::isfinite(r.b.z) && std::isfinite(r.radius);
        if (!finite || static_cast<uint32_t>(r.shape) > static_cast<uint32_t>(ProbeFocusShape::CAPSULE) || r.frames == 0
            || ((r.shape == ProbeFocusShape::SPHERE || r.shape == ProbeFocusShape::CAPSULE) && !(r.radius > 0.0f))
            || !(r.hysteresis < 1.0f) || !std::isfinite(r.hysteresis)) {
            YR_DEBUG_ALERT("ProbeGI::requestFocus: 요청이 잘못됨", static_cast<uint32_t>(r.shape), r.frames);
            return false;
        }
        if (focus.size() >= FOCUS_MAX) {
            YR_DEBUG_ALERT("ProbeGI::requestFocus: 요청이 8 개를 넘음");
            return false;
        }
        focus.pushBack({ r, r.frames });
        return true;
    }

    vec3 ProbeGI::clipmapCenter(uint32_t level) const {
        return level < options.clipmapLevels && level < LEVEL_MAX ? centers[level] : vec3(0.0f);
    }

    uint64_t ProbeGI::memorySize() const {
        if (!isCreated()) { return 0; }
        const uint64_t n = options.clipmapCells, cells = uint64_t(options.clipmapLevels) * n * n * n;
        uint64_t bytes = cells * 3 * 8 + sizeof(ProbeParamsData);   // 클립맵(RGBA16F, 계단 × 채널)
        if (pipelines[SHADE]) { bytes += sizeof(ProbeFrameData); }
        if (atlas) {
            const uint64_t cell = options.directions + 2;
            bytes += uint64_t(columns) * rows * sizeof(ProbeRecordData) * 2;           // 읽는 쪽·작업 기록
            bytes += uint64_t(columns) * cell * uint64_t(rows) * cell * 8 * 2;         // 안쪽·읽는 쪽 아틀라스
        }
        if (rays) {
            bytes += (uint64_t(SELECT_LIST) + slotCapacity + SELECT_ARGS_WORDS) * 4;
            bytes += (uint64_t(slotCapacity) * rayCapacity + uint64_t(volumeCapacity) * volumeRayFit) * RAY_BYTES * 2;   // 광선·맞음
        }
        if (volumeWords) { bytes += (uint64_t(YR_VOLUME_STATE) + cells + volumeCapacity + VOLUME_ARGS_WORDS) * 4 + uint64_t(volumeCapacity) * 48; }
        return bytes;
    }

    const Texture& ProbeGI::clipmapSH(uint32_t i) const {
        static const Texture empty;
        if (i >= options.clipmapLevels * 3) { YR_DEBUG_ALERT("ProbeGI::clipmapSH: 번호가 범위 밖", i); return empty; }
        return clipmap[i];
    }

    bool ProbeGI::fitSurface() {
        if (!isCreated() || !input.depth || !input.normal) {
            records = work = StorageBuffer();
            irradiance = atlas = Texture();
            borderSets[0] = borderSets[1] = ShaderResourceSet();
            columns = rows = fittedTile = fittedWidth = fittedHeight = 0;
            return false;
        }
        const uint32_t w = input.depth.width(), h = input.depth.height();
        if (fittedTile == budget.tileSize && fittedWidth == w && fittedHeight == h && atlas) { return true; }
        const uint32_t cols = (w + budget.tileSize - 1) / budget.tileSize, rws = (h + budget.tileSize - 1) / budget.tileSize;
        const uint32_t cell = options.directions + 2;
        Array<ProbeRecordData> init(size_t(cols) * rws);
        for (ProbeRecordData& r : init) {
            std::memset(&r, 0, sizeof(r));
            r.positionValid[3] = -1.0f;   // 무효로 시작
        }
        StorageBufferCreationOptions bo;
        bo.size = uint32_t(init.size() * sizeof(ProbeRecordData));
        bo.writable = true;
        bo.initialData = init.data();
        StorageBuffer madeRecords = Graphics::createStorageBuffer(bo);
        StorageBuffer madeWork = Graphics::createStorageBuffer(bo);
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA16_FLOAT;
        to.width = cols * cell;
        to.height = rws * cell;
        to.storage = true;
        Texture madeInterior = Graphics::createTexture(to);
        Texture madeAtlas = Graphics::createTexture(to);
        if (!madeRecords || !madeWork || !madeInterior || !madeAtlas) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI: 표면 자원", static_cast<uint32_t>(Graphics::lastResult()), cols, rws); }
            return false;
        }
        records = madeRecords;
        work = madeWork;
        irradiance = madeInterior;
        atlas = madeAtlas;
        borderSets[0] = borderSets[1] = ShaderResourceSet();
        columns = cols;
        rows = rws;
        fittedTile = budget.tileSize;
        fittedWidth = w;
        fittedHeight = h;
        resurfaced = true;   // 지난 기록·아틀라스가 없음 → 다음 실행은 끊긴 것으로
        return fitBorder();
    }

    bool ProbeGI::fitBorder() {
        if (!records || !atlas) { return false; }
        if (borderSets[0] && borderSets[1]) { return true; }
        const StorageBuffer* writeBuffers[1] = { &records };
        const Texture* writeTextures[1] = { &atlas };
        ShaderResourceSetCreationOptions wo;
        wo.shader = &borderShader;
        wo.set = 0;
        wo.storageBuffers = writeBuffers;
        wo.storageBufferCount = 1;
        wo.storageTextures = writeTextures;
        wo.storageTextureCount = 1;
        const StorageBuffer* readBuffers[1] = { &work };
        const Texture* readTextures[1] = { &irradiance };
        const Sampler* readSamplers[1] = { &pointSampler };
        ShaderResourceSetCreationOptions ro;
        ro.shader = &borderShader;
        ro.set = 2;
        ro.storageBuffers = readBuffers;
        ro.storageBufferCount = 1;
        ro.textures = readTextures;
        ro.textureCount = 1;
        ro.samplers = readSamplers;
        ro.samplerCount = 1;
        ShaderResourceSet made[2] = { Graphics::createShaderResourceSet(wo), Graphics::createShaderResourceSet(ro) };
        if (!made[0] || !made[1]) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI: 게시 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        borderSets[0] = made[0];
        borderSets[1] = made[1];
        return true;
    }

    bool ProbeGI::fitTrace(const UniformBuffer& viewBuffer) {
        const Scene3DBase* scene = accel ? accel->getScene() : nullptr;
        const AccelerationStructure& tlas = accel ? accel->topLevel() : AccelerationStructure();
        if (!pipelines[SHADE] || !scene || !tlas || !scene->instanceRecords() || !accel->geometryPool() || !accel->geometryTable()
            || !records || !viewBuffer || columns == 0) { return false; }

        // 슬롯 상한: 기본 + 덧(요청 합의 상한 / R). 상한이 바뀌면 고르기·광선·맞음을 새로 만듭니다.
        const uint32_t probes = columns * rows;
        const uint32_t base = yr::min(probes, yr::max(1u, static_cast<uint32_t>(std::ceil(double(probes) * budget.updateFraction))));
        const uint32_t capacity = yr::min(base + budget.focusRayLimit / budget.raysPerProbe, GROUP_MAX);
        // 부피 슬롯 상한(머리말 "부피"): 기본(올림(모든 칸 × 비율)) + 덧(요청 합의 상한 / volumeRays). 비율 0 이면 부피 자원을 두지 않음.
        const uint32_t n = options.clipmapCells, cells = options.clipmapLevels * n * n * n;
        const uint32_t volumeBase = budget.volumeUpdateFraction > 0.0f
            ? yr::min(cells, yr::max(1u, static_cast<uint32_t>(std::ceil(double(cells) * budget.volumeUpdateFraction)))) : 0u;
        uint32_t volumeCap = volumeBase ? yr::min(volumeBase + budget.focusRayLimit / budget.volumeRaysPerCell, GROUP_MAX) : 0u;
        // 광선·맞음은 표면 슬롯 × R + 부피 슬롯 × volumeRays 칸이 든 저장 버퍼 하나입니다. 장치의 저장 버퍼 한도(GfxLimits — 바인딩 하나·버퍼 전체,
        // 예: Adreno 740 의 128 MiB)에 들도록 부피 슬롯 상한을 줄입니다. 한 프레임에 갱신하는 부피 칸이 줄 뿐(volumeSlots ≤ volumeCapacity)
        // 결과의 뜻은 같습니다. 표면만으로 넘으면 실패입니다.
        const GfxLimits& limits = Graphics::limits();
        const uint64_t rayLimit = yr::min<uint64_t>(yr::min(limits.maxStorageBufferBinding, limits.maxStorageBufferTotal), UINT32_MAX) / RAY_BYTES;
        const uint64_t surfaceRays = uint64_t(capacity) * budget.raysPerProbe;
        if (surfaceRays > rayLimit) {
            YR_DEBUG_ALERT("ProbeGI: 표면 광선만으로 저장 버퍼 한도를 넘음", capacity, budget.raysPerProbe, limits.maxStorageBufferBinding);
            return false;
        }
        const uint64_t volumeFit = volumeCap ? (rayLimit - surfaceRays) / budget.volumeRaysPerCell : 0u;
        const bool volumeLimited = volumeCap > volumeFit;
        if (volumeLimited) { volumeCap = static_cast<uint32_t>(volumeFit); }
        if (capacity != slotCapacity || budget.raysPerProbe != rayCapacity || volumeCap != volumeCapacity || budget.volumeRaysPerCell != volumeRayFit
            || !rays) {
            StorageBufferCreationOptions so;
            so.size = (SELECT_LIST + capacity + SELECT_ARGS_WORDS) * 4;   // 끝 단어는 간접 디스패치 인자(spec-34 IBe)
            so.writable = true;
            so.indirect = true;
            StorageBuffer madeSelect = Graphics::createStorageBuffer(so);
            StorageBufferCreationOptions ro;
            ro.size = (capacity * budget.raysPerProbe + volumeCap * budget.volumeRaysPerCell) * RAY_BYTES;
            ro.writable = true;
            StorageBuffer madeRays = Graphics::createStorageBuffer(ro);
            StorageBuffer madeHits = madeRays ? Graphics::createStorageBuffer(ro) : StorageBuffer();
            // 알림에 찍을 결과는 실패한 생성의 것(lastResult 는 뒤의 성공한 생성으로 덮일 수 있음)
            const GfxResult failed = madeRays && madeHits ? GfxResult::OK : Graphics::lastResult();
            if (madeRays && madeHits && volumeLimited) {
                YR_LOG("[ProbeGI] storage buffer limit %llu bytes: volume slots capped at %u (rays %u bytes)\n",
                    static_cast<unsigned long long>(limits.maxStorageBufferBinding), volumeCap, ro.size);
            }
            StorageBuffer madeWords, madeStaging;
            if (volumeCap) {   // 칸 상태는 0(새로)으로 시작 — 값은 남고 고르기만 새로 시작
                StorageBufferCreationOptions wo;
                wo.size = uint32_t((size_t(YR_VOLUME_STATE) + cells + volumeCap + VOLUME_ARGS_WORDS) * 4);   // 끝은 간접 인자(spec-34 IBe)
                wo.writable = true;
                wo.indirect = true;
                madeWords = Graphics::createStorageBuffer(wo);
                StorageBufferCreationOptions to;
                to.size = volumeCap * 48;
                to.writable = true;
                madeStaging = Graphics::createStorageBuffer(to);
            }
            if (!madeSelect || !madeRays || !madeHits || (volumeCap && (!madeWords || !madeStaging))) {
                // 결과는 실패한 생성의 것(광선·맞음이 실패했으면 그 결과 — lastResult 는 뒤의 성공한 생성으로 덮였을 수 있음)
                const GfxResult why = failed != GfxResult::OK ? failed : Graphics::lastResult();
                if (why != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("ProbeGI: 추적 버퍼", static_cast<uint32_t>(why), capacity, volumeCap);
                }
                return false;
            }
            selection = madeSelect;
            rays = madeRays;
            hits = madeHits;
            volumeWords = madeWords;
            volumeStaging = madeStaging;
            slotCapacity = capacity;
            rayCapacity = budget.raysPerProbe;
            volumeCapacity = volumeCap;
            volumeRayFit = budget.volumeRaysPerCell;
        }

        const StorageBuffer& instances = scene->instanceRecords();
        const StorageBuffer& pool = accel->geometryPool();
        const StorageBuffer& table = accel->geometryTable();
        const detail::GfxObject* now[18] = { viewBuffer.get(), work.get(), records.get(), irradiance.get(), atlas.get(), input.depth.get(),
            input.normal.get(), selection.get(), rays.get(), hits.get(), tlas.get(), instances.get(), pool.get(), table.get(), params.get(),
            clipmap[0].get(), volumeWords.get(), volumeStaging.get() };
        if (computeView && std::memcmp(now, traceHandles, sizeof(now)) == 0) { return true; }
        for (const detail::GfxObject*& h : traceHandles) { h = nullptr; }

        // 세트 1 프로브 컴퓨트 판(probe_layout.glsl YR_PROBE_COMPUTE): ProbeParams + 보기 + 클립맵[12](없는 계단은 첫 계단) + 선형
        const uint32_t levels = options.clipmapLevels;
        const Texture* clip[12];
        for (uint32_t i = 0; i < 12; ++i) { clip[i] = &clipmap[i < levels * 3 ? i : i % 3]; }
        const UniformBuffer* viewStatics[1] = { &params };
        const UniformBuffer* viewDynamics[1] = { &viewBuffer };
        const Sampler* linear[1] = { &linearSampler };
        ShaderResourceSetCreationOptions vo;
        vo.shader = &shaders[PLACE];
        vo.set = 1;
        vo.uniformBuffers = viewStatics;
        vo.uniformBufferCount = 1;
        vo.dynamicUniformBuffers = viewDynamics;
        vo.dynamicUniformBufferCount = 1;
        vo.textures = clip;
        vo.textureCount = 12;
        vo.samplers = linear;
        vo.samplerCount = 1;
        ShaderResourceSet madeView = Graphics::createShaderResourceSet(vo);

        const UniformBuffer* frames[1] = { &frameBuffer };
        const Sampler* point[1] = { &pointSampler };
        const AccelerationStructure* structures[1] = { &tlas };
        ShaderResourceSet made[STAGE_COUNT][2];
        {   // 배치: 0 = 작업 기록 + 안쪽, 2 = 프레임 + 게시된 기록 + (깊이·법선·지난 아틀라스) + 점
            const StorageBuffer* wb[1] = { &work };
            const Texture* wt[1] = { &irradiance };
            ShaderResourceSetCreationOptions w;
            w.shader = &shaders[PLACE];
            w.set = 0;
            w.storageBuffers = wb;
            w.storageBufferCount = 1;
            w.storageTextures = wt;
            w.storageTextureCount = 1;
            made[PLACE][0] = Graphics::createShaderResourceSet(w);
            const StorageBuffer* rb[1] = { &records };
            const Texture* rt[3] = { &input.depth, &input.normal, &atlas };
            ShaderResourceSetCreationOptions r;
            r.shader = &shaders[PLACE];
            r.set = 2;
            r.uniformBuffers = frames;
            r.uniformBufferCount = 1;
            r.storageBuffers = rb;
            r.storageBufferCount = 1;
            r.textures = rt;
            r.textureCount = 3;
            r.samplers = point;
            r.samplerCount = 1;
            made[PLACE][1] = Graphics::createShaderResourceSet(r);
        }
        {   // 고르기: 0 = 고르기 + 광선, 2 = 프레임 + 작업 기록
            const StorageBuffer* wb[2] = { &selection, &rays };
            ShaderResourceSetCreationOptions w;
            w.shader = &shaders[SELECT];
            w.set = 0;
            w.storageBuffers = wb;
            w.storageBufferCount = 2;
            made[SELECT][0] = Graphics::createShaderResourceSet(w);
            const StorageBuffer* rb[1] = { &work };
            ShaderResourceSetCreationOptions r;
            r.shader = &shaders[SELECT];
            r.set = 2;
            r.uniformBuffers = frames;
            r.uniformBufferCount = 1;
            r.storageBuffers = rb;
            r.storageBufferCount = 1;
            made[SELECT][1] = Graphics::createShaderResourceSet(r);
        }
        {   // 추적: 0 = 맞음, 2 = 광선 + TLAS
            const StorageBuffer* wb[1] = { &hits };
            ShaderResourceSetCreationOptions w;
            w.shader = &shaders[TRACE];
            w.set = 0;
            w.storageBuffers = wb;
            w.storageBufferCount = 1;
            made[TRACE][0] = Graphics::createShaderResourceSet(w);
            const StorageBuffer* rb[1] = { &rays };
            ShaderResourceSetCreationOptions r;
            r.shader = &shaders[TRACE];
            r.set = 2;
            r.storageBuffers = rb;
            r.storageBufferCount = 1;
            r.accelerationStructures = structures;
            r.accelerationStructureCount = 1;
            made[TRACE][1] = Graphics::createShaderResourceSet(r);
        }
        {   // 셰이딩: 0 = 작업 기록 + 안쪽, 2 = 프레임 + 고르기·광선·맞음·인스턴스·풀·표 + TLAS
            const StorageBuffer* wb[1] = { &work };
            const Texture* wt[1] = { &irradiance };
            ShaderResourceSetCreationOptions w;
            w.shader = &shaders[SHADE];
            w.set = 0;
            w.storageBuffers = wb;
            w.storageBufferCount = 1;
            w.storageTextures = wt;
            w.storageTextureCount = 1;
            made[SHADE][0] = Graphics::createShaderResourceSet(w);
            const StorageBuffer* rb[6] = { &selection, &rays, &hits, &instances, &pool, &table };
            ShaderResourceSetCreationOptions r;
            r.shader = &shaders[SHADE];
            r.set = 2;
            r.uniformBuffers = frames;
            r.uniformBufferCount = 1;
            r.storageBuffers = rb;
            r.storageBufferCount = 6;
            r.accelerationStructures = structures;
            r.accelerationStructureCount = 1;
            made[SHADE][1] = Graphics::createShaderResourceSet(r);
        }
        if (volumeCapacity) {
            {   // 부피 고르기: 0 = 부피 단어 + 광선 + 클립맵 저장 3D[12], 2 = 프레임 + staging
                const StorageBuffer* wb[2] = { &volumeWords, &rays };
                ShaderResourceSetCreationOptions w;
                w.shader = &shaders[VOLUME_SELECT];
                w.set = 0;
                w.storageBuffers = wb;
                w.storageBufferCount = 2;
                w.storageTextures = clip;
                w.storageTextureCount = 12;
                made[VOLUME_SELECT][0] = Graphics::createShaderResourceSet(w);
                const StorageBuffer* rb[1] = { &volumeStaging };
                ShaderResourceSetCreationOptions r;
                r.shader = &shaders[VOLUME_SELECT];
                r.set = 2;
                r.uniformBuffers = frames;
                r.uniformBufferCount = 1;
                r.storageBuffers = rb;
                r.storageBufferCount = 1;
                made[VOLUME_SELECT][1] = Graphics::createShaderResourceSet(r);
            }
            {   // 부피 셰이딩: 0 = staging, 2 = 프레임 + 부피 단어·광선·맞음·인스턴스·풀·표 + TLAS
                const StorageBuffer* wb[1] = { &volumeStaging };
                ShaderResourceSetCreationOptions w;
                w.shader = &shaders[VOLUME_SHADE];
                w.set = 0;
                w.storageBuffers = wb;
                w.storageBufferCount = 1;
                made[VOLUME_SHADE][0] = Graphics::createShaderResourceSet(w);
                const StorageBuffer* rb[6] = { &volumeWords, &rays, &hits, &instances, &pool, &table };
                ShaderResourceSetCreationOptions r;
                r.shader = &shaders[VOLUME_SHADE];
                r.set = 2;
                r.uniformBuffers = frames;
                r.uniformBufferCount = 1;
                r.storageBuffers = rb;
                r.storageBufferCount = 6;
                r.accelerationStructures = structures;
                r.accelerationStructureCount = 1;
                made[VOLUME_SHADE][1] = Graphics::createShaderResourceSet(r);
            }
        }
        bool ok = static_cast<bool>(madeView);
        for (uint32_t s = 0; s < STAGE_COUNT; ++s) {
            if ((s == VOLUME_SELECT || s == VOLUME_SHADE) && !volumeCapacity) { continue; }
            ok = ok && made[s][0] && made[s][1];
        }
        if (!ok) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI: 추적 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        computeView = madeView;
        for (uint32_t s = 0; s < STAGE_COUNT; ++s) {
            stageSets[s][0] = made[s][0];
            stageSets[s][1] = made[s][1];
        }
        std::memcpy(traceHandles, now, sizeof(now));
        return true;
    }

    void ProbeGI::update(const vec3& camera, const cmat4& viewProj, const vec4& ambientSky, const vec4& ambientGround, const UniformBuffer& viewBuffer,
                         uint32_t index, bool cut) {
        if (!isCreated()) { return; }
        ++frame;
        viewIndex = index;
        const uint32_t restored = detail::deviceRestoreCount();
        if (restores != restored) {
            // 디바이스를 되살림(spec-62): 쌓은 것이 모두 0 이라 처음부터 다시 쌓음. 기록 둘만 처음 내용(무효)이 있어 다시 채움(윗단이 든 핸들은 그대로)
            restores = restored;
            if (detail::isLostObject(records.get()) || detail::isLostObject(work.get())) {
                Array<ProbeRecordData> init(size_t(columns) * rows);
                for (ProbeRecordData& r : init) {
                    std::memset(&r, 0, sizeof(r));
                    r.positionValid[3] = -1.0f;
                }
                StorageBufferCreationOptions bo;
                bo.size = uint32_t(init.size() * sizeof(ProbeRecordData));
                bo.writable = true;
                bo.initialData = init.data();
                for (StorageBuffer* b : { &records, &work }) {
                    if (detail::isLostObject(b->get()) && !b->recreate(bo) && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ProbeGI: 되살린 뒤 기록을 다시 채우지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                }
            }
            resurfaced = true;
            volumeFresh = true;
        }
        fitSurface();
        ProbeParamsData d{};
        d.grid[0] = columns;
        d.grid[1] = rows;
        d.grid[2] = budget.tileSize;
        d.grid[3] = options.directions;
        const uint32_t cell = options.directions + 2;
        d.atlas[0] = columns ? 1.0f / float(columns * cell) : 0.0f;
        d.atlas[1] = rows ? 1.0f / float(rows * cell) : 0.0f;
        d.atlas[2] = float(cell);
        d.blend[0] = budget.blendThreshold;
        d.blend[1] = budget.depthThreshold;
        d.blend[2] = budget.normalPower;
        d.blend[3] = float(options.clipmapLevels);
        float size = options.clipmapFirstCell;
        int32_t cellsNow[LEVEL_MAX][3]{};
        for (uint32_t l = 0; l < LEVEL_MAX; ++l) {
            if (l < options.clipmapLevels) {   // 가운데 = 카메라를 칸 크기의 배수로(칸 경계가 고리 주소와 맞음)
                const float cam[3] = { camera.x, camera.y, camera.z };
                for (int k = 0; k < 3; ++k) {
                    const double c = std::round(double(cam[k]) / size);
                    cellsNow[l][k] = static_cast<int32_t>(yr::max(-1.0e9, yr::min(1.0e9, c)));
                }
                centers[l] = vec3(float(cellsNow[l][0]) * size, float(cellsNow[l][1]) * size, float(cellsNow[l][2]) * size);
            }
            const vec3& c = centers[l < options.clipmapLevels ? l : options.clipmapLevels - 1];
            d.clipmap[l][0] = c.x;
            d.clipmap[l][1] = c.y;
            d.clipmap[l][2] = c.z;
            d.clipmap[l][3] = size;
            size *= 2.0f;
        }
        d.clipmapInfo[0] = float(options.clipmapCells);
        d.clipmapInfo[1] = 1.0f / float(options.clipmapCells);
        params.update(&d);
        static_assert(sizeof(d) == sizeof(paramsCopy), "paramsCopy 는 ProbeParams 크기");
        std::memcpy(paramsCopy, &d, sizeof(d));
        fitBorder();

        // ---- 추적(머리말 "실행") ----
        focus.erase(yr::removeIf(focus.begin(), focus.end(), [](const Focus& f) { return f.left == 0; }), focus.end());
        tracing = fitTrace(viewBuffer);
        // 부피(머리말 "부피"): 이번 실행이 칸을 고치는가. 쉬는 실행이 있으면 다음 부피 실행은 모든 칸을 새로(가운데가 옮겨도 무효화하지 않았음).
        const bool volumeOn = tracing && volumeCapacity > 0 && budget.volumeUpdateFraction > 0.0f;
        movedLevels = 0;
        for (uint32_t l = 0; l < options.clipmapLevels; ++l) {
            const bool moved = cellsNow[l][0] != centerCells[l][0] || cellsNow[l][1] != centerCells[l][1] || cellsNow[l][2] != centerCells[l][2];
            if (volumeOn && (volumeFresh || moved)) { movedLevels |= 1u << l; }
            for (int k = 0; k < 3; ++k) {
                previousCells[l][k] = centerCells[l][k];
                centerCells[l][k] = cellsNow[l][k];
            }
        }
        if (!volumeOn) {
            volumeFresh = true;
            volumeSlots = 0;
        }
        if (!tracing) { return; }
        const uint32_t probes = columns * rows;
        const uint32_t base = yr::min(probes, yr::max(1u, static_cast<uint32_t>(std::ceil(double(probes) * budget.updateFraction))));
        uint64_t extraRays = 0;
        for (const Focus& f : focus) { extraRays += f.request.extraRays; }
        extraRays = yr::min<uint64_t>(extraRays, budget.focusRayLimit);
        frameSlots = yr::min(base + static_cast<uint32_t>(extraRays / budget.raysPerProbe), slotCapacity);
        const uint32_t R = budget.raysPerProbe, volumeRays = budget.volumeRaysPerCell;
        const uint32_t n = options.clipmapCells, cells = options.clipmapLevels * n * n * n;
        const uint32_t volumeBase = volumeOn
            ? yr::min(cells, yr::max(1u, static_cast<uint32_t>(std::ceil(double(cells) * budget.volumeUpdateFraction)))) : 0u;
        if (volumeOn) { volumeSlots = yr::min(volumeBase + static_cast<uint32_t>(extraRays / volumeRays), volumeCapacity); }

        static ProbeFrameData f;   // 9KB — tick 스레드 전용(머리말 "스레드")
        std::memset(&f, 0, sizeof(f));
        f.counts[0] = probes;
        f.counts[1] = frameSlots;
        f.counts[2] = R;
        f.counts[3] = static_cast<uint32_t>(frame);
        f.flags[0] = (cut || resurfaced) ? 1u : 0u;
        f.flags[1] = (budget.directionalShadow ? 1u : 0u) | (budget.localShadow ? 2u : 0u);
        f.flags[2] = budget.adaptiveHysteresis ? 1u : 0u;
        f.flags[3] = static_cast<uint32_t>(focus.size());
        f.source[0] = fittedWidth;
        f.source[1] = fittedHeight;
        f.source[2] = input.encoding == ProbeNormalEncoding::GBUFFER ? 1u : 0u;
        f.source[3] = yr::min(base, frameSlots);
        f.knobs[0] = budget.hysteresis;
        f.knobs[1] = budget.reprojectDepth;
        f.knobs[2] = budget.reprojectNormal;
        f.knobs[3] = budget.adaptiveThreshold;
        f.extra[0] = budget.rayOffset;
        f.extra[1] = budget.rayLength;
        for (size_t i = 0; i < focus.size(); ++i) {
            const ProbeFocusRequest& r = focus[i].request;
            const float shape = r.shape == ProbeFocusShape::AABB ? 0.0f : r.shape == ProbeFocusShape::SPHERE ? 1.0f : 2.0f;   // RAY·CAPSULE = 선분
            const float radius = r.shape == ProbeFocusShape::RAY ? options.clipmapFirstCell : r.radius;
            float* a = f.focus[i * 3];
            float* b = f.focus[i * 3 + 1];
            a[0] = r.a.x; a[1] = r.a.y; a[2] = r.a.z; a[3] = shape;
            b[0] = r.b.x; b[1] = r.b.y; b[2] = r.b.z; b[3] = radius;
            f.focus[i * 3 + 2][0] = r.hysteresis;
            --focus[i].left;
        }
        // 광선 방향: 구면 피보나치 R 점 × 프레임 번호 씨앗의 고른 무작위 회전(Shoemake 사원수). CPU 가 셈 — 백엔드 사이 같은 값.
        const uint64_t h0 = mixBits(frame), h1 = mixBits(h0), h2 = mixBits(h1);
        const double u1 = double(h0 >> 11) * (1.0 / 9007199254740992.0), u2 = double(h1 >> 11) * (1.0 / 9007199254740992.0) * 6.283185307179586,
            u3 = double(h2 >> 11) * (1.0 / 9007199254740992.0) * 6.283185307179586;
        const double qx = std::sqrt(1.0 - u1) * std::sin(u2), qy = std::sqrt(1.0 - u1) * std::cos(u2), qz = std::sqrt(u1) * std::sin(u3),
            qw = std::sqrt(u1) * std::cos(u3);
        const double m[3][3] = {
            { 1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qz * qw), 2 * (qx * qz + qy * qw) },
            { 2 * (qx * qy + qz * qw), 1 - 2 * (qx * qx + qz * qz), 2 * (qy * qz - qx * qw) },
            { 2 * (qx * qz - qy * qw), 2 * (qy * qz + qx * qw), 1 - 2 * (qx * qx + qy * qy) } };
        // 표면 R 점과 부피 volumeRays 점(같은 회전)
        for (uint32_t set = 0; set < 2; ++set) {
            const uint32_t count = set == 0 ? R : volumeRays;
            float (*out)[4] = set == 0 ? f.directions : f.volumeDirections;
            for (uint32_t r = 0; r < count; ++r) {
                const double z = 1.0 - (2.0 * r + 1.0) / count;
                const double s = std::sqrt(yr::max(0.0, 1.0 - z * z));
                const double phi = r * 2.399963229728653;   // 황금각
                const double p[3] = { std::cos(phi) * s, std::sin(phi) * s, z };
                double q[3];
                for (int k = 0; k < 3; ++k) { q[k] = m[k][0] * p[0] + m[k][1] * p[1] + m[k][2] * p[2]; }
                const double len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                for (int k = 0; k < 3; ++k) { out[r][k] = float(q[k] / len); }
            }
        }

        // ---- 부피 칸(머리말 "부피") ----
        f.volume[0] = cells;
        f.volume[1] = volumeSlots;
        f.volume[2] = volumeRays;
        f.volume[3] = n;
        f.volumeSource[0] = yr::min(volumeBase, volumeSlots);
        f.volumeSource[1] = static_cast<uint32_t>(std::floor(double(budget.outerBandRate) * 256.0));
        f.volumeSource[2] = options.clipmapLevels;
        f.volumeSource[3] = volumeFresh ? 1u : 0u;
        f.volumeRays[0] = frameSlots * R;
        f.volumeKnobs[0] = budget.volumeHysteresis;
        // 넓힌 절두체의 옆 평면 넷(Gribb–Hartmann, NDC ±k·w): 행 r0·r1·r3 으로 k·r3 ± r0, k·r3 ± r1. 가깝고 먼 면은 두지 않습니다(원근이면 옆
        // 평면 넷이 카메라 앞 뿔만 남김, 먼 쪽은 클립맵이 자름).
        const double k = 1.0 + 2.0 * double(budget.frustumMargin);
        for (int p = 0; p < 4; ++p) {
            const int row = p < 2 ? 0 : 1;
            const double sign = (p & 1) ? -1.0 : 1.0;
            double plane[4];
            for (int c = 0; c < 4; ++c) { plane[c] = k * double(viewProj.at(3, c)) + sign * double(viewProj.at(row, c)); }
            const double len = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
            for (int c = 0; c < 4; ++c) { f.frustum[p][c] = len > 1e-20 && std::isfinite(len) ? float(plane[c] / len) : (c == 3 ? 1.0f : 0.0f); }
        }
        float levelCell = options.clipmapFirstCell;
        for (uint32_t l = 0; l < LEVEL_MAX; ++l) {
            if (l < options.clipmapLevels) {
                for (int c = 0; c < 3; ++c) {   // lo = 가운데 − n/2, 고리 자리 = lo mod n(0 이상)
                    const int32_t lo = centerCells[l][c] - int32_t(n / 2), previous = previousCells[l][c] - int32_t(n / 2);
                    f.centerCells[l][c] = lo;
                    f.ringBase[l][c] = ((lo % int32_t(n)) + int32_t(n)) % int32_t(n);
                    f.previousCells[l][c] = previous;
                    f.previousRing[l][c] = ((previous % int32_t(n)) + int32_t(n)) % int32_t(n);
                }
            }
            f.levelSize[l] = levelCell;
            levelCell *= 2.0f;
        }
        for (int c = 0; c < 4; ++c) {
            f.ambientSky[c] = ambientSky.entry[c];
            f.ambientGround[c] = ambientGround.entry[c];
        }
        frameBuffer.update(&f);
        resurfaced = false;
        if (volumeOn) { volumeFresh = false; }
    }

    void ProbeGI::record(ComputePass& pass) {
        if (!borderSets[0] || !borderSets[1]) { return; }
        if (tracing) {
            const uint32_t viewDynamic[1] = { viewIndex };
            const uint32_t R = budget.raysPerProbe;
            // 부피 무효화: 고리 주소에서 새로 든 칸에 첫 값(굵은 계단부터 — 고운 계단이 바로 굵은 계단의 새 값을 읽음)
            if (movedLevels) {
                const uint32_t n = options.clipmapCells;
                pass.bindPipeline(pipelines[VOLUME_SELECT]);
                pass.bindSet(0, stageSets[VOLUME_SELECT][0]);
                pass.bindSet(2, stageSets[VOLUME_SELECT][1]);
                for (uint32_t l = options.clipmapLevels; l-- > 0;) {
                    if (!(movedLevels & (1u << l))) { continue; }
                    const uint32_t volumeMode[4] = { 0, l, 0, 0 };
                    pass.push(volumeMode, sizeof(volumeMode));
                    pass.dispatch((n * n * n + 255) / 256);
                    pass.memoryBarrier();
                }
            }
            // 배치
            pass.bindPipeline(pipelines[PLACE]);
            pass.bindSet(0, stageSets[PLACE][0]);
            pass.bindSet(1, computeView, viewDynamic, 1);
            pass.bindSet(2, stageSets[PLACE][1]);
            pass.dispatch(yr::min(columns, GROUP_MAX), yr::min(rows, GROUP_MAX));
            pass.memoryBarrier();
            // 간접 디스패치(spec-34 IBe 소급 ①): 고르기가 고른 슬롯 수로 인자를 고르기 버퍼·부피 단어 버퍼 끝에 쓰고, 같은 노드의 뒤 디스패치가
            // memoryBarrier 뒤 그 인자로 돕니다(최대 슬롯 수 디스패치 + 셰이더 이른 나감 대신). 추적의 열 수는 상한 기준 CPU 값(추적 셰이더의 줄 간격)
            const uint32_t volumeRays = budget.volumeRaysPerCell;
            const uint32_t total = frameSlots * R + volumeSlots * volumeRays;
            const uint32_t groups = yr::max((total + 63) / 64, 1u);
            const uint32_t columnsX = yr::min(groups, GROUP_MAX);
            const uint32_t selectArgs = SELECT_LIST + slotCapacity;                 // 단어
            const uint32_t cellSide = options.clipmapCells;
            const uint32_t volumeArgs = YR_VOLUME_STATE + options.clipmapLevels * cellSide * cellSide * cellSide + volumeCapacity;   // 단어(부피가 있을 때)
            // 고르기 → 광선
            uint32_t mode[4] = { 0, selectArgs, columnsX, 0 };
            pass.bindPipeline(pipelines[SELECT]);
            pass.bindSet(0, stageSets[SELECT][0]);
            pass.bindSet(1, computeView, viewDynamic, 1);
            pass.bindSet(2, stageSets[SELECT][1]);
            pass.push(mode, sizeof(mode));
            pass.dispatch(1);
            pass.memoryBarrier();
            mode[0] = 1;
            pass.push(mode, sizeof(mode));
            pass.dispatchIndirect(selection, selectArgs * 4);
            pass.memoryBarrier();
            // 부피 고르기 → 광선(머리말 "부피")
            if (volumeSlots) {
                pass.bindPipeline(pipelines[VOLUME_SELECT]);
                pass.bindSet(0, stageSets[VOLUME_SELECT][0]);
                pass.bindSet(2, stageSets[VOLUME_SELECT][1]);
                uint32_t volumeMode[4] = { 1, volumeArgs, columnsX, 0 };
                pass.push(volumeMode, sizeof(volumeMode));
                pass.dispatch(1);
                pass.memoryBarrier();
                volumeMode[0] = 2;
                pass.push(volumeMode, sizeof(volumeMode));
                pass.dispatchIndirect(volumeWords, volumeArgs * 4);
                pass.memoryBarrier();
            }
            // 추적(광선 칸 = 표면 + 부피, 묶음이 축 한도를 넘으면 행으로 접음 — 행 수는 고른 수에서)
            if (options.tracer == ProbeTracer::RAY_QUERY) {
                const uint32_t count[4] = { total, columnsX * 64, 0, 0 };
                pass.bindPipeline(pipelines[TRACE]);
                pass.bindSet(0, stageSets[TRACE][0]);
                pass.bindSet(2, stageSets[TRACE][1]);
                pass.push(count, sizeof(count));
                if (volumeSlots) { pass.dispatchIndirect(volumeWords, (volumeArgs + 9) * 4); }
                else { pass.dispatchIndirect(selection, (selectArgs + 6) * 4); }
            }
            else if (tracerRecorder) {
                tracerRecorder->record(pass);
            }
            pass.memoryBarrier();
            // 셰이딩
            pass.bindPipeline(pipelines[SHADE]);
            pass.bindSet(0, stageSets[SHADE][0]);
            pass.bindSet(1, computeView, viewDynamic, 1);
            pass.bindSet(2, stageSets[SHADE][1]);
            pass.dispatchIndirect(selection, (selectArgs + 3) * 4);
            if (volumeSlots) {   // 부피 셰이딩(클립맵은 샘플로 읽고 staging 에 씀) → 적용(클립맵 저장)
                pass.bindPipeline(pipelines[VOLUME_SHADE]);
                pass.bindSet(0, stageSets[VOLUME_SHADE][0]);
                pass.bindSet(1, computeView, viewDynamic, 1);
                pass.bindSet(2, stageSets[VOLUME_SHADE][1]);
                pass.dispatchIndirect(volumeWords, (volumeArgs + 3) * 4);
                pass.memoryBarrier();
                const uint32_t volumeMode[4] = { 3, 0, 0, 0 };
                pass.bindPipeline(pipelines[VOLUME_SELECT]);
                pass.bindSet(0, stageSets[VOLUME_SELECT][0]);
                pass.bindSet(2, stageSets[VOLUME_SELECT][1]);
                pass.push(volumeMode, sizeof(volumeMode));
                pass.dispatchIndirect(volumeWords, (volumeArgs + 6) * 4);
            }
            pass.memoryBarrier();
        }
        // 게시
        const uint32_t cell = options.directions + 2;
        const uint32_t grid[4] = { columns, rows, options.directions, 0 };
        pass.bindPipeline(borderPipeline);
        pass.bindSet(0, borderSets[0]);
        pass.bindSet(2, borderSets[1]);
        pass.push(grid, sizeof(grid));
        pass.dispatch((columns * cell + 7) / 8, (rows * cell + 7) / 8);
    }

    // ================================================================ ProbeIndirectLighting(선언은 yr_lit.h)

    ProbeIndirectLighting::~ProbeIndirectLighting() {
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
    }

    bool ProbeIndirectLighting::create(const LitPipeline& pipeline) {
        if (!pipeline.isCreated() || pipeline.getOutput() != LitOutput::HDR) {
            YR_DEBUG_ALERT("ProbeIndirectLighting::create: 만들지 않았거나 HDR 이 아닌 LitPipeline");
            return false;
        }
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = deferred_probe_frag_yrsh;
        so.size = deferred_probe_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler smp = fs ? Graphics::createSampler(sa) : Sampler();
        if (!smp) { return false; }   // 프로브 판 블롭이 없는 백엔드는 조용히(원인은 lastResult)
        vertexShader = vs;
        fragmentShader = fs;
        nearest = smp;
        cache.clear();
        sourceSet = ShaderResourceSet();
        return true;
    }

    bool ProbeIndirectLighting::setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth) {
        if (!isCreated() || !accumulation || !baseColor || !normal || !depth) {
            YR_DEBUG_ALERT("ProbeIndirectLighting::setSources: 만들기 전이거나 빈 텍스처");
            return false;
        }
        const Texture* t[4] = { &accumulation, &baseColor, &normal, &depth };
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = 4;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) { return false; }
        sourceSet = made;
        return true;
    }

    void ProbeIndirectLighting::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool ProbeIndirectLighting::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("ProbeIndirectLighting::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("ProbeIndirectLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void ProbeIndirectLighting::clearTarget() {
        if (node && hasSuccessor(node)) {
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
    }

    void ProbeIndirectLighting::execute() {
        if (!node || !isCreated()) { return; }
        const TargetLayout layout = node->getPass().targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = &fragmentShader;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po) };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }
            YR_DEBUG_ALERT("ProbeIndirectLighting: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack(std::move(c));
    }

    void ProbeIndirectLighting::record(RenderPass& pass) {
        if (!sourceSet || !view || !view->probeViewSet()) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        DrawItem d;
        d.pipeline = &cached->pipeline;
        d.sets[0] = &sourceSet;
        d.sets[1] = &view->probeViewSet();
        d.dynamicIndices = &slot;
        d.dynamicIndexCount = 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
}
