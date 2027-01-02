// 헤어 묶음(yr_hair_batch.h, spec-33).
#include "yr_hair_batch.h"
#include "yr_hair_groom.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_sim_comp_yrsh.h"
#include "physvis/hair_sim_hat_comp_yrsh.h"
#include "physvis/hair_sim_limit_comp_yrsh.h"
#include "physvis/hair_sim_push_comp_yrsh.h"
#include "physvis/hair_center_comp_yrsh.h"
#include "physvis/hair_strand_comp_yrsh.h"
#include "physvis/hair_strand_limit_comp_yrsh.h"
#include "physvis/hair_strand_cover_comp_yrsh.h"
#include "physvis/hair_clump_comp_yrsh.h"
#include "physvis/hair_strand_vert_yrsh.h"
#include "physvis/hair_strand_frag_yrsh.h"
#include "physvis/hair_strand_side_frag_yrsh.h"
#include "physvis/hair_strand_clump_frag_yrsh.h"
#include "physvis/hair_strand_clump_side_frag_yrsh.h"
#include "physvis/hair_strand_lock_toon_frag_yrsh.h"
#include "physvis/hair_strand_lock_toon_side_frag_yrsh.h"
#include "physvis/hair_strand_lock_paint_frag_yrsh.h"
#include "physvis/hair_strand_lock_paint_side_frag_yrsh.h"
#include "physvis/hair_strand_lock_paint_dry_frag_yrsh.h"
#include "physvis/hair_strand_lock_paint_dry_side_frag_yrsh.h"
#include "physvis/hair_strand_toon_frag_yrsh.h"
#include "physvis/hair_strand_toon_side_frag_yrsh.h"
#include "physvis/hair_strand_debug_frag_yrsh.h"
#include "physvis/hair_strand_debug_side_frag_yrsh.h"
#include "physvis/hair_head_toon_frag_yrsh.h"
#include "physvis/hair_scalp_toon_frag_yrsh.h"
#include "physvis/hair_band_toon_frag_yrsh.h"
#include "physvis/hair_strand_shell_vert_yrsh.h"
#include "physvis/hair_band_shell_vert_yrsh.h"
#include "physvis/hair_shell_frag_yrsh.h"
#include "physvis/hair_shell_side_frag_yrsh.h"
#include "physvis/hair_strand_id_vert_yrsh.h"
#include "physvis/hair_band_id_vert_yrsh.h"
#include "physvis/hair_id_frag_yrsh.h"
#include "physvis/hair_band_vert_yrsh.h"
#include "physvis/hair_band_frag_yrsh.h"
#include "physvis/hair_head_vert_yrsh.h"
#include "physvis/hair_head_frag_yrsh.h"
#include "physvis/hair_scalp_frag_yrsh.h"
#include "physvis/hair_limit_vert_yrsh.h"
#include "physvis/hair_limit_frag_yrsh.h"
#include "physvis/hair_clump_vert_yrsh.h"
#include "physvis/hair_clump_tex_vert_yrsh.h"
#include "physvis/hair_clump_shell_vert_yrsh.h"
#include "physvis/hair_clump_shell_tex_vert_yrsh.h"
#include "physvis/hair_clump_id_vert_yrsh.h"
#include "physvis/hair_clump_id_tex_vert_yrsh.h"
#include "physvis/hair_strand_tex_vert_yrsh.h"
#include "physvis/hair_strand_shell_tex_vert_yrsh.h"
#include "physvis/hair_strand_id_tex_vert_yrsh.h"
#include "physvis/hair_band_tex_vert_yrsh.h"
#include "physvis/hair_band_shell_tex_vert_yrsh.h"
#include "physvis/hair_band_id_tex_vert_yrsh.h"
#include "physvis/hair_head_tex_vert_yrsh.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t POINTS = HairGuide::SEGMENTS + 1;
        static_assert(HairBatch::CLUMP_POINTS == POINTS);
        /// hair_head.vert 의 경도 64 × 위도 32.
        constexpr uint32_t HEAD_VERTICES = 32 * (65 * 2 + 2);
        /// hair_band.vert 의 둘레 32 × 단면 8.
        constexpr uint32_t BAND_VERTICES = 8 * (33 * 2 + 2);
        /// 한 축에 낼 수 있는 작업 묶음 — 가닥 수·머리 수의 상한.
        constexpr uint32_t MAX_GROUPS = 65535;
        constexpr uint32_t MAX_SIM_STEPS = 8;
        /// hair_compute.glsl 의 묶음 크기.
        constexpr uint32_t BUILD_SIZE = 32;
        /// 가닥 합치기: 다발마다 고르게 이만큼은 남김.
        constexpr uint32_t MIN_CLUMP_STRANDS = 4;
        /// 다발 띠의 결 한 칸이 이보다 넓게 그려질 때만 결을 넣음.
        constexpr float GRAIN_PIXELS = 1.1f;
        /// 바람의 진동수가 모두 0.1 의 배수라 이만큼 지나면 처음과 같음(hair_sim.glsl).
        constexpr float WIND_PERIOD = 62.83185307f;

        /// hair_data.glsl 의 HairHead.
        struct HeadData {
            uint32_t counts[4], cells[4], run[4];
            vec4 radii, hold, shape, merge, vary;
            vec4 limits[2][HairBatch::MAX_LIMITS][4];   // 처음과 끝
            struct { vec4 u, v; uint32_t mask[4]; } covers[HairBatch::MAX_COVERS];
            vec4 reach[HairBatch::MAX_LIMITS];
            struct { vec4 move[3], gravity, wind, time; } steps[MAX_SIM_STEPS];
        };
        static_assert(sizeof(HeadData) == 128 + 144 * HairBatch::MAX_LIMITS + 48 * HairBatch::MAX_COVERS + 96 * MAX_SIM_STEPS);
        /// hair_view.glsl 의 HairView.
        struct ViewData {
            uint32_t counts[4], cells[4], flags[4];
            float v[21][4];
            uint32_t limitBits[4];
            vec4 limits[HairBatch::MAX_LIMITS][4];
            vec4 reach[HairBatch::MAX_LIMITS];
        };
        static_assert(sizeof(ViewData) == 400 + 80 * HairBatch::MAX_LIMITS);
        static_assert(HairGroom::MAX_TIES == 8 && MAX_SIM_STEPS == 8, "hair_sim.glsl");
        static_assert(HairGroom::TIE_NODE > 1 && HairGroom::TIE_NODE < HairGuide::SEGMENTS, "hair_sim.glsl");
        static_assert(HairBatch::MAX_COVERS * HairGroom::MAX_TIES <= 32, "HairView 의 cells.w");
        static_assert(HairGroom::HAIRLINE_KNOTS == 8, "hair_head.frag");
        static_assert(HairGroom::HEAD_CELLS == 32, "hair_data.glsl");
        static_assert(HairGuide::SEGMENTS % 8 == 0 && HairGroom::TIE_NODE % 8 == 0, "HairBatch::draw 의 마디 건너뛰기");
        static_assert(POINTS <= BUILD_SIZE, "hair_strand.comp 의 묶음 크기");
    }

    HairBatch::HairBatch() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("hair");
    }

    HairBatch::~HairBatch() = default;

    bool HairBatch::supported() {
        return (Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_BUFFER)) || Graphics::supportsFormat(TextureFormat::RGBA32_UINT, FormatUsage::COLOR_TARGET);
    }

    bool HairBatch::create() {
        if (!supported()) { YR_DEBUG_ALERT("HairBatch::create: 컴퓨트도 정수 색 타깃도 없는 백엔드"); return false; }
        const bool draws = drawSimWanted || !Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER);
        // 컴퓨트로 도는 길의 것. 그리기로 돌면 HairDrawSim 이 대신함.
        const struct {
            ShaderModule* shader;
            ComputePipeline* pipeline;
            ShaderModuleCreationOptions from;
        } computes[] = {
            { &simShader, &simPipeline, { hair_sim_comp_yrsh, hair_sim_comp_yrsh_size } },
            { &simHatShader, &simHatPipeline, { hair_sim_hat_comp_yrsh, hair_sim_hat_comp_yrsh_size } },
            { &simLimitShader, &simLimitPipeline, { hair_sim_limit_comp_yrsh, hair_sim_limit_comp_yrsh_size } },
            { &simPushShader, &simPushPipeline, { hair_sim_push_comp_yrsh, hair_sim_push_comp_yrsh_size } },
            { &centerShader, &centerPipeline, { hair_center_comp_yrsh, hair_center_comp_yrsh_size } },
            { &strandShader, &strandPipeline, { hair_strand_comp_yrsh, hair_strand_comp_yrsh_size } },
            { &strandLimitShader, &strandLimitPipeline, { hair_strand_limit_comp_yrsh, hair_strand_limit_comp_yrsh_size } },
            { &strandCoverShader, &strandCoverPipeline, { hair_strand_cover_comp_yrsh, hair_strand_cover_comp_yrsh_size } },
            { &clumpShader, &clumpPipeline, { hair_clump_comp_yrsh, hair_clump_comp_yrsh_size } },
        };
        for (const auto& c : computes) {
            *c.shader = ShaderModule();
            *c.pipeline = ComputePipeline();
            if (draws) { continue; }
            *c.shader = Graphics::createShaderModule(c.from);
            ComputePipelineCreationOptions co;
            co.computeShader = c.shader;
            if (*c.shader) { *c.pipeline = Graphics::createComputePipeline(co); }
            if (!*c.pipeline) { YR_DEBUG_ALERT("HairBatch::create: 컴퓨트", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        // 정점 셰이더는 점을 읽는 자리에 따라 두 벌(hair_points.glsl): 저장 버퍼, 텍스처.
        const struct {
            ShaderModule* to;
            ShaderModuleCreationOptions buffers, textures;
        } vertices[] = {
            { &strandVertex, { hair_strand_vert_yrsh, hair_strand_vert_yrsh_size }, { hair_strand_tex_vert_yrsh, hair_strand_tex_vert_yrsh_size } },
            { &headVertex, { hair_head_vert_yrsh, hair_head_vert_yrsh_size }, { hair_head_tex_vert_yrsh, hair_head_tex_vert_yrsh_size } },
            { &bandVertex, { hair_band_vert_yrsh, hair_band_vert_yrsh_size }, { hair_band_tex_vert_yrsh, hair_band_tex_vert_yrsh_size } },
            { &strandShellVertex, { hair_strand_shell_vert_yrsh, hair_strand_shell_vert_yrsh_size }, { hair_strand_shell_tex_vert_yrsh, hair_strand_shell_tex_vert_yrsh_size } },
            { &bandShellVertex, { hair_band_shell_vert_yrsh, hair_band_shell_vert_yrsh_size }, { hair_band_shell_tex_vert_yrsh, hair_band_shell_tex_vert_yrsh_size } },
            { &strandIdVertex, { hair_strand_id_vert_yrsh, hair_strand_id_vert_yrsh_size }, { hair_strand_id_tex_vert_yrsh, hair_strand_id_tex_vert_yrsh_size } },
            { &clumpVertex, { hair_clump_vert_yrsh, hair_clump_vert_yrsh_size }, { hair_clump_tex_vert_yrsh, hair_clump_tex_vert_yrsh_size } },
            { &clumpShellVertex, { hair_clump_shell_vert_yrsh, hair_clump_shell_vert_yrsh_size }, { hair_clump_shell_tex_vert_yrsh, hair_clump_shell_tex_vert_yrsh_size } },
            { &clumpIdVertex, { hair_clump_id_vert_yrsh, hair_clump_id_vert_yrsh_size }, { hair_clump_id_tex_vert_yrsh, hair_clump_id_tex_vert_yrsh_size } },
            { &bandIdVertex, { hair_band_id_vert_yrsh, hair_band_id_vert_yrsh_size }, { hair_band_id_tex_vert_yrsh, hair_band_id_tex_vert_yrsh_size } },
        };
        for (const auto& v : vertices) {
            *v.to = Graphics::createShaderModule(draws ? v.textures : v.buffers);
            if (!*v.to) { YR_DEBUG_ALERT("HairBatch::create: 정점 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        const struct {
            ShaderModule* to;
            ShaderModuleCreationOptions from;
        } others[] = {
            { &limitVertex, { hair_limit_vert_yrsh, hair_limit_vert_yrsh_size } },
            { &limitFragment, { hair_limit_frag_yrsh, hair_limit_frag_yrsh_size } },
            { &shellFragment, { hair_shell_frag_yrsh, hair_shell_frag_yrsh_size } },
            { &shellSideFragment, { hair_shell_side_frag_yrsh, hair_shell_side_frag_yrsh_size } },
            { &idFragment, { hair_id_frag_yrsh, hair_id_frag_yrsh_size } },
        };
        for (const auto& o : others) {
            *o.to = Graphics::createShaderModule(o.from);
            if (!*o.to) { YR_DEBUG_ALERT("HairBatch::create: 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        // 엔진의 음영들. 들여다보기의 바탕·머리끈은 기본 음영의 것.
        const struct {
            HairMaterial* to;
            ShaderModuleCreationOptions head, scalp, strand, strandSide, band, clump, clumpSide, lock, lockSide;
        } looks[] = {
            { &plain, { hair_head_frag_yrsh, hair_head_frag_yrsh_size }, { hair_scalp_frag_yrsh, hair_scalp_frag_yrsh_size }, { hair_strand_frag_yrsh, hair_strand_frag_yrsh_size },
              { hair_strand_side_frag_yrsh, hair_strand_side_frag_yrsh_size }, { hair_band_frag_yrsh, hair_band_frag_yrsh_size },
              { hair_strand_clump_frag_yrsh, hair_strand_clump_frag_yrsh_size }, { hair_strand_clump_side_frag_yrsh, hair_strand_clump_side_frag_yrsh_size }, {}, {} },
            { &toon, { hair_head_toon_frag_yrsh, hair_head_toon_frag_yrsh_size }, { hair_scalp_toon_frag_yrsh, hair_scalp_toon_frag_yrsh_size }, { hair_strand_toon_frag_yrsh, hair_strand_toon_frag_yrsh_size },
              { hair_strand_toon_side_frag_yrsh, hair_strand_toon_side_frag_yrsh_size }, { hair_band_toon_frag_yrsh, hair_band_toon_frag_yrsh_size }, {}, {},
              { hair_strand_lock_toon_frag_yrsh, hair_strand_lock_toon_frag_yrsh_size }, { hair_strand_lock_toon_side_frag_yrsh, hair_strand_lock_toon_side_frag_yrsh_size } },
            { &paint, { hair_head_toon_frag_yrsh, hair_head_toon_frag_yrsh_size }, { hair_scalp_toon_frag_yrsh, hair_scalp_toon_frag_yrsh_size }, { hair_strand_toon_frag_yrsh, hair_strand_toon_frag_yrsh_size },
              { hair_strand_toon_side_frag_yrsh, hair_strand_toon_side_frag_yrsh_size }, { hair_band_toon_frag_yrsh, hair_band_toon_frag_yrsh_size }, {}, {},
              { hair_strand_lock_paint_frag_yrsh, hair_strand_lock_paint_frag_yrsh_size }, { hair_strand_lock_paint_side_frag_yrsh, hair_strand_lock_paint_side_frag_yrsh_size } },
            { &paintDry, { hair_head_toon_frag_yrsh, hair_head_toon_frag_yrsh_size }, { hair_scalp_toon_frag_yrsh, hair_scalp_toon_frag_yrsh_size }, { hair_strand_toon_frag_yrsh, hair_strand_toon_frag_yrsh_size },
              { hair_strand_toon_side_frag_yrsh, hair_strand_toon_side_frag_yrsh_size }, { hair_band_toon_frag_yrsh, hair_band_toon_frag_yrsh_size }, {}, {},
              { hair_strand_lock_paint_dry_frag_yrsh, hair_strand_lock_paint_dry_frag_yrsh_size }, { hair_strand_lock_paint_dry_side_frag_yrsh, hair_strand_lock_paint_dry_side_frag_yrsh_size } },
            { &debug, {}, {}, { hair_strand_debug_frag_yrsh, hair_strand_debug_frag_yrsh_size }, { hair_strand_debug_side_frag_yrsh, hair_strand_debug_side_frag_yrsh_size }, {}, {}, {}, {}, {} },
        };
        for (const auto& l : looks) {
            const ShaderModuleCreationOptions* const from[HairMaterial::PART_COUNT] = { &l.head, &l.scalp, &l.strand, &l.strandSide, &l.band, &l.clump, &l.clumpSide, &l.lock, &l.lockSide };
            ShaderModule made[HairMaterial::PART_COUNT];
            HairMaterialOptions mo;
            const ShaderModule** const to[HairMaterial::PART_COUNT] = { &mo.head, &mo.scalp, &mo.strand, &mo.strandSide, &mo.band, &mo.clump, &mo.clumpSide, &mo.lock, &mo.lockSide };
            for (uint32_t i = 0; i < HairMaterial::PART_COUNT; ++i) {
                if (!from[i]->data) { continue; }
                made[i] = Graphics::createShaderModule(*from[i]);
                if (!made[i]) { YR_DEBUG_ALERT("HairBatch::create: 음영 셰이더", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                *to[i] = &made[i];
            }
            if (!l.to->create(mo)) { return false; }
        }
        pipelines.clear();
        idPipelines.clear();
        drawSim.reset();
        if (draws) {
            drawSim = makeUnique<HairDrawSim>();
            if (!drawSim->create()) { return false; }
        }
        ready = true;
        return true;
    }

    // ---- 머리 모양·머리 ---------------------------------------------------------------------------------

    bool HairBatch::pack(const HairGroom& groom, Style* out) {
        const uint32_t guides = uint32_t(groom.guides().size()), strands = uint32_t(groom.strands().size());
        // 두피뿐인 머리(HairGroom::plant)라도 다발 하나는 둠 — 묶음의 자리는 첫 다발의 차례에서 옮김(hair_center.comp). 가닥이 없어 그려지지 않음.
        const HairRoot none;
        const bool bare = groom.planted && groom.clumps().empty();
        const uint32_t clumps = bare ? 1 : uint32_t(groom.clumps().size());
        const uint32_t ties = uint32_t(groom.ties.size());
        if (!guides || (!strands && !bare) || !clumps || strands > MAX_GROUPS || ties > HairGroom::MAX_TIES) {
            YR_DEBUG_ALERT("HairBatch: 쓸 수 없는 머리 모양(기준 가닥, 가닥, 다발, 묶음)", guides, strands, clumps, ties);
            return false;
        }
        // 배치는 hair_data.glsl.
        const size_t clumpBytes = size_t(clumps) * sizeof(HairRoot), strandBytes = size_t(strands) * sizeof(HairRoot);
        Array<vec4> packed;
        packed.resize((clumpBytes + strandBytes) / sizeof(vec4) + size_t(guides) * POINTS + size_t(ties) * 2 + size_t(HairGroom::HEAD_CELLS) * HairGroom::HEAD_CELLS + size_t(strands) * POINTS);
        std::memcpy(packed.data(), bare ? &none : groom.clumps().data(), clumpBytes);
        if (strands) { std::memcpy(packed.data() + clumpBytes / sizeof(vec4), groom.strands().data(), strandBytes); }
        vec4* to = packed.data() + (clumpBytes + strandBytes) / sizeof(vec4);
        float spacing = 0.0f;
        for (const HairGuide& g : groom.guides()) {
            // 기르고 나서 묶음을 줄인 머리 모양이면 없는 묶음은 풀림.
            const uint32_t link = g.region > 0 && g.region <= ties ? g.region << 8 | HairGroom::TIE_NODE : g.laid << 16 | g.hung << 24;
            for (uint32_t k = 0; k < POINTS; ++k) { *to++ = vec4(g.points[k], g.shell[k]); }
            std::memcpy(&to[-int(POINTS)].w, &link, sizeof(link));
            float length = 0.0f;
            for (uint32_t k = 1; k < POINTS; ++k) { length += (g.points[k] - g.points[k - 1]).length(); }
            spacing = length / float(HairGuide::SEGMENTS) > spacing ? length / float(HairGuide::SEGMENTS) : spacing;
        }
        for (const HairTie& t : groom.ties) {
            *to++ = vec4(t.position, 0.0f);
            *to++ = vec4(t.axis.normal(), t.radius);
        }
        for (uint32_t y = 0; y < HairGroom::HEAD_CELLS; ++y) {
            for (uint32_t x = 0; x < HairGroom::HEAD_CELLS; ++x) { *to++ = vec4(groom.headNode(x, y), groom.headNode(x + 1, y), groom.headNode(x, y + 1), groom.headNode(x + 1, y + 1)); }
        }
        // 정지 자세의 벌어짐. 다발의 곡선은 가닥들이 함께 쓰므로 다발마다 한 번(가닥은 다발 차례로 놓임).
        struct Curve {
            vec3 points[POINTS], offset;   // offset = 섞은 기준 가닥의 뿌리에서 제 뿌리까지
            void blend(const HairGroom& g, const HairRoot& r) {
                vec3 sum[POINTS];
                float total = 0.0f;
                for (uint32_t k = 0; k < POINTS; ++k) { sum[k] = vec3(0.0f, 0.0f, 0.0f); }
                for (uint32_t i = 0; i < HairRoot::GUIDES; ++i) {
                    const float w = float(r.weight[i]);
                    if (w <= 0.0f) { continue; }
                    const HairGuide& from = g.guides()[r.guide[i]];
                    for (uint32_t k = 0; k < POINTS; ++k) { sum[k] += from.points[k] * w; }
                    total += w;
                }
                total = total > 1.0f ? total : 1.0f;
                offset = vec3(r.x, r.y, r.z) - sum[0] * (1.0f / total);
                // hair_build.glsl 의 looseOf.
                const uint32_t tied = r.tieNode;
                for (uint32_t k = 0; k < POINTS; ++k) {
                    constexpr float TIED = 0.22f;
                    const float loose = tied == 0 ? 1.0f : k < tied ? 1.0f + (TIED - 1.0f) * float(k) / float(tied) : TIED + 0.35f * float(k - tied) / float(HairGuide::SEGMENTS - tied);
                    points[k] = sum[k] * (1.0f / total) + offset * loose;
                }
            }
        };
        Curve center, own;
        uint32_t blended = ~0u;
        for (const HairRoot& r : groom.strands()) {
            if (r.first != blended) { center.blend(groom, groom.clumps()[r.first]); blended = r.first; }
            own.blend(groom, r);
            *to++ = vec4(own.offset, 0.0f);
            for (uint32_t k = 1; k < POINTS; ++k) { *to++ = vec4(own.points[k] - center.points[k], 0.0f); }
        }
        out->packed = std::move(packed);
        out->counts[0] = clumps; out->counts[1] = strands; out->counts[2] = guides; out->counts[3] = ties;
        out->clumpStep = strands / (clumps * MIN_CLUMP_STRANDS);
        if (out->clumpStep == 0) { out->clumpStep = 1; }
        out->radii = groom.headRadii;
        out->spacing = spacing;
        for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { out->hairline[i] = groom.hairline[i]; }
        return true;
    }

    uint32_t HairBatch::addStyle(const HairGroom& groom) {
        Style made;
        if (!pack(groom, &made)) { return NONE; }
        styles.pushBack(std::move(made));
        sourceDirty = true;
        return uint32_t(styles.size()) - 1;
    }

    bool HairBatch::setStyle(uint32_t style, const HairGroom& groom) {
        if (style >= styles.size()) { YR_DEBUG_ALERT("HairBatch::setStyle: 없는 머리 모양", style); return false; }
        Style made;
        if (!pack(groom, &made)) { return false; }
        // 뿌리들과 가닥마다의 벌어짐 사이(기준 가닥·묶음·겉면)가 그대로면 시뮬 상태도 맞음.
        Style& old = styles[style];
        const size_t from = (size_t(old.counts[0]) + old.counts[1]) * 3, to = (size_t(made.counts[0]) + made.counts[1]) * 3;
        const bool same = old.counts[2] == made.counts[2] && old.counts[3] == made.counts[3] && old.radii.x == made.radii.x && old.radii.y == made.radii.y &&
                          old.radii.z == made.radii.z &&
                          std::memcmp(old.packed.data() + from, made.packed.data() + to, (made.packed.size() - size_t(made.counts[1]) * POINTS - to) * sizeof(vec4)) == 0;
        old = std::move(made);
        sourceDirty = true;
        committed = false;
        for (Head& h : heads) {
            if (!h.used || h.style != style) { continue; }
            if (same) { h.dirty = true; }
            else { rest(&h); }
        }
        return true;
    }

    bool HairBatch::readClumps(uint32_t head, ReadbackCallback callback, void* user) {
        const Head* h = at(head, "readClumps");
        if (!h || !committed || h->slot == NONE) { return false; }
        const uint64_t clumps = styles[h->style].counts[0];
        if (drawSim) { return drawSim->readClumps(this, h->slot, uint32_t(clumps), callback, user); }
        if (!pointBuffer) { return false; }
        Graphics::readback(pointBuffer, uint64_t(h->slot) * pointCells * sizeof(vec4), clumps * POINTS * 2 * sizeof(vec4), callback, user);
        return true;
    }

    uint32_t HairBatch::addHead(uint32_t style) {
        if (style >= styles.size()) { YR_DEBUG_ALERT("HairBatch::addHead: 없는 머리 모양", style); return NONE; }
        uint32_t i = 0;
        while (i < heads.size() && heads[i].used) { ++i; }
        if (i == heads.size()) { heads.pushBack(Head()); }
        heads[i] = Head();
        heads[i].used = true;
        heads[i].style = style;
        rest(&heads[i]);
        return i;
    }

    void HairBatch::removeHead(uint32_t head) {
        Head* h = at(head, "removeHead");
        if (!h) { return; }
        if (h->slot != NONE) { slots[h->slot] = NONE; }
        *h = Head();
        committed = false;
    }

    void HairBatch::reserveHeads(uint32_t count) { reserved = count > reserved ? count : reserved; }

    HairBatch::Head* HairBatch::at(uint32_t head, const char* what) {
        if (head < heads.size() && heads[head].used) { return &heads[head]; }
        YR_DEBUG_ALERT("HairBatch: 없는 머리", what, head);
        return nullptr;
    }

    void HairBatch::rest(Head* h) {
        h->pending = 0.0f;
        h->resetPending = true;
        h->dirty = true;
    }

    void HairBatch::setShape(uint32_t head, const HairShape& shape) {
        Head* h = at(head, "setShape");
        if (!h || shape == h->shape) { return; }
        h->shape = shape;
        h->dirty = true;
    }

    void HairBatch::setMotion(uint32_t head, const HairMotion& motion) {
        Head* h = at(head, "setMotion");
        if (!h) { return; }
        if (!(motion.step > 0.0f)) { YR_DEBUG_ALERT("HairBatch::setMotion: 단계 길이", motion.step); return; }
        h->motion = motion;
    }

    void HairBatch::setLimits(uint32_t head, const HairLimit* limits, uint32_t count) {
        Head* h = at(head, "setLimits");
        if (!h) { return; }
        if (count > MAX_LIMITS) { YR_DEBUG_ALERT("HairBatch::setLimits: 너무 많음", count); return; }
        for (uint32_t i = 0; i < count; ++i) {
            const HairLimit& l = limits[i];
            if (!(l.radii.x > 0.0f && l.radii.y > 0.0f && l.radii.z > 0.0f) || (l.kind == HairLimit::Kind::KEEP_IN && i > 0)) {
                YR_DEBUG_ALERT("HairBatch::setLimits: 반지름이 틀리거나 KEEP_IN 이 맨 앞이 아님", i);
                return;
            }
            if (l.kind == HairLimit::Kind::KEEP_IN && h->coverCount > 0) { YR_DEBUG_ALERT("HairBatch::setLimits: 덮개가 있는 머리에 KEEP_IN", head); return; }
        }
        bool same = count == h->limitCount;
        // 수나 꼴이 바뀌면 앞의 것과 이을 수 없음.
        if (!same) { h->simLimitCount = 0; }
        for (uint32_t i = 0; i < count; ++i) {
            if (i < h->limitCount && (limits[i].kind != h->limits[i].kind || limits[i].onHead != h->limits[i].onHead)) { h->simLimitCount = 0; }
            same = same && limits[i] == h->limits[i];
            h->limits[i] = limits[i];
        }
        h->limitCount = count;
        h->dirty = h->dirty || !same;
    }

    uint32_t HairBatch::addCover(const HairCover& c) {
        const uint32_t row = c.rowBytes ? c.rowBytes : c.width * c.pixelBytes;
        const float across = c.right.dot(c.right), along = c.up.dot(c.up);
        if (!c.mask || !c.width || !c.height || c.width > 8192 || c.height > 8192 || !c.pixelBytes || row < (c.width - 1) * c.pixelBytes + 1 || !(across > 0.0f) || !(along > 0.0f)) {
            YR_DEBUG_ALERT("HairBatch::addCover: 마스크·크기·축", c.width, c.height, across, along);
            return NONE;
        }
        Cover made;
        made.width = c.width;
        made.height = c.height;
        made.packed.resize((size_t(c.width) * c.height + 127) / 128);
        Array<uint32_t> bits;
        bits.resize(made.packed.size() * 4);
        for (uint32_t& b : bits) { b = 0; }
        for (uint32_t y = 0; y < c.height; ++y) {
            for (uint32_t x = 0; x < c.width; ++x) {
                const uint32_t bit = y * c.width + x;
                if (c.mask[size_t(y) * row + size_t(x) * c.pixelBytes] >= c.threshold) { bits[bit / 32] |= 1u << (bit % 32); }
            }
        }
        std::memcpy(made.packed.data(), bits.data(), bits.size() * sizeof(uint32_t));
        const vec3 u = c.right * (0.5f / across), v = c.up * (-0.5f / along);
        made.u = vec4(u, 0.5f - u.dot(c.center));
        made.v = vec4(v, 0.5f - v.dot(c.center));
        covers.pushBack(std::move(made));
        sourceDirty = true;
        committed = false;
        return uint32_t(covers.size()) - 1;
    }

    void HairBatch::setCovers(uint32_t head, const uint32_t* list, uint32_t count) {
        Head* h = at(head, "setCovers");
        if (!h) { return; }
        bool same = count == h->coverCount;
        if (count > MAX_COVERS || (count > 0 && h->limitCount > 0 && h->limits[0].kind == HairLimit::Kind::KEEP_IN)) {
            YR_DEBUG_ALERT("HairBatch::setCovers: 너무 많거나 KEEP_IN 제한이 있음", count);
            return;
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (list[i] >= covers.size()) { YR_DEBUG_ALERT("HairBatch::setCovers: 없는 덮개", list[i]); return; }
            same = same && list[i] == h->covers[i];
        }
        if (same) { return; }
        for (uint32_t i = 0; i < count; ++i) { h->covers[i] = list[i]; }
        h->coverCount = count;
        h->judgePending = true;
        h->dirty = true;
    }

    uint32_t HairBatch::coversOver(const Head& h, const vec3& p) const {
        uint32_t over = 0;
        for (uint32_t i = 0; i < h.coverCount; ++i) {
            // hair_data.glsl 의 coverAt 과 같은 식.
            const Cover& c = covers[h.covers[i]];
            const float x = c.u.dot(vec4(p, 1.0f)), y = c.v.dot(vec4(p, 1.0f));
            if (!(x >= 0.0f && y >= 0.0f && x < 1.0f && y < 1.0f)) { continue; }
            uint32_t column = uint32_t(x * float(c.width)), row = uint32_t(y * float(c.height));
            column = column < c.width ? column : c.width - 1;
            row = row < c.height ? row : c.height - 1;
            const uint32_t bit = row * c.width + column;
            uint32_t word = 0;
            std::memcpy(&word, reinterpret_cast<const char*>(c.packed.data()) + bit / 32 * sizeof(word), sizeof(word));
            if (word >> (bit % 32) & 1u) { over |= 1u << i; }
        }
        return over;
    }

    HairBatch::LimitData HairBatch::place(const Head& h, const HairLimit& l) {
        const quat toHead = h.rotation.conjugate(), turn = l.onHead ? l.rotation : toHead * l.rotation;
        const vec3 c = l.onHead ? l.position : toHead.rotate(l.position - h.position);
        const vec3 x = turn.rotate(vec3(1.0f / l.radii.x, 0.0f, 0.0f)), y = turn.rotate(vec3(0.0f, 1.0f / l.radii.y, 0.0f)), z = turn.rotate(vec3(0.0f, 0.0f, 1.0f / l.radii.z));
        return { { vec4(x, -x.dot(c)), vec4(y, -y.dot(c)), vec4(z, -z.dot(c)) }, vec4(c, l.cut) };
    }

    void HairBatch::setHeadPose(uint32_t head, const vec3& position, const quat& rotation) {
        Head* h = at(head, "setHeadPose");
        if (!h) { return; }
        h->position = position;
        h->rotation = rotation;
    }

    void HairBatch::advance(uint32_t head, float seconds) {
        Head* h = at(head, "advance");
        if (!h || !(seconds > 0.0f)) { return; }
        const float longest = h->motion.step * float(MAX_SIM_STEPS);
        h->pending = h->pending + seconds < longest ? h->pending + seconds : longest;
        h->dirty = true;
    }

    void HairBatch::resetMotion(uint32_t head) {
        Head* h = at(head, "resetMotion");
        if (h) { rest(h); }
    }

    void HairBatch::show(uint32_t head, const HairView& view, uint32_t group) {
        Head* h = at(head, "show");
        if (!h) { return; }
        h->view = view;
        if (view.material && !view.material->isCreated()) {
            YR_DEBUG_ALERT("HairBatch::show: create 전의 머티리얼이라 엔진의 음영으로 그림", head);
            h->view.material = nullptr;
        }
        h->group = group;
        h->shown = true;
    }

    // ---- 프레임 -----------------------------------------------------------------------------------------

    bool HairBatch::commit() {
        committed = false;
        if (!ready) { YR_DEBUG_ALERT("HairBatch::commit: create 전"); return false; }
        running.clear();
        groups.clear();
        builds = buildStrands = buildClumps = 0;
        // 그린다는 표시는 이 commit 의 것. 어디서 실패하든 다음 프레임으로 넘기지 않음.
        Array<uint32_t> shown;
        Array<HairMaterial*> materials;
        for (uint32_t i = 0; i < heads.size(); ++i) {
            if (!heads[i].shown) { continue; }
            Head& h = heads[i];
            HairMaterial* const m = h.view.mode != HairViewMode::SHADED ? &debug : h.view.material ? h.view.material : h.view.paint.enabled ? h.view.paint.dry > 0.0f ? &paintDry : &paint : h.view.toon.enabled ? &toon : &plain;
            uint32_t look = 0;
            while (look < materials.size() && materials[look] != m) { ++look; }
            if (look == materials.size()) { materials.pushBack(m); }
            // 다발 띠의 결. 결의 한 칸(hair_clump_vert.glsl 의 0.02)이 픽셀만 해지면 hair_strand_surface.glsl 이 이미 지우므로, 조각마다 깊이를 쓰는 셰이더를 안 씀.
            h.grain = h.view.form == HairForm::CLUMPS && m->shaders[HairMaterial::CLUMP];
            const float away = h.view.forward.dot(h.position - h.view.eye);
            if (h.grain && h.view.targetHeight > 0.0f && away > h.view.nearPlane) {
                h.grain = styles[h.style].radii.x * 0.01f * h.view.targetHeight / (away * h.view.tanY) > GRAIN_PIXELS;
            }
            h.order = look * 8 + uint32_t(h.view.form) + (h.grain ? 4 : 0);
            // 무리끼리, 그 안에서는 머티리얼과 꼴끼리 이어지게 끼워 넣음.
            shown.pushBack(i);
            for (size_t k = shown.size() - 1; k > 0; --k) {
                const Head& before = heads[shown[k - 1]];
                if (before.group < h.group || (before.group == h.group && before.order <= h.order)) { break; }
                shown[k] = shown[k - 1];
                shown[k - 1] = i;
            }
        }
        const auto failed = [&](const char* what) {
            YR_DEBUG_ALERT("HairBatch::commit", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            for (uint32_t i : shown) { heads[i].shown = false; }
            return false;
        };
        if (styles.empty() || heads.empty()) { committed = true; return true; }

        ShaderResourceSetCreationOptions so;
        const StorageBuffer* one[1] = {};
        so.storageBuffers = one;
        so.storageBufferCount = 1;
        StorageBufferCreationOptions bo;

        // 원본: 머리 모양 전부를 한 버퍼에.
        Array<vec4> all;
        if (sourceDirty) {
            size_t cells = 0;
            for (const Style& s : styles) { cells += s.packed.size(); }
            for (const Cover& c : covers) { cells += c.packed.size(); }
            all.resize(cells);
            cells = 0;
            for (Style& s : styles) {
                s.cell = uint32_t(cells);
                std::memcpy(all.data() + cells, s.packed.data(), s.packed.size() * sizeof(vec4));
                cells += s.packed.size();
            }
            for (Cover& c : covers) {
                c.cell = uint32_t(cells);
                std::memcpy(all.data() + cells, c.packed.data(), c.packed.size() * sizeof(vec4));
                cells += c.packed.size();
            }
            if (drawSim) {
                if (!drawSim->setSource(all.data(), uint32_t(all.size()))) { return failed("원본 텍스처"); }
                drawHeadSet = drawSet = ShaderResourceSet();
                sourceDirty = false;
            }
        }
        if (sourceDirty) {
            bo.size = uint32_t(all.size() * sizeof(vec4));
            bo.initialData = all.data();
            // 칸 하나짜리 동적 버퍼: 그리기에서 가닥 점과 한 세트에 두려는 것(정적·동적 하나씩만 됨).
            bo.dynamic = true;
            StorageBuffer made = Graphics::createStorageBuffer(bo);
            bo.dynamic = false;
            if (!made) { return failed("원본 버퍼"); }
            one[0] = &made;
            so.storageBuffers = nullptr;
            so.storageBufferCount = 0;
            so.dynamicStorageBuffers = one;
            so.dynamicStorageBufferCount = 1;
            so.set = 0;
            so.shader = &strandShader;
            ShaderResourceSet compute = Graphics::createShaderResourceSet(so);
            so.shader = &headVertex;
            ShaderResourceSet drawing = Graphics::createShaderResourceSet(so);
            so.dynamicStorageBuffers = nullptr;
            so.dynamicStorageBufferCount = 0;
            so.storageBuffers = one;
            so.storageBufferCount = 1;
            if (!compute || !drawing) { return failed("원본 세트"); }
            sourceSet = std::move(compute);
            drawHeadSet = std::move(drawing);
            sourceBuffer = std::move(made);
            drawSet = ShaderResourceSet();
            sourceDirty = false;
        }

        // 다발 띠뿐이면 펴는 가닥만큼만 잡음. 가닥으로 그리는 머리가 있으면 가까이 왔을 때 다 펴므로 전부 — 그때마다 새로 만들지 않게.
        bool strandForm = false;
        for (uint32_t i : shown) { strandForm = strandForm || heads[i].view.form == HairForm::STRANDS; }
        uint32_t simNeed = 0, pointNeed = 0, strandNeed = 0;
        for (const Style& s : styles) {
            const uint32_t step = strandForm ? 1 : s.clumpStep, built = (s.counts[1] + step - 1) / step;
            strandNeed = built > strandNeed ? built : strandNeed;
            const uint32_t sim = s.counts[2] * POINTS * 2 + s.counts[3], points = (s.counts[0] + built) * POINTS * 2 + s.counts[3];
            simNeed = sim > simNeed ? sim : simNeed;
            pointNeed = points > pointNeed ? points : pointNeed;
        }
        bo.initialData = nullptr;
        const uint32_t headCount = uint32_t(heads.size()) > reserved ? uint32_t(heads.size()) : reserved;
        if (headCount > MAX_GROUPS) { return failed("머리 수"); }
        if (headCount > headCapacity && drawSim) { headCapacity = headCount > headCapacity * 2 ? headCount : headCapacity * 2; }
        else if (headCount > headCapacity) {
            // 두 배씩이라 하나씩 더해도 새로 만드는 일이 드묾.
            const uint32_t capacity = headCount > headCapacity * 2 ? headCount : headCapacity * 2;
            bo.size = capacity * uint32_t(sizeof(HeadData));
            bo.fixed = false;
            bo.writable = false;
            StorageBuffer made = Graphics::createStorageBuffer(bo);
            if (!made) { return failed("머리 버퍼"); }
            one[0] = &made;
            so.shader = &strandShader;
            so.set = 1;
            ShaderResourceSet set = Graphics::createShaderResourceSet(so);
            if (!set) { return failed("머리 세트"); }
            headBuffer = std::move(made);
            headSet = std::move(set);
            headCapacity = capacity;
        }
        bo.fixed = true;
        bo.writable = true;
        if (!drawSim && (headCapacity > simCapacity || simNeed > simCells)) {
            const uint64_t bytes = uint64_t(headCapacity) * simNeed * 16;
            if (bytes > 0xFFFFFFFFull) { return failed("시뮬 버퍼 크기"); }
            bo.size = uint32_t(bytes);
            StorageBuffer made = Graphics::createStorageBuffer(bo);
            if (!made) { return failed("시뮬 버퍼"); }
            one[0] = &made;
            so.set = 2;
            so.shader = &simShader;
            ShaderResourceSet write = Graphics::createShaderResourceSet(so);
            so.shader = &strandShader;
            ShaderResourceSet read = Graphics::createShaderResourceSet(so);
            if (!write || !read) { return failed("시뮬 세트"); }
            simSet = std::move(write);
            simReadSet = std::move(read);
            simCapacity = headCapacity;
            simCells = simNeed;
            for (Head& h : heads) { if (h.used) { rest(&h); } }
        }
        if (drawSim) {
            uint32_t clumps = 0, guides = 0;
            for (const Style& s : styles) {
                clumps = s.counts[0] > clumps ? s.counts[0] : clumps;
                guides = s.counts[2] > guides ? s.counts[2] : guides;
            }
            bool remade = false;
            if (!drawSim->reserve(headCapacity, guides, sizeof(HeadData) / 16, &remade)) { return failed("그리기 시뮬"); }
            if (remade) {
                for (Head& h : heads) { if (h.used) { rest(&h); } }
                drawSet = ShaderResourceSet();   // 묶음 자리
            }
            if (uint32_t(shown.size()) > pointCapacity) { pointCapacity = uint32_t(shown.size()); }
            if (!drawSim->reservePoints(pointCapacity, clumps, strandNeed, &remade)) { return failed("가닥 점 텍스처"); }
            if (remade) {
                while (slots.size() < pointCapacity) { slots.pushBack(uint32_t(NONE)); }
                for (Head& h : heads) { h.dirty = h.dirty || h.slot != NONE; }
                drawSet = ShaderResourceSet();
            }
            if (!drawSet && pointCapacity > 0) {
                Texture from[HairDrawSim::DRAW_TEXTURES];
                const Texture* list[HairDrawSim::DRAW_TEXTURES];
                drawSim->drawTextures(from);
                for (uint32_t i = 0; i < HairDrawSim::DRAW_TEXTURES; ++i) { list[i] = &from[i]; }
                ShaderResourceSetCreationOptions to;
                to.shader = &strandVertex;
                to.textures = list;
                to.textureCount = HairDrawSim::DRAW_TEXTURES;
                drawSet = Graphics::createShaderResourceSet(to);
                to.shader = &headVertex;
                to.textureCount = 1;
                drawHeadSet = Graphics::createShaderResourceSet(to);
                if (!drawSet || !drawHeadSet) { return failed("그리기 세트"); }
            }
        }
        if (!drawSim && (uint32_t(shown.size()) > pointCapacity || pointNeed > pointCells)) {
            const uint32_t capacity = uint32_t(shown.size()) > pointCapacity ? uint32_t(shown.size()) : pointCapacity;
            const uint64_t bytes = uint64_t(capacity) * pointNeed * 16;
            if (bytes > 0xFFFFFFFFull) { return failed("가닥 점 버퍼 크기"); }
            if (capacity > 0) {
                bo.size = uint32_t(bytes);
                StorageBuffer made = Graphics::createStorageBuffer(bo);
                if (!made) { return failed("가닥 점 버퍼"); }
                one[0] = &made;
                so.set = 3;
                so.shader = &strandShader;
                ShaderResourceSet write = Graphics::createShaderResourceSet(so);
                if (!write) { return failed("가닥 점 세트"); }
                while (slots.size() < capacity) { slots.pushBack(uint32_t(NONE)); }
                pointSet = std::move(write);
                pointBuffer = std::move(made);
                drawSet = ShaderResourceSet();
                pointCapacity = capacity;
                pointCells = pointNeed;
                for (Head& h : heads) { h.dirty = h.dirty || h.slot != NONE; }
            }
        }

        if (!drawSet && pointBuffer) {
            const StorageBuffer* const dynamic[1] = { &sourceBuffer };
            one[0] = &pointBuffer;
            so.set = 0;
            so.shader = &strandVertex;
            so.dynamicStorageBuffers = dynamic;
            so.dynamicStorageBufferCount = 1;
            drawSet = Graphics::createShaderResourceSet(so);
            so.dynamicStorageBuffers = nullptr;
            so.dynamicStorageBufferCount = 0;
            if (!drawSet) { return failed("그리기 세트"); }
        }

        // 가닥 점 칸: 쓰던 머리는 그대로, 새 머리는 이번에 안 그리는 머리의 칸을 넘겨받음.
        uint32_t next = 0;
        for (uint32_t i : shown) {
            Head& h = heads[i];
            if (h.slot != NONE) { continue; }
            while (slots[next] != NONE && heads[slots[next]].shown) { ++next; }
            if (slots[next] != NONE) { heads[slots[next]].slot = NONE; }
            slots[next] = i;
            h.slot = next;
            h.dirty = true;
        }

        // 도는 머리: 가닥도 펼 것을 앞에.
        for (uint32_t i : shown) {
            Head& h = heads[i];
            const Style& s = styles[h.style];
            uint32_t strandStep = 1;
            const float depth = h.view.forward.dot(h.position - h.view.eye);
            if (h.view.targetHeight > 0.0f && depth > h.view.nearPlane && h.shape.strandWidth > 0.0f) {
                const float pixels = h.shape.strandWidth * h.view.targetHeight / (depth * h.view.tanY);   // 가닥 하나의 폭
                const uint32_t most = s.counts[1] / (s.counts[0] * MIN_CLUMP_STRANDS);
                while (strandStep < most && pixels * float(strandStep + 1) <= h.view.strandPixels) { ++strandStep; }
            }
            // 다발 띠는 굵기를 잴 몇 가닥이면 됨.
            if (h.view.form != HairForm::STRANDS) { strandStep = s.clumpStep; }
            if (strandStep != h.strandStep) { h.strandStep = strandStep; h.dirty = true; }
            if (!h.dirty) { continue; }
            running.pushBack(i);
            buildClumps = s.counts[0] > buildClumps ? s.counts[0] : buildClumps;
            const uint32_t strands = (s.counts[1] + strandStep - 1) / strandStep;
            buildStrands = strands > buildStrands ? strands : buildStrands;
        }
        builds = uint32_t(running.size());
        for (uint32_t i = 0; i < heads.size(); ++i) {
            const Head& h = heads[i];
            if (h.used && (h.resetPending || h.judgePending || h.pending > 0.0f) && !(h.shown && h.dirty)) { running.pushBack(i); }
        }

        Array<HeadData> data;
        data.resize(running.size());
        for (uint32_t n = 0; n < running.size(); ++n) {
            Head& h = heads[running[n]];
            const Style& s = styles[h.style];
            HeadData& d = data[n];
            d = HeadData();
            for (uint32_t k = 0; k < 4; ++k) { d.counts[k] = s.counts[k]; }
            d.cells[0] = s.cell;
            d.cells[1] = running[n] * simCells;
            d.cells[2] = h.slot == NONE ? 0 : drawSim ? drawSim->rowsOf(h.slot) : h.slot * pointCells;
            d.cells[3] = h.coverCount;
            for (uint32_t i = 0; i < h.coverCount; ++i) {
                const Cover& c = covers[h.covers[i]];
                d.covers[i] = { c.u, c.v, { c.cell, c.width, c.height, 0 } };
            }
            d.run[1] = (h.resetPending ? 1u : 0u) | (h.coverCount > 0 && (h.resetPending || h.judgePending) ? 2u : 0u);
            d.run[2] = h.strandStep;
            d.radii = vec4(s.radii, 1.01f);
            // 당김·굽힘은 마디마다의 것이라 같은 세기라도 마디가 적으면 뻣뻣해짐. 마디 40 에서 맞춘 값을 옮겨 씀(한 방향으로 당기는 것은 마디 수에,
            // 앞 마디에서 쌓이는 굽힘은 그 제곱에 비례).
            constexpr float NODES = float(HairGuide::SEGMENTS) / 40.0f;
            d.hold = vec4(h.motion.hold * NODES, h.motion.gust, h.motion.bend * NODES * NODES, h.motion.follow);
            d.shape = vec4(h.shape.clump, h.shape.clumpPower, h.shape.splay, h.shape.strandWidth);
            d.merge = vec4(h.shape.merge, h.shape.mergeLow, h.shape.mergeHigh, h.shape.mergeWidth);
            d.vary = vec4(h.shape.clumpLengthVary, h.shape.strandLengthVary, 0.0f, 0.0f);
            // 모자 안은 모자가 그대로인 동안 다시 계산하지 않음(hair_sim.glsl).
            bool settled = false;
            if (h.limitCount > 0) {
                const LimitData hat = place(h, h.limits[0]);
                settled = h.hatSettled && !h.resetPending && h.simLimitCount > 0 && std::memcmp(&hat, &h.simLimits[0], sizeof(hat)) == 0;
                d.run[3] = (settled ? 0x200u : 0u) | h.limitCount | (h.limits[0].kind == HairLimit::Kind::KEEP_IN ? 0x100u : 0u);
                for (uint32_t i = 0; i < h.limitCount; ++i) {
                    const LimitData now = place(h, h.limits[i]);
                    std::memcpy(d.limits[1][i], &now, sizeof(now));
                    const LimitData& from = h.simLimitCount > 0 && !h.resetPending ? h.simLimits[i] : now;
                    std::memcpy(d.limits[0][i], &from, sizeof(from));
                    // 행은 축 / 반지름. 밀어내는 면은 조금 바깥이고(hair_limit.glsl 의 OUT_SCALE), 섞은 행은 짧아져 도형이 조금 커지므로 넉넉히.
                    float shortest = 1.0e30f;
                    for (const vec4* r : { &now.row[0], &now.row[1], &now.row[2], &from.row[0], &from.row[1], &from.row[2] }) {
                        const float square = r->x * r->x + r->y * r->y + r->z * r->z;
                        shortest = square < shortest ? square : shortest;
                    }
                    const vec3 a(from.center.x, from.center.y, from.center.z), b(now.center.x, now.center.y, now.center.z);
                    const float radius = 1.1f / std::sqrt(shortest) + 0.5f * (b - a).length();
                    d.reach[i] = vec4((a + b) * 0.5f, radius * radius);
                }
            }
            h.nextWindTime = h.windTime;
            h.hatSettles = settled;
            if (!(h.pending > 0.0f)) { continue; }
            h.hatSettles = h.limitCount > 0 && h.limits[0].kind == HairLimit::Kind::KEEP_IN;
            Head::Pace pace = h.resetPending ? Head::Pace() : h.pace;
            if (!(pace.frame > 0.0f)) { pace.frame = h.pending; }
            else {
                const float late = pace.late + h.pending - pace.frame;
                pace.since = late * pace.late > 0.0f ? pace.since + 1 : 1;
                pace.late = late;
                // 흔들림은 서로 지워지므로, 이만큼 쌓였으면 빠르기가 다른 것. 많이 다를 때만 쌓이는 동안의 평균으로 바꾸고, 조금이면 쌓인 것을 버림
                // (그만큼 느리거나 빠르게 흔들릴 뿐이고, 바꾸면 머리가 멈춰 선 자리가 옮겨짐).
                if (std::fabs(late) > 0.5f * pace.frame) {
                    const float off = late / float(pace.since);
                    if (std::fabs(off) > 0.1f * pace.frame) { pace.frame += off; }
                    pace.late = 0.0f;
                }
            }
            // 단계 수가 경계에서 오락가락하지 않게, 쓰던 수가 아직 맞으면 그대로.
            const float wanted = pace.frame / h.motion.step;
            if (pace.step != h.motion.step || wanted > float(pace.steps) + 0.15f || wanted <= float(pace.steps) - 1.0f) {
                pace.steps = uint32_t(std::ceil(wanted - 0.15f));
                pace.steps = pace.steps < 1 ? 1 : pace.steps > MAX_SIM_STEPS ? MAX_SIM_STEPS : pace.steps;
                pace.step = h.motion.step;
            }
            h.nextPace = pace;
            const uint32_t steps = pace.steps;
            d.run[0] = steps;
            const float dt = pace.frame / float(steps);
            // 정지 자세로 되돌리는 프레임이면 머리는 이미 거기 있던 것.
            const vec3 startPosition = h.resetPending ? h.position : h.simPosition;
            const quat startRotation = h.resetPending ? h.rotation : h.simRotation;
            vec3 fromPosition = startPosition;
            quat fromRotation = startRotation;
            for (uint32_t i = 0; i < steps; ++i) {
                const float t = float(i + 1) / float(steps);
                const vec3 position = startPosition + (h.position - startPosition) * t;
                const quat rotation = slerp(startRotation, h.rotation, t), toHead = rotation.conjugate();
                // 앞 단계의 머리 좌표 → 이번 머리 좌표.
                const quat turn = slerp(quat(), toHead * fromRotation, h.motion.inertia);
                const vec3 shift = toHead.rotate(fromPosition - position) * h.motion.inertia;
                const vec3 x = turn.rotate(vec3(1.0f, 0.0f, 0.0f)), y = turn.rotate(vec3(0.0f, 1.0f, 0.0f)), z = turn.rotate(vec3(0.0f, 0.0f, 1.0f));
                d.steps[i].move[0] = vec4(x.x, y.x, z.x, shift.x);
                d.steps[i].move[1] = vec4(x.y, y.y, z.y, shift.y);
                d.steps[i].move[2] = vec4(x.z, y.z, z.z, shift.z);
                d.steps[i].gravity = vec4(toHead.rotate(h.motion.gravity), dt);
                d.steps[i].wind = vec4(toHead.rotate(h.motion.wind), 1.0f - std::exp(-h.motion.drag * dt));
                h.nextWindTime = std::fmod(h.nextWindTime + dt, WIND_PERIOD);
                d.steps[i].time = vec4(h.nextWindTime, 0.0f, 0.0f, 0.0f);
                fromPosition = position;
                fromRotation = rotation;
            }
        }
        if (!drawSim && !running.empty() && !headBuffer.update(data.data(), 0, 0, uint32_t(data.size() * sizeof(HeadData)))) { return failed("머리 값 올리기"); }
        if (drawSim) {
            HairDrawSim::Work work;
            for (uint32_t n = 0; n < running.size(); ++n) {
                work.steps = data[n].run[0] > work.steps ? data[n].run[0] : work.steps;
                work.moves = work.moves || data[n].run[0] > 0 || data[n].run[1] != 0;
                work.judges = work.judges || (data[n].run[1] & 2u) != 0;
                const Head& h = heads[running[n]];
                const bool pushed = h.limitCount > 1 || (h.limitCount == 1 && h.limits[0].kind == HairLimit::Kind::KEEP_OUT);
                if (data[n].run[0] > 0 && pushed) { work.limits = HairDrawSim::Limits::PUSH; }
                else if (data[n].run[0] > 0 && h.limitCount > 0 && work.limits == HairDrawSim::Limits::NONE) { work.limits = HairDrawSim::Limits::HAT; }
                work.buildLimits = work.buildLimits || (n < builds && h.limitCount > 0);
                work.buildCovers = work.buildCovers || (n < builds && h.coverCount > 0);
            }
            work.builds = builds;
            work.all = builds == pointCapacity;
            if (!work.moves && builds == 0) { drawSim->idle(this); }
            else {
                // 줄은 머리 번호 순서. 돌지 않는 머리도 묶음 자리를 다시 모으므로 어디를 읽을지는 알아야 함.
                Array<HeadData> rows;
                rows.resize(heads.size());
                for (uint32_t i = 0; i < heads.size(); ++i) {
                    rows[i] = HeadData();
                    if (!heads[i].used) { continue; }
                    const Style& s = styles[heads[i].style];
                    for (uint32_t k = 0; k < 4; ++k) { rows[i].counts[k] = s.counts[k]; }
                    rows[i].cells[0] = s.cell;
                    work.ties = work.ties || s.counts[3] > 0;
                }
                for (uint32_t n = 0; n < running.size(); ++n) { rows[running[n]] = data[n]; }
                const uint32_t guides = drawSim->guides();
                for (HeadData& r : rows) { std::memcpy(&r.vary.w, &guides, sizeof(guides)); }        // 상태에서 머리마다의 칸 수
                for (uint32_t n = 0; n < builds; ++n) { std::memcpy(&rows[n].vary.z, &running[n], sizeof(uint32_t)); }   // n 번째로 펼 머리
                if (!drawSim->commit(this, this, rows.data(), uint32_t(rows.size()), work)) { return failed("그리기 시뮬의 할 일"); }
            }
        }

        if (shown.size() > viewCapacity) {
            TextureCreationOptions to;
            to.format = TextureFormat::RGBA32_UINT;
            to.width = sizeof(ViewData) / 16;
            to.height = uint32_t(shown.size());
            to.updatable = true;
            Texture made = Graphics::createTexture(to);
            if (!made) { return failed("보기 텍스처"); }
            const Texture* list[1] = { &made };
            ShaderResourceSetCreationOptions with;
            with.shader = &strandVertex;
            with.set = 1;
            with.textures = list;
            with.textureCount = 1;
            ShaderResourceSet set = Graphics::createShaderResourceSet(with);
            if (!set) { return failed("보기 세트"); }
            viewTexture = std::move(made);
            viewSet = std::move(set);
            viewCapacity = uint32_t(shown.size());
        }
        Array<ViewData> views;
        views.resize(shown.size());
        for (uint32_t n = 0; n < shown.size(); ++n) {
            const Head& h = heads[shown[n]];
            const Style& s = styles[h.style];
            const HairView& v = h.view;
            // 헤어는 머리 좌표에 있으므로 보기를 머리 좌표로 옮겨 넘깁니다(그림은 같음).
            const quat toHead = h.rotation.conjugate();
            const vec3 eye = toHead.rotate(v.eye - h.position), forward = toHead.rotate(v.forward), right = toHead.rotate(v.right), up = toHead.rotate(v.up);
            const vec3 light = toHead.rotate(v.light);
            if (groups.empty() || groups[groups.size() - 1].id != h.group || groups[groups.size() - 1].material != materials[h.order / 8] || groups[groups.size() - 1].form != v.form || groups[groups.size() - 1].grain != h.grain) {
                Group g;
                g.id = h.group;
                g.material = materials[h.order / 8];
                g.form = v.form;
                g.grain = h.grain;
                g.first = n;
                groups.pushBack(g);
            }
            Group& g = groups[groups.size() - 1];
            ++g.count;
            const uint32_t strands = v.form != HairForm::STRANDS ? s.counts[0] : (s.counts[1] + h.strandStep - 1) / h.strandStep;
            g.strands = strands > g.strands ? strands : g.strands;
            g.ties = s.counts[3] > g.ties ? s.counts[3] : g.ties;
            // 눈에서 머리 한가운데까지의 깊이로 잼.
            const float depth = v.forward.dot(h.position - v.eye);
            const float detail = v.segmentPixels > 0.0f ? s.spacing * 0.5f / ((depth > v.nearPlane ? depth : v.nearPlane) * v.tanY * v.segmentPixels) : 1.0f;
            g.detail = detail > g.detail ? detail : g.detail;
            g.head = g.head || (v.drawHead && !v.scalpOnly);
            g.scalp = g.scalp || (v.drawHead && v.scalpOnly);
            g.strand = g.strand || v.drawStrands;
            const bool shell = v.outline == HairOutline::SHELL && v.outlineWidth > 0.0f;
            g.shell = g.shell || (shell && v.drawStrands);
            const auto pick = [](const vec3& given, const vec3& automatic) { return given.x < 0.0f ? automatic : given; };
            const vec3 white(1.0f, 1.0f, 1.0f);
            const vec3 toonShadow = pick(v.toon.shadow, vec3(v.hairColor.x * 0.52f, v.hairColor.y * 0.46f, v.hairColor.z * 0.62f));
            const vec3 toonLight = pick(v.toon.light, v.hairColor * 1.22f + white * 0.02f);
            const vec3 toonGloss = pick(v.toon.gloss, v.hairColor * 1.55f + white * 0.10f);
            const vec3 line = outlineColor(v);
            g.limit = g.limit || (v.drawLimits != 0 && h.limitCount > 0);
            g.limits = h.limitCount > g.limits ? h.limitCount : g.limits;
            g.band = g.band || (v.drawStrands && v.drawBands && s.counts[3] > 0);
            uint32_t tieCovers = 0;
            for (uint32_t i = 0; h.coverCount > 0 && i < s.counts[3]; ++i) {
                const vec4& tie = s.packed[(size_t(s.counts[0]) + s.counts[1]) * 3 + size_t(s.counts[2]) * POINTS + size_t(i) * 2];   // hair_data.glsl 의 tieCell
                tieCovers |= coversOver(h, vec3(tie.x, tie.y, tie.z)) << (i * 4);
            }
            views[n] = { { s.counts[0], s.counts[1], s.counts[2], s.counts[3] }, { s.cell, shown[n], drawSim ? drawSim->rowsOf(h.slot) : h.slot * pointCells, tieCovers },
                         { v.drawHead ? v.scalpOnly ? 2u : 1u : 0u, v.drawStrands ? 1u : 0u, v.drawStrands && v.drawBands ? 1u : 0u, h.strandStep }, {
                { eye.x, eye.y, eye.z, v.shiftX },
                { forward.x, forward.y, forward.z, v.tanY },
                { right.x, right.y, right.z, v.tanX },
                { up.x, up.y, up.z, v.nearPlane },
                { light.x, light.y, light.z, v.ambient },
                { s.radii.x, s.radii.y, s.radii.z, h.shape.strandWidth * float(h.strandStep) },
                { s.hairline[0], s.hairline[1], s.hairline[2], s.hairline[3] },
                { s.hairline[4], s.hairline[5], s.hairline[6], s.hairline[7] },
                { v.hairColor.x, v.hairColor.y, v.hairColor.z, v.clumpTone },
                { v.skinColor.x, v.skinColor.y, v.skinColor.z, v.form != HairForm::STRANDS ? v.strandTone : v.strandTone / std::sqrt(float(h.strandStep)) },   // 띠의 결은 줄인 가닥의 평균이 아님
                { v.gloss, v.glossPower, v.clumpRound, float(uint32_t(v.mode)) },
                { v.bandColor.x, v.bandColor.y, v.bandColor.z, 0.0f },
                { v.rootOrder, v.shiftY, 0.0f, 0.0f },
                { toonShadow.x, toonShadow.y, toonShadow.z, v.toon.shadowEdge },
                { toonLight.x, toonLight.y, toonLight.z, v.toon.lightEdge },
                { toonGloss.x, toonGloss.y, toonGloss.z, v.toon.glossEdge },
                { v.form != HairForm::CLUMPS ? 0.0f : h.grain ? 2.0f : materials[h.order / 8]->shaders[HairMaterial::CLUMP] ? 1.0f : 0.0f, v.toon.softness,
                  v.form != HairForm::LOCKS ? 0.0f : materials[h.order / 8]->shaders[HairMaterial::LOCK] ? 2.0f : 1.0f, 0.0f },
                { line.x, line.y, line.z, shell ? v.outlineWidth : 0.0f },
                { v.outlineDepth, v.paint.bristle, v.paint.variety, v.paint.dry },
                { v.custom[0].x, v.custom[0].y, v.custom[0].z, v.custom[0].w },
                { v.custom[1].x, v.custom[1].y, v.custom[1].z, v.custom[1].w },
            }, { h.limitCount | (h.limitCount > 0 && h.limits[0].kind == HairLimit::Kind::KEEP_IN ? 0x100u : 0u), v.drawLimits, v.covers, 0 }, {} };
            for (uint32_t i = 0; i < h.limitCount; ++i) {
                const LimitData now = place(h, h.limits[i]);
                std::memcpy(views[n].limits[i], &now, sizeof(now));
                // limitShift 는 눈 쪽으로 보정 / 0.7 안에 있는 면만 봄. 보정은 가닥이 rootOrder 의 1.2 배, 머리끈이 그 아래(hair_strand_vert·hair_band_vert.glsl).
                float shortest = 1.0e30f;
                for (const vec4& r : now.row) {
                    const float square = r.x * r.x + r.y * r.y + r.z * r.z;
                    shortest = square < shortest ? square : shortest;
                }
                const float radius = 1.01f / std::sqrt(shortest) + 1.2f / 0.7f * (v.rootOrder > 0.0f ? v.rootOrder : 0.0f);
                views[n].reach[i] = vec4(now.center.x, now.center.y, now.center.z, radius * radius);
            }
        }
        if (!views.empty() && !viewTexture.updateRegion(views.data(), 0, 0, 0, 0, sizeof(ViewData) / 16, uint32_t(views.size()))) { return failed("보기 올리기"); }
        for (uint32_t i : shown) { heads[i].shown = false; }
        committed = true;
        return true;
    }

    /// 올린 것이 돌았으니 남은 시간과 표시를 지움.
    HairBatch::Ran HairBatch::ran() {
        Ran r;
        for (uint32_t i : running) {
            Head& h = heads[i];
            r.limited = r.limited || h.limitCount > 0;
            r.hatted = r.hatted || (h.limitCount > 0 && h.limits[0].kind == HairLimit::Kind::KEEP_IN);
            r.pushed = r.pushed || h.limitCount > 1 || (h.limitCount == 1 && h.limits[0].kind == HairLimit::Kind::KEEP_OUT);
            r.covered = r.covered || h.coverCount > 0;
            r.moving = r.moving || h.judgePending;
            h.judgePending = false;
            if (!h.resetPending && !(h.pending > 0.0f)) { continue; }
            r.moving = true;
            h.resetPending = false;
            h.pending = 0.0f;
            h.simPosition = h.position;
            h.simRotation = h.rotation;
            h.windTime = h.nextWindTime;
            h.pace = h.nextPace;
            for (uint32_t k = 0; k < h.limitCount; ++k) { h.simLimits[k] = place(h, h.limits[k]); }
            h.simLimitCount = h.limitCount;
            h.hatSettled = h.hatSettles;
        }
        for (uint32_t n = 0; n < builds; ++n) { heads[running[n]].dirty = false; }
        running.clear();   // 다음 commit 없이 다시 돌면 할 일 없음
        return r;
    }

    void HairBatch::drawSimRan() { ran(); }

    void HairBatch::record(ComputePass& pass) {
        if (drawSim || !committed || running.empty()) { return; }
        const uint32_t work = uint32_t(running.size());
        const Ran now = ran();
        const uint32_t slot = 0;
        pass.bindSet(0, sourceSet, &slot, 1);
        pass.bindSet(1, headSet);
        if (now.moving) {
            pass.bindSet(2, simSet);
            pass.bindPipeline(now.pushed ? (now.hatted ? simLimitPipeline : simPushPipeline) : now.limited ? simHatPipeline : simPipeline);
            pass.dispatch(work);
            pass.memoryBarrier();
        }
        if (builds > 0) {
            pass.bindSet(2, simReadSet);
            pass.bindSet(3, pointSet);
            pass.bindPipeline(centerPipeline);
            pass.dispatch(buildClumps, builds);
            pass.memoryBarrier();
            pass.bindPipeline(now.covered ? strandCoverPipeline : now.limited ? strandLimitPipeline : strandPipeline);
            if (buildStrands > 0) { pass.dispatch(buildStrands, builds); }
            pass.memoryBarrier();
            pass.bindPipeline(clumpPipeline);
            pass.dispatch((buildClumps * POINTS + BUILD_SIZE - 1) / BUILD_SIZE, builds);
        }
    }

    vec3 HairBatch::outlineColor(const HairView& v) {
        return v.outlineColor.x < 0.0f ? vec3(v.hairColor.x * 0.28f, v.hairColor.y * 0.22f, v.hairColor.z * 0.30f) : v.outlineColor;
    }

    uint32_t HairBatch::segmentStep(const Group& g, uint32_t height) {
        uint32_t step = 1;
        while (step < 8 && g.detail * float(height) * float(step * 2) <= 1.0f) { step *= 2; }
        return step;
    }

    uint32_t HairBatch::ribbonVertices(const Group& g, uint32_t step) {
        return (HairGuide::SEGMENTS / step + (g.form != HairForm::STRANDS ? 2 : 1)) * 2;
    }

    void HairBatch::drawIds(RenderPass& pass, uint32_t group) {
        if (!committed) { return; }
        size_t which = 0;
        while (which < groups.size() && groups[which].id != group) { ++which; }
        if (which == groups.size()) { return; }
        const TargetLayout layout = pass.targetLayout();
        if (layout.color[0] != TextureFormat::RGBA8_UNORM || layout.samples > 1 || layout.depthStencil == TextureFormat::NONE) {
            YR_DEBUG_ALERT("HairBatch::drawIds: 패스의 꼴", unsigned(layout.color[0]), layout.samples);
            return;
        }
        size_t at = 0;
        while (at < idPipelines.size() && !(idPipelines[at].layout == layout)) { ++at; }
        if (at == idPipelines.size()) {
            IdPipelines made;
            made.layout = layout;
            PipelineCreationOptions po;
            po.targets = layout;
            po.topology = Topology::TRIANGLE_STRIP;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = true;
            po.depthStencil.depthWrite = true;
            po.fragmentShader = &idFragment;
            po.vertexShader = &strandIdVertex;
            made.strand = Graphics::createPipeline(po);
            po.vertexShader = &clumpIdVertex;
            made.clump = Graphics::createPipeline(po);
            po.vertexShader = &bandIdVertex;
            made.band = Graphics::createPipeline(po);
            if (!made.strand || !made.clump || !made.band) { YR_DEBUG_ALERT("HairBatch::drawIds: 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            idPipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        const ClipConvention clip = pass.clipConvention();
        const bool flipped = clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED;
        const float range = clip == ClipConvention::Z_MINUS1 || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? 2.0f : 1.0f;   // hair_view.glsl 의 pc.target.x
        const uint32_t slot = 0;
        for (; which < groups.size() && groups[which].id == group; ++which) {
            const Group& g = groups[which];
            const uint32_t step = segmentStep(g, pass.height());
            for (uint32_t i = 0; i < 2; ++i) {
                const Pipeline& pipeline = i != 0 ? idPipelines[at].band : g.form != HairForm::STRANDS ? idPipelines[at].clump : idPipelines[at].strand;
                const uint32_t perHead = i == 0 ? g.strands : g.ties;
                if (!pipeline || !(i == 0 ? g.strand : g.band) || perHead == 0) { continue; }
                const struct {
                    float target[4];
                    uint32_t draw[4];
                } push = { { (flipped ? -1.0f : 1.0f) * range, 0.0f, float(pass.height()), 0.0f }, { g.first, perHead, step, 3 } };
                DrawItem item;
                item.pipeline = &pipeline;
                item.sets[0] = &drawSet;
                item.sets[1] = &viewSet;
                item.dynamicIndices = drawSim ? nullptr : &slot;
                item.dynamicIndexCount = drawSim ? 0 : 1;
                item.push = &push;
                item.pushSize = sizeof(push);
                item.count = i == 0 ? ribbonVertices(g, step) : BAND_VERTICES;
                item.instanceCount = perHead * g.count;
                pass.record(item);
            }
        }
    }

    void HairBatch::draw(RenderPass& pass, uint32_t group, HairSide side) {
        if (!committed) { return; }
        size_t which = 0;
        while (which < groups.size() && groups[which].id != group) { ++which; }
        if (which == groups.size()) { return; }
        const TargetLayout layout = pass.targetLayout();
        if (layout.depthStencil == TextureFormat::NONE) { YR_DEBUG_ALERT("HairBatch::draw: 깊이 타깃이 없는 패스"); return; }
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            Pipelines made;
            made.layout = layout;
            pipelines.pushBack(std::move(made));
        }
        Pipelines& own = pipelines[at];
        PipelineCreationOptions po;
        po.targets = layout;
        po.topology = Topology::TRIANGLE_STRIP;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = true;
        po.depthStencil.depthWrite = true;
        const ClipConvention clip = pass.clipConvention();
        const bool flipped = clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED;
        const float range = clip == ClipConvention::Z_MINUS1 || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? 2.0f : 1.0f;   // hair_view.glsl 의 pc.target.x
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        struct Push {
            float target[4];
            uint32_t draw[4];
        };
        const bool behind = side != HairSide::FRONT;   // 바탕은 뒤와 함께
        const uint32_t half = uint32_t(side);           // hair_view.glsl 의 pc.draw.w
        const uint32_t slot = 0;
        for (; which < groups.size() && groups[which].id == group; ++which) {
            const Group& g = groups[which];
            // 색: 머티리얼의 파이프라인. 이번에 쓰는 부분만, 처음 쓸 때 만듦.
            HairMaterial& m = *g.material;
            size_t look = 0;
            while (look < m.pipelines.size() && !(m.pipelines[look].layout == layout)) { ++look; }
            if (look == m.pipelines.size()) {
                HairMaterial::Pipelines made;
                made.layout = layout;
                m.pipelines.pushBack(std::move(made));
            }
            HairMaterial::Pipelines& pipe = m.pipelines[look];
            const bool clumps = g.form != HairForm::STRANDS, lock = g.form == HairForm::LOCKS && m.shaders[HairMaterial::LOCK];
            // 색 셰이더. 다발 띠라도 결을 안 넣으면 가닥의 것으로(정점 셰이더가 view.toon.x 를 보고 맞춤).
            const HairMaterial::Part strandPart = lock ? half ? HairMaterial::LOCK_SIDE : HairMaterial::LOCK : g.grain ? half ? HairMaterial::CLUMP_SIDE : HairMaterial::CLUMP : half ? HairMaterial::STRAND_SIDE : HairMaterial::STRAND;
            const uint32_t strandPipe = !clumps || lock || g.grain ? uint32_t(strandPart) : half ? HairMaterial::SMOOTH_SIDE : HairMaterial::SMOOTH;
            const struct {
                bool on;
                HairMaterial::Part part;
                uint32_t pipeline;
                const ShaderModule* vertex;
            } needs[4] = {
                { behind && g.head, HairMaterial::HEAD, HairMaterial::HEAD, &headVertex },
                { behind && g.scalp, HairMaterial::SCALP, HairMaterial::SCALP, &headVertex },
                { g.strand, strandPart, strandPipe, clumps ? &clumpVertex : &strandVertex },
                { g.band, HairMaterial::BAND, HairMaterial::BAND, &bandVertex },
            };
            for (const auto& n : needs) {
                if (!n.on || pipe.made[n.pipeline]) { continue; }
                pipe.made[n.pipeline] = true;
                if (!m.shaders[n.part] && (n.part == HairMaterial::STRAND_SIDE || n.part == HairMaterial::CLUMP_SIDE || n.part == HairMaterial::LOCK_SIDE)) { YR_DEBUG_ALERT("HairBatch::draw: 머티리얼에 strandSide(결이 있으면 clumpSide, 덩어리면 lockSide)가 없어 기본 음영으로 그림"); }
                po.vertexShader = n.vertex;
                po.fragmentShader = m.shaders[n.part] ? &m.shaders[n.part] : n.part == HairMaterial::LOCK_SIDE ? &toon.shaders[n.part] : &plain.shaders[n.part];
                po.alphaToCoverage = (n.part == strandPart || n.part == HairMaterial::SCALP) && layout.samples > 1;
                pipe.parts[n.pipeline] = Graphics::createPipeline(po);
                if (!pipe.parts[n.pipeline]) { YR_DEBUG_ALERT("HairBatch::draw: 색 파이프라인", unsigned(n.part), unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            }
            po.alphaToCoverage = false;
            if (behind && g.limit && !own.limitMade) {
                own.limitMade = true;
                po.vertexShader = &limitVertex;
                po.fragmentShader = &limitFragment;
                own.limit = Graphics::createPipeline(po);
                if (!own.limit) { YR_DEBUG_ALERT("HairBatch::draw: 제한 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            }
            const uint32_t form = uint32_t(g.form);
            if (g.shell && !own.shellMade[form]) {
                own.shellMade[form] = true;
                po.vertexShader = clumps ? &clumpShellVertex : &strandShellVertex;
                po.fragmentShader = &shellFragment;
                own.shell[form] = Graphics::createPipeline(po);
                po.fragmentShader = &shellSideFragment;
                own.shellSide[form] = Graphics::createPipeline(po);
                po.vertexShader = &bandShellVertex;
                po.fragmentShader = &shellFragment;
                if (!own.bandShell) { own.bandShell = Graphics::createPipeline(po); }
                if (!own.shell[form] || !own.shellSide[form] || !own.bandShell) { YR_DEBUG_ALERT("HairBatch::draw: 외곽선 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            }
            const uint32_t step = segmentStep(g, pass.height());
            const ShaderResourceSet* const resources = m.resources ? &m.resources : nullptr;
            const struct {
                bool on;
                const ShaderResourceSet *set, *material;
                const Pipeline* pipeline;
                uint32_t vertices, perHead, form;   // form = hair_view.glsl 의 pc.draw.w
            } calls[7] = {
                { behind && g.head, &drawHeadSet, resources, &pipe.parts[HairMaterial::HEAD], HEAD_VERTICES, 1, 1 },
                { behind && g.scalp, &drawHeadSet, resources, &pipe.parts[HairMaterial::SCALP], HEAD_VERTICES, 1, 2 },
                { g.strand, &drawSet, resources, &pipe.parts[strandPipe], ribbonVertices(g, step), g.strands, half },
                { g.band, &drawSet, resources, &pipe.parts[HairMaterial::BAND], BAND_VERTICES, g.ties, half },
                // 외곽선은 뒤로 밀린 것이라 가닥 다음에 — 대부분 깊이에서 걸러짐.
                { g.shell, &drawSet, nullptr, half ? &own.shellSide[form] : &own.shell[form], ribbonVertices(g, step), g.strands, half },
                { g.shell && g.band, &drawSet, nullptr, &own.bandShell, BAND_VERTICES, g.ties, half },
                { behind && g.limit, nullptr, nullptr, &own.limit, HEAD_VERTICES, g.limits, 0 },
            };
            for (const auto& c : calls) {
                if (!c.on || !*c.pipeline || c.perHead == 0) { continue; }
                const Push push = { { (flipped ? -1.0f : 1.0f) * range, srgb ? 1.0f : 0.0f, float(pass.height()), layout.samples > 1 ? 1.0f : 0.0f }, { g.first, c.perHead, step, c.form } };
                DrawItem item;
                item.pipeline = c.pipeline;
                item.sets[0] = c.set;
                item.sets[1] = &viewSet;
                item.sets[2] = c.material;
                item.dynamicIndices = c.set && !drawSim ? &slot : nullptr;
                item.dynamicIndexCount = c.set && !drawSim ? 1 : 0;
                item.push = &push;
                item.pushSize = sizeof(push);
                item.count = c.vertices;
                item.instanceCount = c.perHead * g.count;
                pass.record(item);
            }
        }
    }
}
