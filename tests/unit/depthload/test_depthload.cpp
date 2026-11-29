// 깊이 읽기 자리(spec-09c RT4b)의 셰이더 도구 쪽 단위 시험: build.bat 이 yr_shaderc 로 재료를 구운 .yrsh 를 읽어
// ShaderSetLayout::depthLoadTextures(#pragma yr_depth_load(set, binding) 가 그 변수의 SAMPLED_TEXTURE 원소 비트를 세움)를 맞춥니다 — 판 10,
// 크기 68B. 도구가 거절해야 하는 재료(인자 꼴, 같은 자리 두 번, 없는 자리, 샘플러 자리, 정수 텍스처)는 build.bat 이 종료 코드와 메시지
// 꼬리표로 보고 결과를 인자로 넘깁니다. WebGPU 의 묶기(unfilterable-float 로 깊이 받기)는 GPU 블록 taa 가 봅니다.
//   test_depthload.exe <구운 폴더> <거절 재료 수> <실제로 거절된 수>
#include "yr_shader_format.h"   // build.bat 이 /I 로 src/shaders 를 줌
#include "../../../src/core/yr_string.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {
    int g_checks = 0, g_failed = 0;

    bool load(const yr::String& path, yr::ShaderFileHeader* h) {
        std::FILE* f = std::fopen(path.cStr(), "rb");
        if (!f) { return false; }
        const size_t n = std::fread(h, 1, sizeof(*h), f);
        std::fclose(f);
        return n == sizeof(*h);
    }
}
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: test_depthload <dir> <refused expected> <refused actual>\n"); return 2; }
    const yr::String dir = argv[1];
    constexpr uint32_t TX = static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE);
    constexpr uint32_t SM = static_cast<uint32_t>(yr::ShaderResourceType::SAMPLER);

    yr::ShaderFileHeader g{};
    CHECK(load(dir + "/good.yrsh", &g));
    CHECK(g.version == yr::SHADER_FILE_VERSION && yr::SHADER_FILE_VERSION == 10);   // 10: TEXTURE_TABLE(spec-34 IBc)
    CHECK(sizeof(yr::ShaderSetLayout) == 68);

    // 세트 0: color(원소 0, 거름)·depth(원소 1)·depths[2](원소 2·3) + 샘플러 → 비트 1·2·3, 변수 나눔은 원소 1·2 에서
    CHECK(g.sets[0].count[TX] == 4 && g.sets[0].count[SM] == 1);
    CHECK(g.sets[0].depthLoadTextures == 0xEu);
    CHECK(g.sets[0].textureSplits == 0x6u);
    CHECK(g.sets[0].sampleType == static_cast<uint8_t>(yr::ShaderBaseType::FLOAT));
    // 세트 1: 표시 없음, 쓰지 않는 세트도 0
    CHECK(g.sets[1].count[TX] == 1 && g.sets[1].depthLoadTextures == 0);
    CHECK(g.sets[2].depthLoadTextures == 0 && g.sets[3].depthLoadTextures == 0);
    for (uint32_t k = 0; k < yr::SHADER_SET_COUNT; ++k) { CHECK(g.sets[k].reserved[0] == 0 && g.sets[k].reserved[1] == 0); }

    // 거절 재료는 모두 그 이유로 거절
    CHECK(std::atoi(argv[2]) == 5);
    CHECK(std::atoi(argv[3]) == std::atoi(argv[2]));

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
