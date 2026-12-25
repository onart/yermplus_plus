#include "yr_lit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include "../core/yr_unique_ptr.h"
#include <cmath>

#include "scene/lit_vert_yrsh.h"
#include "scene/lit_frag_yrsh.h"
#include "scene/lit_tonemap_frag_yrsh.h"
#include "scene/lit_tonemap_srgb_frag_yrsh.h"
#include "scene/lit_cluster_vert_yrsh.h"
#include "scene/lit_cluster_frag_yrsh.h"
#include "scene/lit_cluster_tonemap_frag_yrsh.h"
#include "scene/lit_cluster_tonemap_srgb_frag_yrsh.h"
#include "scene/lit_gbuffer_frag_yrsh.h"
#include "scene/lit_gbuffer_tonemap_frag_yrsh.h"
#include "scene/lit_rayquery_vert_yrsh.h"
#include "scene/lit_rayquery_frag_yrsh.h"
#include "scene/lit_raymask_vert_yrsh.h"
#include "scene/lit_raymask_frag_yrsh.h"
#include "scene/lit_raymask_cluster_vert_yrsh.h"
#include "scene/lit_raymask_cluster_frag_yrsh.h"
#include "scene/lit_probe_raymask_vert_yrsh.h"
#include "scene/lit_probe_raymask_frag_yrsh.h"
#include "scene/lit_probe_vert_yrsh.h"
#include "scene/lit_probe_frag_yrsh.h"
#include "scene/lit_screen_vert_yrsh.h"
#include "scene/lit_screen_frag_yrsh.h"
#include "scene/lit_probe_screen_vert_yrsh.h"
#include "scene/lit_probe_screen_frag_yrsh.h"
#include "scene/lit_screen_ssr_vert_yrsh.h"
#include "scene/lit_screen_ssr_frag_yrsh.h"
#include "scene/lit_screen_ao_ssr_vert_yrsh.h"
#include "scene/lit_screen_ao_ssr_frag_yrsh.h"
#include "scene/lit_probe_screen_ssr_vert_yrsh.h"
#include "scene/lit_probe_screen_ssr_frag_yrsh.h"
#include "scene/lit_probe_screen_ao_ssr_vert_yrsh.h"
#include "scene/lit_probe_screen_ao_ssr_frag_yrsh.h"
#include "scene/lit_screen_contact_vert_yrsh.h"
#include "scene/lit_screen_contact_frag_yrsh.h"
#include "scene/lit_screen_ao_contact_vert_yrsh.h"
#include "scene/lit_screen_ao_contact_frag_yrsh.h"
#include "scene/lit_screen_ssr_contact_vert_yrsh.h"
#include "scene/lit_screen_ssr_contact_frag_yrsh.h"
#include "scene/lit_screen_ao_ssr_contact_vert_yrsh.h"
#include "scene/lit_screen_ao_ssr_contact_frag_yrsh.h"
#include "scene/lit_probe_screen_contact_vert_yrsh.h"
#include "scene/lit_probe_screen_contact_frag_yrsh.h"
#include "scene/lit_probe_screen_ao_contact_vert_yrsh.h"
#include "scene/lit_probe_screen_ao_contact_frag_yrsh.h"
#include "scene/lit_probe_screen_ssr_contact_vert_yrsh.h"
#include "scene/lit_probe_screen_ssr_contact_frag_yrsh.h"
#include "scene/lit_probe_screen_ao_ssr_contact_vert_yrsh.h"
#include "scene/lit_probe_screen_ao_ssr_contact_frag_yrsh.h"
#include "scene/lit_depth_normal_frag_yrsh.h"
#include "scene/lit_motion_vert_yrsh.h"
#include "scene/lit_skin_vert_yrsh.h"
#include "scene/lit_skin_motion_vert_yrsh.h"
#include "scene/lit_skin_cluster_vert_yrsh.h"
#include "scene/lit_depth_surface_frag_yrsh.h"
#include "scene/lit_depth_motion_frag_yrsh.h"
#include "scene/lit_depth_surface_motion_frag_yrsh.h"
#include "scene/lit_gbuffer_motion_frag_yrsh.h"
#include "scene/deferred_lighting_vert_yrsh.h"
#include "scene/deferred_lighting_frag_yrsh.h"
#include "scene/deferred_lighting_tonemap_frag_yrsh.h"
#include "scene/deferred_lighting_tonemap_srgb_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_tonemap_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_tonemap_srgb_frag_yrsh.h"
#include "scene/deferred_probe_frag_yrsh.h"
#include "scene/deferred_screen_frag_yrsh.h"
#include "scene/deferred_screen_probe_frag_yrsh.h"
#include "scene/deferred_screen_ssr_frag_yrsh.h"
#include "scene/deferred_screen_ao_ssr_frag_yrsh.h"
#include "scene/deferred_screen_probe_ssr_frag_yrsh.h"
#include "scene/deferred_screen_probe_ao_ssr_frag_yrsh.h"
#include "scene/deferred_lighting_raymask_frag_yrsh.h"
#include "scene/deferred_lighting_raymask_cluster_frag_yrsh.h"
#include "scene/deferred_lighting_contact_frag_yrsh.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/tonemap_frag_yrsh.h"
#include "scene/tonemap_srgb_frag_yrsh.h"
#include "scene/tonemap_input_frag_yrsh.h"
#include "scene/tonemap_input_srgb_frag_yrsh.h"
#include "scene/tonemap_input_ms_frag_yrsh.h"
#include "scene/tonemap_input_srgb_ms_frag_yrsh.h"

namespace yr {
    /// 머리말 "정점"(depthPrepassOptions 가 가리키므로 정적).
    static const VertexAttribute LIT_VERTEX_ATTRIBUTES[4] = {
        { 0, 0, 3, VertexType::F32, false },
        { 1, 12, 3, VertexType::F32, false },
        { 2, 24, 2, VertexType::F32, false },
        { 3, 32, 4, VertexType::F32, false },
    };
    /// 스킨 판(spec-58 AN4, LIT_SKIN_VERTEX_STRIDE): FLOAT 판 + 관절(정수 U16x4, uvec4) + 무게(정규화 U16x4).
    static const VertexAttribute LIT_SKIN_VERTEX_ATTRIBUTES[6] = {
        { 0, 0, 3, VertexType::F32, false },
        { 1, 12, 3, VertexType::F32, false },
        { 2, 24, 2, VertexType::F32, false },
        { 3, 32, 4, VertexType::F32, false },
        { 4, 48, 4, VertexType::U16, false },
        { 5, 56, 4, VertexType::U16, true },
    };
    /// 머리말 "정점"의 양자화 판(LitVertexFormat::QUANTIZED, src/scene/lit_quantized.yrpipe).
    static const VertexAttribute LIT_QUANTIZED_VERTEX_ATTRIBUTES[4] = {
        { 0, 0, 3, VertexType::F32, false },
        { 1, 12, 4, VertexType::I16, true },
        { 2, 20, 2, VertexType::U16, true },
        { 3, 24, 4, VertexType::I16, true },
    };

    bool LitPipeline::create(LitOutput output_, LitShadowMode shadowMode_, LitVertexFormat vertexFormat_, LitIndirectMode indirect_,
                             BitFlags<LitExtraKind> extra_, BitFlags<LitScreenSpace> screen_) {
        if (output_ != LitOutput::HDR && output_ != LitOutput::TONEMAPPED) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 출력 꼴", static_cast<uint32_t>(output_));
            return false;
        }
        if (shadowMode_ != LitShadowMode::SHADOW_MAP && shadowMode_ != LitShadowMode::RAY_QUERY && shadowMode_ != LitShadowMode::RAY_MASK) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 그림자 꼴", static_cast<uint32_t>(shadowMode_));
            return false;
        }
        if (shadowMode_ == LitShadowMode::RAY_QUERY && output_ != LitOutput::HDR) {
            YR_DEBUG_ALERT("LitPipeline::create: RAY_QUERY 는 HDR 출력만");
            return false;
        }
        if (shadowMode_ == LitShadowMode::RAY_MASK && output_ != LitOutput::HDR) {
            YR_DEBUG_ALERT("LitPipeline::create: RAY_MASK 는 HDR 출력만");
            return false;
        }
        if (vertexFormat_ != LitVertexFormat::FLOAT && vertexFormat_ != LitVertexFormat::QUANTIZED) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 정점 꼴", static_cast<uint32_t>(vertexFormat_));
            return false;
        }
        if (indirect_ != LitIndirectMode::AMBIENT && indirect_ != LitIndirectMode::PROBES) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 간접광 꼴", static_cast<uint32_t>(indirect_));
            return false;
        }
        if (indirect_ == LitIndirectMode::PROBES && (output_ != LitOutput::HDR || shadowMode_ == LitShadowMode::RAY_QUERY)) {
            YR_DEBUG_ALERT("LitPipeline::create: PROBES 는 HDR·SHADOW_MAP·RAY_MASK 만");
            return false;
        }
        if ((extra_ & ~(LitExtraKind::SURFACE_PREPASS | LitExtraKind::NORMAL_MOTION_PREPASS | LitExtraKind::SURFACE_MOTION_PREPASS
                        | LitExtraKind::GBUFFER_MOTION)).any()) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 덧 종류", extra_.bits());
            return false;
        }
        if (extra_.has(LitExtraKind::GBUFFER_MOTION) && output_ != LitOutput::HDR) {
            YR_DEBUG_ALERT("LitPipeline::create: GBUFFER_MOTION 은 HDR 출력만");
            return false;
        }
        if ((screen_ & ~(BitFlags<LitScreenSpace>(LitScreenSpace::AMBIENT_OCCLUSION) | LitScreenSpace::REFLECTION | LitScreenSpace::CONTACT_SHADOW)).any()) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 화면 공간 효과", screen_.bits());
            return false;
        }
        // 조합 거절(spec-09c Q9): 접촉 그림자는 그림자 맵 판에만 곱함 — 광선 그림자와 함께면 윗단이 고름(조용히, 이유 값)
        if (screen_.has(LitScreenSpace::CONTACT_SHADOW) && (shadowMode_ == LitShadowMode::RAY_QUERY || shadowMode_ == LitShadowMode::RAY_MASK)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::CONTACT_RAY_SHADOW);
            return false;
        }
        // 화면 공간 판(머리말 "화면 공간", spec-09c RT4d·RT4e·RT4f): TONEMAPPED·RAY_QUERY·RAY_MASK 는 판이 없음
        if (screen_.any() && (output_ != LitOutput::HDR || shadowMode_ != LitShadowMode::SHADOW_MAP)) {
            YR_DEBUG_ALERT("LitPipeline::create: 화면 공간 효과는 HDR·SHADOW_MAP 만");
            return false;
        }
#if !defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED: 고급 꼴의 셰이더 판이 없음(조합 검사는 켠 판과 같게 위에서)
        if (shadowMode_ != LitShadowMode::SHADOW_MAP || indirect_ != LitIndirectMode::AMBIENT || extra_.any() || screen_.any()) {
            LOGWARN("[lit] LitPipeline: ray shadows, probes, extra kinds and screen space effects are not built (YERM_LIGHT3D_ADVANCED is OFF)");
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_BUILT);
            return false;
        }
