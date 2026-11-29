// 저장 텍스처 넓히기(spec-04r G10a P5)의 셰이더 도구 쪽 단위 시험: build.bat 이 yr_shaderc 로 재료(.comp)를 구운 .yrsh 를 읽어 레이아웃
// (yr_shader_format.h ShaderFileHeader·ShaderSetLayout)을 맞춥니다 — image2DArray 는 storageArray = 1, image2D·image3D 는 0, 판 8(G10c),
// 포맷·접근. 도구가 거절해야 하는 재료(imageCube·imageCubeArray·image2DMSArray)는 build.bat 이 종료 코드로 보고 결과를 인자로 넘깁니다.
// 백엔드의 세트 검증(밉 범위 밖·타입 안 맞음)은 GPU 블록 storagearray 가 봅니다.
//   test_storagetex.exe <구운 폴더> <거절 재료 수> <실제로 거절된 수>
#include "yr_shader_format.h"   // build.bat 이 /I 로 src/shaders 를 줌
#include "../../../src/core/yr_string.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
    if (argc < 4) { std::printf("usage: test_storagetex <dir> <refused expected> <refused actual>\n"); return 2; }
    const yr::String dir = argv[1];
    constexpr uint32_t ST = static_cast<uint32_t>(yr::ShaderResourceType::STORAGE_TEXTURE);

    yr::ShaderFileHeader a{}, f{}, v{};
    CHECK(load(dir + "/array.yrsh", &a));
    CHECK(load(dir + "/flat.yrsh", &f));
    CHECK(load(dir + "/volume.yrsh", &v));
    CHECK(a.version == yr::SHADER_FILE_VERSION && yr::SHADER_FILE_VERSION == 10);   // 10: TEXTURE_TABLE(spec-34 IBc)
    CHECK(sizeof(yr::ShaderSetLayout) == 68);

    // image2DArray: 세트 0 에 저장 텍스처 하나, 배열 표시, rgba16f 쓰기만
    CHECK(a.sets[0].count[ST] == 1);
    CHECK(a.sets[0].storageArray == 1);
    CHECK(a.sets[0].storageTextureFormat == static_cast<uint8_t>(yr::ShaderImageFormat::RGBA16_FLOAT));
    CHECK(a.sets[0].storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::WRITE_ONLY));
    CHECK(a.sets[0].sampleType == 0 && a.sets[0].reserved[0] == 0 && a.sets[0].reserved[1] == 0);
    for (uint32_t s = 1; s < yr::SHADER_SET_COUNT; ++s) { CHECK(a.sets[s].storageArray == 0 && a.sets[s].count[ST] == 0); }

    // image2D(세트 1, 읽고 쓰기 r32f): 배열 아님
    CHECK(f.sets[1].count[ST] == 1);
    CHECK(f.sets[1].storageArray == 0);
    CHECK(f.sets[1].storageTextureFormat == static_cast<uint8_t>(yr::ShaderImageFormat::R32_FLOAT));
    CHECK(f.sets[1].storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::READ_WRITE));
    CHECK(f.sets[0].count[ST] == 0 && f.sets[0].storageArray == 0);

    // image3D: 배열 아님
    CHECK(v.sets[0].count[ST] == 1);
    CHECK(v.sets[0].storageArray == 0);

    // 거절 재료(imageCube·imageCubeArray·image2DMSArray)는 모두 거절
    CHECK(std::atoi(argv[2]) == 3);
    CHECK(std::atoi(argv[3]) == std::atoi(argv[2]));

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
