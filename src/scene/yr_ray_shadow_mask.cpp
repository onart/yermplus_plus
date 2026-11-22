#include "yr_ray_shadow_mask.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/ray_shadow_mask_comp_yrsh.h"
#include "scene/ray_shadow_mask_cluster_comp_yrsh.h"
#include "scene/ray_shadow_mask_count_comp_yrsh.h"
#include "scene/ray_shadow_mask_cluster_count_comp_yrsh.h"

#include "../core/yr_algorithm.h"
#include <cstring>

namespace yr {
    namespace {
        /// RayShadowMaskParams(light_layout.glsl YR_RAY_MASK·ray_shadow_mask.comp, std140).
        struct alignas(16) RayShadowMaskParamsData {
            uint32_t mask[4];     // 너비, 높이, 배율, 구획 수
            uint32_t source[4];   // 입력 너비, 높이, 구획 하나의 단어 수, 부호화
            uint32_t lights[4];   // 빛 수
        };
        static_assert(sizeof(RayShadowMaskParamsData) == 48, "RayShadowMaskParams 는 48B");
    }

    RayShadowMask::RayShadowMask() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("ray_mask");   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
    }

    RayShadowMask::~RayShadowMask() {
        if (view) { view->setRayShadowMask(nullptr); }
    }

    bool RayShadowMask::create() {
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions mo{ ray_shadow_mask_comp_yrsh, ray_shadow_mask_comp_yrsh_size };
        ShaderModule madeShader = Graphics::createShaderModule(mo);   // RAY_QUERY 가 없으면 UNSUPPORTED(원인은 lastReason)
        if (!madeShader) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST && Graphics::lastResult() != GfxResult::UNSUPPORTED
                && Graphics::lastResult() != GfxResult::NO_SHADER_BLOB) {
                YR_DEBUG_ALERT("RayShadowMask::create: 셰이더", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        ShaderModuleCreationOptions co{ ray_shadow_mask_cluster_comp_yrsh, ray_shadow_mask_cluster_comp_yrsh_size };
        ShaderModule madeClusterShader = Graphics::createShaderModule(co);   // 클러스터 판(머리말 "빛")
        ComputePipelineCreationOptions cp;
        cp.computeShader = &madeShader;
        ComputePipeline madePipeline = Graphics::createComputePipeline(cp);
        cp.computeShader = &madeClusterShader;
        ComputePipeline madeClusterPipeline = madeClusterShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
        UniformBufferCreationOptions uo;
        uo.size = sizeof(RayShadowMaskParamsData);
        UniformBuffer madeParams = Graphics::createUniformBuffer(uo);
        SamplerCreationOptions so;
        so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
        Sampler madeSampler = Graphics::createSampler(so);
        StorageBufferCreationOptions bo;
        bo.size = 4 * 64;   // 빛 2048 개분(모자라면 update 가 늘림)
        bo.fixed = false;
        StorageBuffer madeBits = Graphics::createStorageBuffer(bo);
        if (!madePipeline || !madeClusterPipeline || !madeParams || !madeSampler || !madeBits) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask::create: 파이프라인·버퍼", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        shader = madeShader;
        pipeline = madePipeline;
        clusterShader = madeClusterShader;
        clusterPipeline = madeClusterPipeline;
        params = madeParams;
        pointSampler = madeSampler;
        castBits = madeBits;
        castWords = 64;
        fit(1);
        return true;
    }

    bool RayShadowMask::setInput(const RayShadowMaskInput& in) {
        if (in.depth && in.normal && (in.depth.width() != in.normal.width() || in.depth.height() != in.normal.height())) {
            YR_DEBUG_ALERT("RayShadowMask::setInput: 깊이와 법선의 크기가 다름");
            return false;
        }
        if (static_cast<uint32_t>(in.encoding) > static_cast<uint32_t>(ProbeNormalEncoding::GBUFFER)) {
            YR_DEBUG_ALERT("RayShadowMask::setInput: 부호화가 열거형 밖", static_cast<uint32_t>(in.encoding));
            return false;
        }
        input = in;
        fit(yr::max(layerCapacity, 1u));
        return true;
    }

    bool RayShadowMask::setResolution(RayShadowMaskResolution r) {
        if (static_cast<uint32_t>(r) > static_cast<uint32_t>(RayShadowMaskResolution::QUARTER)) {
            YR_DEBUG_ALERT("RayShadowMask::setResolution: 열거형 밖", static_cast<uint32_t>(r));
            return false;
        }
        resolution = r;
        fit(yr::max(layerCapacity, 1u));
        return true;
    }

    bool RayShadowMask::setAccel(SceneAccelBuilder* builder) {
        if (builder && !Graphics::supports(GfxFeature::RAY_QUERY)) {
            YR_DEBUG_ALERT("RayShadowMask::setAccel: RAY_QUERY 가 없는 백엔드");
            return false;
        }
        accel = builder;
        return true;
    }

    bool RayShadowMask::setRayCounting(bool on) {
        if (!isCreated()) { return false; }
        if (on && !counter) {
            ShaderModuleCreationOptions mo{ ray_shadow_mask_count_comp_yrsh, ray_shadow_mask_count_comp_yrsh_size };
            ShaderModule madeShader = Graphics::createShaderModule(mo);
            ShaderModuleCreationOptions co{ ray_shadow_mask_cluster_count_comp_yrsh, ray_shadow_mask_cluster_count_comp_yrsh_size };
            ShaderModule madeClusterShader = Graphics::createShaderModule(co);
            ComputePipelineCreationOptions cp;
            cp.computeShader = &madeShader;
            ComputePipeline madePipeline = madeShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &madeClusterShader;
            ComputePipeline madeClusterPipeline = madeClusterShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
            StorageBufferCreationOptions bo;
            bo.size = 4;
            bo.writable = true;
            StorageBuffer madeCounter = Graphics::createStorageBuffer(bo);
            if (!madePipeline || !madeClusterPipeline || !madeCounter) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask::setRayCounting: 세기 판", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            countShader = madeShader;
            countPipeline = madePipeline;
            countClusterShader = madeClusterShader;
            countClusterPipeline = madeClusterPipeline;
            counter = madeCounter;
        }
        counting = on;
        return true;
    }

    uint64_t RayShadowMask::memorySize() const {
        if (!isCreated()) { return 0; }
        uint64_t bytes = sizeof(RayShadowMaskParamsData) + uint64_t(castWords) * 4 + (counter ? 4u : 0u);
        if (words) { bytes += uint64_t(width) * height * layerCapacity * 4 + uint64_t(width) * height * 8; }
        return bytes;
    }

    bool RayShadowMask::fit(uint32_t layers) {
        if (!isCreated() || !input.depth || !input.normal) {
            words = StorageBuffer();
            guideTexture = Texture();
            sets[0] = sets[1] = sets[2] = clusterViewSet = ShaderResourceSet();
            width = height = layerCapacity = 0;
            return false;
        }
        const uint32_t s = resolution == RayShadowMaskResolution::FULL ? 1u : resolution == RayShadowMaskResolution::HALF ? 2u : 4u;
        const uint32_t w = (input.depth.width() + s - 1) / s, h = (input.depth.height() + s - 1) / s;
        if (words && guideTexture && w == width && h == height && s == scale && layers <= layerCapacity) { return true; }
        StorageBufferCreationOptions bo;
        bo.size = w * h * layers * 4;
        bo.writable = true;
        StorageBuffer madeWords = Graphics::createStorageBuffer(bo);
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA16_FLOAT;
        to.width = w;
        to.height = h;
        to.storage = true;
        Texture madeGuide = Graphics::createTexture(to);
        if (!madeWords || !madeGuide) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask: 마스크 자원", static_cast<uint32_t>(Graphics::lastResult()), w, h, layers); }
            return false;
        }
        words = madeWords;
        guideTexture = madeGuide;
        width = w;
        height = h;
        scale = s;
        layerCapacity = layers;
        sets[0] = sets[1] = ShaderResourceSet();
        return true;
    }

    bool RayShadowMask::update(const UniformBuffer& viewBuffer, uint32_t index, uint32_t lightCount, const Array<uint32_t>& bits,
                               const StorageBuffer* clusterBuffer) {
        running = false;
        clustered = false;
        const AccelerationStructure& tlas = accel ? accel->topLevel() : AccelerationStructure();
        if (!isCreated() || !viewBuffer || !tlas) { return false; }
        const uint32_t layers = yr::max(1u, (lightCount + 31) / 32);
        if (!fit(layers)) { return false; }
        // 표시 비트: 모자라면 늘리고(두 배), 이번 빛 수만큼 씁니다(나머지는 셰이더가 읽지 않음).
        const uint32_t need = yr::max(1u, static_cast<uint32_t>(bits.size()));
        if (need > castWords) {
            uint32_t n = castWords;
            while (n < need) { n *= 2; }
            StorageBufferCreationOptions bo;
            bo.size = n * 4;
            bo.fixed = false;
            StorageBuffer made = Graphics::createStorageBuffer(bo);
            if (!made) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask: 표시 비트 버퍼", static_cast<uint32_t>(Graphics::lastResult()), n); }
                return false;
            }
            castBits = made;
            castWords = n;
            sets[1] = ShaderResourceSet();
        }
        if (!bits.empty() && !castBits.update(bits.data(), 0, 0, static_cast<uint32_t>(bits.size() * 4))) { return false; }
        RayShadowMaskParamsData d{};
        d.mask[0] = width;
        d.mask[1] = height;
        d.mask[2] = scale;
        d.mask[3] = layerCapacity;
        d.source[0] = input.depth.width();
        d.source[1] = input.depth.height();
        d.source[2] = width * height;
        d.source[3] = input.encoding == ProbeNormalEncoding::OCTAHEDRAL ? 0u : 1u;
        d.lights[0] = lightCount;
        if (!params.update(&d)) { return false; }
        static_assert(sizeof(d) == sizeof(paramsCopy), "paramsCopy 는 RayShadowMaskParams 크기");
        std::memcpy(paramsCopy, &d, sizeof(d));

        const detail::GfxObject* now[8] = { words.get(), guideTexture.get(), params.get(), castBits.get(), input.depth.get(), input.normal.get(),
            viewBuffer.get(), tlas.get() };
        if (!sets[0] || !sets[1] || !sets[2] || std::memcmp(now, setHandles, sizeof(now)) != 0) {
            for (const detail::GfxObject*& hnd : setHandles) { hnd = nullptr; }
            const StorageBuffer* wb[1] = { &words };
            const Texture* wt[1] = { &guideTexture };
            ShaderResourceSetCreationOptions w;
            w.shader = &shader;
            w.set = 0;
            w.storageBuffers = wb;
            w.storageBufferCount = 1;
            w.storageTextures = wt;
            w.storageTextureCount = 1;
            const UniformBuffer* ru[1] = { &params };
            const StorageBuffer* rb[1] = { &castBits };
            const Texture* rt[2] = { &input.depth, &input.normal };
            const Sampler* rs[1] = { &pointSampler };
            ShaderResourceSetCreationOptions r;
            r.shader = &shader;
            r.set = 2;
            r.uniformBuffers = ru;
            r.uniformBufferCount = 1;
            r.storageBuffers = rb;
            r.storageBufferCount = 1;
            r.textures = rt;
            r.textureCount = 2;
            r.samplers = rs;
            r.samplerCount = 1;
            const UniformBuffer* vu[1] = { &viewBuffer };
            const AccelerationStructure* va[1] = { &tlas };
            ShaderResourceSetCreationOptions v;
            v.shader = &shader;
            v.set = 1;
            v.dynamicUniformBuffers = vu;
            v.dynamicUniformBufferCount = 1;
            v.accelerationStructures = va;
            v.accelerationStructureCount = 1;
            ShaderResourceSet made[3] = { Graphics::createShaderResourceSet(w), Graphics::createShaderResourceSet(r), Graphics::createShaderResourceSet(v) };
            if (!made[0] || !made[1] || !made[2]) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            sets[0] = made[0];
            sets[1] = made[1];
            sets[2] = made[2];
            std::memcpy(setHandles, now, sizeof(now));
        }
        // 세기 판(머리말 "세기")의 세트 0: 단어 + 카운터(저장 버퍼 배열) + 안내. 세트 1·2 는 보통 판 것을 함께 씁니다.
        if (counting) {
            const detail::GfxObject* nowCount[3] = { words.get(), counter.get(), guideTexture.get() };
            if (!countSet || std::memcmp(nowCount, countHandles, sizeof(nowCount)) != 0) {
                for (const detail::GfxObject*& hnd : countHandles) { hnd = nullptr; }
                const StorageBuffer* cb[2] = { &words, &counter };
                const Texture* ct[1] = { &guideTexture };
                ShaderResourceSetCreationOptions c;
                c.shader = &countShader;
                c.set = 0;
                c.storageBuffers = cb;
                c.storageBufferCount = 2;
                c.storageTextures = ct;
                c.storageTextureCount = 1;
                countSet = Graphics::createShaderResourceSet(c);
                if (!countSet) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask: 세기 판 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                    return false;
                }
                std::memcpy(countHandles, nowCount, sizeof(nowCount));
            }
        }
        // 클러스터 판(머리말 "빛"): 세트 1 = 보기 UBO + 클러스터 칸 + TLAS, 동적 번호 둘 다 index. 세트 0·2 는 블록 판과 같은 배치라 함께 씁니다.
        if (clusterBuffer && *clusterBuffer) {
            const detail::GfxObject* nowCluster[3] = { viewBuffer.get(), clusterBuffer->get(), tlas.get() };
            if (!clusterViewSet || std::memcmp(nowCluster, clusterHandles, sizeof(nowCluster)) != 0) {
                for (const detail::GfxObject*& hnd : clusterHandles) { hnd = nullptr; }
                const UniformBuffer* vu[1] = { &viewBuffer };
                const StorageBuffer* vs[1] = { clusterBuffer };
                const AccelerationStructure* va[1] = { &tlas };
                ShaderResourceSetCreationOptions v;
                v.shader = &clusterShader;
                v.set = 1;
                v.dynamicUniformBuffers = vu;
                v.dynamicUniformBufferCount = 1;
                v.dynamicStorageBuffers = vs;
                v.dynamicStorageBufferCount = 1;
                v.accelerationStructures = va;
                v.accelerationStructureCount = 1;
                clusterViewSet = Graphics::createShaderResourceSet(v);
                if (!clusterViewSet) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("RayShadowMask: 클러스터 판 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                    return false;
                }
                std::memcpy(clusterHandles, nowCluster, sizeof(nowCluster));
            }
            clustered = true;
        }
        viewIndex = index;
        running = true;
        return true;
    }

    void RayShadowMask::record(ComputePass& pass) {
        if (!running) { return; }
        const uint32_t dynamic[2] = { viewIndex, viewIndex };   // 보기 UBO 칸[, 클러스터 칸]
        if (counting) {   // 세기 판(머리말 "세기")
            pass.bindPipeline(clustered ? countClusterPipeline : countPipeline);
            pass.bindSet(0, countSet);
        }
        else {
            pass.bindPipeline(clustered ? clusterPipeline : pipeline);
            pass.bindSet(0, sets[0]);
        }
        if (clustered) { pass.bindSet(1, clusterViewSet, dynamic, 2); }
        else { pass.bindSet(1, sets[2], dynamic, 1); }
        pass.bindSet(2, sets[1]);
        pass.dispatch((width + 7) / 8, (height + 7) / 8);
    }
}
