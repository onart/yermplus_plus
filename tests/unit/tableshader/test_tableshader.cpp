// 자원 표(spec-34 IBc·IBd)의 셰이더 도구 쪽 단위 시험: build.bat 이 yr_shaderc 로 good.frag 를 구운 .yrsh 를 읽어 레이아웃(세트 1 = TEXTURE_TABLE
// 하나, D3D12 레지스터 t0, 세트 0 = 샘플러)과 블롭(SPIR-V·DXIL 만 — GLSL·ESSL·DXBC·WGSL 없음)을 맞춥니다. 판 10, ShaderSetLayout 68 B.
// 도구가 거절해야 하는 재료(표시 없음·표시만·표와 다른 자원이 한 세트·바인딩 1·손으로 쓴 크기 없는 배열·정수 표·배열 텍스처 표)는 build.bat 이
// 종료 코드와 메시지 꼬리표로 보고 결과를 인자로 넘깁니다. 엔진 쪽(만들기·칸·묶기)은 GPU 블록 texturetable·tableset 이 봅니다.
//   test_tableshader.exe <구운 폴더> <거절 재료 수> <실제로 거절된 수>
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
    if (argc < 4) { std::printf("usage: test_tableshader <dir> <refused expected> <refused actual>\n"); return 2; }
    const yr::String dir = argv[1];
    constexpr uint32_t TABLE = static_cast<uint32_t>(yr::ShaderResourceType::TEXTURE_TABLE);
    constexpr uint32_t SM = static_cast<uint32_t>(yr::ShaderResourceType::SAMPLER);

    CHECK(yr::SHADER_FILE_VERSION == 10);
    CHECK(sizeof(yr::ShaderSetLayout) == 68);
    CHECK(TABLE == yr::SHADER_RESOURCE_TYPE_COUNT - 1);   // 맨 뒤에 붙음(ABI)

    yr::ShaderFileHeader g{};
    CHECK(load(dir + "/good.yrsh", &g));
    CHECK(g.version == yr::SHADER_FILE_VERSION && g.resourceOrderHash == yr::SHADER_RESOURCE_ORDER_HASH);
    CHECK(g.stage == static_cast<uint32_t>(yr::ShaderStage::FRAGMENT));

    // 세트 1: 표 하나뿐(개수 1, 다른 타입 0), D3D12 레지스터 t0(space 1 은 세트), D3D11 레지스터 없음
    for (uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) { CHECK(g.sets[1].count[t] == (t == TABLE ? 1u : 0u)); }
    CHECK(g.sets[1].d3d12Register[TABLE] == 0);
    CHECK(g.sets[1].d3d11Register[TABLE] == yr::SHADER_NO_REGISTER);
    CHECK(g.sets[1].sampleType == static_cast<uint8_t>(yr::ShaderBaseType::FLOAT));
    // 세트 0: 샘플러 하나, 표 없음
    CHECK(g.sets[0].count[SM] == 1 && g.sets[0].count[TABLE] == 0);
    CHECK(g.sets[2].count[TABLE] == 0 && g.sets[3].count[TABLE] == 0);

    // 블롭: SPIR-V·DXIL 만(축 8 — 표시 판은 그 둘만 굽고 나머지는 지움)
    auto blob = [&](yr::ShaderTarget t) { return g.blobs[static_cast<uint32_t>(t)].size; };
    CHECK(blob(yr::ShaderTarget::SPIRV) > 0);
    CHECK(blob(yr::ShaderTarget::DXIL) > 0);
    CHECK(blob(yr::ShaderTarget::GLSL) == 0);
    CHECK(blob(yr::ShaderTarget::ESSL) == 0);
    CHECK(blob(yr::ShaderTarget::DXBC) == 0);
    CHECK(blob(yr::ShaderTarget::WGSL) == 0);
    CHECK(blob(yr::ShaderTarget::ESSL_FETCH) == 0);

    // 거절 재료는 모두 그 이유로 거절
    CHECK(std::atoi(argv[2]) == 7);
    CHECK(std::atoi(argv[3]) == std::atoi(argv[2]));

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
