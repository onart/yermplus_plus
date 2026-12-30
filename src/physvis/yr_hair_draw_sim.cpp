// 그리기로 도는 헤어 시뮬(yr_hair_draw_sim.h, spec-33).
#include "yr_hair_draw_sim.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_draw_vert_yrsh.h"
#include "physvis/hair_draw_sim_frag_yrsh.h"
#include "physvis/hair_draw_tie_frag_yrsh.h"
#include "physvis/hair_draw_tail_frag_yrsh.h"

#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        static_assert(HairDrawSim::MAX_TIES == HairGroom::MAX_TIES);
    }

    bool HairDrawSim::create() {
        ShaderModule v = Graphics::createShaderModule({ hair_draw_vert_yrsh, hair_draw_vert_yrsh_size });
        ShaderModule r = Graphics::createShaderModule({ hair_draw_sim_frag_yrsh, hair_draw_sim_frag_yrsh_size });
        ShaderModule t = Graphics::createShaderModule({ hair_draw_tie_frag_yrsh, hair_draw_tie_frag_yrsh_size });
        ShaderModule e = Graphics::createShaderModule({ hair_draw_tail_frag_yrsh, hair_draw_tail_frag_yrsh_size });
        if (!v || !r || !t || !e) { YR_DEBUG_ALERT("HairDrawSim::create: 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        const ShaderModule* const fragments[3] = { &r, &t, &e };
        Pipeline made[3];
        for (uint32_t i = 0; i < 3; ++i) {
            PipelineCreationOptions po;
            po.vertexShader = &v;
            po.fragmentShader = fragments[i];
            po.cullMode = Culling::NONE;
            po.targets.color[0] = TextureFormat::RGBA32_UINT;
            if (Kind(i) != Kind::TIE) { po.targets.color[1] = TextureFormat::RGBA32_UINT; }
            made[i] = Graphics::createPipeline(po);
            if (!made[i]) { YR_DEBUG_ALERT("HairDrawSim::create: 파이프라인", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        for (uint32_t i = 0; i < 3; ++i) { pipelines[i] = std::move(made[i]); }
        vertex = std::move(v);
        rootFragment = std::move(r);
        tieFragment = std::move(t);
        tailFragment = std::move(e);
        return true;
    }

    bool HairDrawSim::setSource(const void* cells, uint32_t count) {
        const uint32_t rows = (count + SOURCE_WIDTH - 1) / SOURCE_WIDTH;
        Array<uint8_t> padded;
        padded.resize(size_t(rows) * SOURCE_WIDTH * 16);
        std::memcpy(padded.data(), cells, size_t(count) * 16);
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA32_UINT;
        to.width = SOURCE_WIDTH;
        to.height = rows;
        to.data = padded.data();
        Texture made = Graphics::createTexture(to);
        if (!made) { YR_DEBUG_ALERT("HairDrawSim::setSource", count, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        sourceTexture = std::move(made);
        dataDirty = true;
        return true;
    }

    bool HairDrawSim::reserve(uint32_t heads, uint32_t guides, uint32_t cells, bool* remade) {
        *remade = false;
        const auto failed = [](const char* what) {
            YR_DEBUG_ALERT("HairDrawSim::reserve", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return false;
        };
        if (heads > headCapacity || cells != rowCells) {
            TextureCreationOptions to;
            to.format = TextureFormat::RGBA32_UINT;
            to.width = cells;
            to.height = heads > headCapacity ? heads : headCapacity;
            to.updatable = true;
            Texture made = Graphics::createTexture(to);
            if (!made) { return failed("머리 값"); }
            headTexture = std::move(made);
            dataDirty = true;
        }
        if (heads > headCapacity || guides > guidesPerHead) {
            const uint32_t h = heads > headCapacity ? heads : headCapacity, g = guides > guidesPerHead ? guides : guidesPerHead;
            RenderPassCreationOptions po;
            for (uint32_t i = 0; i < 2; ++i) {
                po.color[i].format = TextureFormat::RGBA32_UINT;
                po.color[i].load = LoadOp::DONT_CARE;   // 조각이 타깃 전부를 씀
                po.color[i].sampledAfter = true;
            }
            po.width = STATE_GUIDES * POINTS;
            po.height = uint32_t((uint64_t(h) * g + STATE_GUIDES - 1) / STATE_GUIDES);
            RenderPass a = Graphics::createRenderPass(po), b = Graphics::createRenderPass(po);
            po.color[1] = {};
            po.width = MAX_TIES;
            po.height = h;
            RenderPass t = Graphics::createRenderPass(po);
            if (!a || !b || !t) { return failed("상태"); }
            ShaderResourceSet sets[3];
            for (uint32_t i = 0; i < 3; ++i) {
                const RenderPass& from = i == 0 ? a : i == 1 ? b : t;
                const Texture first = from.colorTarget(0), second = i < 2 ? from.colorTarget(1) : Texture();
                const Texture* textures[2] = { &first, &second };
                ShaderResourceSetCreationOptions so;
                so.shader = &tailFragment;
                so.set = i < 2 ? 1 : 2;
                so.textures = textures;
                so.textureCount = i < 2 ? 2 : 1;
                sets[i] = Graphics::createShaderResourceSet(so);
                if (!sets[i]) { return failed("상태 세트"); }
            }
            state[0] = std::move(a);
            state[1] = std::move(b);
            tiePass = std::move(t);
            stateSets[0] = std::move(sets[0]);
            stateSets[1] = std::move(sets[1]);
            tieSet = std::move(sets[2]);
            headCapacity = h;
            guidesPerHead = g;
            current = 0;
            *remade = true;
        }
        rowCells = cells;
        if (dataDirty && sourceTexture) {
            const Texture* textures[2] = { &sourceTexture, &headTexture };
            ShaderResourceSetCreationOptions so;
            so.shader = &tailFragment;
            so.textures = textures;
            so.textureCount = 2;
            dataSet = Graphics::createShaderResourceSet(so);
            if (!dataSet) { return failed("원본 세트"); }
            dataDirty = false;
        }
        return true;
    }

    void HairDrawSim::idle(GfxGraph* user) {
        while (linked > 0) { user->setPredecessor(KEY + int(--linked), nullptr); }
    }

    bool HairDrawSim::commit(GfxGraph* user, const void* rows, uint32_t heads, uint32_t steps, bool ties) {
        if (!dataSet || heads > headCapacity || steps > MAX_STEPS) { YR_DEBUG_ALERT("HairDrawSim::commit", heads, headCapacity, steps); return false; }
        if (!headTexture.updateRegion(rows, 0, 0, 0, 0, rowCells, heads)) { YR_DEBUG_ALERT("HairDrawSim::commit: 머리 값 올리기"); return false; }
        const uint32_t perStep = ties ? 3u : 1u, count = steps > 0 ? steps * perStep : ties ? 2u : 1u;
        while (stages.size() < count) {
            UniquePtr<Stage> s = makeUnique<Stage>();
            s->owner = this;
            s->node = UniquePtr<PassGraph>(new PassGraph(state[0], s.get()));
            // 헤어 노드가 차례로 부르고(깊이가 늘지 않게), 이 연결은 앞 패스가 쓴 것을 기다리게 함.
            if (!stages.empty()) { s->node->setPredecessor(0, stages[stages.size() - 1]->node.get()); }
            stages.pushBack(std::move(s));
        }
        uint32_t at = current;
        for (uint32_t i = 0; i < count; ++i) {
            Stage& s = *stages[i];
            s.kind = Kind(i % perStep);
            s.from = at;
            s.left = steps > 0 ? steps - i / perStep : 0;
            s.first = i == 0;
            s.armed = true;
            switch (s.kind) {
                case Kind::ROOT:
                    s.node->setDebugName("hair_draw_root");
                    break;
                case Kind::TIE:
                    s.node->setDebugName("hair_draw_tie");
                    break;
                case Kind::TAIL:
                    s.node->setDebugName("hair_draw_tail");
                    break;
            }
            if (s.kind != Kind::TIE) { at ^= 1; }
            s.node->setPass(s.kind == Kind::TIE ? tiePass : state[at]);
        }
        while (linked > count) { user->setPredecessor(KEY + int(--linked), nullptr); }
        for (; linked < count; ++linked) { user->setPredecessor(KEY + int(linked), stages[linked]->node.get()); }
        return true;
    }

    void HairDrawSim::Stage::record(RenderPass& pass) {
        // commit 없이 다시 돌면 나아가지 않고 그대로 옮기기만(타깃의 앞 내용은 버려지므로).
        const uint32_t push[4] = { armed ? left : 0u, armed && first ? 1u : 0u, owner->guidesPerHead, 0 };
        armed = false;
        DrawItem item;
        item.pipeline = &owner->pipelines[uint32_t(kind)];
        item.sets[0] = &owner->dataSet;
        item.sets[1] = &owner->stateSets[from];
        if (kind == Kind::TAIL) { item.sets[2] = &owner->tieSet; }
        item.count = 3;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
        if (kind != Kind::TIE) { owner->current = from ^ 1; }
    }
}
