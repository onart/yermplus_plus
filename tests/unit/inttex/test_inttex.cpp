// 정수 포맷(spec-04r G10c)의 셰이더 도구 쪽 단위 시험: build.bat 이 yr_shaderc 로 재료를 구운 .yrsh 를 읽어 레이아웃
// (yr_shader_format.h ShaderSetLayout::sampleType·storageTextureFormat)을 맞춥니다 — utexture2D = UINT, itexture2D = INT, texture2D = FLOAT,
// 저장 이미지 r32ui·r32i·rg32ui = ShaderImageFormat::R32_UINT·R32_SINT·RG32_UINT, 판 10(크기 68B — TEXTURE_TABLE). 도구가 거절해야 하는 재료(한 세트에 샘플 타입 섞음,
// 정수 텍스처를 샘플러와 짝지음, 정수 결합 샘플러)는 build.bat 이 종료 코드와 메시지 꼬리표로 보고 결과를 인자로 넘깁니다.
// 백엔드의 세트 대조(MISMATCH·SAMPLE_TYPE)는 GPU 블록 intformat 이 봅니다.
//   test_inttex.exe <구운 폴더> <거절 재료 수> <실제로 거절된 수>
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
    if (argc < 4) { std::printf("usage: test_inttex <dir> <refused expected> <refused actual>\n"); return 2; }
    const yr::String dir = argv[1];
    constexpr uint32_t TX = static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE);
    constexpr uint32_t SM = static_cast<uint32_t>(yr::ShaderResourceType::SAMPLER);
    constexpr uint32_t ST = static_cast<uint32_t>(yr::ShaderResourceType::STORAGE_TEXTURE);

    yr::ShaderFileHeader s{}, c{};
    CHECK(load(dir + "/sampled.yrsh", &s));
    CHECK(load(dir + "/images.yrsh", &c));
    CHECK(s.version == yr::SHADER_FILE_VERSION && yr::SHADER_FILE_VERSION == 10);   // 10: TEXTURE_TABLE(spec-34 IBc)
    CHECK(sizeof(yr::ShaderSetLayout) == 68);

    // 샘플 텍스처: 세트 0 utexture2D 둘, 세트 1 itexture2D, 세트 2 texture2D + 샘플러
    CHECK(s.sets[0].count[TX] == 2 && s.sets[0].sampleType == static_cast<uint8_t>(yr::ShaderBaseType::UINT));
    CHECK(s.sets[1].count[TX] == 1 && s.sets[1].sampleType == static_cast<uint8_t>(yr::ShaderBaseType::INT));
    CHECK(s.sets[2].count[TX] == 1 && s.sets[2].count[SM] == 1 && s.sets[2].sampleType == static_cast<uint8_t>(yr::ShaderBaseType::FLOAT));
    CHECK(s.sets[3].sampleType == 0);
    for (uint32_t k = 0; k < yr::SHADER_SET_COUNT; ++k) { CHECK(s.sets[k].reserved[0] == 0 && s.sets[k].reserved[1] == 0); }

    // 저장 이미지: 정수 포맷 셋, 접근, 샘플 타입은 건드리지 않음
    CHECK(c.sets[0].count[ST] == 1 && c.sets[0].storageTextureFormat == static_cast<uint8_t>(yr::ShaderImageFormat::R32_UINT));
    CHECK(c.sets[0].storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::WRITE_ONLY));
    CHECK(c.sets[1].count[ST] == 1 && c.sets[1].storageTextureFormat == static_cast<uint8_t>(yr::ShaderImageFormat::R32_SINT));
    CHECK(c.sets[1].storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::READ_WRITE));
    CHECK(c.sets[2].count[ST] == 1 && c.sets[2].storageTextureFormat == static_cast<uint8_t>(yr::ShaderImageFormat::RG32_UINT));
    CHECK(c.sets[2].storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::READ_ONLY));
    for (uint32_t k = 0; k < 3; ++k) { CHECK(c.sets[k].sampleType == 0); }

    // 거절 재료(샘플 타입 섞음·샘플러와 짝지음·정수 결합 샘플러)는 모두 그 이유로 거절
    CHECK(std::atoi(argv[2]) == 3);
    CHECK(std::atoi(argv[3]) == std::atoi(argv[2]));

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