#endif
        if (isCreated()) {
            if (extra_ != extra) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 덧 종류로 만듦"); return false; }
            if (screen_ != screen) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 화면 공간 효과로 만듦"); return false; }
            if (output_ != output) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 출력 꼴로 만듦"); return false; }
            if (shadowMode_ != shadowMode) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 그림자 꼴로 만듦"); return false; }
            if (vertexFormat_ != vertexFormat) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 정점 꼴로 만듦"); return false; }
            if (indirect_ != indirect) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 간접광 꼴로 만듦"); return false; }
            return true;
        }
        const bool rq = shadowMode_ == LitShadowMode::RAY_QUERY;
        const bool mask = shadowMode_ == LitShadowMode::RAY_MASK;
        const bool probes = indirect_ == LitIndirectMode::PROBES;
        const bool ao = screen_.any();   // 화면 공간 판(AO·SSR·접촉 일곱 조합 — 아래 표로 가름)
        if (!kinds[0].isValid()) {
            const ScenePass k[PASS_COUNT + 3] = {
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::BACK_TO_FRONT),
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),   // G 버퍼
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),   // forward 전용
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),   // 깊이·법선 선행
            };
            // 상한을 넘으면 create 가 이미 알림. 일부만 등록된 것은 풀 수 없으니 버림
            for (uint32_t i = 0; i < PASS_COUNT + 3; ++i) {
                if (!k[i].isValid()) { return false; }
            }
            for (uint32_t i = 0; i < PASS_COUNT; ++i) { kinds[i] = k[i]; }
            gbufferKind = k[PASS_COUNT];
            forwardOnlyKind = k[PASS_COUNT + 1];
            depthNormalKind = k[PASS_COUNT + 2];
        }
        // 덧 종류(LitExtraKind, spec-09c RT4a): 켠 것만 등록(앞→뒤). 다시 부를 때는 이미 있는 것을 씀
        const struct { LitExtraKind flag; ScenePass* kind; } extras[4] = { { LitExtraKind::SURFACE_PREPASS, &depthSurfaceKind },
            { LitExtraKind::NORMAL_MOTION_PREPASS, &depthNormalMotionKind }, { LitExtraKind::SURFACE_MOTION_PREPASS, &depthSurfaceMotionKind },
            { LitExtraKind::GBUFFER_MOTION, &gbufferMotionKind } };
        // reset 뒤면 예비 칸의 번호를 먼저 씀(spec-27)
        for (uint32_t i = 0; i < 4; ++i) {
            const auto& e = extras[i];
            if (!extra_.has(e.flag) || e.kind->isValid()) { continue; }
            if (spareExtraKinds[i].isValid()) {
                *e.kind = spareExtraKinds[i];
                spareExtraKinds[i] = ScenePass();
                continue;
            }
            *e.kind = ScenePass::create(ViewSortOrder::FRONT_TO_BACK);
            if (!e.kind->isValid()) { return false; }
        }
        // 그림자 종류는 그림자 맵을 쓰는 판만 등록합니다(마스크 판은 아틀라스 깊이 조리법이 없음 — spec-09d 축 5).
        if (!mask && !shadowKind.isValid()) {
            if (spareShadowKind.isValid()) {
                shadowKind = spareShadowKind;
                spareShadowKind = ScenePass();
            }
            else { shadowKind = ScenePass::create(ViewSortOrder::FRONT_TO_BACK); }
            if (!shadowKind.isValid()) { return false; }
        }
        ShaderModuleCreationOptions so;
        so.data = lit_vert_yrsh;
        so.size = lit_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        // ray query 판(머리말 "그림자"): 정점·조각 둘 다 세트 1 광선 판. RAY_QUERY 없는 백엔드는 모듈 생성이 UNSUPPORTED(원인은 lastReason).
        ShaderModule rqvs;
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        if (rq && vs) {
            so.data = lit_rayquery_vert_yrsh;
            so.size = lit_rayquery_vert_yrsh_size;
            rqvs = Graphics::createShaderModule(so);
        }
#endif
        // 마스크 판(머리말 "그림자"): 정점·조각 둘 다 세트 1 마스크 판. RT 판 표시라 RAY_QUERY 없는 백엔드는 UNSUPPORTED(원인은 lastReason).
        ShaderModule rmvs;
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        if (mask && !probes && vs) {
            so.data = lit_raymask_vert_yrsh;
            so.size = lit_raymask_vert_yrsh_size;
            rmvs = Graphics::createShaderModule(so);
        }
#endif
        // 프로브 판(머리말 "간접광"): 정점·조각 둘 다 세트 1 프로브 판. 컴퓨트·저장 버퍼가 없는 백엔드는 블롭이 없어 모듈 생성이 실패.
        // 마스크 판과 함께면 프로브 마스크 판(lit_probe_raymask.*, RT 판 표시 — RAY_QUERY 없는 백엔드는 UNSUPPORTED).
        ShaderModule pvs;
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        if (probes && !ao && vs) {
            if (mask) { so.data = lit_probe_raymask_vert_yrsh; so.size = lit_probe_raymask_vert_yrsh_size; }
            else { so.data = lit_probe_vert_yrsh; so.size = lit_probe_vert_yrsh_size; }
            pvs = Graphics::createShaderModule(so);
        }
#endif
        ShaderModule svs;
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        // 화면 공간 판(머리말 "화면 공간"): 정점·조각 둘 다 세트 1 화면 공간 판(켠 조합, PROBES 면 프로브 판 — 블롭이 없는 백엔드는 프로브 판과
        // 같이 실패).
        // 판 표[보통·프로브][효과 비트 − 1](비트 1 AO · 2 SSR · 4 접촉, light_layout.glsl 화면 공간 표)
        static const struct { const unsigned char* vert; size_t vertSize; const unsigned char* frag; size_t fragSize; } screenShaders[2][7] = {
            {
                { lit_screen_vert_yrsh, lit_screen_vert_yrsh_size, lit_screen_frag_yrsh, lit_screen_frag_yrsh_size },
                { lit_screen_ssr_vert_yrsh, lit_screen_ssr_vert_yrsh_size, lit_screen_ssr_frag_yrsh, lit_screen_ssr_frag_yrsh_size },
                { lit_screen_ao_ssr_vert_yrsh, lit_screen_ao_ssr_vert_yrsh_size, lit_screen_ao_ssr_frag_yrsh, lit_screen_ao_ssr_frag_yrsh_size },
                { lit_screen_contact_vert_yrsh, lit_screen_contact_vert_yrsh_size, lit_screen_contact_frag_yrsh, lit_screen_contact_frag_yrsh_size },
                { lit_screen_ao_contact_vert_yrsh, lit_screen_ao_contact_vert_yrsh_size, lit_screen_ao_contact_frag_yrsh, lit_screen_ao_contact_frag_yrsh_size },
                { lit_screen_ssr_contact_vert_yrsh, lit_screen_ssr_contact_vert_yrsh_size, lit_screen_ssr_contact_frag_yrsh, lit_screen_ssr_contact_frag_yrsh_size },
                { lit_screen_ao_ssr_contact_vert_yrsh, lit_screen_ao_ssr_contact_vert_yrsh_size, lit_screen_ao_ssr_contact_frag_yrsh, lit_screen_ao_ssr_contact_frag_yrsh_size },
            },
            {
                { lit_probe_screen_vert_yrsh, lit_probe_screen_vert_yrsh_size, lit_probe_screen_frag_yrsh, lit_probe_screen_frag_yrsh_size },
                { lit_probe_screen_ssr_vert_yrsh, lit_probe_screen_ssr_vert_yrsh_size, lit_probe_screen_ssr_frag_yrsh, lit_probe_screen_ssr_frag_yrsh_size },
                { lit_probe_screen_ao_ssr_vert_yrsh, lit_probe_screen_ao_ssr_vert_yrsh_size, lit_probe_screen_ao_ssr_frag_yrsh, lit_probe_screen_ao_ssr_frag_yrsh_size },
                { lit_probe_screen_contact_vert_yrsh, lit_probe_screen_contact_vert_yrsh_size, lit_probe_screen_contact_frag_yrsh, lit_probe_screen_contact_frag_yrsh_size },
                { lit_probe_screen_ao_contact_vert_yrsh, lit_probe_screen_ao_contact_vert_yrsh_size, lit_probe_screen_ao_contact_frag_yrsh, lit_probe_screen_ao_contact_frag_yrsh_size },
                { lit_probe_screen_ssr_contact_vert_yrsh, lit_probe_screen_ssr_contact_vert_yrsh_size, lit_probe_screen_ssr_contact_frag_yrsh, lit_probe_screen_ssr_contact_frag_yrsh_size },
                { lit_probe_screen_ao_ssr_contact_vert_yrsh, lit_probe_screen_ao_ssr_contact_vert_yrsh_size, lit_probe_screen_ao_ssr_contact_frag_yrsh, lit_probe_screen_ao_ssr_contact_frag_yrsh_size },
            },
        };
        const uint32_t screenIndex = ao ? screen_.bits() - 1u : 0u;
        if (ao && vs) {
            so.data = screenShaders[probes ? 1 : 0][screenIndex].vert;
            so.size = screenShaders[probes ? 1 : 0][screenIndex].vertSize;
            svs = Graphics::createShaderModule(so);
        }
        if (ao) {
            so.data = screenShaders[probes ? 1 : 0][screenIndex].frag;
            so.size = screenShaders[probes ? 1 : 0][screenIndex].fragSize;
        }
        else if (rq) { so.data = lit_rayquery_frag_yrsh; so.size = lit_rayquery_frag_yrsh_size; }
        else if (mask && probes) { so.data = lit_probe_raymask_frag_yrsh; so.size = lit_probe_raymask_frag_yrsh_size; }
        else if (mask) { so.data = lit_raymask_frag_yrsh; so.size = lit_raymask_frag_yrsh_size; }
        else if (probes) { so.data = lit_probe_frag_yrsh; so.size = lit_probe_frag_yrsh_size; }
        else
