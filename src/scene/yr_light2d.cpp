#include "yr_light2d.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"
#include "../core/yr_algorithm.h"

#include "scene/deferred_lighting_vert_yrsh.h"
#include "sprite/lighting2d_frag_yrsh.h"
#include "sprite/lighting2d_tiles_frag_yrsh.h"
#include "sprite/lighting2d_reference_frag_yrsh.h"
#include "sprite/lighting2d_tiles_reference_frag_yrsh.h"
#include "sprite/lighting2d_tiles_horizon_frag_yrsh.h"
#include "sprite/shadow2d_scan_comp_yrsh.h"
#include "sprite/lighting2d_horizon_frag_yrsh.h"
#include "sprite/lighting2d_tiles_horizon_texture_frag_yrsh.h"
#include "sprite/shadow2d_seed_frag_yrsh.h"
#include "sprite/shadow2d_step_frag_yrsh.h"
#include "sprite/lighting2d_tiles_maxmip_frag_yrsh.h"
#include "sprite/shadow2d_maxmip_comp_yrsh.h"

#include <cmath>
#include <cstring>

namespace yr {
    // ================================================================ Lighting2D

    namespace {
        /// 세트 0 바인딩 0(std140). lighting2d_main.glsl 의 Params 와 같은 꼴.
        struct alignas(16) Lighting2DParams {
            vec4 clipToCamX;    // 회전한 클립 xy → 화면(카메라) 픽셀
            vec4 clipToCamY;
            vec4 camToWorldX;   // 카메라 픽셀 → 월드
            vec4 camToWorldY;
            vec4 view;          // 월드 → 카메라 2×2 (00, 01, 10, 11) — 높이 기울기를 월드로 돌림
            vec4 gbuffer;       // 화면 원점 오프셋 x·y, G 버퍼 너비·높이
            vec4 ambient;
            uvec4 counts;       // 빛 수, 방향광 수, 타일 열 수, 타일 행 수
            uvec4 offsets;      // 타일 표 시작 단어, 목록 시작 단어, 타일 한 변, 0
            vec4 worldToCam;    // 월드 → 카메라 이동 xy
            vec4 shadow;        // 기준 판 표본 수, 걸음(텍셀)
        };
        constexpr uint32_t TILE = 16;
        constexpr uint32_t LIGHT_WORDS = sizeof(SceneLightData2D) / 4;
        constexpr uint32_t RECORD_WORDS = 8;      // 그림자 배정 기록(shadow2d_horizon.glsl "기록")
        constexpr uint32_t SCAN_MAX_DISTS = 1024; // shadow2d_scan.comp 의 스레드 × 칸
        constexpr float TWO_PI = 6.28318531f;
        constexpr uint32_t ATLAS_WIDTH = 2048;    // fragment 길 아틀라스 폭(shadow2d_fragment.glsl)
        constexpr uint32_t DIRECTIONAL_MAX_CELLS = 8192;   // 방향광 줄당 칸 상한(fragment 길 걸음 13 = Lighting2D::FRAGMENT_STEPS)
        constexpr uint32_t DIRECTIONAL_MAX_ROWS = 65535;   // 디스패치 x 상한
    }

    Lighting2D::Lighting2D() : scanNode(nullptr) {
        scanRecorder.owner = this;
        scanNode.setRecorder(&scanRecorder);
        scanNode.setDebugName("light2d.shadow");   // GPU 측정·디버거 패스 표시(spec-29 GT) — 누적·최댓값 밉 짓기
        for (uint32_t i = 0; i <= FRAGMENT_STEPS; ++i) {
            fragmentRecorders[i].owner = this;
            fragmentRecorders[i].index = i;
        }
    }

    void Lighting2D::ScanRecorder::record(ComputePass& pass) { owner->recordScan(pass); }
    void Lighting2D::FragmentRecorder::record(RenderPass& pass) { owner->recordFragment(pass, index); }

    bool Lighting2D::fragmentPath() const noexcept {
        return horizonPath == Horizon2DPath::FRAGMENT || (horizonPath == Horizon2DPath::AUTO && !computeOk);
    }

    uint32_t Lighting2D::shaderIndex() const noexcept {
        if (shadowMode == Shadow2DMode::REFERENCE) { return 1; }
        if (shadowMode == Shadow2DMode::MAX_MIP) { return 4; }
        if (shadowMode == Shadow2DMode::HORIZON) { return fragmentPath() ? 3 : 2; }
        return 0;
    }

    void Lighting2D::wire() {
        // fragment 길 노드 사슬은 실행 밖(여기 — setTarget·setShadowMode·setHorizonPath)에서만 만들고 잇습니다(갱신 중 구조 변경 금지).
        // 패스는 prepareFragment 가 갱신마다 갈아 끼웁니다(처음엔 빈 패스).
        if (shadowMode == Shadow2DMode::HORIZON && fragmentPath() && !fragmentNodes[0]) {   // 누적 → 표본 → 걸음 1 … → 걸음 13(방향광 줄 8192 칸)
            for (uint32_t i = 0; i <= FRAGMENT_STEPS; ++i) {
                fragmentNodes[i] = makeUnique<PassGraph>(atlasPasses[i & 1u], &fragmentRecorders[i]);
                fragmentNodes[i]->setDebugName(i == 0 ? "light2d.seed" : "light2d.step");   // 걸음은 한 줄로 묶임
                fragmentNodes[i]->setPredecessor(0, i == 0 ? static_cast<ExecGraph*>(&scanNode) : static_cast<ExecGraph*>(fragmentNodes[i - 1].get()));
            }
        }
        if (!node) { return; }
        ExecGraph* tail = &scanNode;
        if (shadowMode == Shadow2DMode::HORIZON && fragmentPath() && fragmentNodes[FRAGMENT_STEPS]) { tail = fragmentNodes[FRAGMENT_STEPS].get(); }
        node->setPredecessor(key, tail);
    }

    Lighting2D::~Lighting2D() {
        clearTarget();
    }

