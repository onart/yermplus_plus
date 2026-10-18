#ifndef YR_SHADERC_TARGETS_H_
#define YR_SHADERC_TARGETS_H_

// SPIR-V 에서 대상별 블롭을 만들고, 만든 것을 그 자리에서 검사합니다.
//   SPIRV  spirv-val(Vulkan 1.0)
//   GLSL   SPIRV-Cross GLSL 400 → glslang 으로 GL 규칙 컴파일
//   ESSL   SPIRV-Cross GLSL ES 300 → glslang 으로 ES 규칙 컴파일
//   DXBC   SPIRV-Cross HLSL SM 5.0 → FXC(D3DCompile)
//   DXIL   SPIRV-Cross HLSL SM 6.0 → DXC, dxil.dll 서명까지 확인
//   WGSL   push 를 uniform 으로 바꾼 SPIR-V → Tint → Tint 의 WGSL 읽기로 다시 검사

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

    /// mask 의 대상을 전부 만듭니다. D3D 레지스터 표는 layout 에 채웁니다. 하나라도 실패하면 false.
    bool buildTargets(const std::string& path, const std::vector<uint32_t>& spirv, uint32_t mask, Layout* layout, TargetBlobs* out);

    const char* targetName(yr::ShaderTarget target);
    bool targetFromName(const std::string& name, yr::ShaderTarget* target);
}

#endif
