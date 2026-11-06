#ifndef YR_CLUSTER_H_
#define YR_CLUSTER_H_

// forward+ 의 빛 클러스터(froxel): 화면 타일 × 로그 깊이 조각마다 그 조각에 닿을 수 있는 빛 번호 목록을 CPU 에서 만듭니다.
// 보기에 묶이지 않는 부품입니다(보기가 쓰는 길은 yr_scene.h).
//
//   좌표    클러스터는 뷰 공간(카메라 앞 +Z)에서 정합니다. 투영은 엔진 규약 STANDARD 이고 화면 회전을 곱하기 전의 것입니다
//           (setProjection). 그래서 패스의 클립 규약·회전·프레임버퍼 y 방향과 상관없고, 셰이더는 gl_FragCoord 대신 픽셀의 뷰 공간
//           위치 v 로 클러스터를 셉니다(clusterIndex 와 같은 식, 머리 SceneClusterHeader 에 그 값이 다 있음):
//             w = rowW·v,  ndc = (rowX·v, rowY·v) / w
//             열 = floor((ndc.x · 0.5 + 0.5) · scale.x), 행 = floor((ndc.y · 0.5 + 0.5) · scale.y)   (행 0 이 ndc 아래, 0 ~ 수−1 로 자름)
//             조각 = floor(log(max(v.z, FLT_MIN)) · scale.z + scale.w)                              (0 ~ 수−1 로 자름)
//             번호 = (조각 · 행 수 + 행) · 열 수 + 열
//           조각 경계는 z_k = near · (far / near)^(k / 조각 수)(k = 1 .. 수−1)이고, 첫 조각은 그 앞 전부, 끝 조각은 그 뒤 전부입니다
//           (near·far 는 분포만 정하고 자르지 않음). 타일 배율 scale 이 열 수보다 작으면(타일 픽셀 크기로 정한 격자) 끝 열이 좁습니다.
//   보수성  계약은 "픽셀에 닿는 빛을 그 픽셀의 클러스터 목록에서 빼지 않음"입니다(클러스터 상한으로 자른 것은 예외). 넣는 쪽은 넉넉합니다.
//           - 빛의 구(점광은 위치·범위, 스폿은 원뿔을 감싼 구 — 씬의 컬링 구와 같은 식)를 조각마다 그 조각 깊이 판으로 잘라
//             더 작은 구로 바꾸고, 열 경계 평면·행 경계 평면과 구를 따로 시험합니다(열·행·조각이 각각 맞으면 넣음).
//             첫·끝 열과 행의 바깥 경계는 시험하지 않습니다.
//           - 스폿은 클러스터를 감싸는 구가 유한하면(첫·끝 조각이 아니면) 원뿔(바깥 각 < 90°) 시험을 더합니다.
//           - 셰이더의 부동소수 반올림으로 경계 너머 클러스터를 고를 수 있어 경계를 ndc 1e-4·깊이 상대 1e-4 바깥으로 늘려 시험합니다.
//   자르기  build 는 빛을 받은 순서(우선순위 순)로 넣고, 클러스터마다 clusterMax 개가 차면 그 뒤 빛은 그 클러스터에 넣지 않습니다
//           (알리지 않음). 그래서 클러스터 목록은 받은 순서(빛 번호 오름차순)입니다. 방향광·범위가 0 이하이거나 유한하지 않은 빛은
//           빛 배열에는 그대로 두고 어느 클러스터에도 넣지 않습니다.
//   칸      build 의 출력은 셰이더 저장 버퍼 칸 하나와 같은 꼴입니다: SceneClusterHeader(24 단어) 뒤에 uint words[] 이고,
//           words 안에 빛 배열(빛마다 SceneLightData 그대로 16 단어, 월드 공간), 클러스터 표(클러스터마다 (목록 안 시작, 개수) 2 단어),
//           번호 목록(빛 배열 번호, 1 단어씩)이 그 순서로 이어집니다. 머리 offsets 가 words 안 시작 단어 번호입니다. GPU 빌더가 같은
//           칸을 채울 수 있게 다른 곳(이 객체)에 기대는 값이 없습니다.
//   스레드  한 객체를 동시에 쓰지 않으면 어느 스레드에서나 됩니다.
//
//     LightClusterBuilder b;
//     b.setGrid(16, 9, 24, 16.0f, 9.0f, 0.1f, 1000.0f);
//     b.setProjection(perspectiveInfinite<cmat4>(fovY, aspect, zNear, ClipConvention::STANDARD));
//     b.build(view, lights, lightCount, 64, &words);   // words 를 저장 버퍼 칸으로 올림

#include "yr_scene.h"

#include <cstdint>
#include <vector>

namespace yr {