#endif
        if (output_ == LitOutput::HDR) { so.data = lit_frag_yrsh; so.size = lit_frag_yrsh_size; }
        else { so.data = lit_tonemap_frag_yrsh; so.size = lit_tonemap_frag_yrsh_size; }
        ShaderModule fs = vs && (!rq || rqvs) && (!mask || probes || rmvs) && (!probes || ao || pvs) && (!ao || svs) ? Graphics::createShaderModule(so) : ShaderModule();
        ShaderModule fsSrgb;
        if (output_ == LitOutput::TONEMAPPED && fs) {
            so.data = lit_tonemap_srgb_frag_yrsh;
            so.size = lit_tonemap_srgb_frag_yrsh_size;
            fsSrgb = Graphics::createShaderModule(so);
        }
        ShaderModule gfs;
        if (fs && (output_ == LitOutput::HDR || fsSrgb)) {
            if (output_ == LitOutput::HDR) { so.data = lit_gbuffer_frag_yrsh; so.size = lit_gbuffer_frag_yrsh_size; }
            else { so.data = lit_gbuffer_tonemap_frag_yrsh; so.size = lit_gbuffer_tonemap_frag_yrsh_size; }
            gfs = Graphics::createShaderModule(so);
        }
        ShaderModule dnfs;
        if (gfs) {
            so.data = lit_depth_normal_frag_yrsh;
            so.size = lit_depth_normal_frag_yrsh_size;
            dnfs = Graphics::createShaderModule(so);
        }
        // 덧 종류의 셰이더(머리말 "깊이 선행 판"·"G 버퍼", spec-09c RT4a): 켠 종류가 쓰는 것만. 하나라도 못 만들면 전체를 실패로 둡니다.
        ShaderModule mvs, dsfs, dmfs, dsmfs, gmfs;
        bool extrasOk = static_cast<bool>(dnfs);
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        const bool wantSurface = extra_.has(LitExtraKind::SURFACE_PREPASS), wantNormalMotion = extra_.has(LitExtraKind::NORMAL_MOTION_PREPASS);
        const bool wantSurfaceMotion = extra_.has(LitExtraKind::SURFACE_MOTION_PREPASS), wantGBufferMotion = extra_.has(LitExtraKind::GBUFFER_MOTION);
        if (extrasOk && (wantNormalMotion || wantSurfaceMotion || wantGBufferMotion)) {
            so.data = lit_motion_vert_yrsh; so.size = lit_motion_vert_yrsh_size;
            mvs = Graphics::createShaderModule(so);
            extrasOk = static_cast<bool>(mvs);
        }
        if (extrasOk && wantSurface) {
            so.data = lit_depth_surface_frag_yrsh; so.size = lit_depth_surface_frag_yrsh_size;
            dsfs = Graphics::createShaderModule(so);
            extrasOk = static_cast<bool>(dsfs);
        }
        if (extrasOk && wantNormalMotion) {
            so.data = lit_depth_motion_frag_yrsh; so.size = lit_depth_motion_frag_yrsh_size;
            dmfs = Graphics::createShaderModule(so);
            extrasOk = static_cast<bool>(dmfs);
        }
        if (extrasOk && wantSurfaceMotion) {
            so.data = lit_depth_surface_motion_frag_yrsh; so.size = lit_depth_surface_motion_frag_yrsh_size;
            dsmfs = Graphics::createShaderModule(so);
            extrasOk = static_cast<bool>(dsmfs);
        }
        if (extrasOk && wantGBufferMotion) {
            so.data = lit_gbuffer_motion_frag_yrsh; so.size = lit_gbuffer_motion_frag_yrsh_size;
            gmfs = Graphics::createShaderModule(so);
            extrasOk = static_cast<bool>(gmfs);
        }
