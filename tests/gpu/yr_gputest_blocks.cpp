#include "yr_gputest.h"

// 블록 등록 표. 블록을 더하면 생성 함수를 선언하고 여기에 한 줄 적습니다(sources.cmake 에 파일도).
namespace yr {
    GpuTestBlock* createPatternBlock();
    GpuTestBlock* createShadowBlock();

    const GpuTest::Entry GpuTest::blocks[] = {
        { "pattern", "position-dependent color + sloped depth (D24S8), self-checks partial-rect readbacks", createPatternBlock },
        { "shadow",  "S4c/S4d shadow scene (CSM + spot + tilted panel), self-checks against the CPU reference", createShadowBlock },
        { nullptr, nullptr, nullptr },
    };
}
