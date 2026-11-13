// 프로브 GI 맞은 점 셰이딩(spec-09b RT3b·Q4, yr_probe_gi.h 머리말 "실행"). 표면(probe_shade.comp)과 부피(probe_volume_shade.comp, RT3c)가
// 같이 씁니다. 넣기 전에: light_layout.glsl(YR_PROBE_COMPUTE)·probe_sample.glsl·probe_tracer.glsl(YR_PROBE_FRAME_UBO)·scene_geometry.glsl,
// 가속 구조 yr_tlas, 단어 읽기 매크로 셋 — YR_PROBE_RAY_WORD(i)(광선, 칸마다 8 단어 = YrProbeRay)·YR_PROBE_HIT_WORD(i)(맞음, 8 단어 =
// YrProbeHit)·YR_PROBE_INSTANCE_WORD(i)(인스턴스 저장 버퍼, 36 단어 = SceneInstanceRecord).
//   광선 하나의 들어오는 radiance L:
//     빗나감  반구 환경광. L(d) = max(0, (위 + 아래) / 2 + 1.5 × (위 − 아래) / 2 × d.y) — 코사인으로 모으면 Lit 의 반구 환경광
//             (π × mix(아래, 위, n.y × 0.5 + 0.5) 의 irradiance)과 같은 꼴.
//     맞음    맞은 점 = 원점 + t × 방향, 법선 = 삼각형 기하 법선(scene_geometry.glsl, 광선 쪽으로 뒤집음 — 양면),
//             L = 대표 알베도 / π × (직접광 + 지난 클립맵 irradiance) + 대표 방출. 직접광은 빛 블록의 빛마다 yrLightIncoming × N·L,
//             빛마다 그림자 광선 하나(방향광은 directionalShadow, 점·스폿은 localShadow 손잡이로 끔 — spec-09d RTD-b 축 4). 원점 = 맞은 점 +
//             법선 × 밀기, 방향광은 빗나감 거리, 점·스폿은 빛까지 − 여유(YR_PROBE_LIGHT_MARGIN), 범위 밖·원뿔 밖은 앞에서 이미 0 이라 쏘지 않음.
//             인스턴스 마스크 YR_PROBE_SHADOW_OPAQUE(= SCENE_RAY_MASK_OPAQUE — 반투명은 가리지 않음, 프로브 GI 광선 자체는 0xFF).
#ifndef YR_PROBE_HIT_GLSL_
#define YR_PROBE_HIT_GLSL_

const float PI = 3.14159265358979;
// 점·스폿 그림자 광선 끝을 빛 앞에서 멈추는 여유(월드, ray_shadow_mask_main.glsl 과 같은 값)
#define YR_PROBE_LIGHT_MARGIN 0.01
// SCENE_RAY_MASK_OPAQUE(yr_scene.h)
#define YR_PROBE_SHADOW_OPAQUE 0x01

YrProbeRay yrLoadRay(uint k) {
    uint o = k * 8u;
    YrProbeRay r;
    r.origin = uintBitsToFloat(uvec3(YR_PROBE_RAY_WORD(o), YR_PROBE_RAY_WORD(o + 1u), YR_PROBE_RAY_WORD(o + 2u)));
    r.tMin = uintBitsToFloat(YR_PROBE_RAY_WORD(o + 3u));
    r.dir = uintBitsToFloat(uvec3(YR_PROBE_RAY_WORD(o + 4u), YR_PROBE_RAY_WORD(o + 5u), YR_PROBE_RAY_WORD(o + 6u)));
    r.tMax = uintBitsToFloat(YR_PROBE_RAY_WORD(o + 7u));
    return r;
}

YrProbeHit yrLoadHit(uint k) {
    uint o = k * 8u;
    YrProbeHit h;
    h.t = uintBitsToFloat(YR_PROBE_HIT_WORD(o));
    h.instance = YR_PROBE_HIT_WORD(o + 1u);
    h.primitive = YR_PROBE_HIT_WORD(o + 2u);
    h.reserved = 0u;
    h.bary = uintBitsToFloat(uvec2(YR_PROBE_HIT_WORD(o + 4u), YR_PROBE_HIT_WORD(o + 5u)));
    h.reserved2 = vec2(0.0);
    return h;
}