    bool Lighting2D::create() {
        if (isCreated()) { return true; }
        const bool storageOk = Graphics::supports(GfxFeature::STORAGE_BUFFER);
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        if (storageOk) { so.data = lighting2d_tiles_frag_yrsh; so.size = lighting2d_tiles_frag_yrsh_size; }
        else { so.data = lighting2d_frag_yrsh; so.size = lighting2d_frag_yrsh_size; }
        ShaderModule fsNone = vs ? Graphics::createShaderModule(so) : ShaderModule();
        if (storageOk) { so.data = lighting2d_tiles_reference_frag_yrsh; so.size = lighting2d_tiles_reference_frag_yrsh_size; }
        else { so.data = lighting2d_reference_frag_yrsh; so.size = lighting2d_reference_frag_yrsh_size; }
        ShaderModule fsRef = fsNone ? Graphics::createShaderModule(so) : ShaderModule();
        // 주 경로 compute 길(HLc): compute 가 있는 타일 판만.
        ShaderModule fsHorizon, scan;
        if (fsRef && storageOk && Graphics::supports(GfxFeature::COMPUTE)) {
            so.data = lighting2d_tiles_horizon_frag_yrsh; so.size = lighting2d_tiles_horizon_frag_yrsh_size;
            fsHorizon = Graphics::createShaderModule(so);
            so.data = shadow2d_scan_comp_yrsh; so.size = shadow2d_scan_comp_yrsh_size;
            scan = fsHorizon ? Graphics::createShaderModule(so) : ShaderModule();
            if (!scan) { fsHorizon = ShaderModule(); }
        }
        // 주 경로 fragment 길(HLd): 모든 백엔드(조명 판은 GLES 면 UBO 판, 아니면 타일 판).
        ShaderModule fsTexture, seed, step;
        if (fsRef) {
            if (storageOk) { so.data = lighting2d_tiles_horizon_texture_frag_yrsh; so.size = lighting2d_tiles_horizon_texture_frag_yrsh_size; }
            else { so.data = lighting2d_horizon_frag_yrsh; so.size = lighting2d_horizon_frag_yrsh_size; }
            fsTexture = Graphics::createShaderModule(so);
            so.data = shadow2d_seed_frag_yrsh; so.size = shadow2d_seed_frag_yrsh_size;
            seed = fsTexture ? Graphics::createShaderModule(so) : ShaderModule();
            so.data = shadow2d_step_frag_yrsh; so.size = shadow2d_step_frag_yrsh_size;
            step = seed ? Graphics::createShaderModule(so) : ShaderModule();
            if (!step) { fsTexture = ShaderModule(); seed = ShaderModule(); }
        }
        // 비교 후보 MAX_MIP(HLg): compute 가 있는 타일 판만.
        ShaderModule fsMaxMip, maxMip;
        if (fsRef && storageOk && Graphics::supports(GfxFeature::COMPUTE)) {
            so.data = lighting2d_tiles_maxmip_frag_yrsh; so.size = lighting2d_tiles_maxmip_frag_yrsh_size;
            fsMaxMip = Graphics::createShaderModule(so);
            so.data = shadow2d_maxmip_comp_yrsh; so.size = shadow2d_maxmip_comp_yrsh_size;
            maxMip = fsMaxMip ? Graphics::createShaderModule(so) : ShaderModule();
            if (!maxMip) { fsMaxMip = ShaderModule(); }
        }
        computeOk = static_cast<bool>(scan);
        if (horizonPath == Horizon2DPath::COMPUTE && !computeOk) { horizonPath = Horizon2DPath::AUTO; }   // 기억한 길이 이 백엔드에서 안 됨
        if (shadowMode == Shadow2DMode::HORIZON && (fragmentPath() ? !step : !scan)) { shadowMode = Shadow2DMode::NONE; }
        if (shadowMode == Shadow2DMode::MAX_MIP && !maxMip) { shadowMode = Shadow2DMode::NONE; }
        const ShaderModule fs = shadowMode == Shadow2DMode::REFERENCE ? fsRef : shadowMode == Shadow2DMode::HORIZON ? (fragmentPath() ? fsTexture : fsHorizon) :
                                shadowMode == Shadow2DMode::MAX_MIP ? fsMaxMip : fsNone;
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler smp = fsRef ? Graphics::createSampler(sa) : Sampler();
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Lighting2DParams);
        UniformBuffer pb = smp ? Graphics::createUniformBuffer(uo) : UniformBuffer();
        UniformBuffer lb;
        ShaderResourceSet ls;
        if (pb && !storageOk) {
            uo.size = LIGHT2D_UNIFORM_MAX * sizeof(SceneLightData2D);
            lb = Graphics::createUniformBuffer(uo);
            if (lb) {
                const UniformBuffer* ubs[1] = { &lb };
                ShaderResourceSetCreationOptions o;
                o.shader = &fs;
                o.set = 1;
                o.uniformBuffers = ubs;
                o.uniformBufferCount = 1;
                ls = Graphics::createShaderResourceSet(o);
            }
        }
        if (!pb || (!storageOk && !ls)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("Lighting2D::create: 셰이더·버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        fragmentShaders[0] = fsNone;
        fragmentShaders[1] = fsRef;
        fragmentShaders[2] = fsHorizon;
        fragmentShaders[3] = fsTexture;
        fragmentShaders[4] = fsMaxMip;
        maxMipShader = maxMip;
        maxMipPipeline = ComputePipeline();
        seedShader = seed;
        stepShader = step;
        seedPipeline = Pipeline();
        stepPipeline = Pipeline();
        scanShader = scan;
        scanPipeline = ComputePipeline();
        nearest = smp;
        params = pb;
        lightBuffer = lb;
        lightSet = ls;
        tiled = storageOk;
        cache.clear();
        if (sources[0]) { setSources(sources[0], sources[1], sources[2]); }
        return true;
    }

    void Lighting2D::setView(View2D* view_) {
        view = view_;
        setPredecessor(0, view_ ? static_cast<ExecGraph*>(view_) : nullptr);
    }

    bool Lighting2D::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("Lighting2D::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("Lighting2D::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        // 보기 → 이것(빛·배정) → [G 버퍼] → 누적(compute) → [fragment 길 표본·걸음] → 타깃.
        scanNode.setPredecessor(0, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        wire();
        return true;
    }

    void Lighting2D::setGBufferNode(PassGraph* g) {
        gbufferNode = g;
        if (g) { scanNode.setPredecessor(1, g); }
        else { scanNode.setPredecessor(1, nullptr); }
    }

    bool Lighting2D::setSources(const Texture& albedo, const Texture& normalHeight, const Texture& specular) {
        if (!isCreated() || !albedo || !normalHeight || !specular) { YR_DEBUG_ALERT("Lighting2D::setSources: 만들기 전이거나 빈 텍스처"); return false; }
        if (normalHeight.width() != albedo.width() || normalHeight.height() != albedo.height() ||
            specular.width() != albedo.width() || specular.height() != albedo.height()) {
            YR_DEBUG_ALERT("Lighting2D::setSources: 텍스처 크기가 다름");
            return false;
        }
        const UniformBuffer* ubs[1] = { &params };
        const Texture* t[3] = { &albedo, &normalHeight, &specular };
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = t;
        o.textureCount = 3;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D::setSources: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        sourceSet = made;
        sources[0] = albedo;
        sources[1] = normalHeight;
        sources[2] = specular;
        return true;
    }

    void Lighting2D::clearTarget() {
        if (node) {
            ExecGraph* tail = fragmentNodes[FRAGMENT_STEPS] ? static_cast<ExecGraph*>(fragmentNodes[FRAGMENT_STEPS].get()) : nullptr;
            const bool alive = scanNode.hasSuccessor(node) || (tail && tail->hasSuccessor(node));
            if (alive) {
                if (node->getRecorder() == this) { node->setRecorder(nullptr); }
                ExecGraph* pred = node->getPredecessor(key);
                if (pred == &scanNode || (tail && pred == tail)) { node->setPredecessor(key, nullptr); }
            }
        }
        node = nullptr;
    }

    bool Lighting2D::setShadowMode(Shadow2DMode mode) {
        if (mode != Shadow2DMode::NONE && mode != Shadow2DMode::REFERENCE && mode != Shadow2DMode::HORIZON && mode != Shadow2DMode::MAX_MIP) {
            YR_DEBUG_ALERT("Lighting2D::setShadowMode: 열거형 밖", uint32_t(mode));
            return false;
        }
        if (mode == Shadow2DMode::HORIZON && isCreated() && !fragmentShaders[fragmentPath() ? 3 : 2]) { return false; }
        if (mode == Shadow2DMode::MAX_MIP && isCreated() && !fragmentShaders[4]) { return false; }
        if (mode == shadowMode) { return true; }
        shadowMode = mode;
        if (!isCreated()) { return true; }
        return useShader();
    }

    bool Lighting2D::useShader() {
        fragmentShader = fragmentShaders[shaderIndex()];
        atlasSet = ShaderResourceSet();
        maxMipSet = ShaderResourceSet();
        textureSets[0] = textureSets[1] = ShaderResourceSet();
        wire();
        cache.clear();
        // 세트는 셰이더로 만들므로 다시: 세트 0(있으면), 세트 1(GLES 판은 바로, 타일 판은 다음 갱신에 버퍼째).
        bool ok = true;
        if (sources[0]) { ok = setSources(sources[0], sources[1], sources[2]); }
        if (tiled) {
            storage = StorageBuffer();
            storageCapacity = 0;
            lightSet = ShaderResourceSet();
        }
        else {
            const UniformBuffer* ubs[1] = { &lightBuffer };
            ShaderResourceSetCreationOptions o;
            o.shader = &fragmentShader;
            o.set = 1;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
            if (s) { lightSet = s; }
            else { ok = false; }
        }
        return ok;
    }

    bool Lighting2D::setReferenceQuality(uint32_t samples, float stepTexels) {
        if (samples < 1 || samples > 256 || !(stepTexels >= 0.25f && stepTexels <= 8.0f)) {
            YR_DEBUG_ALERT("Lighting2D::setReferenceQuality: 표본 1~256·걸음 0.25~8 밖", samples);
            return false;
        }
        referenceSamples = samples;
        referenceStep = stepTexels;
        return true;
    }

    bool Lighting2D::setHorizonPath(Horizon2DPath path) {
        if (path != Horizon2DPath::AUTO && path != Horizon2DPath::COMPUTE && path != Horizon2DPath::FRAGMENT) {
            YR_DEBUG_ALERT("Lighting2D::setHorizonPath: 열거형 밖", uint32_t(path));
            return false;
        }
        if (path == Horizon2DPath::COMPUTE && isCreated() && !computeOk) { return false; }
        if (path == horizonPath) { return true; }
        horizonPath = path;
        if (!isCreated()) { return true; }
        return useShader();
    }

    bool Lighting2D::prepareFragment() {
        if (!Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) { return false; }
        const uint32_t rows = (shadowBudget + directionalBudget + ATLAS_WIDTH - 1) / ATLAS_WIDTH;
        if (!atlasPasses[0] || atlasRows != rows) {
            RenderPassCreationOptions po;
            po.width = ATLAS_WIDTH;
            po.height = rows;
            po.color[0].format = TextureFormat::RGBA16_FLOAT;
            po.color[0].load = LoadOp::LOAD;   // 빈 걸음은 그대로 둠
            po.color[0].sampledAfter = true;
            RenderPass a = Graphics::createRenderPass(po);
            RenderPass b = a ? Graphics::createRenderPass(po) : RenderPass();
            if (!b) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: fragment 아틀라스 패스", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            atlasPasses[0] = a;
            atlasPasses[1] = b;
            atlasRows = rows;
            seedPipeline = Pipeline();
            stepPipeline = Pipeline();
            seedSet = stepSets[0] = stepSets[1] = textureSets[0] = textureSets[1] = ShaderResourceSet();
            for (uint32_t i = 0; i <= FRAGMENT_STEPS; ++i) {
                if (fragmentNodes[i]) { fragmentNodes[i]->setPass(atlasPasses[i & 1u]); }
            }
        }
        if (!fragmentNodes[0]) { return false; }   // 사슬은 wire() 가 실행 밖에서 만듦
        if (!jobBuffer) {
            UniformBufferCreationOptions uo;
            uo.size = (2 + LIGHT2D_UNIFORM_MAX * 3) * sizeof(vec4);   // 머리 view·offset + 작업
            jobBuffer = Graphics::createUniformBuffer(uo);
            uo.size = LIGHT2D_UNIFORM_MAX * 2 * sizeof(vec4);
            recordBuffer = jobBuffer ? Graphics::createUniformBuffer(uo) : UniformBuffer();
            if (!recordBuffer) { jobBuffer = UniformBuffer(); return false; }
        }
        const TargetLayout layout = atlasPasses[0].targetLayout();
        if (!seedPipeline) {
            PipelineCreationOptions po;
            po.vertexShader = &vertexShader;
            po.fragmentShader = &seedShader;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = false;
            po.depthStencil.depthWrite = false;
            po.alphaBlend[0] = AlphaBlend::overwrite();
            po.targets = layout;
            seedPipeline = Graphics::createPipeline(po);
            po.fragmentShader = &stepShader;
            stepPipeline = seedPipeline ? Graphics::createPipeline(po) : Pipeline();
            if (!stepPipeline) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: fragment 누적 파이프라인", static_cast<uint32_t>(Graphics::lastResult())); }
                seedPipeline = Pipeline();
                return false;
            }
        }
        auto makeSet = [&](const ShaderModule& shader, uint32_t set, const UniformBuffer& ub, const Texture& tex) {
            const UniformBuffer* ubs[1] = { &ub };
            const Texture* ts[1] = { &tex };
            const Sampler* ss[1] = { &nearest };
            ShaderResourceSetCreationOptions o;
            o.shader = &shader;
            o.set = set;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            o.textures = ts;
            o.textureCount = 1;
            o.samplers = ss;
            o.samplerCount = 1;
            return Graphics::createShaderResourceSet(o);
        };
        if (!seedSet || seedSource.get() != sources[1].get()) {
            seedSet = makeSet(seedShader, 0, jobBuffer, sources[1]);
            seedSource = seedSet ? sources[1] : Texture();
            if (!seedSet) { return false; }
        }
        for (uint32_t i = 0; i < 2; ++i) {
            if (!stepSets[i]) { stepSets[i] = makeSet(stepShader, 0, jobBuffer, atlasPasses[i].colorTarget(0)); }
            if (!textureSets[i]) { textureSets[i] = makeSet(fragmentShader, 2, recordBuffer, atlasPasses[i].colorTarget(0)); }
            if (!stepSets[i] || !textureSets[i]) { return false; }
        }
        return true;
    }

    void Lighting2D::recordFragment(RenderPass& pass, uint32_t index) {
        if (!ready || shadowMode != Shadow2DMode::HORIZON || !fragmentPath() || jobs.empty() || usedRows == 0) { return; }
        if (index > fragmentSteps) { return; }   // 빈 걸음(LOAD 라 그대로)
        const bool seed = index == 0;
        const Pipeline& pl = seed ? seedPipeline : stepPipeline;
        const ShaderResourceSet& set = seed ? seedSet : stepSets[(index - 1u) & 1u];   // 걸음 i 는 앞 노드(i − 1)가 쓴 타깃을 읽음
        if (!pl || !set) { return; }
        const float push[4] = { 0.0f, float(jobs.size()), seed ? 0.0f : float(1u << (index - 1u)), 0.0f };
        pass.setViewport(0.0f, 0.0f, float(ATLAS_WIDTH), float(usedRows));
        DrawItem d;
        d.pipeline = &pl;
        d.sets[0] = &set;
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        pass.record(d);
    }

    bool Lighting2D::setShadowMinResolution(uint32_t angles, uint32_t dists) {
        if (angles < 1 || dists < 2 || angles > 65536 || dists > SCAN_MAX_DISTS) {
            YR_DEBUG_ALERT("Lighting2D::setShadowMinResolution: 줄 1~65536·칸 2~1024 밖", angles, dists);
            return false;
        }
        minAngles = angles;
        minDists = dists + (dists & 1u);
        return true;
    }

    bool Lighting2D::setShadowBudget(uint32_t cells) {
        if (cells < 1024u || cells > (1u << 26)) { YR_DEBUG_ALERT("Lighting2D::setShadowBudget: 1024 ~ 2^26 밖", cells); return false; }
        shadowBudget = (cells + 1u) & ~1u;
        return true;
    }

    bool Lighting2D::setDirectionalShadowBudget(uint32_t cells) {
        if (cells < 1024u || cells > (1u << 26)) { YR_DEBUG_ALERT("Lighting2D::setDirectionalShadowBudget: 1024 ~ 2^26 밖", cells); return false; }
        directionalBudget = (cells + 1u) & ~1u;
        return true;
    }

    bool Lighting2D::prepareHorizon() {
        if (!scanPipeline) {
            ComputePipelineCreationOptions cp;
            cp.computeShader = &scanShader;
            scanPipeline = Graphics::createComputePipeline(cp);
            if (!scanPipeline) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: 누적 파이프라인", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
        }
        if (!atlas || atlasCells != shadowBudget + directionalBudget) {
            StorageBufferCreationOptions o;
            o.size = (shadowBudget + directionalBudget) * 4u;   // 칸마다 반정밀도 둘(H_b, r_b) — 방향광 예산은 뒤쪽
            o.writable = true;
            o.fixed = true;
            StorageBuffer made = Graphics::createStorageBuffer(o);
            if (!made) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: 아틀라스 버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            atlas = made;
            atlasCells = shadowBudget + directionalBudget;
            scanSet = ShaderResourceSet();
            atlasSet = ShaderResourceSet();
        }
        if (!scanSet || scanSource.get() != sources[1].get()) {
            const StorageBuffer* sbs[1] = { &atlas };
            const Texture* t[1] = { &sources[1] };
            const Sampler* s[1] = { &nearest };
            ShaderResourceSetCreationOptions o;
            o.shader = &scanShader;
            o.set = 0;
            o.storageBuffers = sbs;
            o.storageBufferCount = 1;
            o.textures = t;
            o.textureCount = 1;
            o.samplers = s;
            o.samplerCount = 1;
            scanSet = Graphics::createShaderResourceSet(o);
            scanSource = scanSet ? sources[1] : Texture();
            if (!scanSet) { return false; }
        }
        if (!atlasSet) {
            const StorageBuffer* sbs[1] = { &atlas };
            ShaderResourceSetCreationOptions o;
            o.shader = &fragmentShader;
            o.set = 2;
            o.storageBuffers = sbs;
            o.storageBufferCount = 1;
            atlasSet = Graphics::createShaderResourceSet(o);
            if (!atlasSet) { return false; }
        }
        return true;
    }

    bool Lighting2D::prepareMaxMip() {
        if (!maxMipPipeline) {
            ComputePipelineCreationOptions cp;
            cp.computeShader = &maxMipShader;
            maxMipPipeline = Graphics::createComputePipeline(cp);
            if (!maxMipPipeline) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: 최댓값 밉 파이프라인", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
        }
        const uint32_t gw = sources[1].width(), gh = sources[1].height();
        if (!maxMipBuffer || maxMipWidth != gw || maxMipHeight != gh) {
            uint32_t total = 0, w = gw, hh = gh;
            for (uint32_t l = 1; l < 13 && yr::max(w, hh) > 1; ++l) {   // shadow2d_maxmip.glsl 과 같은 배치
                w = (gw + (1u << l) - 1) >> l;
                hh = (gh + (1u << l) - 1) >> l;
                total += w * hh;
            }
            StorageBufferCreationOptions o;
            o.size = yr::max(total, 1u) * 4u;
            o.writable = true;
            o.fixed = true;
            StorageBuffer made = Graphics::createStorageBuffer(o);
            if (!made) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: 최댓값 밉 버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            maxMipBuffer = made;
            maxMipWidth = gw;
            maxMipHeight = gh;
            maxMipBuildSet = ShaderResourceSet();
            maxMipSet = ShaderResourceSet();
        }
        if (!maxMipBuildSet || maxMipSource.get() != sources[1].get()) {
            const StorageBuffer* sbs[1] = { &maxMipBuffer };
            const Texture* t[1] = { &sources[1] };
            const Sampler* s[1] = { &nearest };
            ShaderResourceSetCreationOptions o;
            o.shader = &maxMipShader;
            o.set = 0;
            o.storageBuffers = sbs;
            o.storageBufferCount = 1;
            o.textures = t;
            o.textureCount = 1;
            o.samplers = s;
            o.samplerCount = 1;
            maxMipBuildSet = Graphics::createShaderResourceSet(o);
            maxMipSource = maxMipBuildSet ? sources[1] : Texture();
            if (!maxMipBuildSet) { return false; }
        }
        if (!maxMipSet) {
            const StorageBuffer* sbs[1] = { &maxMipBuffer };
            ShaderResourceSetCreationOptions o;
            o.shader = &fragmentShader;
            o.set = 2;
            o.storageBuffers = sbs;
            o.storageBufferCount = 1;
            maxMipSet = Graphics::createShaderResourceSet(o);
            if (!maxMipSet) { return false; }
        }
        return true;
    }

    void Lighting2D::recordMaxMip(ComputePass& pass) {
        if (!maxMipPipeline || !maxMipBuildSet) { return; }
        pass.bindPipeline(maxMipPipeline);
        pass.bindSet(0, maxMipBuildSet);
        const uint32_t gw = maxMipWidth, gh = maxMipHeight;
        uint32_t pw = gw, ph = gh, prevOffset = 0, offset = 0;
        for (uint32_t l = 1; l < 13 && yr::max(pw, ph) > 1; ++l) {
            const uint32_t w = (gw + (1u << l) - 1) >> l, hh = (gh + (1u << l) - 1) >> l;
            const vec4 push[2] = { vec4(float(l), float(prevOffset), float(offset), 0.0f), vec4(float(pw), float(ph), float(w), float(hh)) };
            if (l > 1) { pass.memoryBarrier(); }
            pass.push(push, sizeof(push));
            pass.dispatch((w + 7) / 8, (hh + 7) / 8);
            prevOffset = offset;
            offset += w * hh;
            pw = w;
            ph = hh;
        }
    }

    void Lighting2D::recordScan(ComputePass& pass) {
        if (ready && shadowMode == Shadow2DMode::MAX_MIP) { recordMaxMip(pass); return; }
        if (!ready || shadowMode != Shadow2DMode::HORIZON || fragmentPath() || jobs.empty() || !scanPipeline || !scanSet) { return; }
        pass.bindPipeline(scanPipeline);
        pass.bindSet(0, scanSet);
        for (const ScanJob& j : jobs) {
            const vec4 push[5] = { j.cells, j.light, j.angle, j.view, j.offset };
            pass.push(push, sizeof(push));
            pass.dispatch(j.rows);
        }
    }

    bool Lighting2D::setAmbient(const vec3& c) {
        if (!(c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f && std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z))) {
            YR_DEBUG_ALERT("Lighting2D::setAmbient: 음수이거나 유한하지 않은 성분");
            return false;
        }
        ambient = c;
        return true;
    }

