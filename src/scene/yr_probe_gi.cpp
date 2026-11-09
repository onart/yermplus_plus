#include "yr_probe_gi.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/probe_border_comp_yrsh.h"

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
    }

    ProbeGI::ProbeGI() : ComputeGraph(nullptr) {
        setRecorder(this);
    }

    ProbeGI::~ProbeGI() {
        if (view) { view->setProbeGI(nullptr); }
    }

    bool ProbeGI::create(const ProbeGIOptions& o) {
        if (o.directions < 2 || o.directions > 16 || o.clipmapCells < 4 || o.clipmapCells > 64 || (o.clipmapCells & 1u)
            || o.clipmapLevels < 1 || o.clipmapLevels > LEVEL_MAX || !(o.clipmapFirstCell > 0.0f) || !std::isfinite(o.clipmapFirstCell)) {
            YR_DEBUG_ALERT("ProbeGI::create: 옵션이 범위 밖", o.directions, o.clipmapCells, o.clipmapLevels);
            return false;
        }
        if (isCreated() && o.directions == options.directions && o.clipmapCells == options.clipmapCells
            && o.clipmapLevels == options.clipmapLevels && o.clipmapFirstCell == options.clipmapFirstCell) { return true; }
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
            t.storage = true;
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
        const bool directionsChanged = o.directions != options.directions;
        options = o;
        for (uint32_t i = 0; i < 12; ++i) { clipmap[i] = made[i]; }
        params = madeParams;
        pointSampler = madeSampler;
        linearSampler = madeLinear;
        borderShader = madeShader;
        borderPipeline = madePipeline;
        if (directionsChanged) { fittedTile = 0; }   // 아틀라스 칸 크기가 바뀜
        for (vec3& c : centers) { c = vec3(0.0f); }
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
            || !std::isfinite(b.blendThreshold) || !std::isfinite(b.depthThreshold) || !std::isfinite(b.normalPower)) {
            YR_DEBUG_ALERT("ProbeGI::setBudget: 손잡이가 범위 밖", b.tileSize);
            return false;
        }
        budget = b;
        fitSurface();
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
            records = StorageBuffer();
            irradiance = atlas = Texture();
            borderSet = ShaderResourceSet();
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
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA16_FLOAT;
        to.width = cols * cell;
        to.height = rws * cell;
        to.storage = true;
        Texture madeInterior = Graphics::createTexture(to);
        Texture madeAtlas = Graphics::createTexture(to);
        ShaderResourceSet madeSet;
        if (madeInterior && madeAtlas) {
            const Texture* t[1] = { &madeInterior };
            const Sampler* s[1] = { &pointSampler };
            const Texture* st[1] = { &madeAtlas };
            ShaderResourceSetCreationOptions ro;
            ro.shader = &borderShader;
            ro.set = 0;
            ro.textures = t; ro.textureCount = 1;
            ro.samplers = s; ro.samplerCount = 1;
            ro.storageTextures = st; ro.storageTextureCount = 1;
            madeSet = Graphics::createShaderResourceSet(ro);
        }
        if (!madeRecords || !madeSet) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("ProbeGI: 표면 자원", static_cast<uint32_t>(Graphics::lastResult()), cols, rws); }
            return false;
        }
        records = madeRecords;
        irradiance = madeInterior;
        atlas = madeAtlas;
        borderSet = madeSet;
        columns = cols;
        rows = rws;
        fittedTile = budget.tileSize;
        fittedWidth = w;
        fittedHeight = h;
        return true;
    }

    void ProbeGI::update(const vec3& camera) {
        if (!isCreated()) { return; }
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
    }

    void ProbeGI::record(ComputePass& pass) {
        if (!borderSet) { return; }
        const uint32_t cell = options.directions + 2;
        const uint32_t grid[4] = { columns, rows, options.directions, 0 };
        pass.bindPipeline(borderPipeline);
        pass.bindSet(0, borderSet);
        pass.push(grid, sizeof(grid));
        pass.dispatch((columns * cell + 7) / 8, (rows * cell + 7) / 8);
    }
}