#endif
        // forward+ 판(머리말 "forward+"): 저장 버퍼가 있는 백엔드만. 만들지 못하면 전체를 실패로 둡니다. 마스크 판은 forward+ 마스크 판
        // (lit_raymask_cluster.*, 세트 1 forward+ 마스크 판).
        ShaderModule cvs, cfs, cfsSrgb;
        const bool clusters = !rq && !probes && !ao && Graphics::supports(GfxFeature::STORAGE_BUFFER);   // ray query·프로브·AO 판은 forward+ 변형 없음
        if (clusters && extrasOk) {
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
            if (mask) { so.data = lit_raymask_cluster_vert_yrsh; so.size = lit_raymask_cluster_vert_yrsh_size; }
            else
#endif
            { so.data = lit_cluster_vert_yrsh; so.size = lit_cluster_vert_yrsh_size; }
            cvs = Graphics::createShaderModule(so);
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
            if (mask) { so.data = lit_raymask_cluster_frag_yrsh; so.size = lit_raymask_cluster_frag_yrsh_size; }
            else
#endif
            if (output_ == LitOutput::HDR) { so.data = lit_cluster_frag_yrsh; so.size = lit_cluster_frag_yrsh_size; }
            else { so.data = lit_cluster_tonemap_frag_yrsh; so.size = lit_cluster_tonemap_frag_yrsh_size; }
            cfs = cvs ? Graphics::createShaderModule(so) : ShaderModule();
            if (output_ == LitOutput::TONEMAPPED && cfs) {
                so.data = lit_cluster_tonemap_srgb_frag_yrsh;
                so.size = lit_cluster_tonemap_srgb_frag_yrsh_size;
                cfsSrgb = Graphics::createShaderModule(so);
            }
        }
        // 스킨 판(spec-58 AN4): 보통 정점은 늘, 모션·forward+ 는 그 판이 있을 때(마스크 forward+ 는 스킨 판 없음). 항등 관절 UBO 하나.
        ShaderModule skvs, skmvs, skcvs;
        Texture identity;
        Sampler jointPoint;
        if (extrasOk && vs) {
            so.data = lit_skin_vert_yrsh; so.size = lit_skin_vert_yrsh_size;
            skvs = Graphics::createShaderModule(so);
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
            if (skvs && mvs) {
                so.data = lit_skin_motion_vert_yrsh; so.size = lit_skin_motion_vert_yrsh_size;
                skmvs = Graphics::createShaderModule(so);
            }
#endif
            if (skvs && cvs && !mask) {
                so.data = lit_skin_cluster_vert_yrsh; so.size = lit_skin_cluster_vert_yrsh_size;
                skcvs = Graphics::createShaderModule(so);
            }
            const float zero = 0.0f;
            TextureCreationOptions to;
            to.format = TextureFormat::R32_FLOAT;
            to.width = 1;
            to.height = 1;
            to.data = &zero;
            identity = Graphics::createTexture(to);
            SamplerCreationOptions jo;
            jo.magFilter = jo.minFilter = jo.mipFilter = Filter::NEAREST;
            jointPoint = Graphics::createSampler(jo);
        }
        const bool skinOk = skvs && identity && jointPoint && (!mvs || skmvs) && (!cvs || mask || skcvs);
        const bool shadersOk = extrasOk && skinOk && (!clusters || (cfs && (output_ == LitOutput::HDR || cfsSrgb)));
        static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
        static const uint8_t FLAT[4] = { 128, 128, 255, 255 };   // 접선 공간 (0, 0, 1)(glTF 관례, 8비트라 xy 는 0.004)
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = 1;
        to.height = 1;
        to.data = WHITE;
        Texture w = shadersOk ? Graphics::createTexture(to) : Texture();
        to.data = FLAT;
        Texture n = w ? Graphics::createTexture(to) : Texture();
        SamplerCreationOptions sa;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::REPEAT;
        Sampler smp = n ? Graphics::createSampler(sa) : Sampler();
        if (!smp) {
            // RAY_QUERY 를 지원하지 않는 백엔드에서 ray query 판을 고른 것은 윗단이 supports 로 미리 물을 일이라 조용히(원인은 lastReason)
            const bool unsupportedRq = ((rq && !rqvs) || (mask && !probes && !rmvs)) && Graphics::lastResult() == GfxResult::UNSUPPORTED;
            const bool unsupportedProbes = probes && (ao ? !svs : !pvs);   // 프로브 판 블롭이 없는 백엔드(GLES·WebGL — NO_SHADER_BLOB)
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !unsupportedRq && !unsupportedProbes) {
                YR_DEBUG_ALERT("LitPipeline::create: 셰이더·텍스처·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        rayQueryVertexShader = rqvs;
        rayMaskVertexShader = rmvs;
        probeVertexShader = pvs;
        screenVertexShader = svs;
        screen = screen_;
        depthNormalFragmentShader = dnfs;
        motionVertexShader = mvs;
        depthSurfaceFragmentShader = dsfs;
        depthMotionFragmentShader = dmfs;
        depthSurfaceMotionFragmentShader = dsmfs;
        gbufferMotionFragmentShader = gmfs;
        skinVertexShader = skvs;
        skinMotionVertexShader = skmvs;
        skinClusterVertexShader = skcvs;
        identityJoints = identity;
        jointSampler = jointPoint;
        indirect = indirect_;
        extra = extra_;
        shadowMode = shadowMode_;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        gbufferFragmentShader = gfs;
        clusterVertexShader = cvs;
        clusterFragmentShader = cfs;
        clusterSrgbFragmentShader = cfsSrgb;
        flatNormal = n;
        sampler = smp;
        output = output_;
        vertexFormat = vertexFormat_;
        white = w;
        return true;
    }

    void LitPipeline::reset() {
        if (!isCreated()) { return; }
        // 덧·그림자 종류는 꼴을 따라 비는 접근자라 예비 칸으로(번호는 다음 create 가 다시 씀). 바탕 여섯은 늘 쓰므로 그대로.
        ScenePass* const extraKinds[4] = { &depthSurfaceKind, &depthNormalMotionKind, &depthSurfaceMotionKind, &gbufferMotionKind };
        for (uint32_t i = 0; i < 4; ++i) {
            if (extraKinds[i]->isValid()) { spareExtraKinds[i] = *extraKinds[i]; }
            *extraKinds[i] = ScenePass();
        }
        if (shadowKind.isValid()) { spareShadowKind = shadowKind; }
        shadowKind = ScenePass();
        vertexShader = ShaderModule();
        fragmentShader = ShaderModule();
        gbufferFragmentShader = ShaderModule();
        srgbFragmentShader = ShaderModule();
        clusterVertexShader = ShaderModule();
        clusterFragmentShader = ShaderModule();
        clusterSrgbFragmentShader = ShaderModule();
        rayQueryVertexShader = ShaderModule();
        rayMaskVertexShader = ShaderModule();
        probeVertexShader = ShaderModule();
        screenVertexShader = ShaderModule();
        depthNormalFragmentShader = ShaderModule();
        motionVertexShader = ShaderModule();
        depthSurfaceFragmentShader = ShaderModule();
        depthMotionFragmentShader = ShaderModule();
        depthSurfaceMotionFragmentShader = ShaderModule();
        gbufferMotionFragmentShader = ShaderModule();
        skinVertexShader = ShaderModule();
        skinMotionVertexShader = ShaderModule();
        skinClusterVertexShader = ShaderModule();
        identityJoints = Texture();
        jointSampler = Sampler();
        white = Texture();
        flatNormal = Texture();
        sampler = Sampler();
        output = LitOutput::HDR;
        shadowMode = LitShadowMode::SHADOW_MAP;
        vertexFormat = LitVertexFormat::FLOAT;
        indirect = LitIndirectMode::AMBIENT;
        extra = BitFlags<LitExtraKind>();
        screen = BitFlags<LitScreenSpace>();
    }

    bool LitPipeline::depthPrepassOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader_) const {
        if (!options) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: nullptr"); return false; }
        if (!isCreated()) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: 만들기 전"); return false; }
        if (vertexShader_ && !*vertexShader_) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: 빈 정점 셰이더"); return false; }
        const bool quantized = vertexFormat == LitVertexFormat::QUANTIZED;
        options->vertexAttributes = quantized ? LIT_QUANTIZED_VERTEX_ATTRIBUTES : LIT_VERTEX_ATTRIBUTES;
        options->vertexAttributeCount = 4;
        options->vertexStride = quantized ? 32 : 48;
        options->vertexShader = vertexShader_ ? vertexShader_ : &vertexShader;
        options->fragmentShader = nullptr;
        options->depthStencil.depthTest = true;
        options->depthStencil.comparison = CompareOp::GREATER;
        options->depthStencil.depthWrite = true;
        // 조각 셰이더가 없으므로 색을 쓰지 않음(패스의 색 타깃 수와 무관하게 모든 칸)
        for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { options->colorWriteMask[i] = 0; }
        return true;
    }

    bool LitPipeline::depthNormalPrepassOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader_) const {
        if (!depthPrepassOptions(options, vertexShader_)) { return false; }   // 알림은 그쪽에서
        options->fragmentShader = &depthNormalFragmentShader;
        options->colorWriteMask[0] = COLOR_WRITE_ALL;
        return true;
    }

    RenderPassChainCreationOptions LitPipeline::gbufferChainOptions(uint32_t width, uint32_t height) const {
        RenderPassChainCreationOptions o;
        if (!isCreated() || width == 0 || height == 0) {
            YR_DEBUG_ALERT("LitPipeline::gbufferChainOptions: 만들기 전이거나 크기가 0", width, height);
            return o;
        }
        const bool hdr = output == LitOutput::HDR;
        o.width = width;
        o.height = height;
        o.color[0].format = hdr ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
        o.color[1].format = TextureFormat::RGBA8_SRGB;
        o.color[2].format = TextureFormat::RGBA8_UNORM;
        o.color[3].format = TextureFormat::RGBA8_UNORM;
        for (uint32_t a = 0; a < 4; ++a) { o.color[a].store = StoreOp::DISCARD; }
        const uint32_t result = hdr ? 1u : 0u;   // 사슬 결과(머리말 "사슬")
        o.color[result].store = StoreOp::STORE;
        o.color[result].sampledAfter = true;
        o.depth.format = TextureFormat::D32_FLOAT;
        o.depth.store = StoreOp::DISCARD;
        o.subpasses[GBUFFER_SUBPASS].colorMask = hdr ? 0xFu : 0xEu;
        o.subpasses[GBUFFER_SUBPASS].depth = SubpassDepth::READ_WRITE;
        o.subpasses[LIGHTING_SUBPASS].colorMask = 0x1u;
        o.subpasses[LIGHTING_SUBPASS].inputMask = 0xEu;
        o.subpasses[LIGHTING_SUBPASS].depth = SubpassDepth::INPUT;
        o.subpasses[FORWARD_SUBPASS].colorMask = 0x1u;
        o.subpasses[FORWARD_SUBPASS].depth = SubpassDepth::READ_WRITE;
        o.subpassCount = 3;
        if (hdr) {
            o.subpasses[TONEMAP_SUBPASS].colorMask = 0x2u;
            o.subpasses[TONEMAP_SUBPASS].inputMask = 0x1u;
            o.subpassCount = 4;
        }
        return o;
    }

    RenderPassCreationOptions LitPipeline::gbufferPassOptions(uint32_t width, uint32_t height) const {
        RenderPassCreationOptions o;
        if (!isCreated() || width == 0 || height == 0) {
            YR_DEBUG_ALERT("LitPipeline::gbufferPassOptions: 만들기 전이거나 크기가 0", width, height);
            return o;
        }
        o.width = width;
        o.height = height;
        o.color[0].format = output == LitOutput::HDR ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
        o.color[1].format = TextureFormat::RGBA8_SRGB;
        o.color[2].format = TextureFormat::RGBA8_UNORM;
        o.color[3].format = TextureFormat::RGBA8_UNORM;
        for (uint32_t a = 0; a < 4; ++a) {
            o.color[a].store = StoreOp::STORE;
            o.color[a].sampledAfter = true;
        }
        o.depth.format = TextureFormat::D32_FLOAT;
        o.depth.store = StoreOp::STORE;
        o.depth.sampledAfter = true;
        return o;
    }

    RenderPassCreationOptions LitPipeline::gbufferMotionPassOptions(uint32_t width, uint32_t height) const {
        if (output != LitOutput::HDR) {
            YR_DEBUG_ALERT("LitPipeline::gbufferMotionPassOptions: HDR 출력만");
            return RenderPassCreationOptions{};
        }
        RenderPassCreationOptions o = gbufferPassOptions(width, height);   // 알림은 그쪽에서
        if (o.width) { o.color[3].format = TextureFormat::RGBA16_FLOAT; }
        return o;
    }

    bool LitPipeline::shadowOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader_) const {
        if (!depthPrepassOptions(options, vertexShader_)) { return false; }   // 알림은 그쪽에서
        options->depthStencil.depthBiasConstant = -1.0f;
        options->depthStencil.depthBiasSlope = -1.5f;
        options->depthStencil.depthBiasClamp = 0.0f;
        return true;
    }

    bool LitMaterial::create(const LitPipeline& pipeline, LitMode mode_, const ShaderModule* fragment, const ShaderModule* srgbFragment,
                             const ShaderModule* clusterFragment, const ShaderModule* clusterSrgbFragment) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("LitMaterial::create: 만들지 않은 LitPipeline"); return false; }
        if (mode_ != LitMode::SOLID && mode_ != LitMode::BLENDED) {
            YR_DEBUG_ALERT("LitMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
        if (srgbFragment && !fragment) { YR_DEBUG_ALERT("LitMaterial::create: fragment 없이 srgbFragment 만 줌"); return false; }
        if (clusterSrgbFragment && !clusterFragment) { YR_DEBUG_ALERT("LitMaterial::create: clusterFragment 없이 clusterSrgbFragment 만 줌"); return false; }
        if ((fragment && !*fragment) || (srgbFragment && !*srgbFragment) || (clusterFragment && !*clusterFragment) || (clusterSrgbFragment && !*clusterSrgbFragment)) {
            YR_DEBUG_ALERT("LitMaterial::create: 빈 셰이더 모듈");
            return false;
        }
        // 스킨 판(setSkinJoints, spec-58 AN4): FLOAT 정점 꼴이고, 빌트인 조각이면 세트 1 판이 바뀌는 그림자·간접광·화면 공간 판에는 스킨 정점이 없음
        const bool skin = static_cast<bool>(skinJoints);
        if (skin && (pipeline.vertexFormat != LitVertexFormat::FLOAT
                     || (!fragment && (pipeline.shadowMode != LitShadowMode::SHADOW_MAP || pipeline.indirect != LitIndirectMode::AMBIENT || pipeline.screen.any())))) {
            YR_DEBUG_ALERT("LitMaterial::create: 스킨 판은 FLOAT 정점·SHADOW_MAP·AMBIENT·화면 공간 없음만(그 밖은 컴퓨트 스키닝)");
            return false;
        }
        const ShaderModule& fs = fragment ? *fragment : pipeline.fragmentShader;
        const ShaderModule* srgb = fragment ? srgbFragment : (pipeline.srgbFragmentShader ? &pipeline.srgbFragmentShader : nullptr);
        // forward+ 변형: 파이프라인에 forward+ 판이 있을 때만. 사용자 조각을 주면 그 짝(없으면 변형 없음), 아니면 빌트인 짝.
        const bool clusters = static_cast<bool>(pipeline.clusterVertexShader);
        const ShaderModule* cfs = !clusters ? nullptr : clusterFragment ? clusterFragment : fragment ? nullptr : &pipeline.clusterFragmentShader;
        const ShaderModule* cfsSrgb = !cfs ? nullptr : clusterFragment ? clusterSrgbFragment
                                    : (pipeline.clusterSrgbFragmentShader ? &pipeline.clusterSrgbFragmentShader : nullptr);
        UniformBuffer ub = valueBuffer;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(Values);
            uo.initialData = &values;
            ub = Graphics::createUniformBuffer(uo);
        }
        ShaderResourceSet s;
        if (ub) {
            const Texture* fallback[LIT_TEXTURE_COUNT] = { &pipeline.white, &pipeline.flatNormal, &pipeline.white, &pipeline.white };
            const UniformBuffer* ubs[1] = { &ub };
            const Texture* ts[LIT_TEXTURE_COUNT + 1];   // 넷 + 관절(lit_material.glsl materialJoints)
            for (uint32_t i = 0; i < LIT_TEXTURE_COUNT; ++i) { ts[i] = textures[i] ? &textures[i] : fallback[i]; }
            ts[LIT_TEXTURE_COUNT] = skin ? &skinJoints : &pipeline.identityJoints;
            const Sampler* ss[2] = { sampler ? &sampler : &pipeline.sampler, &pipeline.jointSampler };
            ShaderResourceSetCreationOptions o;
            o.shader = &fs;
            o.set = 2;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            o.textures = ts;
            o.textureCount = LIT_TEXTURE_COUNT + 1;
            o.samplers = ss;
            o.samplerCount = 2;
            s = Graphics::createShaderResourceSet(o);
        }
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LitMaterial::create: 값 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        // ray query 판(LitShadowMode::RAY_QUERY, 빌트인 조각일 때): 불투명·반투명은 정점도 광선 판이고 세트 1 광선 판으로 그립니다.
        const bool rq = !fragment && pipeline.shadowMode == LitShadowMode::RAY_QUERY;
        const bool mask = !fragment && pipeline.shadowMode == LitShadowMode::RAY_MASK;   // 마스크 판(머리말 "그림자")
        const bool ao = !fragment && pipeline.screen.any();   // 머리말 "화면 공간"(켠 조합의 판, 프로브 판도 이것)
        const bool probes = !fragment && pipeline.indirect == LitIndirectMode::PROBES;   // 머리말 "간접광"
        PipelineCreationOptions po;
        pipeline.depthPrepassOptions(&po, skin ? &pipeline.skinVertexShader : nullptr);   // 정점 꼴·정점 셰이더·깊이 시험은 종류 셋이 같음
        if (skin) {
            po.vertexAttributes = LIT_SKIN_VERTEX_ATTRIBUTES;
            po.vertexAttributeCount = 6;
            po.vertexStride = LIT_SKIN_VERTEX_STRIDE;
        }
        const ShaderModule* const plainVs = skin ? &pipeline.skinVertexShader : &pipeline.vertexShader;
        const ShaderModule* const motionVs = skin ? &pipeline.skinMotionVertexShader : &pipeline.motionVertexShader;
        const ShaderModule* const clusterVs = skin ? &pipeline.skinClusterVertexShader : &pipeline.clusterVertexShader;
        const Culling cull = doubleSided ? Culling::NONE : Culling::BACK;   // setDoubleSided
        po.cullMode = cull;
        if (mode_ == LitMode::SOLID) {
            setPass(pipeline.depthPrepass(), po);
            PipelineCreationOptions dn;   // 깊이·법선 선행(머리말 "깊이·법선 선행") — 조각 셰이더를 바꾼 머티리얼도 같은 조리법
            pipeline.depthNormalPrepassOptions(&dn, plainVs);
            dn.vertexAttributes = po.vertexAttributes;
            dn.vertexAttributeCount = po.vertexAttributeCount;
            dn.vertexStride = po.vertexStride;
            dn.cullMode = cull;
            setPass(pipeline.depthNormalPrepass(), dn);
            // 깊이 선행 판(머리말 "깊이 선행 판", 켠 것만): 표면 판은 조각이 세트 2 를 읽고, 모션 판은 정점이 lit_motion.vert. 색 쓰기는 쓰는 칸만.
            if (pipeline.depthSurfacePrepass().isValid()) {
                dn.fragmentShader = &pipeline.depthSurfaceFragmentShader;
                setPass(pipeline.depthSurfacePrepass(), dn);
            }
            dn.vertexShader = motionVs;
            dn.colorWriteMask[1] = COLOR_WRITE_ALL;
            if (pipeline.depthNormalMotionPrepass().isValid()) {
                dn.fragmentShader = &pipeline.depthMotionFragmentShader;
                setPass(pipeline.depthNormalMotionPrepass(), dn);
            }
            if (pipeline.depthSurfaceMotionPrepass().isValid()) {
                dn.fragmentShader = &pipeline.depthSurfaceMotionFragmentShader;
                setPass(pipeline.depthSurfaceMotionPrepass(), dn);
            }
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = COLOR_WRITE_ALL; }
            po.fragmentShader = &fs;
            po.depthStencil.comparison = CompareOp::EQUAL;
            po.depthStencil.depthWrite = false;
            if (rq) { po.vertexShader = &pipeline.rayQueryVertexShader; }
            if (mask) { po.vertexShader = &pipeline.rayMaskVertexShader; }
            if (probes) { po.vertexShader = &pipeline.probeVertexShader; }
            if (ao) { po.vertexShader = &pipeline.screenVertexShader; }
            setPass(pipeline.opaque(), po);
            if (rq) { setRayQueryViewSet(pipeline.opaque(), true); }
            if (mask) { setRayShadowMaskViewSet(pipeline.opaque(), true); }
            if (probes) { setProbeViewSet(pipeline.opaque(), true); }
            if (ao) { setScreenSpaceViewSet(pipeline.opaque(), pipeline.screen); }
            po.vertexShader = plainVs;
            if (srgb) { setSrgbFragmentShader(pipeline.opaque(), srgb); }
            if (cfs) { setLightClusterShaders(pipeline.opaque(), clusterVs, cfs, cfsSrgb); }
            clearPass(pipeline.transparent());
            // deferred(머리말 "G 버퍼"): 깊이 선행 없이 GREATER·씀. 빌트인 조명이면 G 버퍼, 바꾼 조명이면 forward 전용(같은 조리법).
            po.depthStencil.comparison = CompareOp::GREATER;
            po.depthStencil.depthWrite = true;
            if (fragment) {
                clearPass(pipeline.gbuffer());
                if (pipeline.gbufferMotion().isValid()) { clearPass(pipeline.gbufferMotion()); }
                setPass(pipeline.forwardOnly(), po);
                if (srgb) { setSrgbFragmentShader(pipeline.forwardOnly(), srgb); }
                if (cfs) { setLightClusterShaders(pipeline.forwardOnly(), clusterVs, cfs, cfsSrgb); }
            }
            else {
                clearPass(pipeline.forwardOnly());
                po.fragmentShader = &pipeline.gbufferFragmentShader;
                if (pipeline.output == LitOutput::TONEMAPPED) { po.colorWriteMask[0] = 0; }   // 누적은 조명 패스가 씀
                setPass(pipeline.gbuffer(), po);
                if (pipeline.gbufferMotion().isValid()) {   // 모션 판(머리말 "G 버퍼"): 정점 lit_motion.vert, 조각 lit_gbuffer_motion.frag
                    PipelineCreationOptions gm = po;
                    gm.vertexShader = motionVs;
                    gm.fragmentShader = &pipeline.gbufferMotionFragmentShader;
                    setPass(pipeline.gbufferMotion(), gm);
                }
            }
            PipelineCreationOptions so;
            pipeline.shadowOptions(&so);
            so.vertexAttributes = po.vertexAttributes;
            so.vertexAttributeCount = po.vertexAttributeCount;
            so.vertexStride = po.vertexStride;
            if (customShadowBias) {
                so.depthStencil.depthBiasConstant = shadowBias[0];
                so.depthStencil.depthBiasSlope = shadowBias[1];
                so.depthStencil.depthBiasClamp = shadowBias[2];
            }
            shadowVertexShader = *plainVs;
            so.vertexShader = &shadowVertexShader;
            so.cullMode = cull;
            if (pipeline.shadow().isValid()) { setPass(pipeline.shadow(), so); }   // 마스크 판은 그림자 종류가 없음
            shadowRecipe = so;
        }
        else {
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = COLOR_WRITE_ALL; }
            po.fragmentShader = &fs;
            po.depthStencil.comparison = CompareOp::GREATER;
            po.depthStencil.depthWrite = false;
            po.alphaBlend[0] = AlphaBlend::normal();
            clearPass(pipeline.depthPrepass());
            clearPass(pipeline.opaque());
            if (pipeline.shadow().isValid()) { clearPass(pipeline.shadow()); }   // 반투명은 그림자를 드리우지 않음
            clearPass(pipeline.gbuffer());
            clearPass(pipeline.forwardOnly());
            clearPass(pipeline.depthNormalPrepass());
            for (const ScenePass k : { pipeline.depthSurfacePrepass(), pipeline.depthNormalMotionPrepass(), pipeline.depthSurfaceMotionPrepass() }) {
                if (k.isValid()) { clearPass(k); }
            }
            if (pipeline.gbufferMotion().isValid()) { clearPass(pipeline.gbufferMotion()); }
            if (rq) { po.vertexShader = &pipeline.rayQueryVertexShader; }
            if (mask) { po.vertexShader = &pipeline.rayMaskVertexShader; }
            if (probes) { po.vertexShader = &pipeline.probeVertexShader; }
            if (ao) { po.vertexShader = &pipeline.screenVertexShader; }
            setPass(pipeline.transparent(), po);
            if (rq) { setRayQueryViewSet(pipeline.transparent(), true); }
            if (mask) { setRayShadowMaskViewSet(pipeline.transparent(), true); }
            if (probes) { setProbeViewSet(pipeline.transparent(), true); }
            if (ao) { setScreenSpaceViewSet(pipeline.transparent(), pipeline.screen); }
            if (srgb) { setSrgbFragmentShader(pipeline.transparent(), srgb); }
            if (cfs) { setLightClusterShaders(pipeline.transparent(), clusterVs, cfs, cfsSrgb); }
        }
        valueBuffer = ub;
        jointsBound = skin ? skinJoints : pipeline.identityJoints;
        jointSampler = pipeline.jointSampler;
        this->pipeline = &pipeline;
        customFragments[0] = fragment ? *fragment : ShaderModule();
        customFragments[1] = srgbFragment ? *srgbFragment : ShaderModule();
        customFragments[2] = clusterFragment ? *clusterFragment : ShaderModule();
        customFragments[3] = clusterSrgbFragment ? *clusterSrgbFragment : ShaderModule();
        defaults[0] = pipeline.white;
        defaults[1] = pipeline.flatNormal;
        defaults[2] = pipeline.white;
        defaults[3] = pipeline.white;
        defaultSampler = pipeline.sampler;
        shader = fs;
        shadowKind = pipeline.shadow();
        litKinds[0] = pipeline.depthPrepass();
        litKinds[1] = pipeline.opaque();
        litKinds[2] = pipeline.transparent();
        litKinds[3] = pipeline.shadow();
        litKinds[4] = pipeline.gbuffer();
        litKinds[5] = pipeline.forwardOnly();
        litKinds[6] = pipeline.depthNormalPrepass();
        litKinds[7] = pipeline.depthSurfacePrepass();
        litKinds[8] = pipeline.depthNormalMotionPrepass();
        litKinds[9] = pipeline.depthSurfaceMotionPrepass();
        litKinds[10] = pipeline.gbufferMotion();
        mode = mode_;
        setTranslucent(mode_ == LitMode::BLENDED);   // TLAS 인스턴스 마스크(spec-09d 축 6)
        setSet(s);
        return true;
    }

    bool LitMaterial::setDoubleSided(bool on) {
        if (on == doubleSided) { return true; }
        doubleSided = on;
        const Culling cull = on ? Culling::NONE : Culling::BACK;
        shadowRecipe.cullMode = cull;
        if (!isCreated()) { return true; }
        // 조리법이 있는 종류(모드에 따라 다름)만 바꿉니다. 그림자 기억(shadowRecipe)도 같이 바꿔 setShadowBias 가 되돌리지 않게 합니다.
        for (const ScenePass& k : litKinds) {
            if (hasPass(k)) { setCullMode(k, cull); }
        }
        return true;
    }

    bool LitMaterial::upload() {
        if (!valueBuffer) { return true; }
        return valueBuffer.update(&values);
    }

    bool LitMaterial::setBaseColor(const vec4& c) {
        for (int i = 0; i < 4; ++i) {
            if (!(c.entry[i] >= 0.0f && std::isfinite(c.entry[i]))) { YR_DEBUG_ALERT("LitMaterial::setBaseColor: 음수이거나 유한하지 않은 성분"); return false; }
        }
        values.baseColor = c;
        return upload();
    }

    bool LitMaterial::setMetallic(float m) {
        if (!(m >= 0.0f && m <= 1.0f)) { YR_DEBUG_ALERT("LitMaterial::setMetallic: 0~1 밖"); return false; }
        values.params.x = m;
        return upload();
    }

    bool LitMaterial::setRoughness(float r) {
        if (!(r >= 0.0f && r <= 1.0f)) { YR_DEBUG_ALERT("LitMaterial::setRoughness: 0~1 밖"); return false; }
        values.params.y = r;
        return upload();
    }

    bool LitMaterial::setEmissive(const vec3& e) {
        if (!(e.x >= 0.0f && e.y >= 0.0f && e.z >= 0.0f && std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.z))) {
            YR_DEBUG_ALERT("LitMaterial::setEmissive: 음수이거나 유한하지 않은 성분");
            return false;
        }
        values.emissive = vec4(e.x, e.y, e.z, 0.0f);
        return upload();
    }

    bool LitMaterial::setNormalScale(float s) {
        if (!std::isfinite(s)) { YR_DEBUG_ALERT("LitMaterial::setNormalScale: 유한하지 않음"); return false; }
        values.params.z = s;
        return upload();
    }

    bool LitMaterial::setTexture(LitTexture slot, const Texture* texture) {
        const uint32_t i = static_cast<uint32_t>(slot);
        if (i >= LIT_TEXTURE_COUNT) { YR_DEBUG_ALERT("LitMaterial::setTexture: 자리가 열거형 밖", i); return false; }
        textures[i] = texture ? *texture : Texture();
        return rebuildSet("LitMaterial::setTexture: 세트를 만들지 못함");
    }

    bool LitMaterial::setSampler(const Sampler* sampler_) {
        sampler = sampler_ ? *sampler_ : Sampler();
        return rebuildSet("LitMaterial::setSampler: 세트를 만들지 못함");
    }

    bool LitMaterial::setShadowBias(float constant, float slope, float clamp) {
        if (!std::isfinite(constant) || !std::isfinite(slope) || !std::isfinite(clamp)) { YR_DEBUG_ALERT("LitMaterial::setShadowBias: 유한하지 않음"); return false; }
        shadowBias[0] = constant;
        shadowBias[1] = slope;
        shadowBias[2] = clamp;
        customShadowBias = true;
        if (isCreated() && mode == LitMode::SOLID && shadowKind.isValid()) {
            shadowRecipe.depthStencil.depthBiasConstant = constant;
            shadowRecipe.depthStencil.depthBiasSlope = slope;
            shadowRecipe.depthStencil.depthBiasClamp = clamp;
            setPass(shadowKind, shadowRecipe);
        }
        return true;
    }

    bool LitMaterial::setSkinJoints(const Texture* joints) {
        if (isCreated()) { YR_DEBUG_ALERT("LitMaterial::setSkinJoints: create 뒤(스킨 판은 create 전에 정함)"); return false; }
        skinJoints = joints ? *joints : Texture();
        return true;
    }

    Material* LitMaterial::createSkinnedCopy(const Texture& joints) const {
        if (!isCreated() || !pipeline || !joints) { return nullptr; }
        UniquePtr<LitMaterial> m(new LitMaterial());
        m->values = values;
        for (uint32_t i = 0; i < LIT_TEXTURE_COUNT; ++i) { m->textures[i] = textures[i]; }
        m->sampler = sampler;
        m->doubleSided = doubleSided;
        m->customShadowBias = customShadowBias;
        for (int i = 0; i < 3; ++i) { m->shadowBias[i] = shadowBias[i]; }
        m->skinJoints = joints;
        const ShaderModule* f[4];
        for (int i = 0; i < 4; ++i) { f[i] = customFragments[i] ? &customFragments[i] : nullptr; }
        if (!m->create(*pipeline, mode, f[0], f[1], f[2], f[3])) { return nullptr; }
        return m.release();
    }

    bool LitMaterial::rebuildSet(const char* what) {
        if (!valueBuffer) { return true; }
        const UniformBuffer* ubs[1] = { &valueBuffer };
        const Texture* ts[LIT_TEXTURE_COUNT + 1];
        for (uint32_t i = 0; i < LIT_TEXTURE_COUNT; ++i) { ts[i] = textures[i] ? &textures[i] : &defaults[i]; }
        ts[LIT_TEXTURE_COUNT] = &jointsBound;
        const Sampler* ss[2] = { sampler ? &sampler : &defaultSampler, &jointSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shader;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = LIT_TEXTURE_COUNT + 1;
        o.samplers = ss;
        o.samplerCount = 2;
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT(what, static_cast<uint32_t>(Graphics::lastResult())); }
            (void)what;   // 릴리스에서는 알림이 비어 쓰지 않음
            return false;
        }
        setSet(s);
        return true;
    }

    // ================================================================ CSM 도우미

    bool csmSplits(float zNear, float zFar, float lambda, uint32_t count, float* out) {
        if (!(zNear > 0.0f && zFar > zNear && std::isfinite(zFar) && lambda >= 0.0f && lambda <= 1.0f && count >= 1 && out)) {
            YR_DEBUG_ALERT("csmSplits: 잘못된 인자");
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const float t = float(i + 1) / float(count);
            const float logSplit = zNear * std::pow(zFar / zNear, t);
            const float linSplit = zNear + (zFar - zNear) * t;
            out[i] = lambda * logSplit + (1.0f - lambda) * linSplit;
        }
        out[count - 1] = zFar;   // 끝은 정확히
        return true;
    }

    bool csmCascade(const cmat4& camera, float fovY, float aspect, const vec3& lightDirection, float splitNear, float splitFar,
                    uint32_t resolution, CsmCascade* out) {
        const float dirLength = lightDirection.length();
        if (!(splitNear > 0.0f && splitFar > splitNear && std::isfinite(splitFar) && fovY > 0.0f && fovY < 3.14159265f && aspect > 0.0f
              && std::isfinite(aspect) && resolution >= 2 && dirLength > 0.0f && std::isfinite(dirLength) && out)) {
            YR_DEBUG_ALERT("csmCascade: 잘못된 인자");
            return false;
        }
        // 조각을 감싸는 구: 축 위 중심 zc 에서 가까운·먼 모서리까지 거리가 같게(먼 쪽을 넘으면 먼 면 중심), k = tan²(fovY/2)(1 + aspect²).
        const float t = std::tan(fovY * 0.5f), k = t * t * (1.0f + aspect * aspect);
        const float n = splitNear, f = splitFar;
        const float zc = yr::min((n + f) * (1.0f + k) * 0.5f, f);
        // 스냅이 중심을 축마다 반 텍셀(r / resolution)까지 옮기므로 반지름에 여유(× (1 + 2/resolution))를 둡니다:
        // r(1 − 1/res) ≥ 감싸는 반지름 이면 옮긴 뒤에도 덮고, res ≥ 2 에서 이 여유로 성립합니다. r 은 카메라 자세와 무관해(조각·시야·비율만)
        // 카메라가 움직여도 크기가 그대로입니다.
        const float r = std::sqrt((f - zc) * (f - zc) + f * f * k) * (1.0f + 2.0f / float(resolution));
        const vec4 c4 = camera * vec4(0.0f, 0.0f, zc, 1.0f);
        const vec3 forward = lightDirection / dirLength;
        const vec3 up = std::abs(forward.y) > 0.99f ? vec3(1.0f, 0.0f, 0.0f) : vec3(0.0f, 1.0f, 0.0f);
        // 빛 공간(회전만, 원점)에서 중심을 텍셀에 맞춤
        const cmat4 lightRotation = lookTo<cmat4>(vec3(0.0f, 0.0f, 0.0f), forward, up);
        cmat4 lightRotationInverse;
        if (!lightRotation.affineInverse(&lightRotationInverse)) { YR_DEBUG_ALERT("csmCascade: 빛 방향으로 기저를 만들 수 없음"); return false; }
        const float texel = 2.0f * r / float(resolution);
        vec4 lc = lightRotation * vec4(c4.x, c4.y, c4.z, 1.0f);
        lc.x = std::round(lc.x / texel) * texel;
        lc.y = std::round(lc.y / texel) * texel;
        const vec4 snapped = lightRotationInverse * lc;
        const vec3 center(snapped.x, snapped.y, snapped.z);
        const vec3 eye = center - forward * (r * 3.0f);   // 구 앞(빛 쪽)으로 지름만큼 더
        const cmat4 view = lookTo<cmat4>(eye, forward, up);
        cmat4 global;
        if (!view.affineInverse(&global)) { YR_DEBUG_ALERT("csmCascade: 빛 방향으로 기저를 만들 수 없음"); return false; }
        out->position = eye;
        out->rotation = quat::fromRotation(global);
        out->projection = orthographic<cmat4>(-r, r, -r, r, 0.0f, r * 4.0f, ClipConvention::STANDARD);
        out->viewProj = out->projection * view;
        return true;
    }

    // ================================================================ ToneMapper

    ToneMapper::~ToneMapper() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (graph && hasSuccessor(graph)) {
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
            if (subpass && subpass->getRecorder() == this) { subpass->setRecorder(nullptr); }
        }
    }

    bool ToneMapper::create(const ShaderModule* fragment, const ShaderModule* srgbFragment) {
        if (!fragment != !srgbFragment) { YR_DEBUG_ALERT("ToneMapper::create: 조각 셰이더 짝 중 하나만 줌"); return false; }
        if (fragment && (!*fragment || !*srgbFragment)) { YR_DEBUG_ALERT("ToneMapper::create: 빈 셰이더 모듈"); return false; }
        if (isCreated()) {
            if (!fragment && !customShaders) { return true; }
            if (fragment && customShaders && fragment->get() == fragmentShader.get() && srgbFragment->get() == srgbFragmentShader.get()) { return true; }
        }
        ShaderModuleCreationOptions so;
        ShaderModule vs = vertexShader;
        if (!vs) {
            so.data = tonemap_vert_yrsh;
            so.size = tonemap_vert_yrsh_size;
            vs = Graphics::createShaderModule(so);
        }
        ShaderModule fs, fsSrgb, ifs, ifsSrgb;
        if (fragment) {
            fs = ifs = *fragment;
            fsSrgb = ifsSrgb = *srgbFragment;
        }
        else if (vs) {
            so.data = tonemap_frag_yrsh;
            so.size = tonemap_frag_yrsh_size;
            fs = Graphics::createShaderModule(so);
            so.data = tonemap_srgb_frag_yrsh;
            so.size = tonemap_srgb_frag_yrsh_size;
            fsSrgb = fs ? Graphics::createShaderModule(so) : ShaderModule();
            so.data = tonemap_input_frag_yrsh;
            so.size = tonemap_input_frag_yrsh_size;
            ifs = fsSrgb ? Graphics::createShaderModule(so) : ShaderModule();
            so.data = tonemap_input_srgb_frag_yrsh;
            so.size = tonemap_input_srgb_frag_yrsh_size;
            ifsSrgb = ifs ? Graphics::createShaderModule(so) : ShaderModule();
        }
        Sampler smp = sampler;
        if (!smp && vs && ifsSrgb) {
            SamplerCreationOptions sa;
            sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
            smp = Graphics::createSampler(sa);
        }
        if (!vs || !ifsSrgb || !smp) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ToneMapper::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        inputFragmentShader = ifs;
        inputSrgbFragmentShader = ifsSrgb;
        inputMsFragmentShader = ShaderModule();   // 다중 표본 판은 표본 > 1 사슬을 처음 볼 때(execute — GLES·WebGL 에는 그 블롭이 없음)
        inputMsSrgbFragmentShader = ShaderModule();
        customShaders = fragment != nullptr;
        sampler = smp;
        cache.clear();   // 조각 셰이더가 바뀜
        set = ShaderResourceSet();
        priorSource = Texture();
        priorSet = ShaderResourceSet();
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
        if (source) { rebuildSet(); }
        return true;
    }

    bool ToneMapper::setSource(const Texture* hdr) {
        if (hdr && *hdr && hdr->get() == source.get() && set) { return true; }
        if (hdr && *hdr && hdr->get() == priorSource.get() && priorSet) {   // 번갈아 주는 원본(핑퐁): 세트를 맞바꿈
            std::swap(source, priorSource);
            std::swap(set, priorSet);
            return true;
        }
        priorSource = source;
        priorSet = set;
        source = hdr ? *hdr : Texture();
        set = ShaderResourceSet();
        if (!source || !isCreated()) { return true; }
        return rebuildSet();
    }

    bool ToneMapper::rebuildSet() {
        const Texture* ts[1] = { &source };
        const Sampler* ss[1] = { &sampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = ts;
        o.textureCount = 1;
        o.samplers = ss;
        o.samplerCount = 1;
        set = Graphics::createShaderResourceSet(o);
        if (!set) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ToneMapper::setSource: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    void ToneMapper::setExposure(float e) {
        if (!(e > 0.0f && std::isfinite(e))) { YR_DEBUG_ALERT("ToneMapper::setExposure: 0 이하이거나 유한하지 않음"); return; }
        exposure = e;
    }

    void ToneMapper::setCurve(ToneMapCurve c) {
        if (c != ToneMapCurve::ACES && c != ToneMapCurve::REINHARD && c != ToneMapCurve::NONE) {
            YR_DEBUG_ALERT("ToneMapper::setCurve: 곡선이 열거형 밖", static_cast<uint32_t>(c));
            return;
        }
        curve = c;
    }

    bool ToneMapper::setTarget(PassGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        pass = node;
        graph = node;
        key = key_;
        return true;
    }

    bool ToneMapper::setTarget(PresentGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        present = node;
        graph = node;
        key = key_;
        return true;
    }

    bool ToneMapper::setTarget(SubpassGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        subpass = node;
        graph = node;
        key = key_;
        return true;
    }

    void ToneMapper::clearTarget() {
        if (graph && hasSuccessor(graph)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            GfxGraph* node = pass ? static_cast<GfxGraph*>(pass) : present ? static_cast<GfxGraph*>(present) : static_cast<GfxGraph*>(subpass);
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
            if (subpass && subpass->getRecorder() == this) { subpass->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        pass = nullptr;
        present = nullptr;
        subpass = nullptr;
        graph = nullptr;
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
    }

    void ToneMapper::execute() {
        // 노드가 먼저 소멸하거나 키를 덮어쓰면 이것은 그 노드의 선행이 아니므로 실행되지 않는다. 그 정리는 clearTarget 몫.
        if (!graph || !isCreated()) { return; }
        TargetLayout layout;
        if (pass) {
            const RenderPass& rp = pass->getPass();
            if (!rp) { return; }
            layout = rp.targetLayout();
        }
        else if (present) {
            layout = present->targetLayout();
            if (layout.color[0] == TextureFormat::NONE) { return; }   // 스왑체인 전
        }
        else {
            const RenderPassChain& chain = subpass->getChain();
            const RenderPass rp = chain.pass(subpass->getSubpass());
            if (!rp) { return; }
            // 표본 > 1 사슬(spec-04q G9c): 표본마다 도는 판(빌트인 tonemap_input*_ms — 처음 쓸 때 만듦, 윗단 짝이면 그것 그대로)
            const bool ms = rp.targetLayout().samples > 1;
            if (ms && !customShaders && !inputMsSrgbFragmentShader) {
                ShaderModuleCreationOptions so;
                so.data = tonemap_input_ms_frag_yrsh;
                so.size = tonemap_input_ms_frag_yrsh_size;
                ShaderModule m = Graphics::createShaderModule(so);
                so.data = tonemap_input_srgb_ms_frag_yrsh;
                so.size = tonemap_input_srgb_ms_frag_yrsh_size;
                ShaderModule ms2 = m ? Graphics::createShaderModule(so) : ShaderModule();
                if (!ms2) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ToneMapper: 다중 표본 입력 판 셰이더를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
                inputMsFragmentShader = m;
                inputMsSrgbFragmentShader = ms2;
            }
            const ShaderModule& inputShader = ms && !customShaders ? inputMsFragmentShader : inputFragmentShader;
            // 입력 세트: 사슬을 갈아 끼웠으면 다시(세트 0 은 입력 첨부뿐이라 두 판의 레이아웃이 같음)
            if (inputChain.get() != chain.get()) {
                ShaderResourceSetCreationOptions o;
                o.shader = &inputShader;
                o.set = 0;
                o.inputChain = &chain;
                o.inputSubpass = subpass->getSubpass();
                inputSet = Graphics::createShaderResourceSet(o);
                if (!inputSet) {   // 다음 실행에서 다시
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ToneMapper: 입력 세트를 만들지 못함(사슬 꼴은 yr_lit.h 머리말 \"톤 매핑 패스\")", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    inputChain = RenderPassChain();
                    return;
                }
                inputChain = chain;
            }
            layout = rp.targetLayout();
        }
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        // 인코딩은 쓰는 첫 색 칸의 포맷으로(사슬 판은 첨부 1)
        TextureFormat out = TextureFormat::NONE;
        for (uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS && out == TextureFormat::NONE; ++a) { out = layout.color[a]; }
        const bool srgb = out == TextureFormat::RGBA8_SRGB || out == TextureFormat::BGRA8_SRGB;
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        if (subpass) {
            const bool ms = layout.samples > 1 && !customShaders;
            po.fragmentShader = srgb ? (ms ? &inputMsSrgbFragmentShader : &inputSrgbFragmentShader) : (ms ? &inputMsFragmentShader : &inputFragmentShader);
        }
        else { po.fragmentShader = srgb ? &srgbFragmentShader : &fragmentShader; }
        po.cullMode = Culling::NONE;   // 회전·뒤집기로 감김이 바뀜
        po.targets = layout;
        Pipeline p = Graphics::createPipeline(po);
        if (!p) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }   // 다음 실행에서 다시
            YR_DEBUG_ALERT("ToneMapper: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack({ layout, std::move(p) });
    }

    void ToneMapper::record(RenderPass& pass_) {
        const ShaderResourceSet& s = subpass ? inputSet : set;
        if (!s) { return; }
        const TargetLayout layout = pass_.targetLayout();
        const Pipeline* pipeline = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { pipeline = c.pipeline ? &c.pipeline : nullptr; break; }
        }
        if (!pipeline) { return; }   // 이 배치는 아직 준비 전(첫 프레임·포맷 바뀐 프레임) 또는 실패
        const ClipConvention c = pass_.clipConvention();
        const float params[4] = {
            (c == ClipConvention::STANDARD || c == ClipConvention::Z_MINUS1) ? 1.0f : 0.0f,
            float(pass_.rotationQuarters()),
            exposure,
            float(static_cast<uint32_t>(curve)),
        };
        DrawItem d;
        d.pipeline = pipeline;
        d.sets[0] = &s;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass_.record(d);
    }
}

namespace yr {
    // ================================================================ DeferredLighting

    DeferredLighting::~DeferredLighting() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
        if (passNode && hasSuccessor(passNode) && passNode->getRecorder() == this) { passNode->setRecorder(nullptr); }
    }

    bool DeferredLighting::create(const LitPipeline& pipeline) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("DeferredLighting::create: 만들지 않은 LitPipeline"); return false; }
        const LitOutput output_ = pipeline.getOutput();
        const bool mask = pipeline.getShadowMode() == LitShadowMode::RAY_MASK;   // 마스크 판(머리말 "조명 패스", HDR 만)
        // 접촉 판(머리말 "접촉 판 deferred", HDR·SHADOW_MAP 만 — LitPipeline 이 거름): 마스크 판과 같이 나눈 보통 패스
        const bool contact = pipeline.getScreenSpace().has(LitScreenSpace::CONTACT_SHADOW);
        if (isCreated() && output_ == output && mask == maskMode && contact == contactMode) { return true; }
        if (isCreated() && (mask || contact) != (maskMode || contactMode) && (node || passNode)) {
            YR_DEBUG_ALERT("DeferredLighting::create: 타깃을 건 채 나눈 판(마스크·접촉) 여부를 바꿈(먼저 clearTarget)");
            return false;
        }
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        if (mask) { so.data = deferred_lighting_raymask_frag_yrsh; so.size = deferred_lighting_raymask_frag_yrsh_size; }
        else if (contact) { so.data = deferred_lighting_contact_frag_yrsh; so.size = deferred_lighting_contact_frag_yrsh_size; }
        else
#endif
        if (output_ == LitOutput::HDR) { so.data = deferred_lighting_frag_yrsh; so.size = deferred_lighting_frag_yrsh_size; }
        else { so.data = deferred_lighting_tonemap_frag_yrsh; so.size = deferred_lighting_tonemap_frag_yrsh_size; }
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        // 마스크 판은 RT 판 표시라 RAY_QUERY 없는 백엔드에서 UNSUPPORTED(LitPipeline 이 이미 거름 — 조용히)
        if (mask && !fs) { return false; }
        ShaderModule fsSrgb;
        if (output_ == LitOutput::TONEMAPPED && fs) {
            so.data = deferred_lighting_tonemap_srgb_frag_yrsh;
            so.size = deferred_lighting_tonemap_srgb_frag_yrsh_size;
            fsSrgb = Graphics::createShaderModule(so);
        }
        const bool baseOk = fs && (output_ == LitOutput::HDR || fsSrgb);
        // forward+ 판: 저장 버퍼가 있는 백엔드만(접촉 판은 없음). 만들지 못하면 전체를 실패로 둡니다(LitPipeline 과 같음).
        ShaderModule cfs, cfsSrgb;
        const bool clusters = !contact && Graphics::supports(GfxFeature::STORAGE_BUFFER);
        if (clusters && baseOk) {
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
            if (mask) { so.data = deferred_lighting_raymask_cluster_frag_yrsh; so.size = deferred_lighting_raymask_cluster_frag_yrsh_size; }
            else
#endif
            if (output_ == LitOutput::HDR) { so.data = deferred_lighting_cluster_frag_yrsh; so.size = deferred_lighting_cluster_frag_yrsh_size; }
            else { so.data = deferred_lighting_cluster_tonemap_frag_yrsh; so.size = deferred_lighting_cluster_tonemap_frag_yrsh_size; }
            cfs = Graphics::createShaderModule(so);
            if (output_ == LitOutput::TONEMAPPED && cfs) {
                so.data = deferred_lighting_cluster_tonemap_srgb_frag_yrsh;
                so.size = deferred_lighting_cluster_tonemap_srgb_frag_yrsh_size;
                cfsSrgb = Graphics::createShaderModule(so);
            }
        }
        Sampler smp;
        if ((mask || contact) && baseOk) {
            SamplerCreationOptions sa;
            sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
            smp = Graphics::createSampler(sa);
        }
        if (!baseOk || (clusters && !(cfs && (output_ == LitOutput::HDR || cfsSrgb))) || ((mask || contact) && !smp)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DeferredLighting::create: 셰이더를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        maskMode = mask;
        contactMode = contact;
        nearest = smp;
        sourceSet = ShaderResourceSet();
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        clusterFragmentShader = cfs;
        clusterSrgbFragmentShader = cfsSrgb;
        output = output_;
        cache.clear();
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
        return true;
    }

    void DeferredLighting::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool DeferredLighting::setTarget(SubpassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("DeferredLighting::setTarget: nullptr"); return false; }
        if (maskMode || contactMode) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 나눈 판(마스크·접촉)은 보통 패스(PassGraph)에 그림"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    bool DeferredLighting::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("DeferredLighting::setTarget: nullptr"); return false; }
        if (!maskMode && !contactMode) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 보통 패스 타깃은 나눈 판(마스크·접촉)만(만들기 전이거나 사슬 판)"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        passNode = node_;
        key = key_;
        return true;
    }

    bool DeferredLighting::setSources(const Texture& baseColor, const Texture& normal, const Texture& material, const Texture& depth) {
        if ((!maskMode && !contactMode) || !baseColor || !normal || !material || !depth) {
            YR_DEBUG_ALERT("DeferredLighting::setSources: 나눈 판(마스크·접촉)이 아니거나(만들기 전) 빈 텍스처");
            return false;
        }
        const Texture* t[4] = { &baseColor, &normal, &material, &depth };
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = 4;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("DeferredLighting::setSources: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        sourceSet = made;
        return true;
    }

    void DeferredLighting::clearTarget() {
        if (node && hasSuccessor(node)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        if (passNode && hasSuccessor(passNode)) {
            if (passNode->getRecorder() == this) { passNode->setRecorder(nullptr); }
            if (passNode->getPredecessor(key) == static_cast<ExecGraph*>(this)) { passNode->setPredecessor(key, nullptr); }
        }
        node = nullptr;
        passNode = nullptr;
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
    }

    void DeferredLighting::execute() {
        // 노드가 먼저 소멸하거나 키를 덮어쓰면 이것은 그 노드의 선행이 아니므로 실행되지 않는다. 그 정리는 clearTarget 몫.
        if ((!node && !passNode) || !isCreated()) { return; }
        const RenderPass pass = passNode ? passNode->getPass() : node->getChain().pass(node->getSubpass());
        if (!pass) { return; }
        // 입력 세트: 사슬을 갈아 끼웠으면 다시(세트 0 은 입력 첨부뿐이라 조각 셰이더 판끼리 레이아웃이 같음). 나눈 판은 setSources 의 세트.
        const RenderPassChain& chain = passNode ? inputChain : node->getChain();
        if (!passNode && inputChain.get() != chain.get()) {
            ShaderResourceSetCreationOptions o;
            o.shader = &fragmentShader;
            o.set = 0;
            o.inputChain = &chain;
            o.inputSubpass = node->getSubpass();
            inputSet = Graphics::createShaderResourceSet(o);
            if (!inputSet) {   // 다음 실행에서 다시
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("DeferredLighting: 입력 세트를 만들지 못함(사슬 꼴은 yr_lit.h 머리말)", static_cast<uint32_t>(Graphics::lastResult()));
                }
                inputChain = RenderPassChain();
                return;
            }
            inputChain = chain;
        }
        const TargetLayout layout = pass.targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = srgb && srgbFragmentShader ? &srgbFragmentShader : &fragmentShader;
        po.cullMode = Culling::NONE;   // 회전·뒤집기로 감김이 바뀜
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        if (output == LitOutput::HDR) {   // 빛을 누적에 더함
            po.alphaBlend[0] = AlphaBlend{ BlendOperator::ADD, BlendOperator::ADD, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE };
        }
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po), Pipeline() };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }   // 다음 실행에서 다시
            YR_DEBUG_ALERT("DeferredLighting: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        if (c.pipeline && clusterFragmentShader) {
            po.fragmentShader = srgb && clusterSrgbFragmentShader ? &clusterSrgbFragmentShader : &clusterFragmentShader;
            c.clusterPipeline = Graphics::createPipeline(po);
            if (!c.clusterPipeline && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DeferredLighting: forward+ 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
        }
        cache.pushBack(std::move(c));
    }

    void DeferredLighting::record(RenderPass& pass) {
        static const BitFlags<LitScreenSpace> contactBits(LitScreenSpace::CONTACT_SHADOW);
        const ShaderResourceSet* splitSet = !view ? nullptr : maskMode ? &view->rayShadowMaskViewSet() : contactMode ? &view->screenSpaceViewSet(contactBits, false) : nullptr;
        if ((maskMode || contactMode) ? (!sourceSet || !splitSet || !*splitSet) : (!inputSet || !view || !view->viewSet())) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }   // 이 배치는 아직 준비 전 또는 실패
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        // forward+: 보기가 클러스터 판 세트를 들고 이 칸에 클러스터가 있으면(View3D::record 와 같은 판정). 마스크 판은 forward+ 마스크 판.
        const ShaderResourceSet& clusterViewSet = maskMode ? view->rayShadowMaskClusterViewSet() : view->lightClusterViewSet();
        const bool clustered = cached->clusterPipeline && clusterViewSet && !view->lightClusterSlot(slot).empty();
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        const uint32_t dynamic[2] = { slot, slot };
        DrawItem d;
        d.pipeline = clustered ? &cached->clusterPipeline : &cached->pipeline;
        d.sets[0] = (maskMode || contactMode) ? &sourceSet : &inputSet;
        d.sets[1] = clustered ? &clusterViewSet : (maskMode || contactMode) ? splitSet : &view->viewSet();
        d.dynamicIndices = dynamic;
        d.dynamicIndexCount = clustered ? 2 : 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
}

