#include "yr_depth_pyramid.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/depth_pyramid_copy_comp_yrsh.h"
#include "scene/depth_pyramid_reduce_comp_yrsh.h"
#include "scene/depth_pyramid_reduce_frag_yrsh.h"
#include "scene/depth_pyramid_reduce_nearest_comp_yrsh.h"
#include "scene/depth_pyramid_reduce_nearest_frag_yrsh.h"
#include "scene/depth_pyramid_atlas_frag_yrsh.h"
#include "scene/tonemap_vert_yrsh.h"

namespace yr {
    DepthPyramid::DepthPyramid() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("hiz");   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a) — 수준 패스는 hiz.level(한 줄로 묶임), 모음은 hiz.atlas
    }

    // 수준 노드(levelNodes·atlasNode)는 이 노드의 선행이라 그 소멸자가 연결을 끊습니다(멤버가 이 노드보다 먼저 소멸).
    DepthPyramid::~DepthPyramid() = default;

    bool DepthPyramid::create(DepthPyramidReduce reduce) {
        if (isCreated()) {
            if (reduce != pyramidReduce) { YR_DEBUG_ALERT("DepthPyramid::create: 다른 모으기 방향으로 이미 만듦", static_cast<uint32_t>(reduce)); return false; }
            return true;
        }
        if (reduce != DepthPyramidReduce::FARTHEST && reduce != DepthPyramidReduce::NEAREST) { YR_DEBUG_ALERT("DepthPyramid::create: 모으기 방향이 열거형 밖", static_cast<uint32_t>(reduce)); return false; }
        const bool nearest = reduce == DepthPyramidReduce::NEAREST;
        SamplerCreationOptions so;
        so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
        if (Graphics::supports(GfxFeature::STORAGE_TEXTURE)) {
            ShaderModuleCreationOptions co{ depth_pyramid_copy_comp_yrsh, depth_pyramid_copy_comp_yrsh_size };
            ShaderModule madeCopy = Graphics::createShaderModule(co);
            ShaderModuleCreationOptions ro{ nearest ? depth_pyramid_reduce_nearest_comp_yrsh : depth_pyramid_reduce_comp_yrsh,
                nearest ? depth_pyramid_reduce_nearest_comp_yrsh_size : depth_pyramid_reduce_comp_yrsh_size };
            ShaderModule madeReduce = madeCopy ? Graphics::createShaderModule(ro) : ShaderModule();
            ComputePipelineCreationOptions cp;
            cp.computeShader = &madeCopy;
            ComputePipeline madeCopyPipeline = madeReduce ? Graphics::createComputePipeline(cp) : ComputePipeline();
            cp.computeShader = &madeReduce;
            ComputePipeline madeReducePipeline = madeCopyPipeline ? Graphics::createComputePipeline(cp) : ComputePipeline();
            Sampler madeSampler = madeReducePipeline ? Graphics::createSampler(so) : Sampler();
            if (!madeSampler) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("DepthPyramid::create: 컴퓨트 셰이더·파이프라인·샘플러", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
            copyShader = madeCopy;
            reduceShader = madeReduce;
            copyPipeline = madeCopyPipeline;
            reducePipeline = madeReducePipeline;
            pyramidLayout = DepthPyramidLayout::MIPS;
            pyramidReduce = reduce;
            pointSampler = madeSampler;
            return true;
        }
        ShaderModuleCreationOptions vo{ tonemap_vert_yrsh, tonemap_vert_yrsh_size };
        ShaderModule madeVertex = Graphics::createShaderModule(vo);
        ShaderModuleCreationOptions ro{ nearest ? depth_pyramid_reduce_nearest_frag_yrsh : depth_pyramid_reduce_frag_yrsh,
            nearest ? depth_pyramid_reduce_nearest_frag_yrsh_size : depth_pyramid_reduce_frag_yrsh_size };
        ShaderModule madeReduce = madeVertex ? Graphics::createShaderModule(ro) : ShaderModule();
        ShaderModuleCreationOptions ao{ depth_pyramid_atlas_frag_yrsh, depth_pyramid_atlas_frag_yrsh_size };
        ShaderModule madeAtlas = madeReduce ? Graphics::createShaderModule(ao) : ShaderModule();
        PipelineCreationOptions po;
        po.vertexShader = &madeVertex;
        po.fragmentShader = &madeReduce;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets.color[0] = TextureFormat::R32_FLOAT;
        Pipeline madeReducePipe = madeAtlas ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &madeAtlas;
        Pipeline madeAtlasPipe = madeReducePipe ? Graphics::createPipeline(po) : Pipeline();
        Sampler madeSampler = madeAtlasPipe ? Graphics::createSampler(so) : Sampler();
        if (!madeSampler) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DepthPyramid::create: 조각 셰이더·파이프라인·샘플러", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = madeVertex;
        reduceFragment = madeReduce;
        atlasFragment = madeAtlas;
        reducePipe = madeReducePipe;
        atlasPipe = madeAtlasPipe;
        pyramidLayout = DepthPyramidLayout::ATLAS;
        pyramidReduce = reduce;
        pointSampler = madeSampler;
        return true;
    }

    bool DepthPyramid::setSource(const Texture& depth) {
        if (!isCreated()) { YR_DEBUG_ALERT("DepthPyramid::setSource: 만들기 전"); return false; }
        running = false;
        if (!depth) {
            source = Texture();
            pyramid = Texture();
            width = height = levels = atlasWidth = atlasHeight = 0;
            copySourceSet = copyDestinationSet = ShaderResourceSet();
            sourceSets.clear();
            destinationSets.clear();
            readSets.clear();
            setPredecessor(INTERNAL_KEY, nullptr);
            atlasNode.node.reset();
            levelNodes.reset();
            return true;
        }
        const bool sameSize = pyramid && depth.width() == width && depth.height() == height;
        source = depth;
        if (!sameSize) {
            width = depth.width();
            height = depth.height();
            if (!fit()) {
                pyramid = Texture();
                width = height = levels = atlasWidth = atlasHeight = 0;
                return false;
            }
        }
        if (!makeSourceSets()) { return false; }
        running = true;
        return true;
    }

    bool DepthPyramid::fit() {
        uint32_t n = 1;
        for (uint32_t m = (width > height ? width : height); m > 1; m >>= 1) { ++n; }
        levels = n;
        // 앞 자원을 먼저 놓음(세트가 옛 텍스처를 쥠)
        copySourceSet = copyDestinationSet = ShaderResourceSet();
        sourceSets.clear();
        destinationSets.clear();
        readSets.clear();
        if (pyramidLayout == DepthPyramidLayout::MIPS) {
            TextureCreationOptions to;
            to.format = TextureFormat::R32_FLOAT;
            to.width = width;
            to.height = height;
            to.mipLevels = levels;
            to.storage = true;
            pyramid = Graphics::createTexture(to);
            if (!pyramid) { return false; }
            const Texture* ts[1] = { &pyramid };
            ShaderResourceSetCreationOptions s;
            s.storageTextures = ts;
            s.storageTextureCount = 1;
            const uint32_t zero = 0;
            s.shader = &copyShader;
            s.set = 1;
            s.storageTextureMips = &zero;
            copyDestinationSet = Graphics::createShaderResourceSet(s);
            if (!copyDestinationSet) { return false; }
            sourceSets.resize(levels);
            destinationSets.resize(levels);
            s.shader = &reduceShader;
            for (uint32_t k = 1; k < levels; ++k) {
                const uint32_t previous = k - 1;
                s.set = 0;
                s.storageTextureMips = &previous;
                sourceSets[k] = Graphics::createShaderResourceSet(s);
                s.set = 1;
                s.storageTextureMips = &k;
                destinationSets[k] = sourceSets[k] ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!destinationSets[k]) { return false; }
            }
            atlasWidth = width;
            atlasHeight = height;
            return true;
        }
        // ATLAS: 수준 타깃 1 ~ n − 1(앞 수준을 읽음) → 모음 패스(아틀라스)
        setPredecessor(INTERNAL_KEY, nullptr);
        atlasNode.node.reset();
        levelNodes.reset();
        if (levels > 1) { levelNodes.reset(new LevelNode[levels - 1]); }
        uint32_t w = width, h = height, column = 0;
        for (uint32_t k = 1; k < levels; ++k) {
            w = (w > 1u ? w >> 1 : 1u);
            h = (h > 1u ? h >> 1 : 1u);
            column += h;
            RenderPassCreationOptions o;
            o.width = w;
            o.height = h;
            o.color[0].format = TextureFormat::R32_FLOAT;
            o.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
            o.color[0].sampledAfter = true;        // 다음 수준·모음이 읽음
            RenderPass pass = Graphics::createRenderPass(o);
            if (!pass) { levelNodes.reset(); return false; }
            LevelNode& ln = levelNodes[k - 1];
            ln.owner = this;
            ln.level = k;
            ln.node.reset(new PassGraph(pass, &ln));
            ln.node->setDebugName("hiz.level");
            if (k > 1) { ln.node->setPredecessor(0, levelNodes[k - 2].node.get()); }
        }
        atlasWidth = width + (levels > 1 ? (width > 1u ? width >> 1 : 1u) : 0u);
        atlasHeight = (height > column ? height : column);
        RenderPassCreationOptions o;
        o.width = atlasWidth;
        o.height = atlasHeight;
        o.color[0].format = TextureFormat::R32_FLOAT;
        o.color[0].load = LoadOp::CLEAR;   // 수준 사이 빈 곳 = 0(먼 면)
        o.color[0].sampledAfter = true;
        RenderPass atlasPass = Graphics::createRenderPass(o);
        if (!atlasPass) { levelNodes.reset(); return false; }
        atlasNode.owner = this;
        atlasNode.level = 0;
        atlasNode.node.reset(new PassGraph(atlasPass, &atlasNode));
        atlasNode.node->setDebugName("hiz.atlas");
        if (levels > 1) { atlasNode.node->setPredecessor(0, levelNodes[levels - 2].node.get()); }
        setPredecessor(INTERNAL_KEY, atlasNode.node.get());
        pyramid = atlasPass.colorTarget(0);
        return true;
    }

    bool DepthPyramid::makeSourceSets() {
        if (pyramidLayout == DepthPyramidLayout::MIPS) {
            const Texture* ts[1] = { &source };
            const Sampler* ss[1] = { &pointSampler };
            ShaderResourceSetCreationOptions s;
            s.shader = &copyShader;
            s.set = 0;
            s.textures = ts;
            s.textureCount = 1;
            s.samplers = ss;
            s.samplerCount = 1;
            copySourceSet = Graphics::createShaderResourceSet(s);
            if (!copySourceSet) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("DepthPyramid: 원본 세트", static_cast<uint32_t>(Graphics::lastResult())); }
                return false;
            }
            return true;
        }
        // 읽기 세트: 수준 0 = 원본, 수준 k = 수준 타깃 k. 줄이기·모음 셰이더의 세트 0 은 같은 배치(텍스처 + 점 샘플러)라 줄이기 셰이더로 만든 것을 함께 씀.
        readSets.assign(levels, ShaderResourceSet());
        for (uint32_t k = 0; k < levels; ++k) {
            const Texture t = k == 0 ? source : levelNodes[k - 1].node->getPass().colorTarget(0);
            const Texture* ts[1] = { &t };
            const Sampler* ss[1] = { &pointSampler };
            ShaderResourceSetCreationOptions s;
            s.shader = &reduceFragment;
            s.set = 0;
            s.textures = ts;
            s.textureCount = 1;
            s.samplers = ss;
            s.samplerCount = 1;
            readSets[k] = Graphics::createShaderResourceSet(s);
            if (!readSets[k]) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("DepthPyramid: 수준 읽기 세트", k, static_cast<uint32_t>(Graphics::lastResult())); }
                readSets.clear();
                return false;
            }
        }
        return true;
    }

    DepthPyramidRect DepthPyramid::levelRect(uint32_t level) const noexcept {
        DepthPyramidRect r;
        if (level >= levels) { return r; }
        uint32_t w = width, h = height, y = 0;
        for (uint32_t k = 1; k <= level; ++k) {
            if (k > 1) { y += h; }
            w = (w > 1u ? w >> 1 : 1u);
            h = (h > 1u ? h >> 1 : 1u);
        }
        r.width = w;
        r.height = h;
        if (pyramidLayout == DepthPyramidLayout::ATLAS && level > 0) {
            r.x = width;
            r.y = y;
        }
        return r;
    }

    uint64_t DepthPyramid::memorySize() const {
        if (!pyramid) { return 0; }
        uint64_t texels = 0;
        uint32_t w = width, h = height;
        for (uint32_t k = 0; k < levels; ++k) {
            if (k > 0 || pyramidLayout == DepthPyramidLayout::MIPS) { texels += uint64_t(w) * h; }   // ATLAS 의 수준 0 은 타깃 없음(원본을 읽음)
            w = (w > 1u ? w >> 1 : 1u);
            h = (h > 1u ? h >> 1 : 1u);
        }
        if (pyramidLayout == DepthPyramidLayout::ATLAS) { texels += uint64_t(atlasWidth) * atlasHeight; }
        return texels * 4;
    }

    void DepthPyramid::record(ComputePass& pass) {
        if (!running || pyramidLayout != DepthPyramidLayout::MIPS) { return; }
        const int32_t base[4] = { int32_t(width), int32_t(height), 0, 0 };
        pass.bindPipeline(copyPipeline);
        pass.bindSet(0, copySourceSet);
        pass.bindSet(1, copyDestinationSet);
        pass.push(base, sizeof(base));
        pass.dispatch((width + 7) / 8, (height + 7) / 8);
        pass.bindPipeline(reducePipeline);
        uint32_t w = width, h = height;
        for (uint32_t k = 1; k < levels; ++k) {
            pass.memoryBarrier();   // 앞 디스패치가 쓴 밉 k − 1 을 읽음
            const uint32_t pw = w, ph = h;
            w = (w > 1u ? w >> 1 : 1u);
            h = (h > 1u ? h >> 1 : 1u);
            const int32_t push[4] = { int32_t(w), int32_t(h), int32_t(pw), int32_t(ph) };
            pass.bindSet(0, sourceSets[k]);
            pass.bindSet(1, destinationSets[k]);
            pass.push(push, sizeof(push));
            pass.dispatch((w + 7) / 8, (h + 7) / 8);
        }
    }

    void DepthPyramid::LevelNode::record(RenderPass& pass) {
        if (!owner->running) { return; }
        if (level == 0) { owner->recordAtlas(pass); }
        else { owner->recordLevel(pass, level); }
    }

    void DepthPyramid::recordLevel(RenderPass& pass, uint32_t level) {
        const float push[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // 정점 셰이더: 뒤집기·회전 없음(크기는 조각 셰이더가 textureSize 로 셈)
        DrawItem d;
        d.pipeline = &reducePipe;
        d.sets[0] = &readSets[level - 1];
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        pass.record(d);
    }

    void DepthPyramid::recordAtlas(RenderPass& pass) {
        pass.bindPipeline(atlasPipe);
        for (uint32_t k = 0; k < levels; ++k) {
            const DepthPyramidRect r = levelRect(k);
            const float push[4] = { 0.0f, 0.0f, float(r.x), float(r.y) };   // 정점: 뒤집기·회전 없음, 조각: 사각형 원점
            pass.setViewport(float(r.x), float(r.y), float(r.width), float(r.height));
            pass.setScissor(int32_t(r.x), int32_t(r.y), r.width, r.height);
            pass.bindSet(0, readSets[k]);
            pass.push(push, sizeof(push));
            pass.draw(nullptr, 0, 3);
        }
    }
}
