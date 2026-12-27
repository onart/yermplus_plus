// 헤어 가닥 시뮬과 그리기(yr_hair_strand_renderer.h, spec-33 H1·H2).
#include "yr_hair_strand_renderer.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_sim_comp_yrsh.h"
#include "physvis/hair_center_comp_yrsh.h"
#include "physvis/hair_strand_comp_yrsh.h"
#include "physvis/hair_clump_comp_yrsh.h"
#include "physvis/hair_strand_vert_yrsh.h"
#include "physvis/hair_strand_frag_yrsh.h"
#include "physvis/hair_head_vert_yrsh.h"
#include "physvis/hair_head_frag_yrsh.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        /// hair_head.vert 의 경도 64 × 위도 32.
        constexpr uint32_t HEAD_VERTICES = 64 * 32 * 6;
        /// 한 축에 낼 수 있는 작업 묶음(hair_strand.comp 가 y 로 넘긴 것을 이 수로 되돌림).
        constexpr uint32_t GROUPS_X = 32768;
        constexpr float SIM_STEP = 1.0f / 120.0f;
        constexpr uint32_t MAX_SIM_STEPS = 8;
        /// 바람의 진동수가 모두 0.1 의 배수라 이만큼 지나면 처음과 같음(hair_sim.comp).
        constexpr float WIND_PERIOD = 62.83185307f;

        /// hair_sim.comp 의 push.
        struct SimPush {
            vec4 move[3];
            vec4 gravity, wind, head, hold;
            uint32_t counts[4];
        };
        static_assert(sizeof(SimPush) == 128);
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
        ShaderModule sim = Graphics::createShaderModule({ hair_sim_comp_yrsh, hair_sim_comp_yrsh_size });
        ShaderModule center = Graphics::createShaderModule({ hair_center_comp_yrsh, hair_center_comp_yrsh_size });
        ShaderModule strand = Graphics::createShaderModule({ hair_strand_comp_yrsh, hair_strand_comp_yrsh_size });
        ShaderModule clump = Graphics::createShaderModule({ hair_clump_comp_yrsh, hair_clump_comp_yrsh_size });
        ShaderModule sv = Graphics::createShaderModule({ hair_strand_vert_yrsh, hair_strand_vert_yrsh_size });
        ShaderModule sf = Graphics::createShaderModule({ hair_strand_frag_yrsh, hair_strand_frag_yrsh_size });
        ShaderModule hv = Graphics::createShaderModule({ hair_head_vert_yrsh, hair_head_vert_yrsh_size });
        ShaderModule hf = Graphics::createShaderModule({ hair_head_frag_yrsh, hair_head_frag_yrsh_size });
        if (!sim || !center || !strand || !clump || !sv || !sf || !hv || !hf) {
            YR_DEBUG_ALERT("HairStrandRenderer::create: 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        }
        ComputePipelineCreationOptions co;
        co.computeShader = &sim;
        ComputePipeline simPipe = Graphics::createComputePipeline(co);
        co.computeShader = &center;
        ComputePipeline centerPipe = Graphics::createComputePipeline(co);
        co.computeShader = &strand;
        ComputePipeline strandPipe = Graphics::createComputePipeline(co);
        co.computeShader = &clump;
        ComputePipeline clumpPipe = Graphics::createComputePipeline(co);
        UniformBufferCreationOptions uo;
        uo.size = sizeof(ViewData);
        UniformBuffer uniforms = Graphics::createUniformBuffer(uo);
        if (!simPipe || !centerPipe || !strandPipe || !clumpPipe || !uniforms) {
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
        simShader = std::move(sim);
        simPipeline = std::move(simPipe);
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
            for (uint32_t k = 0; k < POINTS; ++k) { *guidePoint++ = vec4(g.points[k], g.shell[k]); }
        }
        StorageBufferCreationOptions bo;
        bo.size = uint32_t(packed.size() * sizeof(vec4));
        bo.initialData = packed.data();
        StorageBuffer source = Graphics::createStorageBuffer(bo);
        bo.size = (clumpCount + strandCount + guideCount) * POINTS * 32;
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
        guides = guideCount;
        headRadii = groom.headRadii;
        for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { hairline[i] = groom.hairline[i]; }
        computed = false;
        resetMotion();
        return true;
    }

    void HairStrandRenderer::setHeadPose(const vec3& position, const quat& rotation) {
        headPosition = position;
        headRotation = rotation;
    }

    void HairStrandRenderer::advance(float seconds) {
        if (!(seconds > 0.0f)) { return; }
        const float longest = SIM_STEP * float(MAX_SIM_STEPS);
        pending = pending + seconds < longest ? pending + seconds : longest;
        dirty = true;
    }

    void HairStrandRenderer::resetMotion() {
        pending = 0.0f;
        resetPending = true;
        dirty = true;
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
        // 헤어는 머리 좌표에 있으므로 보기를 머리 좌표로 옮겨 넘깁니다(그림은 같음).
        const quat toHead = headRotation.conjugate();
        const vec3 eye = toHead.rotate(v.eye - headPosition), forward = toHead.rotate(v.forward), right = toHead.rotate(v.right), up = toHead.rotate(v.up);
        const vec3 light = toHead.rotate(v.light);
        const ViewData d = { {
            { eye.x, eye.y, eye.z, v.shiftX },
            { forward.x, forward.y, forward.z, v.tanY },
            { right.x, right.y, right.z, v.tanX },
            { up.x, up.y, up.z, v.nearPlane },
            { light.x, light.y, light.z, v.ambient },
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

        if (resetPending || pending > 0.0f) {
            SimPush sim;
            sim.head = vec4(headRadii, 0.0f);
            sim.hold = vec4(motion.hold, motion.gust, motion.bend, motion.follow);
            sim.counts[0] = clumps; sim.counts[1] = strands; sim.counts[2] = guides; sim.counts[3] = 0;
            pass.bindPipeline(simPipeline);
            if (resetPending) {
                resetPending = false;
                pass.push(&sim, sizeof(sim));   // 단계 시간 0 = 정지 자세로
                pass.dispatch((guides + 15) / 16);
                pass.memoryBarrier();
                simPosition = headPosition;
                simRotation = headRotation;
            }
            if (pending > 0.0f) {
                uint32_t steps = uint32_t(std::ceil(pending / SIM_STEP - 0.01f));
                if (steps < 1) { steps = 1; }
                const float dt = pending / float(steps);
                pending = 0.0f;
                vec3 fromPosition = simPosition;
                quat fromRotation = simRotation;
                for (uint32_t i = 1; i <= steps; ++i) {
                    const float t = float(i) / float(steps);
                    const vec3 position = simPosition + (headPosition - simPosition) * t;
                    const quat rotation = slerp(simRotation, headRotation, t), toHead = rotation.conjugate();
                    // 앞 단계의 머리 좌표 → 이번 머리 좌표.
                    const quat turn = slerp(quat(), toHead * fromRotation, motion.inertia);
                    const vec3 shift = toHead.rotate(fromPosition - position) * motion.inertia;
                    const vec3 x = turn.rotate(vec3(1.0f, 0.0f, 0.0f)), y = turn.rotate(vec3(0.0f, 1.0f, 0.0f)), z = turn.rotate(vec3(0.0f, 0.0f, 1.0f));
                    sim.move[0] = vec4(x.x, y.x, z.x, shift.x);
                    sim.move[1] = vec4(x.y, y.y, z.y, shift.y);
                    sim.move[2] = vec4(x.z, y.z, z.z, shift.z);
                    sim.gravity = vec4(toHead.rotate(motion.gravity), dt);
                    sim.wind = vec4(toHead.rotate(motion.wind), 1.0f - std::exp(-motion.drag * dt));
                    windTime = std::fmod(windTime + dt, WIND_PERIOD);
                    sim.head = vec4(headRadii, windTime);
                    pass.push(&sim, sizeof(sim));
                    pass.dispatch((guides + 15) / 16);
                    pass.memoryBarrier();
                    fromPosition = position;
                    fromRotation = rotation;
                }
                simPosition = headPosition;
                simRotation = headRotation;
            }
        }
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
