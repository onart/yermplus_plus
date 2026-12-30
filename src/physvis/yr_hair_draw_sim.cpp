// 그리기로 도는 헤어 시뮬(yr_hair_draw_sim.h, spec-33).
#include "yr_hair_draw_sim.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_draw_vert_yrsh.h"
#include "physvis/hair_draw_sim_frag_yrsh.h"
#include "physvis/hair_draw_tie_frag_yrsh.h"
#include "physvis/hair_draw_tail_frag_yrsh.h"
#include "physvis/hair_draw_build_vert_yrsh.h"
#include "physvis/hair_draw_split_frag_yrsh.h"
#include "physvis/hair_draw_center_frag_yrsh.h"
#include "physvis/hair_draw_strand_frag_yrsh.h"
#include "physvis/hair_draw_clump_frag_yrsh.h"

#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        static_assert(HairDrawSim::MAX_TIES == HairGroom::MAX_TIES);
    }

    bool HairDrawSim::create() {
        const ShaderModuleCreationOptions from[KINDS] = {
            { hair_draw_sim_frag_yrsh, hair_draw_sim_frag_yrsh_size }, { hair_draw_tie_frag_yrsh, hair_draw_tie_frag_yrsh_size },
            { hair_draw_tail_frag_yrsh, hair_draw_tail_frag_yrsh_size }, { hair_draw_split_frag_yrsh, hair_draw_split_frag_yrsh_size },
            { hair_draw_center_frag_yrsh, hair_draw_center_frag_yrsh_size }, { hair_draw_strand_frag_yrsh, hair_draw_strand_frag_yrsh_size },
            { hair_draw_clump_frag_yrsh, hair_draw_clump_frag_yrsh_size },
        };
        vertex = Graphics::createShaderModule({ hair_draw_vert_yrsh, hair_draw_vert_yrsh_size });
        buildVertex = Graphics::createShaderModule({ hair_draw_build_vert_yrsh, hair_draw_build_vert_yrsh_size });
        for (uint32_t i = 0; i < KINDS; ++i) {
            const Kind kind = Kind(i);
            fragments[i] = Graphics::createShaderModule(from[i]);
            if (!vertex || !buildVertex || !fragments[i]) { YR_DEBUG_ALERT("HairDrawSim::create: 셰이더", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
            PipelineCreationOptions po;
            po.vertexShader = kind >= Kind::SPLIT ? &buildVertex : &vertex;
            po.fragmentShader = &fragments[i];
            po.topology = kind >= Kind::SPLIT ? Topology::TRIANGLE_STRIP : Topology::TRIANGLE_LIST;
            po.cullMode = Culling::NONE;
            po.targets.color[0] = TextureFormat::RGBA32_UINT;
            if (kind == Kind::ROOT || kind == Kind::TAIL || kind == Kind::STRAND) { po.targets.color[1] = TextureFormat::RGBA32_UINT; }
            pipelines[i] = Graphics::createPipeline(po);
            if (!pipelines[i]) { YR_DEBUG_ALERT("HairDrawSim::create: 파이프라인", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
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
                so.shader = &fragments[uint32_t(Kind::TAIL)];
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
            so.shader = &fragments[uint32_t(Kind::TAIL)];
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

    bool HairDrawSim::reservePoints(uint32_t slots, uint32_t clumps, uint32_t strands, bool* remade) {
        *remade = false;
        const uint32_t clumpNeed = (clumps + CLUMPS_ROW - 1) / CLUMPS_ROW, strandNeed = (strands + STRANDS_ROW - 1) / STRANDS_ROW;
        if (slots <= slotCapacity && clumpNeed <= clumpRows && strandNeed <= strandRows) { return true; }
        const uint32_t n = slots > slotCapacity ? slots : slotCapacity, c = clumpNeed > clumpRows ? clumpNeed : clumpRows, s = strandNeed > strandRows ? strandNeed : strandRows;
        if (n == 0) { return true; }
        const uint32_t most = Graphics::limits().maxTexture2D, tallest = most < 0xFFFF ? most : 0xFFFF;   // rowsOf 가 16 비트씩
        if (STRANDS_ROW * POINTS > most || uint64_t(n) * s > tallest || uint64_t(n) * c > tallest) { YR_DEBUG_ALERT("HairDrawSim::reservePoints: 텍스처 크기", n, s, c, most); return false; }
        const struct {
            uint32_t width, height, targets;
        } sizes[4] = { { CLUMPS_ROW, n * c, 1 }, { CLUMPS_ROW * POINTS, n * c, 1 }, { STRANDS_ROW * POINTS, n * s, 2 }, { CLUMPS_ROW * POINTS, n * c, 1 } };
        RenderPass made[4][2];
        ShaderResourceSet sets[3];
        for (uint32_t i = 0; i < 4; ++i) {
            for (uint32_t k = 0; k < 2; ++k) {
                RenderPassCreationOptions po;
                po.width = sizes[i].width;
                po.height = sizes[i].height;
                for (uint32_t a = 0; a < sizes[i].targets; ++a) {
                    po.color[a].format = TextureFormat::RGBA32_UINT;
                    po.color[a].load = k == 0 ? LoadOp::DONT_CARE : LoadOp::LOAD;
                    po.color[a].sampledAfter = true;
                    if (k == 1) {
                        po.color[a].shareFrom = made[i][0];
                        po.color[a].shareIndex = a;
                    }
                }
                made[i][k] = Graphics::createRenderPass(po);
                if (!made[i][k]) { YR_DEBUG_ALERT("HairDrawSim::reservePoints: 타깃", i, k, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
            }
            if (i == 3) { break; }
            const Texture out = made[i][0].colorTarget(i == 2 ? 1 : 0);
            const Texture* textures[1] = { &out };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragments[uint32_t(Kind::CENTER) + i];
            so.set = 2;
            so.textures = textures;
            so.textureCount = 1;
            sets[i] = Graphics::createShaderResourceSet(so);
            if (!sets[i]) { YR_DEBUG_ALERT("HairDrawSim::reservePoints: 세트", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        for (uint32_t i = 0; i < 4; ++i) {
            for (uint32_t k = 0; k < 2; ++k) { buildPasses[i][k] = std::move(made[i][k]); }
            if (i < 3) { buildSets[i] = std::move(sets[i]); }
        }
        slotCapacity = n;
        clumpRows = c;
        strandRows = s;
        *remade = true;
        return true;
    }

    void HairDrawSim::drawTextures(Texture (&out)[DRAW_TEXTURES]) const {
        out[0] = sourceTexture;
        out[1] = buildPasses[2][0].colorTarget(0);
        out[2] = buildPasses[2][0].colorTarget(1);
        out[3] = buildPasses[3][0].colorTarget(0);
        out[4] = tiePass.colorTarget(0);
    }

    bool HairDrawSim::commit(GfxGraph* user, Listener* listener, const void* rows, uint32_t heads, const Work& work) {
        if (!dataSet || heads > headCapacity || work.steps > MAX_STEPS || (work.builds > 0 && slotCapacity == 0)) {
            YR_DEBUG_ALERT("HairDrawSim::commit", heads, headCapacity, work.steps, work.builds);
            return false;
        }
        if (!headTexture.updateRegion(rows, 0, 0, 0, 0, rowCells, heads)) { YR_DEBUG_ALERT("HairDrawSim::commit: 머리 값 올리기"); return false; }
        const uint32_t perStep = work.ties ? 3u : 1u, moves = !work.moves ? 0u : work.steps > 0 ? work.steps * perStep : work.ties ? 2u : 1u;
        const uint32_t count = moves + (work.builds > 0 ? 4u : 0u);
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
            s.kind = i < moves ? Kind(i % perStep) : Kind(uint32_t(Kind::SPLIT) + i - moves);
            s.from = at;
            s.left = i < moves && work.steps > 0 ? work.steps - i / perStep : 0;
            s.heads = work.builds;
            s.first = i == 0;
            s.armed = true;
            s.last = i + 1 == count ? listener : nullptr;
            const char* const names[KINDS] = { "hair_draw_root", "hair_draw_tie", "hair_draw_tail", "hair_draw_split", "hair_draw_center", "hair_draw_strand", "hair_draw_clump" };
            s.node->setDebugName(names[uint32_t(s.kind)]);
            switch (s.kind) {
                case Kind::ROOT:
                case Kind::TAIL:
                    at ^= 1;
                    s.node->setPass(state[at]);
                    break;
                case Kind::TIE:
                    s.node->setPass(tiePass);
                    break;
                case Kind::SPLIT:
                case Kind::CENTER:
                case Kind::STRAND:
                case Kind::CLUMP:
                    s.node->setPass(buildPasses[uint32_t(s.kind) - uint32_t(Kind::SPLIT)][work.all ? 0 : 1]);
                    break;
            }
        }
        while (linked > count) { user->setPredecessor(KEY + int(--linked), nullptr); }
        for (; linked < count; ++linked) { user->setPredecessor(KEY + int(linked), stages[linked]->node.get()); }
        return true;
    }

    void HairDrawSim::Stage::record(RenderPass& pass) {
        // commit 없이 다시 돌면 시뮬은 나아가지 않고 그대로 옮기기만(타깃의 앞 내용은 버려지므로), 펴기는 같은 것을 다시.
        const bool building = kind >= Kind::SPLIT;
        const ClipConvention clip = pass.clipConvention();
        const uint32_t push[4] = {
            building ? (kind == Kind::STRAND ? 1u : 0u) : armed ? left : 0u,
            building ? pass.height() : armed && first ? 1u : 0u,
            building ? (clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? 1u : 0u) : owner->guidesPerHead, 0,
        };
        DrawItem item;
        item.pipeline = &owner->pipelines[uint32_t(kind)];
        item.sets[0] = &owner->dataSet;
        item.sets[1] = &owner->stateSets[from];
        if (kind == Kind::TAIL) { item.sets[2] = &owner->tieSet; }
        if (kind > Kind::SPLIT) { item.sets[2] = &owner->buildSets[uint32_t(kind) - uint32_t(Kind::CENTER)]; }
        item.count = building ? 4 : 3;
        item.instanceCount = building ? heads : 1;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
        if (kind == Kind::ROOT || kind == Kind::TAIL) { owner->current = from ^ 1; }
        if (armed && last) { last->drawSimRan(); }
        armed = false;
    }
}
