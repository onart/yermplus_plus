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
    }

    Lighting2D::Lighting2D() : scanNode(nullptr) {
        scanRecorder.owner = this;
        scanNode.setRecorder(&scanRecorder);
    }

    void Lighting2D::ScanRecorder::record(ComputePass& pass) { owner->recordScan(pass); }

    Lighting2D::~Lighting2D() {
        if (node && scanNode.hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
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
        // 주 경로(HLc): compute 가 있는 타일 판만. 없으면 HORIZON 을 거절(HLd 전).
        ShaderModule fsHorizon, scan;
        if (fsRef && storageOk && Graphics::supports(GfxFeature::COMPUTE)) {
            so.data = lighting2d_tiles_horizon_frag_yrsh; so.size = lighting2d_tiles_horizon_frag_yrsh_size;
            fsHorizon = Graphics::createShaderModule(so);
            so.data = shadow2d_scan_comp_yrsh; so.size = shadow2d_scan_comp_yrsh_size;
            scan = fsHorizon ? Graphics::createShaderModule(so) : ShaderModule();
            if (!scan) { fsHorizon = ShaderModule(); }
        }
        if (shadowMode == Shadow2DMode::HORIZON && !scan) { shadowMode = Shadow2DMode::NONE; }   // 기억한 모드가 이 백엔드에서 안 됨
        const ShaderModule fs = shadowMode == Shadow2DMode::REFERENCE ? fsRef : shadowMode == Shadow2DMode::HORIZON ? fsHorizon : fsNone;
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
        // 보기 → 이것(빛·배정) → [G 버퍼] → 누적 → 타깃.
        scanNode.setPredecessor(0, static_cast<ExecGraph*>(this));
        node_->setPredecessor(key_, &scanNode);
        node = node_;
        key = key_;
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
        if (node && scanNode.hasSuccessor(node)) {
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == &scanNode) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
    }

    bool Lighting2D::setShadowMode(Shadow2DMode mode) {
        if (mode != Shadow2DMode::NONE && mode != Shadow2DMode::REFERENCE && mode != Shadow2DMode::HORIZON) {
            YR_DEBUG_ALERT("Lighting2D::setShadowMode: 열거형 밖", uint32_t(mode));
            return false;
        }
        // 주 경로는 compute·저장 버퍼가 있는 백엔드만(GLES·WebGL 은 HLd 전까지 거절, 조용히).
        if (mode == Shadow2DMode::HORIZON && !(Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_BUFFER))) { return false; }
        if (mode == Shadow2DMode::HORIZON && isCreated() && !fragmentShaders[2]) { return false; }
        if (mode == shadowMode) { return true; }
        shadowMode = mode;
        if (!isCreated()) { return true; }
        return useShader();
    }

    bool Lighting2D::useShader() {
        fragmentShader = fragmentShaders[shadowMode == Shadow2DMode::REFERENCE ? 1 : shadowMode == Shadow2DMode::HORIZON ? 2 : 0];
        atlasSet = ShaderResourceSet();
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

    bool Lighting2D::setShadowBudget(uint32_t cells) {
        if (cells < 1024u || cells > (1u << 26)) { YR_DEBUG_ALERT("Lighting2D::setShadowBudget: 1024 ~ 2^26 밖", cells); return false; }
        shadowBudget = (cells + 1u) & ~1u;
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
        if (!atlas || atlasCells != shadowBudget) {
            StorageBufferCreationOptions o;
            o.size = shadowBudget * 4u;   // 칸마다 반정밀도 둘(m, r_b)
            o.writable = true;
            o.fixed = true;
            StorageBuffer made = Graphics::createStorageBuffer(o);
            if (!made) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("Lighting2D: 아틀라스 버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            atlas = made;
            atlasCells = shadowBudget;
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

    void Lighting2D::recordScan(ComputePass& pass) {
        if (!ready || shadowMode != Shadow2DMode::HORIZON || jobs.empty() || !scanPipeline || !scanSet) { return; }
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

        // 3. 빛 버퍼: GLES 판은 UBO, 타일 판은 저장 버퍼(빛 + 타일 표 + 목록).
        Lighting2DParams pr{};
        const uint32_t columns = (w + TILE - 1) / TILE, rows = (h + TILE - 1) / TILE;
        if (tiled) {
            const float sx = std::sqrt(worldToCam.entry[0] * worldToCam.entry[0] + worldToCam.entry[1] * worldToCam.entry[1]);
            const float sy = std::sqrt(worldToCam.entry[4] * worldToCam.entry[4] + worldToCam.entry[5] * worldToCam.entry[5]);
            const float scale = yr::max(sx, sy);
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
            if (n) { std::memcpy(words.data(), gathered.data(), size_t(n) * sizeof(SceneLightData2D)); }
            std::memset(words.data() + recordStart, 0, size_t(n) * RECORD_WORDS * 4);
            if (!table.empty()) { std::memcpy(words.data() + tableStart, table.data(), table.size() * 4); }
            if (words.empty()) { words.pushBack(0); }
            pr.offsets = uvec4(tableStart, tableStart + columns * rows * 2, TILE, recordStart);
            // 그림자 주 경로(HLc): 빛 차례로 아틀라스 배정, 넘치면 그 빛은 그림자만 끔(머리말 "그림자").
            jobs.clear();
            shadowDropped = 0;
            if (shadowMode == Shadow2DMode::HORIZON && prepareHorizon()) {
                const uint32_t gwOff = detail::heightMarginOffset(sources[0].width(), view->heightMargin);
                const uint32_t ghOff = detail::heightMarginOffset(sources[0].height(), view->heightMargin);
                const vec4 toG(worldToCam.entry[0], worldToCam.entry[4], worldToCam.entry[1], worldToCam.entry[5]);
                const vec4 offG(worldToCam.entry[8] + float(gwOff), worldToCam.entry[9] + float(ghOff), 0.0f, 0.0f);
                uint32_t used = 0;
                for (uint32_t i = directional; i < n; ++i) {
                    const SceneLightData2D& d = gathered[i];
                    if (!(d.spot.z > 0.5f)) { continue; }
                    const float rangePx = d.positionRange.w * scale;
                    uint32_t dists = yr::min(uint32_t(std::ceil(yr::max(2.0f * rangePx, 2.0f))), SCAN_MAX_DISTS);   // 칸 = 반 화면 픽셀(scan 머리말)
                    dists += dists & 1u;
                    const bool spot = d.directionType.w > 1.5f;
                    float a0 = -3.14159265f, span = TWO_PI;
                    if (spot) {
                        const float outer = std::acos(yr::clamp(d.spot.y, -1.0f, 1.0f));
                        a0 = std::atan2(d.directionType.y, d.directionType.x) - outer;
                        span = 2.0f * outer;
                    }
                    const uint32_t angles = yr::max(uint32_t(std::ceil(span * yr::max(rangePx, 1.0f))), 1u);
                    const uint64_t cells = uint64_t(angles) * dists;
                    if (used + cells > shadowBudget) { ++shadowDropped; continue; }
                    const float dr = d.positionRange.w / float(dists), da = span / float(angles);
                    const float rec[RECORD_WORDS] = { float(used), float(angles), float(dists), dr, a0, da, spot ? 0.0f : 1.0f, 0.0f };
                    std::memcpy(words.data() + recordStart + i * RECORD_WORDS, rec, sizeof(rec));
                    ScanJob j;
                    j.cells = vec4(float(used), float(angles), float(dists), dr);
                    j.light = vec4(d.positionRange.x, d.positionRange.y, d.positionRange.z, a0);
                    j.angle = vec4(da, 0.0f, float(sources[1].width()), float(sources[1].height()));
                    j.view = toG;
                    j.offset = offG;
                    j.rows = angles;
                    jobs.pushBack(j);
                    used += uint32_t(cells);
                }
            }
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

        // 4. 칸.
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

        // 5. 파이프라인(배치마다 한 번).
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
        if (shadowMode == Shadow2DMode::HORIZON && !atlasSet) { return; }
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
        if (shadowMode == Shadow2DMode::HORIZON) { d.sets[2] = &atlasSet; }
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        pass.record(d);
    }
}
