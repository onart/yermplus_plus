#ifndef YR_WARP_KERNEL_H_
#define YR_WARP_KERNEL_H_

// 선 비틀기 커널 파일(.yrwarp, spec-47a WK1)의 엔진 읽기. 파일은 JSON 텍스트 하나에 편집 몫(keys·vt·curves·pairs·regions·outer·blend)과
// 굽힌 몫(baked)을 같이 둡니다. 엔진은 keys·blend·baked 만 읽고, 곡선·짝·닻·VT 출처는 편집기(samples/linewarp)만 읽습니다.
//
//   좌표   키마다 그 원본의 픽셀 연속 좌표(픽셀 (x, y) 의 중심이 (x + 0.5, y + 0.5) — yr_line_fill.h 「좌표」와 같음).
//   점     baked 의 선마다 점은 키 n 개의 좌표를 붙인 것(x0, y0, x1, y1, …). points 에 선 순서대로 점마다 n × 2 개 float.
//          키마다 점 수가 같고(닻 사이 호 길이로 다시 찍은 결과), 사이 그림의 선 = Σ w_k(t) · p_k, 값 = 활성 키의 좌표.
//   영역   regions 는 z 오름차순(뒤 → 앞, 같은 z 는 파일 순서). 영역마다 LineFill 을 따로 풀고 덮개 안을 뒤에서 앞으로 덮습니다(spec-47a 축 4).
//          outer(바깥 커널)는 있으면 가장 뒤 — 그림 테두리끼리 짝(BORDER 선)이고 영역 경계 고리는 구멍 경계입니다.
//   섞기   blend 의 문턱·흐림은 음수면 비어 있음 — 영역 값 → 전역 값 → 섞기 쪽 기본값 순으로 씁니다.
//   stamp  편집 몫(맨 위 객체에서 baked 칸을 뺀 것)을 한 줄로 dump 한 글자의 FNV-1a 64. baked.stamp 와 다르면 stale(편집 뒤 다시 굽지 않음) —
//          읽기는 성공하고 부르는 쪽이 경고합니다.

#include "../core/yr_array.h"
#include "../core/yr_string.h"

#include <cstddef>
#include <cstdint>

namespace yr {

    class Json;

    /// 선의 역할.
    enum class WarpKernelRole : uint32_t {
        BOUNDARY,   ///< 영역의 경계 고리(닫힘) — 덮개가 이 고리의 안
        INNER,      ///< 영역 안쪽 짝 — 덮개 안을 지나는 픽셀만 고정
        PIN,        ///< 모든 키 좌표가 같은 짝 — 변위 0 보조선
        BORDER,     ///< 바깥 커널의 그림 테두리 짝(키 크기에서 저절로 만듦)
    };

    /// 가림 덮개 매개변수(spec-47a 축 10). 음수 = 비어 있음(위 단계 값).
    struct WarpKernelBlend {
        float threshold = -1.0f;
        float blur = -1.0f;
    };

    /// 키(원본 그림 하나).
    struct WarpKernelKey {
        String id;
        String image;           ///< 그림 이름(편집기가 연 파일 이름 — 엔진은 열지 않음)
        uint32_t width = 0;
        uint32_t height = 0;
        float offsetX = 0.0f;   ///< 공용 캔버스 안 자리(지금은 0)
        float offsetY = 0.0f;
        String hash;            ///< 그림 파일 바이트의 "fnv1a64:…"(없으면 빈 글)
    };

    /// 굽힌 선 하나: points[firstPoint × keyCount × 2 …] 부터 count 점.
    struct WarpKernelLine {
        uint32_t firstPoint = 0;
        uint32_t count = 0;
        bool closed = false;
        WarpKernelRole role = WarpKernelRole::INNER;
        uint32_t flatKeys = 0;  ///< 넓이 없음 짝에서 납작한 키(비트 k = 키 k, 파일 "flat") — 이 선 안의 섞기 무게는 넓이 있는 쪽 100%(spec-47b 축 4)
        String pair;            ///< 편집 몫의 짝 id(BORDER 는 빈 글)
    };

    /// 한 번 풀이하는 단위. lines[firstLine .. firstLine + lineCount).
    struct WarpKernelRegion {
        String id;
        int32_t z = 0;
        uint32_t firstLine = 0;
        uint32_t lineCount = 0;
        WarpKernelBlend blend;
    };

    enum class WarpKernelResult : uint32_t {
        OK,
        BAD_JSON,       ///< JSON 이 아님(errorOffset 에 자리)
        BAD_FORMAT,     ///< 맨 위가 객체가 아니거나 format 이 "yr.warpkernel" 이 아님
        BAD_VERSION,    ///< 읽을 수 없는 version
        BAD_KEYS,       ///< keys 가 없거나 꼴이 틀림(키 둘 미만 포함)
        BAD_BAKED,      ///< baked 가 없거나 꼴이 틀림(점 수·좌표 수가 맞지 않음 등)
    };

    struct WarpKernel {
        Array<WarpKernelKey> keys;
        Array<WarpKernelRegion> regions;    ///< z 오름차순
        bool hasOuter = false;
        bool outerBorder = true;            ///< 바깥 커널이 그림 테두리를 고정하는지
        WarpKernelRegion outer;             ///< hasOuter 일 때만
        Array<WarpKernelLine> lines;
        Array<float> points;                ///< 점마다 keys.size() × 2
        WarpKernelBlend blend;              ///< 전역
        uint64_t stamp = 0;                 ///< 편집 몫으로 다시 센 값
        bool stale = false;                 ///< baked.stamp 가 stamp 와 다름
    };

    /// 파일 글을 읽어 out 을 채웁니다(out 은 먼저 비움). 실패하면 out 은 비고 errorOffset(BAD_JSON 일 때만)에 자리를 적습니다.
    WarpKernelResult parseWarpKernel(const char* text, size_t size, WarpKernel* out, size_t* errorOffset = nullptr);

    /// file(맨 위 객체)의 편집 몫 stamp: baked 칸을 뺀 객체를 한 줄로 dump 한 글자의 FNV-1a 64. 편집기가 저장할 때도 같은 셈을 씁니다.
    uint64_t warpKernelStamp(const Json& file);

}

#endif
