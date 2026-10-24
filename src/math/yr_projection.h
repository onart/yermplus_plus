#ifndef YR_PROJECTION_H_
#define YR_PROJECTION_H_

// 투영·뷰 행렬(카메라)과 그 역, 행렬에서 절두체 만들기.
//
// 좌표 규약은 yr_math.h 머리 주석과 같습니다: 왼손, Y-up, 카메라 앞 +Z. 투영에서 축을 뒤집지 않습니다(뷰 공간이 곧 NDC 방향).
//
// 엔진 NDC 규약: x 오른쪽 +, y 위 +, 깊이는 역 Z — 저장 깊이가 near 면에서 1, far 면에서 0 입니다.
//   그래서 깊이 비교는 GREATER(또는 GREATER_EQUAL), 깊이 지울 값은 0 이 기본이고, 원평면 무한 투영이 자연스럽게 됩니다(far → 0).
//   백엔드마다 클립 공간이 달라 투영 행렬은 ClipConvention 을 받아 그 백엔드에 맞는 것을 바로 만듭니다(보정 행렬을 따로 곱하지 않음).
//   빌드된 백엔드의 값은 yr_gfx.h 의 NATIVE_CLIP_CONVENTION 입니다.
//
// 행렬 타입 M 은 rmat4 또는 cmat4 입니다(cpp 에서 두 타입만 명시적 인스턴스화 — 다른 타입은 링크 오류).
// 결과 타입은 템플릿 인자로 고릅니다: cmat4 p = perspective<cmat4>(fovY, aspect, 0.1f, 1000.0f, NATIVE_CLIP_CONVENTION);
// 행렬을 받는 함수는 인자에서 추론합니다.
//
// 잘못된 인자(아래 함수마다 적음, 그리고 유한하지 않은 값)는 YR_DEBUG_ALERT 후 예외성 리턴입니다:
// 행렬은 단위 행렬, 절두체는 공간 전체(기본 생성값), bool 함수는 false 이고 out 은 그대로입니다.

#include "yr_math.h"
#include "yr_volume.h"

#include <cstdint>

namespace yr {

    /// 백엔드의 클립 공간 규약. 투영 행렬은 이 값에 맞춰 만들어지고, 행렬을 읽는 쪽(역투영·절두체)도 같은 값을 받습니다.
    enum class ClipConvention : uint8_t {
        /// D3D11·D3D12·WebGPU, 그리고 glClipControl 로 깊이 0~1 을 쓰는 GL 4.5+. 깊이 0~1, y 위.
        STANDARD,
        /// Vulkan. 깊이 0~1, NDC y 가 아래로 +. 투영에서 y 를 뒤집습니다(VK_KHR_maintenance1 의 음수 높이 뷰포트를 요구하지 않음).
        /// 클립 공간에서는 감김이 거꾸로 되지만 Vulkan 은 감김을 y 가 아래인 프레임버퍼 좌표에서 판정하므로 상쇄되어, 화면의 상과
        /// 감김이 함께 바로 섭니다. 앞면 설정은 뒤집지 않습니다(yr_gfx_resource.h 머리 주석, 2026-10-18 실측).
        Y_FLIPPED,
        /// GLES3·WebGL, clip control 이 없는 GL. 깊이 -1~1, y 위. 저장 깊이 d 는 z_ndc = 2d - 1 로 들어갑니다
        /// (near 1, far -1 → 창 깊이 1·0). 깊이 버퍼 정밀도에서 역 Z 의 이득은 없지만 규약은 같습니다.
        Z_MINUS1,
        /// GLES3·WebGL 의 오프스크린 패스(RenderPass::clipConvention). Z_MINUS1 에 y 뒤집기를 더한 것입니다.
        /// GLES 는 NDC y = -1 을 렌더 타깃 메모리 0 행에 두므로, y 를 뒤집어 그리면 오프스크린 결과의 행 순서가 다른 백엔드와 같아집니다
        /// (샘플링해도 위아래가 뒤집히지 않음). 감김은 백엔드가 그 패스에서 앞면 설정을 반대로 넣어 맞춥니다.
        Z_MINUS1_Y_FLIPPED,
    };

    // ================================================================ 투영
    // 뷰 공간 점 (x, y, z, 1) → 클립 (x_c, y_c, z_c, w_c). 아래 식은 STANDARD 기준이고, Y_FLIPPED 는 y_c 의 부호를 뒤집고,
    // Z_MINUS1 은 z_c' = 2·z_c - w_c 로 바꾸고, Z_MINUS1_Y_FLIPPED 는 둘 다 합니다. 깊이 d = z_c / w_c 는 near 면 1, far 면 0 입니다.

