// 헤어 가닥 그리기(yr_hair_strand_renderer.h, spec-33 H1).
#include "yr_hair_strand_renderer.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_center_comp_yrsh.h"
#include "physvis/hair_strand_comp_yrsh.h"
#include "physvis/hair_clump_comp_yrsh.h"
#include "physvis/hair_strand_vert_yrsh.h"
#include "physvis/hair_strand_frag_yrsh.h"
#include "physvis/hair_head_vert_yrsh.h"
#include "physvis/hair_head_frag_yrsh.h"

#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        /// hair_head.vert 의 경도 64 × 위도 32.
        constexpr uint32_t HEAD_VERTICES = 64 * 32 * 6;
        /// 한 축에 낼 수 있는 작업 묶음(hair_strand.comp 가 y 로 넘긴 것을 이 수로 되돌림).
        constexpr uint32_t GROUPS_X = 32768;
        static_assert(HairGroom::HAIRLINE_KNOTS == 8, "hair_head.frag");
        static_assert(POINTS <= 64, "hair_strand.comp 의 묶음 크기");
    }

    HairStrandRenderer::HairStrandRenderer() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("hair");
    }

    HairStrandRenderer::~HairStrandRenderer() = default;

    bool HairStrandRenderer::supported() { return Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_BUFFER); }

    bool HairStrandRenderer::create() {
        if (!supported()) { YR_DEBUG_ALERT("HairStrandRenderer::create: 컴퓨트나 저장 버퍼가 없는 백엔드"); return false; }
        ShaderModule center = Graphics::createShaderModule({ hair_center_comp_yrsh, hair_center_comp_yrsh_size });
        ShaderModule strand = Graphics::createShaderModule({ hair_strand_comp_yrsh, hair_strand_comp_yrsh_size });
        ShaderModule clump = Graphics::createShaderModule({ hair_clump_comp_yrsh, hair_clump_comp_yrsh_size });
        ShaderModule sv = Graphics::createShaderModule({ hair_strand_vert_yrsh, hair_strand_vert_yrsh_size });
        ShaderModule sf = Graphics::createShaderModule({ hair_strand_frag_yrsh, hair_strand_frag_yrsh_size });
        ShaderModule hv = Graphics::createShaderModule({ hair_head_vert_yrsh, hair_head_vert_yrsh_size });
        ShaderModule hf = Graphics::createShaderModule({ hair_head_frag_yrsh, hair_head_frag_yrsh_size });
        if (!center || !strand || !clump || !sv || !sf || !hv || !hf) {
            YR_DEBUG_ALERT("HairStrandRenderer::create: 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        ComputePipelineCreationOptions co;
        co.computeShader = &center;
        ComputePipeline centerPipe = Graphics::createComputePipeline(co);
        co.computeShader = &strand;
        ComputePipeline strandPipe = Graphics::createComputePipeline(co);
        co.computeShader = &clump;
        ComputePipeline clumpPipe = Graphics::createComputePipeline(co);
        UniformBufferCreationOptions uo;
        uo.size = sizeof(ViewData);
        UniformBuffer uniforms = Graphics::createUniformBuffer(uo);
        if (!centerPipe || !strandPipe || !clumpPipe || !uniforms) {
            YR_DEBUG_ALERT("HairStrandRenderer::create: 파이프라인·보기 버퍼", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        const UniformBuffer* one[1] = { &uniforms };
        ShaderResourceSetCreationOptions so;
        so.shader = &sv;
        so.set = 1;
        so.uniformBuffers = one;
        so.uniformBufferCount = 1;
        ShaderResourceSet set = Graphics::createShaderResourceSet(so);
        if (!set) { YR_DEBUG_ALERT("HairStrandRenderer::create: 보기 세트", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        centerShader = std::move(center);
        strandShader = std::move(strand);
        clumpShader = std::move(clump);
        centerPipeline = std::move(centerPipe);
        strandPipeline = std::move(strandPipe);
        clumpPipeline = std::move(clumpPipe);
        strandVertex = std::move(sv);
        strandFragment = std::move(sf);
        headVertex = std::move(hv);
        headFragment = std::move(hf);
        viewBuffer = std::move(uniforms);
        viewSet = std::move(set);
        pipelines.clear();
        setView(HairView());
        return true;
    }

    bool HairStrandRenderer::setGroom(const HairGroom& groom) {
        if (!centerPipeline) { YR_DEBUG_ALERT("HairStrandRenderer::setGroom: create 전"); return false; }
        const uint32_t guideCount = uint32_t(groom.guides().size()), strandCount = uint32_t(groom.strands().size()), clumpCount = uint32_t(groom.clumps().size());
        if (!guideCount || !strandCount || !clumpCount) { YR_DEBUG_ALERT("HairStrandRenderer::setGroom: 뿌리지 않은 머리 모양", guideCount, strandCount, clumpCount); return false; }

        // 원본·결과 버퍼의 배치는 hair_data.glsl.
        const size_t clumpBytes = size_t(clumpCount) * sizeof(HairRoot), strandBytes = size_t(strandCount) * sizeof(HairRoot);
        Array<vec4> packed;
        packed.resize((clumpBytes + strandBytes) / sizeof(vec4) + size_t(guideCount) * POINTS);
        std::memcpy(packed.data(), groom.clumps().data(), clumpBytes);
        std::memcpy(packed.data() + clumpBytes / sizeof(vec4), groom.strands().data(), strandBytes);
        vec4* guidePoint = packed.data() + (clumpBytes + strandBytes) / sizeof(vec4);
        for (const HairGuide& g : groom.guides()) {
            for (const vec3& p : g.points) { *guidePoint++ = vec4(p, 0.0f); }
        }
        StorageBufferCreationOptions bo;
        bo.size = uint32_t(packed.size() * sizeof(vec4));
        bo.initialData = packed.data();
        StorageBuffer source = Graphics::createStorageBuffer(bo);
        bo.size = (clumpCount + strandCount) * POINTS * 32;
        bo.initialData = nullptr;
        bo.writable = true;
        StorageBuffer result = Graphics::createStorageBuffer(bo);
        if (!source || !result) { YR_DEBUG_ALERT("HairStrandRenderer::setGroom: 버퍼", bo.size, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        const StorageBuffer* one[1] = { &source };
        ShaderResourceSetCreationOptions so;
        so.shader = &strandShader;
        so.set = 0;
        so.storageBuffers = one;
        so.storageBufferCount = 1;
        ShaderResourceSet madeSource = Graphics::createShaderResourceSet(so);
        one[0] = &result;
        so.set = 1;
        ShaderResourceSet madeResult = Graphics::createShaderResourceSet(so);
        so.shader = &strandVertex;
        so.set = 2;
        ShaderResourceSet madeDrawResult = Graphics::createShaderResourceSet(so);
        one[0] = &source;
        so.set = 0;
        ShaderResourceSet madeDrawSource = Graphics::createShaderResourceSet(so);
        if (!madeSource || !madeResult || !madeDrawResult || !madeDrawSource) {
            YR_DEBUG_ALERT("HairStrandRenderer::setGroom: 세트", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        sourceSet = std::move(madeSource);
        resultSet = std::move(madeResult);
        drawSourceSet = std::move(madeDrawSource);
        drawResultSet = std::move(madeDrawResult);
        strands = strandCount;
        clumps = clumpCount;
        headRadii = groom.headRadii;
        for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { hairline[i] = groom.hairline[i]; }
        dirty = true;
        computed = false;
        return true;
    }

    void HairStrandRenderer::setShape(const HairShape& next) {
        if (next == shape) { return; }
        shape = next;
        dirty = true;
    }

    void HairStrandRenderer::setView(const HairView& v) {
        if (!viewBuffer) { YR_DEBUG_ALERT("HairStrandRenderer::setView: create 전"); return; }
        drawHead = v.drawHead;
        drawStrands = v.drawStrands;
        const ViewData d = { {
            { v.eye.x, v.eye.y, v.eye.z, v.shiftX },
            { v.forward.x, v.forward.y, v.forward.z, v.tanY },
            { v.right.x, v.right.y, v.right.z, v.tanX },
            { v.up.x, v.up.y, v.up.z, v.nearPlane },
            { v.light.x, v.light.y, v.light.z, v.ambient },
            { headRadii.x, headRadii.y, headRadii.z, shape.strandWidth },
            { hairline[0], hairline[1], hairline[2], hairline[3] },
            { hairline[4], hairline[5], hairline[6], hairline[7] },
            { v.hairColor.x, v.hairColor.y, v.hairColor.z, v.clumpTone },
            { v.skinColor.x, v.skinColor.y, v.skinColor.z, v.strandTone },
            { v.gloss, v.glossPower, v.clumpRound, float(uint32_t(v.mode)) },
            { v.rootOrder, 0.0f, 0.0f, 0.0f },
        } };
        if (!viewBuffer.update(&d)) { YR_DEBUG_ALERT("HairStrandRenderer::setView: 올리기"); }
    }

    void HairStrandRenderer::record(ComputePass& pass) {
        if (!dirty || !resultSet) { return; }
        dirty = false;
        computed = true;
        const struct {
            float head[4], shape[4], merge[4], vary[4];
            uint32_t counts[4];
        } push = {
            { headRadii.x, headRadii.y, headRadii.z, 1.01f },
            { shape.clump, shape.clumpPower, shape.splay, shape.strandWidth },
            { shape.merge, shape.mergeLow, shape.mergeHigh, shape.mergeWidth },
            { shape.clumpLengthVary, shape.strandLengthVary, 0.0f, 0.0f },
            { clumps, strands, 0, 0 },
        };
        pass.bindSet(0, sourceSet);
        pass.bindSet(1, resultSet);
        pass.bindPipeline(centerPipeline);
        pass.push(&push, sizeof(push));
        pass.dispatch((clumps * POINTS + 63) / 64);
        pass.memoryBarrier();
        pass.bindPipeline(strandPipeline);
        pass.push(&push, sizeof(push));
        if (strands <= GROUPS_X) { pass.dispatch(strands); }
        else { pass.dispatch(GROUPS_X, (strands + GROUPS_X - 1) / GROUPS_X); }
        pass.memoryBarrier();
        pass.bindPipeline(clumpPipeline);
        pass.push(&push, sizeof(push));
        pass.dispatch((clumps * POINTS + 63) / 64);
    }

    void HairStrandRenderer::draw(RenderPass& pass) {
        if (!strandVertex) { YR_DEBUG_ALERT("HairStrandRenderer::draw: create 전"); return; }
        const TargetLayout layout = pass.targetLayout();
        if (layout.depthStencil == TextureFormat::NONE) { YR_DEBUG_ALERT("HairStrandRenderer::draw: 깊이 타깃이 없는 패스"); return; }
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            Pipelines made;
            made.layout = layout;
            PipelineCreationOptions po;
            po.targets = layout;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = true;
            po.depthStencil.depthWrite = true;
            po.vertexShader = &headVertex;
            po.fragmentShader = &headFragment;
            made.head = Graphics::createPipeline(po);
            po.vertexShader = &strandVertex;
            po.fragmentShader = &strandFragment;
            po.alphaToCoverage = layout.samples > 1;
            made.strand = Graphics::createPipeline(po);
            if (!made.head || !made.strand) { YR_DEBUG_ALERT("HairStrandRenderer::draw: 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            pipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        const Pipelines& pipe = pipelines[at];
        const ClipConvention clip = pass.clipConvention();
        const bool flipped = clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED;
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        const struct {
            float target[4];
            uint32_t counts[4];
        } push = { { flipped ? -1.0f : 1.0f, srgb ? 1.0f : 0.0f, float(pass.height()), layout.samples > 1 ? 1.0f : 0.0f }, { clumps, strands, 0, 0 } };
        DrawItem item;
        item.sets[1] = &viewSet;
        item.push = &push;
        item.pushSize = sizeof(push);
        if (drawHead && strands && pipe.head) {
            item.pipeline = &pipe.head;
            item.count = HEAD_VERTICES;
            pass.record(item);
        }
        if (drawStrands && computed && pipe.strand) {
            item.pipeline = &pipe.strand;
            item.sets[0] = &drawSourceSet;
            item.sets[2] = &drawResultSet;
            item.count = HairGuide::SEGMENTS * 6;
            item.instanceCount = strands;
            pass.record(item);
        }
    }
}
