// 그리기로 도는 헤어 시뮬(yr_hair_draw_sim.h, spec-33).
#include "yr_hair_draw_sim.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_draw_vert_yrsh.h"
#include "physvis/hair_draw_sim_frag_yrsh.h"
#include "physvis/hair_draw_sim_hat_frag_yrsh.h"
#include "physvis/hair_draw_sim_limit_frag_yrsh.h"
#include "physvis/hair_draw_sim_judge_frag_yrsh.h"
#include "physvis/hair_draw_tie_frag_yrsh.h"
#include "physvis/hair_draw_tail_frag_yrsh.h"
#include "physvis/hair_draw_tail_hat_frag_yrsh.h"
#include "physvis/hair_draw_tail_limit_frag_yrsh.h"
#include "physvis/hair_draw_rest_frag_yrsh.h"
#include "physvis/hair_draw_rest_hat_frag_yrsh.h"
#include "physvis/hair_draw_rest_limit_frag_yrsh.h"
#include "physvis/hair_draw_strip_vert_yrsh.h"
#include "physvis/hair_draw_copy_frag_yrsh.h"
#include "physvis/hair_draw_build_vert_yrsh.h"
#include "physvis/hair_draw_split_frag_yrsh.h"
#include "physvis/hair_draw_center_frag_yrsh.h"
#include "physvis/hair_draw_strand_frag_yrsh.h"
#include "physvis/hair_draw_strand_limit_frag_yrsh.h"
#include "physvis/hair_draw_strand_cover_frag_yrsh.h"
#include "physvis/hair_draw_clump_frag_yrsh.h"