    /// 원근 투영. fovY 는 세로 시야각(라디안, (0, π)), aspect = 너비 / 높이(> 0), 0 < zNear < zFar.
    /// g = 1 / tan(fovY / 2): x_c = (g / aspect)·x, y_c = g·y, w_c = z, z_c = A·z + B(A = -n / (f - n), B = n·f / (f - n)).
    template<class M> M perspective(float fovY, float aspect, float zNear, float zFar, ClipConvention clip);
    /// 원평면 무한 원근 투영(A = 0, B = n 이라 d = n / z, z → ∞ 이면 d → 0). 인자 조건은 perspective 와 같습니다(zFar 없음).
    template<class M> M perspectiveInfinite(float fovY, float aspect, float zNear, ClipConvention clip);
    /// 직교 투영. [left, right]·[bottom, top] → [-1, 1](left ≠ right, bottom ≠ top), 깊이 d = (zFar - z) / (zFar - zNear)(zNear < zFar,
    /// 음수 zNear 도 됨). w_c = 1 이라 정밀도 이득은 없고 규약(near 1, far 0)만 맞춥니다.
    template<class M> M orthographic(float left, float right, float bottom, float top, float zNear, float zFar, ClipConvention clip);
    /// 2D 기본 투영(세계 y 위). [left, right]·[bottom, top] → [-1, 1](left ≠ right, bottom ≠ top), 깊이는 1(near) 고정입니다.
    template<class M> M projection2D(float left, float right, float bottom, float top, ClipConvention clip);
    /// UI 픽셀 투영. (0, 0) 이 왼쪽 위이고 y 가 아래로 +(창·입력 좌표와 같음), (width, height) 가 오른쪽 아래(둘 다 > 0).
    /// projection2D(0, width, height, 0) 과 같습니다.
    template<class M> M projectionPixels(float width, float height, ClipConvention clip);

    // ================================================================ 뷰 행렬
    // 월드 → 뷰. 카메라 앞이 +Z, 오른쪽 +X, 위 +Y(왼손). 클립 규약과 무관합니다.
    // z = normalize(앞), x = normalize(up × z), y = z × x. 행이 x·y·z 이고 이동은 -(x·eye, y·eye, z·eye) 입니다.
    // eye = 0, 앞 = +Z, up = +Y 면 단위 행렬입니다.

    /// target 을 보는 뷰 행렬. target = eye 이거나 up 이 보는 방향과 평행(외적 0)이면 잘못된 인자입니다.
    template<class M> M lookAt(const vec3& eye, const vec3& target, const vec3& up);
    /// forward 방향(길이 무관)을 보는 뷰 행렬. forward 가 0 이거나 up 과 평행이면 잘못된 인자입니다.
    template<class M> M lookTo(const vec3& eye, const vec3& forward, const vec3& up);

    // ================================================================ 역투영
    /// 엔진 NDC 점 → 월드. ndc 는 클립 규약과 무관하게 엔진 규약으로 줍니다: x 오른쪽 +, y 위 +, z 는 저장 깊이 d(near 1, far 0).
    /// clip 은 invViewProj 를 만든 투영의 규약이고, 그에 맞춰 클립 좌표로 바꾼 뒤 invViewProj 를 곱해 w 로 나눕니다.
    /// invViewProj 는 (투영 × 뷰)의 역행렬입니다. w 가 0 이거나 결과가 유한하지 않으면 false, world 는 그대로입니다.
    template<class M> bool unproject(const M& invViewProj, const vec3& ndc, ClipConvention clip, vec3* world);
    /// 픽셀 → 월드 광선. pixel 은 왼쪽 위 원점·y 아래(창·입력 좌표, 픽셀 중심을 원하면 +0.5), viewportSize 는 뷰포트 너비·높이(> 0).
    /// 원점은 near 면(d = 1)의 점이고, 방향은 그 점에서 d = 0.5 의 점을 향하는 단위 벡터입니다(무한 far 에서도 d = 0 을 쓰지 않음).
    /// 결과 성분의 w 는 0 입니다. 역투영이 실패하거나 두 점이 같으면 false, out 은 그대로입니다.
    template<class M> bool screenRay(const M& invViewProj, const vec2& pixel, const vec2& viewportSize, ClipConvention clip, Ray3D* out);

    // ================================================================ 절두체
    // 평면 법선은 안쪽, 단위 길이입니다. 평면 순서는 의미가 없지만 둘 다 왼쪽·오른쪽·아래·위·far·near 순서로 채웁니다
    // (Y_FLIPPED 의 행렬 판은 아래·위가 바뀜). 무한 far 의 far 면은 "늘 통과" 칸(법선 0, d = 최저값)이 됩니다.

    /// (투영 × 뷰) 행렬의 절두체(Gribb–Hartmann: 클립 조건 -w ≤ x ≤ w 등을 행의 합·차로 읽음). 마지막 행까지 읽습니다.
    /// 법선이 0 으로 나오는 면(무한 far)은 상수항이 0 이상이면 늘 통과, 음수면 늘 실패(d = 최대값)로 둡니다.
    /// Z_MINUS1 의 far 면은 행렬 칸(2A - 1)에서 상쇄가 일어나 반올림 오차가 큽니다(측정: 매개변수 판 대비 d 의 상대 오차 3e-4,
    /// 다른 면·규약은 2e-6). 정밀해야 하면 frustumFromPerspective 를 쓰십시오.
    template<class M> Frustum frustumFromViewProj(const M& viewProj, ClipConvention clip);
    /// 행렬을 거치지 않고 원근 매개변수로 만든 절두체. view 는 아핀 뷰 행렬(마지막 행은 읽지 않음, 스케일이 있어도 법선을 다시 정규화).
    /// zFar 가 +무한이면 far 면이 없습니다(perspectiveInfinite 와 짝). 인자 조건은 perspective 와 같습니다.
    template<class M> Frustum frustumFromPerspective(const M& view, float fovY, float aspect, float zNear, float zFar);
}

#endif // YR_PROJECTION_H_
