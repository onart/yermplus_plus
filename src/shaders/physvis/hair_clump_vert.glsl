// 다발 띠(HairForm::CLUMPS): 다발 하나를 띠 하나로. 다발의 단면을 두피에 누운 납작한 타원으로 보고, 띠의 양옆을 눈에서 본 그 타원의 윤곽에 둡니다 —
// 늘 화면을 향하면서도 머리 옆에서는 두피에 붙어 부풀지 않습니다. HAIR_PASS 와 넘기는 값은 hair_strand_vert.glsl 과 같아 가닥의 조각 셰이더를 그대로 씁니다(결까지 넣으려면 HAIR_CLUMP 1 로 구운 것).
// 합침은 가닥으로 그릴 때의 것 그대로라 음영도 같고, 결을 넣으면 가닥마다의 난수 자리에 띠를 가로지르는 결의 좌표를 넘깁니다. 인스턴스 = 다발, 정점 = 그리는 마디마다 양옆 둘, 그 앞에 뿌리 둘. 한가운데는 편 가닥 하나가 제 벗어난 만큼을 물린 자리 — 다발의 길이와
// 덮개의 앞뒤도 그 가닥의 것입니다.
#define HAIR_BRIM_MARGIN 0.0   // 꼭짓점을 챙에 맞추므로(main) 여유가 필요 없음
#include "hair_data.glsl"
#include "hair_view.glsl"

#include "hair_points.glsl"

#if HAIR_PASS == 0
layout(location = 0) out vec3 vPosition;
layout(location = 1) out vec3 vTangent;
layout(location = 2) out vec3 vOffset;
layout(location = 3) out vec4 vVary;
layout(location = 4) out vec4 vCover;

layout(location = 5) flat out uint vHead;
#elif HAIR_PASS == 1
layout(location = 0) out vec4 vLine;
#else
layout(location = 0) out vec3 vId;
#endif

// 모자(first) 안을 지나는 다발의 점 p 를 모자 안으로. 챙 밑에서도 바로 풀지 않고 내려간 만큼만 벌어지게 합니다 — 챙
// 바로 밑에서 옆선에 턱이 지지 않게.
vec3 underHat(HairLimit hat, vec3 p) {
    vec3 q = limitSpace(hat, p);
    float e = length(q), most = KEEP_SCALE + max(hat.center.w - q.y, 0.0);
    return e <= most ? p : hat.center.xyz + (p - hat.center.xyz) * (most / e);
}

// 다발 한가운데. 가닥의 자리는 움직임 제한을 거친 것이지만 벗어난 만큼은 그 앞의 것이라, 한가운데도 같은 제한을 거치게 합니다(hair_build.glsl 의 strandPoint).
vec3 middleAt(uint strand, uint k) {
    vec3 p = pointAt(strand, k).xyz, c = p - offsetAt(strand, k).xyz;
    bool keeps = (view.limitBits.x & LIMIT_KEEPS) != 0u;
    if (keeps) {
        HairLimit hat = viewLimit(0u);
        if (length(limitSpace(hat, p)) < 0.98) { c = underHat(hat, c); }
    }
    for (uint i = keeps ? 1u : 0u; i < (view.limitBits.x & LIMIT_COUNT); ++i) { c = pushOut(viewLimit(i), c); }
    return c;
}

// 모자(first)의 챙 밑인가(q 는 limitSpace). 시뮬은 갓 나온 마디를 챙 높이에 꼭 맞춰 두므로 그것도 밑으로 셈.
bool underBrim(vec3 q) { return q.y <= viewLimit(0u).center.w + 2e-3; }

// 모자 안에 든 마디인가.
bool inHat(uint strand, uint k) {
    vec3 q = limitSpace(viewLimit(0u), pointAt(strand, k).xyz);
    return !underBrim(q) && dot(q, q) < 0.98 * 0.98;
}

// from(두피 위)에서 to 로 가다가 두피 끝을 넘으면 거기까지의 비율. 높이를 둘로만 재어 잇는 어림.
float inScalp(vec3 from, vec3 to) {
    float a = max(scalpHeight(normalize(from / view.headRadii.xyz)), 0.0), b = scalpHeight(normalize(to / view.headRadii.xyz));
    return b < 0.0 ? a / (a - b) : 1.0;
}