#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        // 시뮬의 패스 하나가 도는 마디 수. 조각은 패스의 첫 마디부터 제 마디까지 되풀이하므로 길수록 비쌈.
        constexpr uint32_t SPAN = 8;
        static_assert(HairDrawSim::MAX_TIES == HairGroom::MAX_TIES);
        static_assert(SPAN * 3 == HairGuide::SEGMENTS && HairGroom::TIE_NODE <= SPAN, "commit 의 패스 나눔");
    }

    bool HairDrawSim::create() {
        const struct {
            Kind kind;
            ShaderModuleCreationOptions from;
        } programs[PROGRAMS] = {   // Program 순서
            { Kind::ROOT, { hair_draw_sim_frag_yrsh, hair_draw_sim_frag_yrsh_size } }, { Kind::ROOT, { hair_draw_sim_hat_frag_yrsh, hair_draw_sim_hat_frag_yrsh_size } },
            { Kind::ROOT, { hair_draw_sim_limit_frag_yrsh, hair_draw_sim_limit_frag_yrsh_size } }, { Kind::ROOT, { hair_draw_sim_judge_frag_yrsh, hair_draw_sim_judge_frag_yrsh_size } },
            { Kind::TIE, { hair_draw_tie_frag_yrsh, hair_draw_tie_frag_yrsh_size } },
            { Kind::TAIL, { hair_draw_tail_frag_yrsh, hair_draw_tail_frag_yrsh_size } }, { Kind::TAIL, { hair_draw_tail_hat_frag_yrsh, hair_draw_tail_hat_frag_yrsh_size } },
            { Kind::TAIL, { hair_draw_tail_limit_frag_yrsh, hair_draw_tail_limit_frag_yrsh_size } },
            { Kind::REST, { hair_draw_rest_frag_yrsh, hair_draw_rest_frag_yrsh_size } }, { Kind::REST, { hair_draw_rest_hat_frag_yrsh, hair_draw_rest_hat_frag_yrsh_size } },
            { Kind::REST, { hair_draw_rest_limit_frag_yrsh, hair_draw_rest_limit_frag_yrsh_size } },
            { Kind::REST, { hair_draw_copy_frag_yrsh, hair_draw_copy_frag_yrsh_size } },
            { Kind::SPLIT, { hair_draw_split_frag_yrsh, hair_draw_split_frag_yrsh_size } }, { Kind::CENTER, { hair_draw_center_frag_yrsh, hair_draw_center_frag_yrsh_size } },
            { Kind::STRAND, { hair_draw_strand_frag_yrsh, hair_draw_strand_frag_yrsh_size } }, { Kind::STRAND, { hair_draw_strand_limit_frag_yrsh, hair_draw_strand_limit_frag_yrsh_size } },
            { Kind::STRAND, { hair_draw_strand_cover_frag_yrsh, hair_draw_strand_cover_frag_yrsh_size } },
            { Kind::CLUMP, { hair_draw_clump_frag_yrsh, hair_draw_clump_frag_yrsh_size } },
        };
        vertex = Graphics::createShaderModule({ hair_draw_vert_yrsh, hair_draw_vert_yrsh_size });
        stripVertex = Graphics::createShaderModule({ hair_draw_strip_vert_yrsh, hair_draw_strip_vert_yrsh_size });
        buildVertex = Graphics::createShaderModule({ hair_draw_build_vert_yrsh, hair_draw_build_vert_yrsh_size });
        for (uint32_t i = 0; i < PROGRAMS; ++i) {
            const Kind kind = programs[i].kind;
            fragments[i] = Graphics::createShaderModule(programs[i].from);
            if (!vertex || !stripVertex || !buildVertex || !fragments[i]) { YR_DEBUG_ALERT("HairDrawSim::create: 셰이더", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
            PipelineCreationOptions po;
            po.vertexShader = kind >= Kind::SPLIT ? &buildVertex : kind == Kind::TIE ? &vertex : &stripVertex;
            po.fragmentShader = &fragments[i];
            po.topology = kind == Kind::TIE ? Topology::TRIANGLE_LIST : Topology::TRIANGLE_STRIP;
            po.cullMode = Culling::NONE;
            po.targets.color[0] = TextureFormat::RGBA32_UINT;
            if (kind == Kind::ROOT || kind == Kind::TAIL || kind == Kind::REST || kind == Kind::STRAND) { po.targets.color[1] = TextureFormat::RGBA32_UINT; }
            pipelines[i] = Graphics::createPipeline(po);
            if (!pipelines[i]) { YR_DEBUG_ALERT("HairDrawSim::create: 파이프라인", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        copier.owner = asker.owner = this;
        asker.asks = true;
        copier.node.setRecorder(&copier);
        asker.node.setRecorder(&asker);
        copier.node.setDebugName("hair_read_copy");
        asker.node.setDebugName("hair_read_ask");
        asker.node.setPredecessor(0, &copier.node);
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
                so.shader = &fragments[TAIL_NONE];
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
            so.shader = &fragments[TAIL_NONE];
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
        linkReads(0);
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
                    po.color[a].copySource = i == 1 || i == 3;   // readClumps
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
            so.shader = &fragments[i == 0 ? CENTERS : i == 1 ? STRANDS : CLUMPS];
            so.set = 2;
            so.textures = textures;
            so.textureCount = 1;
            sets[i] = Graphics::createShaderResourceSet(so);
            if (!sets[i]) { YR_DEBUG_ALERT("HairDrawSim::reservePoints: 세트", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        dropReads();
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
        const uint32_t perStep = work.ties ? 5u : 3u, moves = !work.moves ? 0u : work.steps > 0 ? work.steps * perStep : work.ties ? 2u : 1u;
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
            const uint32_t part = i % perStep, span = !work.ties ? part : part > 2 ? part - 2 : 0;
            s.kind = i < moves ? (part == 0 ? Kind::ROOT : span > 0 ? Kind::REST : Kind(part)) : Kind(uint32_t(Kind::SPLIT) + i - moves);
            s.from = at;
            s.begin = span * SPAN + 1;
            s.end = (span + 1) * SPAN;
            s.columns[0] = span * SPAN;   // 앞 마디도 되돌려받는 몫이 있어 셈함
            s.columns[1] = s.end;
            s.left = i < moves && work.steps > 0 ? work.steps - i / perStep : 0;
            s.heads = work.builds;
            s.first = i == 0;
            s.armed = true;
            s.last = i + 1 == count ? listener : nullptr;
            switch (s.kind) {
                case Kind::ROOT: s.program = i == 0 && work.judges ? ROOT_JUDGE : Program(ROOT_NONE + uint32_t(work.limits)); break;
                case Kind::TIE: s.program = TIES; break;
                case Kind::TAIL: s.program = Program(TAIL_NONE + uint32_t(work.limits)); break;
                case Kind::REST: s.program = Program(REST_NONE + uint32_t(work.limits)); break;
                case Kind::SPLIT: s.program = SPLITS; break;
                case Kind::CENTER: s.program = CENTERS; break;
                case Kind::STRAND: s.program = work.buildCovers ? STRANDS_COVER : work.buildLimits ? STRANDS_LIMIT : STRANDS; break;
                case Kind::CLUMP: s.program = CLUMPS; break;
            }
            const char* const names[] = { "hair_draw_root", "hair_draw_tie", "hair_draw_tail", "hair_draw_rest", "hair_draw_split", "hair_draw_center", "hair_draw_strand", "hair_draw_clump" };
            s.node->setDebugName(names[uint32_t(s.kind)]);
            switch (s.kind) {
                case Kind::ROOT:
                case Kind::TAIL:
                case Kind::REST:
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
        linkReads(work.builds > 0 ? count : 0);
        return true;
    }

    // ---- 다발 읽기 ----------------------------------------------------------------------------------------

    /// 이번에 도는 패스 count 개 가운데 복사가 기다릴 것(뒤의 넷이 펴기). 안 도는 패스를 물고 있으면 지난 일이 다시 돎.
    void HairDrawSim::linkReads(uint32_t count) {
        copier.node.setPredecessor(0, count > 0 ? stages[count - 3]->node.get() : nullptr);
        copier.node.setPredecessor(1, count > 0 ? stages[count - 1]->node.get() : nullptr);
    }

    bool HairDrawSim::readClumps(GfxGraph* user, uint32_t slot, uint32_t clumps, ReadbackCallback callback, void* to) {
        const uint32_t rows = (clumps + CLUMPS_ROW - 1) / CLUMPS_ROW, width = CLUMPS_ROW * POINTS;
        if (!callback || clumps == 0 || slot >= slotCapacity || rows > clumpRows) { YR_DEBUG_ALERT("HairDrawSim::readClumps", slot, slotCapacity, clumps); return false; }
        size_t at = 0;
        while (at < reads.size() && reads[at]->state != Read::State::IDLE) { ++at; }
        if (at == reads.size()) { reads.pushBack(makeUnique<Read>()); }
        Read& r = *reads[at];
        for (uint32_t i = 0; i < 2; ++i) {
            if (r.targets[i] && r.targets[i].height() == rows) { continue; }
            r.targets[i] = Graphics::createColorCopyTarget(buildPasses[i == 0 ? 1 : 3][0], 0, CopyTargetKind::BUFFER, width, rows);
            if (!r.targets[i]) { YR_DEBUG_ALERT("HairDrawSim::readClumps: 받을 곳", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        r.state = Read::State::WANTED;
        r.row = slot * clumpRows;
        r.cells = clumps * POINTS;
        r.callback = callback;
        r.user = to;
        r.arrived = 0;
        r.result = GfxResult::OK;
        if (!readLinked) {
            user->setPredecessor(READ_KEY, &copier.node);
            user->setPredecessor(READ_KEY + 1, &asker.node);
            readLinked = true;
        }
        return true;
    }

    void HairDrawSim::Copier::record(TransferPass& pass) {
        for (UniquePtr<Read>& it : owner->reads) {
            Read* const r = it.get();
            if (asks && r->state == Read::State::COPIED) {
                r->state = Read::State::ASKED;
                Graphics::readback(r->targets[0], &Read::onPart<0>, r);
                Graphics::readback(r->targets[1], &Read::onPart<1>, r);
            }
            else if (!asks && r->state == Read::State::WANTED) {
                r->state = Read::State::COPIED;
                pass.copyColor(owner->buildPasses[1][0], 0, r->targets[0], 0, r->row);
                pass.copyColor(owner->buildPasses[3][0], 0, r->targets[1], 0, r->row);
            }
        }
    }

    template <uint32_t PART> void HairDrawSim::Read::onPart(const ReadbackResult& from, void* self) {
        Read* const r = static_cast<Read*>(self);
        const size_t part = size_t(r->cells) * 16;
        if (from.result != GfxResult::OK) { r->result = from.result; }
        else if (from.size < part) { YR_DEBUG_ALERT("HairDrawSim: 읽은 크기", from.size, part); r->result = GfxResult::INVALID_ARGUMENT; }
        else {
            // 한 줄에 다발 CLUMPS_ROW 개, 다발마다 POINTS 칸이라 줄을 이으면 그대로 다발의 차례.
            r->bytes.resize(part * 2);
            std::memcpy(r->bytes.data() + part * PART, from.data, part);
        }
        if (++r->arrived < 2) { return; }
        ReadbackResult out;
        out.result = r->result;
        if (out.result == GfxResult::OK) {
            out.data = r->bytes.data();
            out.size = r->bytes.size();
        }
        r->callback(out, r->user);
        if (r->orphan) { delete r; }
        else { r->state = State::IDLE; }
    }

    void HairDrawSim::dropReads() {
        for (UniquePtr<Read>& r : reads) {
            if (r->state != Read::State::WANTED && r->state != Read::State::COPIED) { continue; }
            detail::failReadback(r->callback, r->user, GfxResult::INVALID_ARGUMENT);
            r->state = Read::State::IDLE;
        }
    }

    HairDrawSim::~HairDrawSim() {
        dropReads();
        for (UniquePtr<Read>& r : reads) {
            if (r->state == Read::State::ASKED) { r.release()->orphan = true; }
        }
    }

    void HairDrawSim::Stage::record(RenderPass& pass) {
        // commit 없이 다시 돌면 시뮬은 나아가지 않고 그대로 옮기기만(타깃의 앞 내용은 버려지므로), 펴기는 같은 것을 다시.
        const bool building = kind >= Kind::SPLIT, moving = !building && kind != Kind::TIE;
        const ClipConvention clip = pass.clipConvention();
        uint32_t push[4] = {
            building ? (kind == Kind::STRAND ? 1u : 0u) : armed ? left : 0u,
            building ? pass.height() : armed && first ? 1u : 0u,
            building ? (clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? 1u : 0u) : owner->guidesPerHead, 0,
        };
        DrawItem item;
        item.pipeline = &owner->pipelines[program];
        item.sets[0] = &owner->dataSet;
        item.sets[1] = &owner->stateSets[from];
        if (kind == Kind::TAIL) { item.sets[2] = &owner->tieSet; }
        if (kind > Kind::SPLIT) { item.sets[2] = &owner->buildSets[uint32_t(kind) - uint32_t(Kind::CENTER)]; }
        item.count = kind == Kind::TIE ? 3 : 4;
        item.instanceCount = building ? heads : moving ? STATE_GUIDES : 1;
        item.push = push;
        item.pushSize = sizeof(push);
        if (moving) { push[3] = begin | end << 8 | columns[0] << 16 | columns[1] << 24; }
        pass.record(item);
        if (moving) {
            // 셈하지 않는 칸. 첫 패스는 정지 자세로 되돌리는 머리가 있을 수 있어 같은 셰이더가 맡음(도는 마디가 없어 가벼움).
            if (!first) {
                item.pipeline = &owner->pipelines[COPIES];
                item.sets[2] = nullptr;
            }
            const uint32_t others[2][2] = { { 0, columns[0] }, { columns[1] + 1, POINTS } };
            for (const auto& o : others) {
                if (o[0] == o[1]) { continue; }
                push[3] = begin | end << 8 | o[0] << 16 | (o[1] - 1) << 24;
                pass.record(item);
            }
        }
        if (kind == Kind::ROOT || kind == Kind::TAIL || kind == Kind::REST) { owner->current = from ^ 1; }
        if (armed && last) { last->drawSimRan(); }
        armed = false;
    }
}