    /// 클러스터 칸의 머리(96B, 24 단어). 셰이더 저장 버퍼 블록의 앞부분과 std430 으로 같은 꼴입니다. 머리말 "좌표"·"칸".
    struct alignas(16) SceneClusterHeader {
        /// x·y·z = 열·행·조각 수, w = 빛 배열의 빛 수.
        uvec4 grid;
        /// x·y = 타일 배율(열·행 = floor((ndc · 0.5 + 0.5) · 배율)), z·w = 조각 식의 기울기·치우침(floor(log(z) · z + w)).
        vec4 scale;
        /// 뷰 → 클립(STANDARD, 회전 전)의 x·y·w 행.
        vec4 rowX, rowY, rowW;
        /// words 안 시작 단어 번호: x = 빛 배열, y = 클러스터 표, z = 번호 목록. w = words 의 단어 수.
        uvec4 offsets;
    };
    static_assert(sizeof(SceneClusterHeader) == 96, "SceneClusterHeader 는 96B");

    class LightClusterBuilder {
    public:
        /// 열 × 행 × 조각의 상한.
        static constexpr uint32_t MAX_CLUSTERS = 1u << 16;
        /// 머리의 단어 수.
        static constexpr uint32_t HEADER_WORDS = sizeof(SceneClusterHeader) / 4;

        LightClusterBuilder() = default;

        /// 격자. 열·행·조각 수는 1 이상이고 곱이 MAX_CLUSTERS 이하, 타일 배율은 (수 − 1, 수], 0 < near < far(유한).
        /// 잘못되면 YR_DEBUG_ALERT 후 false(그대로 둠).
        bool setGrid(uint32_t columns, uint32_t rows, uint32_t slices, float scaleX, float scaleY, float depthNear, float depthFar);
        /// 투영(STANDARD, 회전 전, clip = proj · 뷰 공간 점). 성분이 유한하지 않거나, x·y 행의 xyz 와 w 행으로 만든 경계 평면이
        /// 퇴화하면 YR_DEBUG_ALERT 후 false(그대로 둠).
        bool setProjection(const cmat4& proj);
        /// setGrid·setProjection 이 둘 다 한 번 성공했는가. 아니면 build 는 빈 칸을 냅니다.
        bool isReady() const noexcept { return gridSet && projectionSet; }

        uint32_t columns() const noexcept { return nx; }
        uint32_t rows() const noexcept { return ny; }
        uint32_t slices() const noexcept { return nz; }
        uint32_t clusterCount() const noexcept { return nx * ny * nz; }

        /// 뷰 공간 위치의 클러스터 번호(머리말 "좌표"의 셰이더 식). 준비 전이면 0.
        uint32_t clusterIndex(const vec4& viewPosition) const;

        /// 칸을 만듭니다(머리말 "칸"). view 는 월드 → 뷰, lights[0..count) 는 우선순위 순(월드 값), clusterMax 는 클러스터마다 상한(≥ 1).
        /// *out 을 머리 + words 로 바꾸고 단어 수를 돌려줍니다. 준비 전이거나 clusterMax 가 0 이면 YR_DEBUG_ALERT 후 빛 0·빈 표의 칸
        /// (머리 + 빈 words, 준비 전이면 격자 수 0).
        uint32_t build(const cmat4& view, const SceneLightData* lights, uint32_t count, uint32_t clusterMax, std::vector<uint32_t>* out);

    private:
        /// 격자·투영이 바뀌면 경계 평면·조각 경계·클러스터를 감싸는 구를 다시 셉니다.
        void prepare();

        /// 경계 평면(정규화, 앞쪽이 +). 열 경계 b(1 .. 열 수−1)는 lo(열 b 의 왼쪽, ndc 를 여유만큼 왼쪽으로)·hi(열 b−1 의 오른쪽).
        struct Plane { float x, y, z, w; };
        std::vector<Plane> columnLo, columnHi, rowLo, rowHi;
        /// 조각 k 의 깊이 판 [sliceLo[k], sliceHi[k]](여유 포함, 첫·끝은 무한).
        std::vector<float> sliceLo, sliceHi;
        /// 클러스터를 감싸는 구(뷰 공간, w = 반지름, 무한이면 +inf).
        std::vector<vec4> bounds;
        /// build 의 작업 배열.
        std::vector<uint32_t> counts;
        std::vector<uint32_t> pairs;            // (클러스터, 빛) 쌍을 받은 순서로
        std::vector<uint32_t> passColumns, passRows;
        cmat4 projection;
        uint32_t nx = 0, ny = 0, nz = 0;
        float sx = 1.0f, sy = 1.0f, zNear = 1.0f, zFar = 2.0f;
        bool gridSet = false, projectionSet = false, dirty = true;
    };
}

#endif // YR_CLUSTER_H_