void main() {
    loadView(pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y);
#if HAIR_PASS == 0
    vHead = viewIndex;
    vPosition = vec3(0.0);
    vTangent = vec3(0.0, -1.0, 0.0);
    vOffset = vec3(0.0);
    vVary = vec4(0.0);
    vCover = vec4(0.0);
#elif HAIR_PASS == 1
    vLine = vec4(0.0);
    if (view.line.w <= 0.0) { gl_Position = nowhere(); return; }
#else
    vId = vec3(0.0);
#endif
    uint clump = uint(gl_InstanceIndex) % pc.draw.y, v = uint(gl_VertexIndex);
    if (view.flags.y == 0u || clump >= view.counts.x) { gl_Position = nowhere(); return; }
    uint cell = clumpCell(view.cells, clump), every = view.flags.w;
    vec4 root = uintBitsToFloat(sourceAt(cell));
    uvec2 rest = sourceAt(cell + 2u).zw;
    // 편 가닥(every 개마다 하나)이 없는 작은 다발은 그리지 않음.
    uint strand = rest.x + (every - rest.x % every) % every;
    if (strand >= rest.x + (rest.y & 0xFFFFu)) { gl_Position = nowhere(); return; }
    // 첫 둘은 뿌리 구역이 가는 쪽의 반대로 둥글게 나온 몫 — 없으면 띠의 시작이 네모나게 섬.
    bool lead = v < 2u;
    uint k = lead ? 0u : (v / 2u - 1u) * pc.draw.z;
    float u = v % 2u == 0u ? 1.0 : -1.0;
    vec3 p = middleAt(strand, k);
    // 띠의 한 칸은 여러 마디라 챙을 길게 걸침 — 모자 안의 마디 중 이웃이 챙 밑인 것은 챙을 지나는 자리로 옮겨, 걸치는 칸이 없게 합니다. 걸친 칸은
    // 깊이를 당기면 챙 위의 몫이 모자를 뚫고, 안 당기면 챙 밑의 몫이 살에 묻힘.
    uint drawnAt = k;
    float along = 0.0;
    bool atBrim = false;
    if (!lead && (view.limitBits.x & LIMIT_KEEPS) != 0u && inHat(strand, k)) {
        HairLimit hat = viewLimit(0u);
        uint below = min(k + pc.draw.z, SEGMENTS), above = k >= pc.draw.z ? k - pc.draw.z : 0u;
        bool down = underBrim(limitSpace(hat, pointAt(strand, below).xyz)), up = underBrim(limitSpace(hat, pointAt(strand, above).xyz));
        // 한가운데는 가닥과 높이가 조금 달라 끝까지 챙을 안 넘기도 함 — 그래도 챙에 둠.
        atBrim = down || up;
        vec3 from = p;
        float high = limitSpace(hat, from).y - hat.center.w;
        for (uint i = 0u; i < pc.draw.z && atBrim; ++i) {
            uint next = down ? min(k + 1u, SEGMENTS) : max(k, 1u) - 1u;
            vec3 to = middleAt(strand, next);
            float low = limitSpace(hat, to).y - hat.center.w;
            if (low < 0.0) {
                float f = clamp(high / max(high - low, 1e-6), 0.0, 1.0);
                p = mix(from, to, f);
                along = down ? f : -f;
                break;
            }
            k = next;
            from = to;
            high = low;
            p = to;
        }
    }
    float s = (float(k) + along) / float(SEGMENTS);
    vec3 t = normalize(middleAt(strand, min(k + 1u, SEGMENTS)) - middleAt(strand, k > 0u ? k - 1u : 0u) + vec3(0.0, -1e-6, 0.0));
    vec4 state = clumpAt(clump, k);
    float thick = state.x;
    bool lock = view.toon.z > 0.5;
    float whole = 1.0;   // 좁히기 앞의 폭에 견준 비
    if (lock) {
        // 덩어리(HairForm::LOCKS): 다발이 끝으로 모이며 가늘어지는 대신 뿌리 쪽(묶였으면 묶음 아래)의 굵기를 이어 가다가, 아래 절반에서 칼끝처럼 좁아짐.
        uint tied = rest.y >> 24u, full = tied > 0u ? min(tied + 6u, SEGMENTS) : 5u;
        float keep = tied > 0u ? smoothstep(float(tied), float(full), float(k)) : smoothstep(0.0, 5.0, float(k));
        float t = clamp((s - 0.35) / 0.65, 0.0, 1.0);
        whole = 1.0 - t * t;
        thick = mix(thick, max(thick, clumpAt(clump, full).x), keep) * 1.3 * whole;
    } else {
        // 이웃 다발과 겹칠 만큼 넓게, 끝은 둥글게 모아 뾰족하게.
        thick *= 1.25 * sqrt(clamp((1.0 - s) * 3.0, 0.0, 1.0));
    }
    // 결이 너무 가늘어 지워지는 크기(toon.x = 1)면 결 없는 셰이더로 그리므로, 결이 풀던 가장자리만큼 좁힘.
    bool loose = view.toon.x > 0.5, grain = view.toon.x > 1.5;
    if (loose && !grain) { thick *= 0.87; }
    // 결을 넣으면 띠의 시작(뿌리 구역을 지나는 동안)과 두피 끝에서 덮는 만큼을 줄임 — 조각 셰이더가 결마다 다른 자리에서 시작하게 함(MSAA).
    float solid = !loose ? 1.0 : lead ? 0.0 : 1.0;
    if (lead) {
        // 뒤로 나온 몫은 두피를 따라 눕힘 — 가닥은 들려 나오므로 접선을 그대로 거스르면 두피 속에 묻힘.
        vec3 from = p, back = t * (thick * (loose ? 1.5 : 0.8));
        p -= back * inScalp(p, p - back);
        p *= length(from / view.headRadii.xyz) / max(length(p / view.headRadii.xyz), 1e-4) * 1.004;
        thick *= loose || lock ? 0.8 : 0.4;
    }
    vec3 toEye = view.eye.xyz - p, eyeward = normalize(toEye), outward = normalize(p / (view.headRadii.xyz * view.headRadii.xyz));
    vec3 look = cross(t, toEye);
    look /= max(length(look), 1e-6);
    // 단면: 너비는 두피를 따라, 두께는 바깥쪽으로(둥근 단면으로 심은 다발은 너비와 같게).
    vec3 wide = cross(t, outward);
    wide = dot(wide, wide) > 1e-4 ? normalize(wide) : look;
    vec3 deep = cross(wide, t);
    float flatness = (rest.y >> 16u & 0xFFu) != 0u ? 1.0 : mix(0.12, 0.45, smoothstep(0.1, 0.7, s));
    float a = dot(look, wide), b = dot(look, deep) * flatness, reach = max(sqrt(a * a + b * b), 1e-4);
    // 타원이 look 쪽으로 가장 나온 점(길이 단위는 너비의 반).
    vec3 side = (wide * a + deep * (b * flatness)) / reach;
    float width = thick * reach;
    float pixel = dot(-toEye, view.forward.xyz) * view.forward.w / max(pc.target.z, 1.0);
    float drawn = max(width, pixel * 0.6);
#if HAIR_PASS == 1
    float line = pixel * 2.0 * view.line.w * smoothstep(0.03, 0.2, s);
    drawn += line;
    if (k == SEGMENTS) { p += t * line; }
#endif
    vec3 middle = p;
    float behind = 0.0;
    if (pc.draw.w != 0u) {
        // 나눠 그리기: hair_strand_vert.glsl 과 같음.
        uint covers = view.limitBits.z, step = pc.draw.z;
        bool here = (uint(offsetAt(strand, drawnAt).w) & covers) != 0u;
        bool before = here || (uint(offsetAt(strand, drawnAt >= step ? drawnAt - step : 0u).w) & covers) != 0u;
        bool after = here || (uint(offsetAt(strand, min(drawnAt + step, SEGMENTS)).w) & covers) != 0u;
        if (pc.draw.w == 1u ? !before && !after : pc.draw.w == 2u && before && after) { drawn = 0.0; }
        behind = here ? 1.0 : 0.0;
    }
    vec3 apart = side * (drawn / reach * u);
    // 뿌리와, 묶이기 전에 두피에 누운 마디는 두피 끝을 넘지 않게 — 가닥은 그 안에서만 나므로. 늘어진 마디는 넘는 것이 맞음.
    if (k + (along > 0.0 ? 1u : 0u) < max(rest.y >> 24u, 1u)) {
        float inside = inScalp(middle, middle + apart);
        apart *= inside;
        if (loose) { solid *= inside * inside; }
    }
    p += apart;
    if ((view.limitBits.x & LIMIT_KEEPS) != 0u) {
        HairLimit hat = viewLimit(0u);
        // 모자 안인가는 가닥의 자리로 — 뿌리 쪽으로 나온 몫은 제 자리가 이미 모자 밖일 수 있음.
        vec3 strandIn = limitSpace(hat, pointAt(strand, k).xyz);
        if (length(strandIn) < 0.98) { p = underHat(hat, p); }
        // 비스듬히 누운 띠는 양옆의 높이가 달라 한쪽만 챙을 넘음 — 챙에 옮긴 마디는 양옆도 챙에, 챙 밑의 마디는 양옆도 챙 밑에.
        float over = limitSpace(hat, p).y - hat.center.w;
        if (atBrim || over > 0.0 && underBrim(strandIn)) { p -= hat.row1.xyz * (over / dot(hat.row1.xyz, hat.row1.xyz)); }
    }
    gl_Position = project(p);
    // 앞뒤 순서는 가닥과 같은 뿌리 고도로.
    float height = clamp(root.y / view.headRadii.y * 0.5 + 0.5, 0.0, 1.0);
    float lying = clamp(-t.y * 1.5, -1.0, 1.0);
    float layer = 0.5 + 0.5 * lying * (height * 2.0 - 1.0) + 0.2 * root.w;
    float facing = dot(outward, eyeward), shift = view.order.x * layer * facing;
    // 결이 없으면 띠의 시작은 이웃 다발의 밑으로 — 정수리에서는 고도가 비슷해 반듯한 시작이 위로 드러남. 결이 있으면 결마다 흩어져 시작하므로 그대로
    // (가라앉히면 이웃 위로 나오는 자리가 반듯한 줄이 됨).
    if (!loose) { shift *= lead ? 0.0 : smoothstep(-0.05, 0.2, s); }
    shift = limitShift(p, eyeward, shift);
    if ((view.limitBits.x & LIMIT_KEEPS) != 0u && shift > 0.0 && (atBrim || inHat(strand, k))) {
        // 모자 안의 마디는 눈에 입구로 보이는 자리여도 모자의 면까지만 — 한 칸의 한쪽 끝만 막히면 그 사이에서 모자 앞으로 나옴.
        HairLimit hat = viewLimit(0u);
        vec3 q = limitSpace(hat, p), d = vec3(dot(hat.row0.xyz, eyeward), dot(hat.row1.xyz, eyeward), dot(hat.row2.xyz, eyeward));
        float a2 = dot(d, d), b2 = dot(q, d);
        shift = min(shift, max(sqrt(max(b2 * b2 - a2 * (dot(q, q) - 1.0), 0.0)) - b2, 0.0) / a2 * 0.7);
    }
#if HAIR_PASS == 1
    shift -= view.lineDepth.x;
#endif
    gl_Position.z = clipDepth(gl_Position.w, shift);
#if HAIR_PASS == 1
    vLine = vec4(view.line.xyz, behind);
#elif HAIR_PASS == 2
    vId = vec3(root.w, behind, s);
#else
    vPosition = p;
    vTangent = t;
    // 띠 하나가 관처럼 둥글어 보이지 않게 법선을 눕힘. 카툰은 단계가 갈리게 그대로.
    vOffset = wide * ((a < 0.0 ? -u : u) * (loose ? 0.35 : 1.0));
    // 결의 칸은 머리에 견준 길이로 재어, 띠가 좁아지면 결이 좁아지지 않고 수가 줄어듦(좁히면 삼각형마다 꺾여 물결침).
    vVary = vec4(s, state.z, root.w, grain ? 64.0 + root.w * 64.0 + u * thick / (view.headRadii.x * 0.02) : 0.5);
    // 덩어리의 끝은 뾰족한 꼴이 이미 좁히므로 덮는 만큼까지 줄이지 않음(줄이면 마지막 칸이 층져 스러짐).
    vCover = vec4(lock ? min(width / max(whole, 0.05) / max(pixel * 0.6, 1e-6), 1.0) : width / max(drawn, 1e-6) * solid, height, behind, u);
    // 덩어리의 색 셰이더에는 가로를 폭과 나눠 넘김 — 좁아지는 칸에서 u 를 그대로 이으면 삼각형마다 꺾임.
    if (view.toon.z > 1.5) { vVary.w = max(drawn, 1e-6); vCover.w = u * vVary.w; }
#endif
}
