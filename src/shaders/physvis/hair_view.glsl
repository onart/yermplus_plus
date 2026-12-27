// 헤어 그리기의 공용 자리: 머리마다의 보기·머티리얼(세트 1)과 콜마다의 push.
// 한 콜이 같은 타깃의 머리 전부를 그립니다. 정점 셰이더는 인스턴스 번호로 머리를 찾아 viewIndex 에 두고 vHead 로 넘깁니다.
struct HairView {
    uvec4 counts, cells;         // hair_data.glsl
    uvec4 flags;                 // 그리는가: 바탕, 가닥, 머리끈. w = 가닥을 몇 개마다 하나만 그리는가
    vec4 eye;           // 눈, w = 화면 가운데를 옮길 만큼(NDC x)
    vec4 forward;       // 앞, w = tan(세로 반각)
    vec4 right;         // 오른쪽, w = tan(가로 반각)
    vec4 up;            // 위, w = 가까운 평면
    vec4 light;         // 빛 쪽 방향(세계), w = 고른 빛
    vec4 headRadii;     // xyz, w = 가닥 반폭
    vec4 hairline0, hairline1;   // 두피 끝(HairGroom::hairline)
    vec4 hairColor;     // 머리색, w = 다발 색 차
    vec4 skinColor;     // 피부색, w = 가닥 색 차
    vec4 shade;         // 반사 세기, 반사 날카로움, 다발 입체감, 보기 꼴(0 = 그림, 1 = 합침 m, 2 = 다발, 3 = 뿌리 고도)
    vec4 bandColor;     // 머리끈 색
    vec4 order;         // x = 뿌리 고도로 앞뒤를 정하는 깊이 보정의 세기(세계 단위), y = 화면 가운데를 옮길 만큼(NDC y, 위가 양수)
};
layout(set = 1, binding = 0, std430) readonly buffer Views { HairView views[]; };
uint viewIndex;
#define view views[viewIndex]

layout(push_constant) uniform Push {
    vec4 target;        // x = 세로 부호, y = sRGB 로 쓰는 타깃이면 1, z = 화면 높이(픽셀), w = 덮인 만큼을 알파로(MSAA)
    uvec4 draw;         // 첫 머리(views 의 번호), 머리 하나의 인스턴스 수, 가닥을 몇 마디마다 하나로 그리는가
} pc;

vec4 project(vec3 world) {
    vec3 v = world - view.eye.xyz;
    float z = dot(v, view.forward.xyz);
    // 역 Z(가까운 평면 1, 무한대 0).
    return vec4(dot(v, view.right.xyz) / view.right.w + view.eye.w * z, pc.target.x * (dot(v, view.up.xyz) / view.forward.w + view.order.y * z), view.up.w, z);
}

// 그리지 않을 인스턴스: 넓이 없는 삼각형.
vec4 nowhere() { return vec4(2.0, 2.0, 0.5, 1.0); }

// 색은 화면(sRGB) 값으로 정합니다. sRGB 타깃이면 하드웨어가 다시 인코딩하므로 선형으로 풀어 씀.
vec3 encode(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return pc.target.y > 0.5 ? mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)) : c;
}
