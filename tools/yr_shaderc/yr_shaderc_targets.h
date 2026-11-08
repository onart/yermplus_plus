#ifndef YR_SHADERC_TARGETS_H_
#define YR_SHADERC_TARGETS_H_

// SPIR-V 에서 대상별 블롭을 만들고, 만든 것을 그 자리에서 검사합니다.
//   SPIRV  spirv-val(Vulkan 1.0, #pragma yr_ray_query 셰이더는 Vulkan 1.2)
//   GLSL   SPIRV-Cross GLSL 460 → glslang 으로 GL 규칙 컴파일
//   ESSL   SPIRV-Cross GLSL ES 300 → glslang 으로 ES 규칙 컴파일
//   DXBC   SPIRV-Cross HLSL SM 5.0 → FXC(D3DCompile)
//   DXIL   SPIRV-Cross HLSL SM 6.0(ray query 셰이더는 6.5) → DXC, dxil.dll 서명까지 확인
//   WGSL   push 를 uniform 으로 바꾼 SPIR-V → Tint → Tint 의 WGSL 읽기로 다시 검사
//   ESSL_FETCH  fetch 판 SPIR-V → SPIRV-Cross GLSL ES 300 → 입력 첨부 출력을 inout 으로 고침

#include <cstdint>
#include <string>
#include <vector>

#include "yr_shader_format.h"
#include "yr_shaderc_layout.h"

namespace yrsc {

    struct TargetBlobs {
        /// 만든 대상(ShaderTarget 비트).
        uint32_t mask = 0;
        std::vector<uint8_t> blob[yr::SHADER_TARGET_COUNT];
        /// GLSL·ESSL 의 결합 쌍. 두 대상이 같은 표를 씁니다(같은 SPIR-V 에 같은 순서로 만들어서).
        std::vector<yr::ShaderCombinedPair> combinedPairs;
    };

    /// 이 호스트에서 만들 수 있는 대상(D3D 는 Windows 만).
    uint32_t hostTargets();

    /// 입력 첨부의 판마다 SPIR-V 와 그 반영(yr_shaderc_compile.h 의 InputVariant). 입력 첨부가 없으면 vulkan·texture 가 같은 것이고 fetch 는 없습니다.
    struct TargetSources {
        /// SPIRV 블롭.
        const std::vector<uint32_t>* vulkan = nullptr;
        /// GLSL·ESSL·DXBC·DXIL·WGSL 블롭. D3D 레지스터 표는 textureLayout 에 채우고, 컨테이너도 이 레이아웃을 씁니다.
        const std::vector<uint32_t>* texture = nullptr;
        Layout* textureLayout = nullptr;
        /// ESSL_FETCH 블롭(입력 첨부가 있을 때만).
        const std::vector<uint32_t>* fetch = nullptr;
        const Layout* fetchLayout = nullptr;
        uint32_t inputAttachmentMask = 0;
        /// ray query 셰이더(#pragma yr_ray_query): SPIR-V 를 Vulkan 1.2 규칙으로 검증하고 DXIL 을 SM 6.5 로 굽습니다.
        bool rayQuery = false;
    };

    /// mask 의 대상을 전부 만듭니다. 하나라도 실패하면 false.
    bool buildTargets(const std::string& path, const TargetSources& src, uint32_t mask, TargetBlobs* out);

    const char* targetName(yr::ShaderTarget target);
    bool targetFromName(const std::string& name, yr::ShaderTarget* target);
}

#endif
