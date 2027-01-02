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

    bool LitPipeline::registerNames(const char* prefix) {
        if (!isCreated() || !prefix || !*prefix) { YR_DEBUG_ALERT("LitPipeline::registerNames: 만들기 전이거나 빈 앞말"); return false; }
        constexpr uint32_t COUNT = PASS_COUNT + 8;
        const struct { const char* suffix; ScenePass kind; } all[COUNT] = {
            { ".depthPrepass", kinds[0] }, { ".opaque", kinds[1] }, { ".transparent", kinds[2] }, { ".shadow", shadowKind }, { ".gbuffer", gbufferKind },
            { ".forwardOnly", forwardOnlyKind }, { ".depthNormalPrepass", depthNormalKind }, { ".depthSurfacePrepass", depthSurfaceKind },
            { ".depthNormalMotionPrepass", depthNormalMotionKind }, { ".depthSurfaceMotionPrepass", depthSurfaceMotionKind }, { ".gbufferMotion", gbufferMotionKind },
        };
        String names[COUNT];
        for (uint32_t i = 0; i < COUNT; ++i) {
            if (!all[i].kind.isValid()) { continue; }   // 이 꼴에 없는 종류
            names[i] = prefix;
            names[i] += all[i].suffix;
            const ScenePass holder = ScenePass::find(names[i].cStr());
            const bool free = holder.isValid() ? holder == all[i].kind : all[i].kind.name()[0] == 0;
            if (!free) { YR_DEBUG_ALERT("LitPipeline::registerNames: 다른 종류가 쓰는 이름이거나 이미 다른 이름이 있음", names[i]); return false; }
        }
        for (uint32_t i = 0; i < COUNT; ++i) {
            if (all[i].kind.isValid()) { all[i].kind.registerName(names[i].cStr()); }
        }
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
}