namespace yr {
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED: 끈 판에서 아래 둘을 부르는 코드는 링크되지 않음
    // ================================================================ ProbeIndirectLighting

    ProbeIndirectLighting::~ProbeIndirectLighting() {
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
    }

    bool ProbeIndirectLighting::create(const LitPipeline& pipeline) {
        if (!pipeline.isCreated() || pipeline.getOutput() != LitOutput::HDR) {
            YR_DEBUG_ALERT("ProbeIndirectLighting::create: 만들지 않았거나 HDR 이 아닌 LitPipeline");
            return false;
        }
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = deferred_probe_frag_yrsh;
        so.size = deferred_probe_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler smp = fs ? Graphics::createSampler(sa) : Sampler();
        if (!smp) { return false; }   // 프로브 판 블롭이 없는 백엔드는 조용히(원인은 lastResult)
        vertexShader = vs;
        fragmentShader = fs;
        nearest = smp;
        cache.clear();
        sourceSet = ShaderResourceSet();
        return true;
    }

    bool ProbeIndirectLighting::setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth) {
        if (!isCreated() || !accumulation || !baseColor || !normal || !depth) {
            YR_DEBUG_ALERT("ProbeIndirectLighting::setSources: 만들기 전이거나 빈 텍스처");
            return false;
        }
        const Texture* t[4] = { &accumulation, &baseColor, &normal, &depth };
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = 4;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) { return false; }
        sourceSet = made;
        return true;
    }

    void ProbeIndirectLighting::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool ProbeIndirectLighting::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("ProbeIndirectLighting::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("ProbeIndirectLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void ProbeIndirectLighting::clearTarget() {
        if (node && hasSuccessor(node)) {
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
    }

    void ProbeIndirectLighting::execute() {
        if (!node || !isCreated()) { return; }
        const TargetLayout layout = node->getPass().targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = &fragmentShader;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po) };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }
            YR_DEBUG_ALERT("ProbeIndirectLighting: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack(std::move(c));
    }

    void ProbeIndirectLighting::record(RenderPass& pass) {
        if (!sourceSet || !view || !view->probeViewSet()) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        DrawItem d;
        d.pipeline = &cached->pipeline;
        d.sets[0] = &sourceSet;
        d.sets[1] = &view->probeViewSet();
        d.dynamicIndices = &slot;
        d.dynamicIndexCount = 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }

    // ================================================================ ScreenSpaceComposite

    ScreenSpaceComposite::~ScreenSpaceComposite() {
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
    }

    bool ScreenSpaceComposite::create(const LitPipeline& pipeline) {
        // 합성은 가림·반사만(접촉은 조명 패스 — 머리말 "접촉 판 deferred")
        if (!pipeline.isCreated() || pipeline.getOutput() != LitOutput::HDR
            || !(pipeline.getScreenSpace() & (BitFlags<LitScreenSpace>(LitScreenSpace::AMBIENT_OCCLUSION) | LitScreenSpace::REFLECTION)).any()) {
            YR_DEBUG_ALERT("ScreenSpaceComposite::create: 만들지 않았거나 HDR·가림·반사 효과가 아닌 LitPipeline");
            return false;
        }
        const bool probes_ = pipeline.getIndirectMode() == LitIndirectMode::PROBES;
        const BitFlags<LitScreenSpace> screen_ = pipeline.getScreenSpace();
        if (isCreated() && probes_ == probes && screen_ == screen) { return true; }
        const bool aoOn = screen_.has(LitScreenSpace::AMBIENT_OCCLUSION), ssrOn = screen_.has(LitScreenSpace::REFLECTION);
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        if (probes_ && aoOn && ssrOn) { so.data = deferred_screen_probe_ao_ssr_frag_yrsh; so.size = deferred_screen_probe_ao_ssr_frag_yrsh_size; }
        else if (probes_ && ssrOn) { so.data = deferred_screen_probe_ssr_frag_yrsh; so.size = deferred_screen_probe_ssr_frag_yrsh_size; }
        else if (probes_) { so.data = deferred_screen_probe_frag_yrsh; so.size = deferred_screen_probe_frag_yrsh_size; }
        else if (aoOn && ssrOn) { so.data = deferred_screen_ao_ssr_frag_yrsh; so.size = deferred_screen_ao_ssr_frag_yrsh_size; }
        else if (ssrOn) { so.data = deferred_screen_ssr_frag_yrsh; so.size = deferred_screen_ssr_frag_yrsh_size; }
        else { so.data = deferred_screen_frag_yrsh; so.size = deferred_screen_frag_yrsh_size; }
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler smp = fs ? Graphics::createSampler(sa) : Sampler();
        if (!smp) {
            // 프로브 판 블롭이 없는 백엔드는 조용히(원인은 lastResult)
            if (!probes_ && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ScreenSpaceComposite::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        nearest = smp;
        probes = probes_;
        screen = screen_;
        cache.clear();
        sourceSet = ShaderResourceSet();
        return true;
    }

    bool ScreenSpaceComposite::setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth,
                                          const Texture& occlusion, const Texture& material, const Texture& reflection) {
        const bool aoOn = screen.has(LitScreenSpace::AMBIENT_OCCLUSION), ssrOn = screen.has(LitScreenSpace::REFLECTION);
        if (!isCreated() || !accumulation || !baseColor || !normal || !depth || (aoOn && !occlusion) || (ssrOn && (!material || !reflection))) {
            YR_DEBUG_ALERT("ScreenSpaceComposite::setSources: 만들기 전이거나 판에 필요한 텍스처가 빔");
            return false;
        }
        // 세트 0 배치(deferred_screen_main.glsl): 누적, 기본색, 법선·거칠기, 깊이[, 가림][, 재질, 반사]
        const Texture* t[7] = { &accumulation, &baseColor, &normal, &depth };
        uint32_t count = 4;
        if (aoOn) { t[count++] = &occlusion; }
        if (ssrOn) {
            t[count++] = &material;
            t[count++] = &reflection;
        }
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = count;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) { return false; }
        sourceSet = made;
        return true;
    }

    void ScreenSpaceComposite::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool ScreenSpaceComposite::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("ScreenSpaceComposite::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("ScreenSpaceComposite::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void ScreenSpaceComposite::clearTarget() {
        if (node && hasSuccessor(node)) {
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
    }

    void ScreenSpaceComposite::execute() {
        if (!node || !isCreated()) { return; }
        const TargetLayout layout = node->getPass().targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = &fragmentShader;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po) };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }
            YR_DEBUG_ALERT("ScreenSpaceComposite: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack(std::move(c));
    }

    void ScreenSpaceComposite::record(RenderPass& pass) {
        if (!sourceSet || !view) { return; }
        const ShaderResourceSet& viewSet = probes ? view->probeViewSet() : view->viewSet();
        if (!viewSet) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        DrawItem d;
        d.pipeline = &cached->pipeline;
        d.sets[0] = &sourceSet;
        d.sets[1] = &viewSet;
        d.dynamicIndices = &slot;
        d.dynamicIndexCount = 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
#endif
}
