#ifndef YR_GPUTEST_IMAGE_H_
#define YR_GPUTEST_IMAGE_H_

// 시험 틀(tests/gpu)이 쓰고 비교 도구(tools/yr_imgcmp)가 읽는 원시 이미지 파일(.yrimg)의 머리.
// 엔진 헤더를 넣지 않습니다(호스트 도구가 함께 씀).
//
// 파일 = 머리(GpuTestImageHeader, 리틀 엔디언) + 행 height 개(행마다 width × channels × 성분 바이트, 패딩 없음, 위 행부터).
// 내용은 읽기(Graphics::readback) 결과 그대로이고, BGRA8 만 RGBA 순서로 바꿔 씁니다(비교가 백엔드의 타깃 포맷에 매이지 않게).
// 깊이는 늘 float32 성분 하나(읽기 층이 D32_FLOAT 로 줌)입니다.

#include <cstdint>

namespace yr {
    struct GpuTestImageHeader {
        static constexpr uint32_t MAGIC = 0x4D495259u;   // "YRIM"
        static constexpr uint32_t VERSION = 1;
        /// 성분 형: 부호 없는 8비트 정규화(0~255) 또는 float32. 그 밖(RGBA16_FLOAT 등)은 틀이 float32 로 풀어 씁니다.
        static constexpr uint32_t TYPE_UNORM8 = 0;
        static constexpr uint32_t TYPE_FLOAT32 = 1;

        uint32_t magic = MAGIC;
        uint32_t version = VERSION;
        uint32_t width = 0;
        uint32_t height = 0;
        /// 1~4.
        uint32_t channels = 0;
        uint32_t type = TYPE_UNORM8;
        /// 읽기 결과의 엔진 포맷(TextureFormat 값, 참고용). 비교는 channels·type 만 봅니다.
        uint32_t engineFormat = 0;
        uint32_t reserved = 0;
        /// 사람이 읽는 꼬리표(널 끝): "<block> <backend> f<frame> color|depth".
        char label[64] = {};
    };
    static_assert(sizeof(GpuTestImageHeader) == 96, "yrimg 머리 크기");
}

#endif