YrSceneInstance yrLoadInstance(uint i) {
    uint o = i * 36u;
    YrSceneInstance s;
    for (uint r = 0u; r < 3u; ++r) {
        s.world[r] = uintBitsToFloat(uvec4(YR_PROBE_INSTANCE_WORD(o + r * 4u), YR_PROBE_INSTANCE_WORD(o + r * 4u + 1u),
                                           YR_PROBE_INSTANCE_WORD(o + r * 4u + 2u), YR_PROBE_INSTANCE_WORD(o + r * 4u + 3u)));
        s.prevWorld[r] = vec4(0.0);
    }
    s.ids = uvec4(YR_PROBE_INSTANCE_WORD(o + 24u), YR_PROBE_INSTANCE_WORD(o + 25u), YR_PROBE_INSTANCE_WORD(o + 26u), YR_PROBE_INSTANCE_WORD(o + 27u));
    s.albedo = uintBitsToFloat(uvec4(YR_PROBE_INSTANCE_WORD(o + 28u), YR_PROBE_INSTANCE_WORD(o + 29u), YR_PROBE_INSTANCE_WORD(o + 30u),
                                     YR_PROBE_INSTANCE_WORD(o + 31u)));
    s.emissive = uintBitsToFloat(uvec4(YR_PROBE_INSTANCE_WORD(o + 32u), YR_PROBE_INSTANCE_WORD(o + 33u), YR_PROBE_INSTANCE_WORD(o + 34u),
                                       YR_PROBE_INSTANCE_WORD(o + 35u)));
    return s;
}

vec3 yrProbeHitRadiance(YrProbeRay ray, YrProbeHit hit) {
    if (hit.instance == YR_PROBE_MISS) {
        vec3 a = (view.ambientSky.rgb + view.ambientGround.rgb) * 0.5;
        vec3 b = (view.ambientSky.rgb - view.ambientGround.rgb) * 0.5;
        return max(a + 1.5 * b * ray.dir.y, vec3(0.0));
    }
    YrSceneInstance inst = yrLoadInstance(hit.instance);
    vec3 pa, pb, pc;
    vec3 n = -ray.dir;
    if (yrSceneTriangle(hit.instance, hit.primitive, pa, pb, pc)) {
        vec3 wa = yrSceneToWorld(inst, pa), wb = yrSceneToWorld(inst, pb), wc = yrSceneToWorld(inst, pc);
        vec3 c = cross(wb - wa, wc - wa);
        float len = length(c);
        if (len > 0.0) { n = c / len; }
        if (dot(n, ray.dir) > 0.0) { n = -n; }
    }
    vec3 x = ray.origin + ray.dir * hit.t;
    vec3 direct = vec3(0.0);
    uint lights = yrLightCount();
    for (uint i = 0u; i < lights; ++i) {
        YrLight light = view.lights[i];
        vec3 l;
        vec3 incoming = yrLightIncoming(light, x, l);
        float ndl = dot(n, l);
        if (ndl <= 0.0 || max(incoming.r, max(incoming.g, incoming.b)) <= 0.0) { continue; }   // 등짐·범위 밖·원뿔 밖·세기 0
        float visible = 1.0;
        bool directional = int(light.directionType.w + 0.5) == YR_LIGHT_DIRECTIONAL;
        if ((frame.flags.y & (directional ? 1u : 2u)) != 0u) {
            vec3 origin = x + n * frame.extra.x;
            float tMax = directional ? frame.extra.y : distance(light.positionRange.xyz, origin) - YR_PROBE_LIGHT_MARGIN;
            if (tMax > 0.0) {
                rayQueryEXT q;
                rayQueryInitializeEXT(q, yr_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, YR_PROBE_SHADOW_OPAQUE, origin, 0.0, l, tMax);
                while (rayQueryProceedEXT(q)) {}
                visible = rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
            }
        }
        direct += incoming * ndl * visible;
    }
    vec3 indirect = yrProbeVolumeValue(x, n);
    return inst.albedo.rgb / PI * (direct + indirect) + inst.emissive.rgb;
}

#endif
