#include "yr_probe_gi.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/probe_border_comp_yrsh.h"
#include "scene/probe_place_comp_yrsh.h"
#include "scene/probe_select_comp_yrsh.h"
#include "scene/probe_trace_comp_yrsh.h"
#include "scene/probe_shade_comp_yrsh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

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

        /// ProbeFrame(probe_tracer.glsl, std140).
        struct alignas(16) ProbeFrameData {
            uint32_t counts[4];
            uint32_t flags[4];
            uint32_t source[4];
            float knobs[4];
            float extra[4];
            float focus[FOCUS_MAX * 3][4];
            float directions[RAY_MAX][4];
        };
        static_assert(sizeof(ProbeFrameData) == 80 + FOCUS_MAX * 48 + RAY_MAX * 16, "ProbeFrame");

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
        const std::vector<uint8_t> zeros(size_t(n) * n * n * 8, 0);   // 0 으로 시작(맞은 점·새 프로브가 읽음 — 갱신은 RT3c)
        for (uint32_t i = 0; i < o.clipmapLevels * 3; ++i) {
            TextureCreationOptions t;
            t.type = TextureType::TEXTURE_3D;
            t.format = TextureFormat::RGBA16_FLOAT;
            t.width = t.height = t.depth = n;
            t.storage = true;
            t.data = zeros.data();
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
        // 추적 실행(머리말 "실행")의 단계 넷: RAY_QUERY 백엔드만(셰이더가 Vulkan·D3D12 에만 구워짐). 없으면 게시만 하는 노드.
        ShaderModule madeStages[STAGE_COUNT];
        ComputePipeline madeStagePipelines[STAGE_COUNT];
        UniformBuffer madeFrame;
        if (Graphics::supports(GfxFeature::RAY_QUERY)) {
            const ShaderModuleCreationOptions stageSources[STAGE_COUNT] = {
                { probe_place_comp_yrsh, probe_place_comp_yrsh_size }, { probe_select_comp_yrsh, probe_select_comp_yrsh_size },
                { probe_trace_comp_yrsh, probe_trace_comp_yrsh_size }, { probe_shade_comp_yrsh, probe_shade_comp_yrsh_size } };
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
            || !(b.rayOffset >= 0.0f) || !std::isfinite(b.rayOffset) || !(b.rayLength > 0.0f) || !std::isfinite(b.rayLength)) {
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
        focus.push_back({ r, r.frames });
        return true;
    }

    vec3 ProbeGI::clipmapCenter(uint32_t level) const {
        return level < options.clipmapLevels && level < LEVEL_MAX ? centers[level] : vec3(0.0f);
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
        std::vector<ProbeRecordData> init(size_t(cols) * rws);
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
        const uint32_t base = std::min(probes, std::max(1u, static_cast<uint32_t>(std::ceil(double(probes) * budget.updateFraction))));
        const uint32_t capacity = std::min(base + budget.focusRayLimit / budget.raysPerProbe, GROUP_MAX);
        if (capacity != slotCapacity || budget.raysPerProbe != rayCapacity || !rays) {
            StorageBufferCreationOptions so;
            so.size = (SELECT_LIST + capacity) * 4;
            so.writable = true;
            StorageBuffer madeSelect = Graphics::createStorageBuffer(so);
            StorageBufferCreationOptions ro;
            ro.size = capacity * budget.raysPerProbe * RAY_BYTES;
            ro.writable = true;
            StorageBuffer madeRays = Graphics::createStorageBuffer(ro);
            StorageBuffer madeHits = Graphics::createStorageBuffer(ro);
            if (!madeSelect || !madeRays || !madeHits) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI: 추적 버퍼", static_cast<uint32_t>(Graphics::lastResult()), capacity); }
                return false;
            }
            selection = madeSelect;
            rays = madeRays;
            hits = madeHits;
            slotCapacity = capacity;
            rayCapacity = budget.raysPerProbe;
        }

        const StorageBuffer& instances = scene->instanceRecords();
        const StorageBuffer& pool = accel->geometryPool();
        const StorageBuffer& table = accel->geometryTable();
        const detail::GfxObject* now[16] = { viewBuffer.get(), work.get(), records.get(), irradiance.get(), atlas.get(), input.depth.get(),
            input.normal.get(), selection.get(), rays.get(), hits.get(), tlas.get(), instances.get(), pool.get(), table.get(), params.get(),
            clipmap[0].get() };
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
        bool ok = static_cast<bool>(madeView);
        for (uint32_t s = 0; s < STAGE_COUNT; ++s) { ok = ok && made[s][0] && made[s][1]; }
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

    void ProbeGI::update(const vec3& camera, const UniformBuffer& viewBuffer, uint32_t index, bool cut) {
        if (!isCreated()) { return; }
        ++frame;
        viewIndex = index;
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
        for (uint32_t l = 0; l < LEVEL_MAX; ++l) {
            if (l < options.clipmapLevels) {   // 가운데 = 카메라를 칸 크기의 배수로(칸 경계가 고리 주소와 맞음)
                centers[l] = vec3(std::round(camera.x / size) * size, std::round(camera.y / size) * size, std::round(camera.z / size) * size);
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
        fitBorder();

        // ---- 추적(머리말 "실행") ----
        focus.erase(std::remove_if(focus.begin(), focus.end(), [](const Focus& f) { return f.left == 0; }), focus.end());
        tracing = fitTrace(viewBuffer);
        if (!tracing) { return; }
        const uint32_t probes = columns * rows;
        const uint32_t base = std::min(probes, std::max(1u, static_cast<uint32_t>(std::ceil(double(probes) * budget.updateFraction))));
        uint64_t extraRays = 0;
        for (const Focus& f : focus) { extraRays += f.request.extraRays; }
        extraRays = std::min<uint64_t>(extraRays, budget.focusRayLimit);
        frameSlots = std::min(base + static_cast<uint32_t>(extraRays / budget.raysPerProbe), slotCapacity);
        const uint32_t R = budget.raysPerProbe;

        static ProbeFrameData f;   // 4.5KB — tick 스레드 전용(머리말 "스레드")
        std::memset(&f, 0, sizeof(f));
        f.counts[0] = probes;
        f.counts[1] = frameSlots;
        f.counts[2] = R;
        f.counts[3] = static_cast<uint32_t>(frame);
        f.flags[0] = (cut || resurfaced) ? 1u : 0u;
        f.flags[1] = budget.directionalShadow ? 1u : 0u;
        f.flags[2] = budget.adaptiveHysteresis ? 1u : 0u;
        f.flags[3] = static_cast<uint32_t>(focus.size());
        f.source[0] = fittedWidth;
        f.source[1] = fittedHeight;
        f.source[2] = input.encoding == ProbeNormalEncoding::GBUFFER ? 1u : 0u;
        f.source[3] = std::min(base, frameSlots);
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
        for (uint32_t r = 0; r < R; ++r) {
            const double z = 1.0 - (2.0 * r + 1.0) / R;
            const double s = std::sqrt(std::max(0.0, 1.0 - z * z));
            const double phi = r * 2.399963229728653;   // 황금각
            const double p[3] = { std::cos(phi) * s, std::sin(phi) * s, z };
            double q[3];
            for (int k = 0; k < 3; ++k) { q[k] = m[k][0] * p[0] + m[k][1] * p[1] + m[k][2] * p[2]; }
            const double len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            for (int k = 0; k < 3; ++k) { f.directions[r][k] = float(q[k] / len); }
        }
        frameBuffer.update(&f);
        resurfaced = false;
    }

    void ProbeGI::record(ComputePass& pass) {
        if (!borderSets[0] || !borderSets[1]) { return; }
        if (tracing) {
            const uint32_t viewDynamic[1] = { viewIndex };
            const uint32_t R = budget.raysPerProbe;
            // 배치
            pass.bindPipeline(pipelines[PLACE]);
            pass.bindSet(0, stageSets[PLACE][0]);
            pass.bindSet(1, computeView, viewDynamic, 1);
            pass.bindSet(2, stageSets[PLACE][1]);
            pass.dispatch(std::min(columns, GROUP_MAX), std::min(rows, GROUP_MAX));
            pass.memoryBarrier();
            // 고르기 → 광선
            uint32_t mode[4] = { 0, 0, 0, 0 };
            pass.bindPipeline(pipelines[SELECT]);
            pass.bindSet(0, stageSets[SELECT][0]);
            pass.bindSet(1, computeView, viewDynamic, 1);
            pass.bindSet(2, stageSets[SELECT][1]);
            pass.push(mode, sizeof(mode));
            pass.dispatch(1);
            pass.memoryBarrier();
            mode[0] = 1;
            pass.push(mode, sizeof(mode));
            pass.dispatch(std::min((frameSlots * R + 255) / 256, GROUP_MAX));
            pass.memoryBarrier();
            // 추적
            if (options.tracer == ProbeTracer::RAY_QUERY) {
                const uint32_t count[4] = { frameSlots * R, 0, 0, 0 };
                pass.bindPipeline(pipelines[TRACE]);
                pass.bindSet(0, stageSets[TRACE][0]);
                pass.bindSet(2, stageSets[TRACE][1]);
                pass.push(count, sizeof(count));
                pass.dispatch(std::min((count[0] + 63) / 64, GROUP_MAX));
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
            pass.dispatch(std::max(frameSlots, 1u));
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
}