    void Lighting2D::execute() {
        ready = false;
        if (!isCreated() || !node || !view || !sourceSet) { return; }
        const RenderPass pass = node->getPass();
        if (!pass) { return; }
        const uint32_t w = pass.width(), h = pass.height();
        if (w == 0 || h == 0) { return; }

        // 1. 사상: 회전한 클립 → 화면 픽셀(View2D 의 조합과 같은 투영의 역), 카메라 픽셀 → 월드.
        const cmat4 p4 = projectionPixels<cmat4>(float(w), float(h), pass.clipConvention());
        cmat3 proj(p4._11, p4._12, p4._14,
                   p4._21, p4._22, p4._24,
                   0.0f, 0.0f, 1.0f);
        const uint32_t rotation = pass.rotationQuarters();
        if (rotation != 0) {
            cmat3 r;
            r.entry[0] = r.entry[5] = 0.0f;
            if (rotation == 1) { r.entry[4] = -1.0f; r.entry[1] = 1.0f; }
            else if (rotation == 2) { r.entry[0] = -1.0f; r.entry[5] = -1.0f; }
            else { r.entry[4] = 1.0f; r.entry[1] = -1.0f; }
            proj = r * proj;
        }
        cmat3 clipToCam, worldToCam;
        const cmat3 g = view->camera.getGlobalTransform();
        if (!proj.affineInverse2D(&clipToCam) || !g.affineInverse2D(&worldToCam)) { return; }

        // 2. 빛 모으기: 보기가 컬링한 것, 방향광 먼저(씬 차례·씬 안 차례 그대로).
        gathered.clear();
        uint32_t directional = 0;
        for (int pass2 = 0; pass2 < 2; ++pass2) {
            for (const View2D::Link& l : view->links) {
                const Scene2DBase& sc = *l.scene;
                if (l.revision != sc.revision) { continue; }   // 보기 갱신 뒤 씬이 바뀜(다음 프레임에 맞춰짐)
                for (uint32_t i : l.visibleLights) {
                    if (i >= sc.lightData.size()) { continue; }
                    const SceneLightData2D& d = sc.lightData[i];
                    const bool dir = d.directionType.w < 0.5f;
                    if (dir != (pass2 == 0)) { continue; }
                    gathered.pushBack(d);
                    if (dir) { ++directional; }
                }
            }
        }
        uint32_t n = uint32_t(gathered.size());
        dropped = 0;
        if (!tiled && n > LIGHT2D_UNIFORM_MAX) {
            // 중요도(세기 × 색 최댓값 × 범위², 방향광은 무한) 내림차순으로 상한까지. 같은 값은 앞 것이 먼저(안정 정렬).
            importance.resize(n);
            order.resize(n);
            for (uint32_t i = 0; i < n; ++i) {
                const SceneLightData2D& d = gathered[i];
                const float c = yr::max(d.colorIntensity.x, yr::max(d.colorIntensity.y, d.colorIntensity.z)) * d.colorIntensity.w;
                importance[i] = i < directional ? INFINITY : c * d.positionRange.w * d.positionRange.w;
                order[i] = i;
            }
            for (uint32_t i = 1; i < n; ++i) {   // 삽입 정렬(넘칠 때만, 빛 수가 적음)
                const uint32_t v = order[i];
                uint32_t j = i;
                while (j > 0 && importance[order[j - 1]] < importance[v]) { order[j] = order[j - 1]; --j; }
                order[j] = v;
            }
            Array<SceneLightData2D> kept;
            kept.resize(LIGHT2D_UNIFORM_MAX);
            uint32_t keptDirectional = 0;
            for (uint32_t i = 0; i < LIGHT2D_UNIFORM_MAX; ++i) {   // 방향광이 앞(중요도 무한)이라 차례가 유지됨
                kept[i] = gathered[order[i]];
                if (order[i] < directional) { ++keptDirectional; }
            }
            dropped = n - LIGHT2D_UNIFORM_MAX;
            gathered = std::move(kept);
            n = LIGHT2D_UNIFORM_MAX;
            directional = keptDirectional;
        }
        listed = n;

        // 3. 그림자 주 경로(HLc·HLd·HLe·HLf): 점·스폿은 배분(allocate) 뒤 빛 차례로 아틀라스 배정, 방향광은 그 뒤 방향광 예산에(머리말 "그림자").
        //    기록은 빛마다 2 vec4 (시작 칸, 각도 줄, 거리 칸, 칸 크기), (시작 각, 각 간격, 감쌈, 0) — 방향광은 (시작 칸, 줄, 줄당 칸, 칸 크기),
        //    (격자 모서리 xy, 줄 간격, 1) — compute 길은 빛 단어 뒤에, fragment 길은 기록 UBO 에.
        const float sx = std::sqrt(worldToCam.entry[0] * worldToCam.entry[0] + worldToCam.entry[1] * worldToCam.entry[1]);
        const float sy = std::sqrt(worldToCam.entry[4] * worldToCam.entry[4] + worldToCam.entry[5] * worldToCam.entry[5]);
        const float scale = yr::max(sx, sy);
        const bool frag = fragmentPath();
        jobs.clear();
        shadowDropped = 0;
        recordData.resize(size_t(n) * 2);
        for (vec4& v : recordData) { v = vec4(0, 0, 0, 0); }
        uint32_t maxDists = 0, used = 0;
        if (shadowMode == Shadow2DMode::MAX_MIP && !prepareMaxMip()) { return; }
        if (shadowMode == Shadow2DMode::HORIZON && (frag ? prepareFragment() : prepareHorizon())) {
            const uint32_t gwOff = detail::heightMarginOffset(sources[0].width(), view->heightMargin);
            const uint32_t ghOff = detail::heightMarginOffset(sources[0].height(), view->heightMargin);
            const vec4 toG(worldToCam.entry[0], worldToCam.entry[4], worldToCam.entry[1], worldToCam.entry[5]);
            const vec4 offG(worldToCam.entry[8] + float(gwOff), worldToCam.entry[9] + float(ghOff), 0.0f, 0.0f);
            // 원 해상도·중요도(HLe): 빛마다 (줄, 칸) 과 세기 × 색 최댓값 × (원 ∩ 화면+띠 사각 넓이).
            const float* m = worldToCam.entry;
            const float rx0 = -float(gwOff), ry0 = -float(ghOff), rx1 = float(w) + float(gwOff), ry1 = float(h) + float(ghOff);
            requests.clear();
            requestLight.clear();
            uint32_t dirShadows = 0;   // 그림자 드리우는 방향광(2D 방향이 있는 것)
            for (uint32_t i = 0; i < directional; ++i) {
                const SceneLightData2D& d = gathered[i];
                if (d.spot.z > 0.5f && d.directionType.x * d.directionType.x + d.directionType.y * d.directionType.y > 1e-12f) { ++dirShadows; }
            }
            for (uint32_t i = directional; i < n; ++i) {
                const SceneLightData2D& d = gathered[i];
                if (!(d.spot.z > 0.5f)) { continue; }
                if (frag && (i >= LIGHT2D_UNIFORM_MAX || requests.size() + dirShadows >= LIGHT2D_UNIFORM_MAX)) { ++shadowDropped; continue; }   // 기록·작업 UBO 상한
                const float rangePx = d.positionRange.w * scale;
                uint32_t dists = yr::min(uint32_t(std::ceil(yr::max(2.0f * rangePx, 2.0f))), SCAN_MAX_DISTS);   // 칸 = 반 화면 픽셀(scan 머리말)
                dists += dists & 1u;
                float span = TWO_PI;
                if (d.directionType.w > 1.5f) { span = 2.0f * std::acos(yr::clamp(d.spot.y, -1.0f, 1.0f)); }
                const uint32_t angles = yr::max(uint32_t(std::ceil(span * yr::max(rangePx, 1.0f))), 1u);
                // 원과 사각의 겹침 넓이: x 띠 32 개로 적분.
                const float cx = m[0] * d.positionRange.x + m[4] * d.positionRange.y + m[8];
                const float cy = m[1] * d.positionRange.x + m[5] * d.positionRange.y + m[9];
                const float xa = yr::max(cx - rangePx, rx0), xb = yr::min(cx + rangePx, rx1);
                float area = 0.0f;
                if (xb > xa) {
                    const float stepX = (xb - xa) / 32.0f;
                    for (int k = 0; k < 32; ++k) {
                        const float x = xa + (float(k) + 0.5f) * stepX - cx;
                        const float half = std::sqrt(yr::max(rangePx * rangePx - x * x, 0.0f));
                        const float ya = yr::max(cy - half, ry0), yb = yr::min(cy + half, ry1);
                        if (yb > ya) { area += (yb - ya) * stepX; }
                    }
                }
                const float bright = yr::max(d.colorIntensity.x, yr::max(d.colorIntensity.y, d.colorIntensity.z)) * d.colorIntensity.w;
                requests.pushBack({ angles, dists, bright * area });
                requestLight.pushBack(i);
            }
            allocation.resize(requests.size());
            lastScale = requests.empty() ? 1.0f : detail::ShadowAtlas2D::allocate(requests.data(), uint32_t(requests.size()), shadowBudget, minAngles, minDists, allocation.data());
            for (size_t k = 0; k < requests.size(); ++k) {
                const uint32_t i = requestLight[k];
                const SceneLightData2D& d = gathered[i];
                const uint32_t angles = allocation[k].angles, dists = allocation[k].dists;
                if (angles == 0) { ++shadowDropped; continue; }
                const bool spot = d.directionType.w > 1.5f;
                float a0 = -3.14159265f, span = TWO_PI;
                if (spot) {
                    const float outer = std::acos(yr::clamp(d.spot.y, -1.0f, 1.0f));
                    a0 = std::atan2(d.directionType.y, d.directionType.x) - outer;
                    span = 2.0f * outer;
                }
                const uint64_t cells = uint64_t(angles) * dists;
                const float dr = d.positionRange.w / float(dists), da = span / float(angles);
                recordData[size_t(i) * 2] = vec4(float(used), float(angles), float(dists), dr);
                recordData[size_t(i) * 2 + 1] = vec4(a0, da, spot ? 0.0f : 1.0f, 0.0f);
                ScanJob jb;
                jb.cells = vec4(float(used), float(angles), float(dists), dr);
                jb.light = vec4(d.positionRange.x, d.positionRange.y, d.positionRange.z, a0);
                jb.angle = vec4(da, 0.0f, float(sources[1].width()), float(sources[1].height()));
                jb.view = toG;
                jb.offset = offG;
                jb.rows = angles;
                jobs.pushBack(jb);
                used += uint32_t(cells);
                maxDists = yr::max(maxDists, dists);
            }
            // 방향광 회전 격자(HLf): 예산 뒤쪽에 빛마다 directionalBudget / dirShadows 칸. 간격 기준(배율 1)은 길 0.5·옆 1 G 버퍼 픽셀.
            lastDirectionalScale = 1.0f;
            if (dirShadows) {
                const uint32_t per = directionalBudget / dirShadows;
                const float* gc = g.entry;   // 카메라 픽셀 → 월드
                const float gwF = float(sources[1].width()), ghF = float(sources[1].height());
                const vec2 corners[4] = { vec2(-float(gwOff), -float(ghOff)), vec2(gwF - float(gwOff), -float(ghOff)),
                                          vec2(-float(gwOff), ghF - float(ghOff)), vec2(gwF - float(gwOff), ghF - float(ghOff)) };
                for (uint32_t i = 0; i < directional; ++i) {
                    const SceneLightData2D& d = gathered[i];
                    const float lxy2 = d.directionType.x * d.directionType.x + d.directionType.y * d.directionType.y;
                    if (!(d.spot.z > 0.5f) || !(lxy2 > 1e-12f)) { continue; }
                    const float lxy = std::sqrt(lxy2);
                    const vec2 dv(d.directionType.x / lxy, d.directionType.y / lxy), nv(-dv.y, dv.x);
                    const float k = -d.directionType.z / lxy;
                    float s0 = INFINITY, s1 = -INFINITY, l0 = INFINITY, l1 = -INFINITY;
                    for (const vec2& cp : corners) {
                        const float wx = gc[0] * cp.x + gc[4] * cp.y + gc[8], wy = gc[1] * cp.x + gc[5] * cp.y + gc[9];
                        const float s = wx * dv.x + wy * dv.y, l = wx * nv.x + wy * nv.y;
                        s0 = yr::min(s0, s); s1 = yr::max(s1, s); l0 = yr::min(l0, l); l1 = yr::max(l1, l);
                    }
                    const float drBase = 0.5f / scale, dlBase = 1.0f / scale;
                    auto fit = [&](float sigma, uint32_t* rows, uint32_t* cellsPerRow) {
                        *rows = yr::max(uint32_t(std::ceil((l1 - l0) / (dlBase * sigma))), 1u);
                        *cellsPerRow = uint32_t(std::ceil((s1 - s0) / (drBase * sigma))) + 1u;
                    };
                    auto over = [&](uint32_t r, uint32_t cc) { return uint64_t(r) * cc > per || cc > DIRECTIONAL_MAX_CELLS || r > DIRECTIONAL_MAX_ROWS; };
                    float sigma = 1.0f;
                    uint32_t rowsN, cellsN;
                    fit(sigma, &rowsN, &cellsN);
                    if (over(rowsN, cellsN)) {
                        sigma = yr::max(std::sqrt(float(uint64_t(rowsN) * cellsN) / float(per)), 1.0f);
                        fit(sigma, &rowsN, &cellsN);
                        while (over(rowsN, cellsN)) { sigma *= 1.01f; fit(sigma, &rowsN, &cellsN); }
                    }
                    const float dr = drBase * sigma, dl = dlBase * sigma;
                    const vec2 p0(dv.x * s0 + nv.x * l0, dv.y * s0 + nv.y * l0);
                    recordData[size_t(i) * 2] = vec4(float(used), float(rowsN), float(cellsN), dr);
                    recordData[size_t(i) * 2 + 1] = vec4(p0.x, p0.y, dl, 1.0f);
                    ScanJob jb;
                    jb.cells = vec4(float(used), float(rowsN), float(cellsN), dr);
                    jb.light = vec4(p0.x, p0.y, k, 0.0f);
                    jb.angle = vec4(dl, 1.0f, gwF, ghF);
                    jb.view = toG;
                    jb.offset = vec4(offG.x, offG.y, dv.x, dv.y);
                    jb.rows = rowsN;
                    jobs.pushBack(jb);
                    used += rowsN * cellsN;
                    maxDists = yr::max(maxDists, cellsN);
                    lastDirectionalScale = yr::max(lastDirectionalScale, sigma);
                }
            }
        }
        if (frag && !jobs.empty()) {
            jobData.resize(2 + jobs.size() * 3);
            jobData[0] = jobs[0].view;
            jobData[1] = vec4(jobs[0].offset.x, jobs[0].offset.y, jobs[0].angle.z, jobs[0].angle.w);
            for (size_t k = 0; k < jobs.size(); ++k) {
                jobData[2 + k * 3] = jobs[k].light;
                jobData[2 + k * 3 + 1] = jobs[k].cells;
                jobData[2 + k * 3 + 2] = vec4(jobs[k].angle.x, jobs[k].angle.y, jobs[k].offset.z, jobs[k].offset.w);
            }
            const uint32_t nr = yr::min(n, LIGHT2D_UNIFORM_MAX);
            if (!jobBuffer.update(jobData.data(), 0, 0, uint32_t(jobData.size() * sizeof(vec4))) ||
                (nr && !recordBuffer.update(recordData.data(), 0, 0, nr * 2u * uint32_t(sizeof(vec4))))) { return; }
            usedRows = (used + ATLAS_WIDTH - 1) / ATLAS_WIDTH;
            fragmentSteps = 0;
            while ((1u << fragmentSteps) < maxDists) { ++fragmentSteps; }
        }
        else { usedRows = 0; fragmentSteps = 0; }

        // 4. 빛 버퍼: GLES 판은 UBO, 타일 판은 저장 버퍼(빛 + 그림자 기록 + 타일 표 + 목록).
        Lighting2DParams pr{};
        const uint32_t columns = (w + TILE - 1) / TILE, rows = (h + TILE - 1) / TILE;
        if (tiled) {
            circles.resize(n);
            for (uint32_t i = 0; i < n; ++i) {
                const SceneLightData2D& d = gathered[i];
                const float* m = worldToCam.entry;
                const float x = d.positionRange.x, y = d.positionRange.y;
                circles[i] = { m[0] * x + m[4] * y + m[8], m[1] * x + m[5] * y + m[9], i < directional ? -1.0f : d.positionRange.w * scale };
            }
            Array<uint32_t> table;
            tiles.build(circles.data(), n, TILE, columns, rows, &table);
            const uint32_t recordStart = n * LIGHT_WORDS;
            const uint32_t tableStart = recordStart + n * RECORD_WORDS;
            words.resize(tableStart + uint32_t(table.size()));
            if (n) {
                std::memcpy(words.data(), gathered.data(), size_t(n) * sizeof(SceneLightData2D));
                std::memcpy(words.data() + recordStart, recordData.data(), size_t(n) * RECORD_WORDS * 4);
            }
            if (!table.empty()) { std::memcpy(words.data() + tableStart, table.data(), table.size() * 4); }
            if (words.empty()) { words.pushBack(0); }
            pr.offsets = uvec4(tableStart, tableStart + columns * rows * 2, TILE, recordStart);
            const uint32_t need = uint32_t(words.size());
            if (need > storageCapacity || !storage) {
                const uint32_t cap = yr::max(need, storageCapacity * 2);
                StorageBufferCreationOptions o;
                o.size = cap * 4;
                o.fixed = false;
                StorageBuffer sb = Graphics::createStorageBuffer(o);
                ShaderResourceSet ns;
                if (sb) {
                    const StorageBuffer* sbs[1] = { &sb };
                    ShaderResourceSetCreationOptions so;
                    so.shader = &fragmentShader;
                    so.set = 1;
                    so.storageBuffers = sbs;
                    so.storageBufferCount = 1;
                    ns = Graphics::createShaderResourceSet(so);
                }
                if (!ns) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("Lighting2D: 빛 저장 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
                storage = sb;
                lightSet = ns;
                storageCapacity = cap;
            }
            if (!storage.update(words.data(), 0, 0, need * 4)) { return; }
        }
        else if (n && !lightBuffer.update(gathered.data(), 0, 0, n * uint32_t(sizeof(SceneLightData2D)))) { return; }

        // 5. 칸.
        const float* c = clipToCam.entry;
        pr.clipToCamX = vec4(c[0], c[4], c[8], 0.0f);
        pr.clipToCamY = vec4(c[1], c[5], c[9], 0.0f);
        pr.camToWorldX = vec4(g.entry[0], g.entry[4], g.entry[8], 0.0f);
        pr.camToWorldY = vec4(g.entry[1], g.entry[5], g.entry[9], 0.0f);
        pr.view = vec4(worldToCam.entry[0], worldToCam.entry[4], worldToCam.entry[1], worldToCam.entry[5]);
        const uint32_t gw = sources[0].width(), gh = sources[0].height();
        pr.gbuffer = vec4(float(detail::heightMarginOffset(gw, view->heightMargin)), float(detail::heightMarginOffset(gh, view->heightMargin)), float(gw), float(gh));
        pr.ambient = vec4(ambient.x, ambient.y, ambient.z, 0.0f);
        pr.counts = uvec4(n, directional, columns, rows);
        pr.worldToCam = vec4(worldToCam.entry[8], worldToCam.entry[9], 0.0f, 0.0f);
        pr.shadow = vec4(float(referenceSamples), referenceStep, 0.0f, 0.0f);
        if (!params.update(&pr)) { return; }

        // 6. 파이프라인(배치마다 한 번).
        const TargetLayout layout = pass.targetLayout();
        bool have = false;
        for (const Cached& k : cache) {
            if (k.layout == layout) { have = true; break; }
        }
        if (!have) {
            PipelineCreationOptions po;
            po.vertexShader = &vertexShader;
            po.fragmentShader = &fragmentShader;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = false;
            po.depthStencil.depthWrite = false;
            po.alphaBlend[0] = AlphaBlend::overwrite();
            po.targets = layout;
            Cached k{ layout, Graphics::createPipeline(po) };
            if (!k.pipeline) {
                if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }
                YR_DEBUG_ALERT("Lighting2D: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            cache.pushBack(std::move(k));
        }
        ready = true;
    }

    void Lighting2D::record(RenderPass& pass) {
        if (!ready || !sourceSet || !lightSet) { return; }
        const ShaderResourceSet* shadowSet = nullptr;
        if (shadowMode == Shadow2DMode::HORIZON) {
            shadowSet = fragmentPath() ? &textureSets[fragmentSteps & 1u] : &atlasSet;
            if (!*shadowSet) { return; }
        }
        else if (shadowMode == Shadow2DMode::MAX_MIP) {
            shadowSet = &maxMipSet;
            if (!*shadowSet) { return; }
        }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& k : cache) {
            if (k.layout == layout) { cached = &k; break; }
        }
        if (!cached || !cached->pipeline) { return; }
        const float push[4] = { float(pass.rotationQuarters()), 0.0f, 0.0f, 0.0f };
        DrawItem d;
        d.pipeline = &cached->pipeline;
        d.sets[0] = &sourceSet;
        d.sets[1] = &lightSet;
        if (shadowSet) { d.sets[2] = shadowSet; }
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        pass.record(d);
    }
}
