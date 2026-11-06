#ifndef YR_SHADERC_COMPILE_H_
#define YR_SHADERC_COMPILE_H_

// GLSL(Vulkan) → SPIR-V. include 추적·내용 해시·대상 좁히기 표시(#pragma yr_backends)도 여기서 읽습니다.
// 그리고 다른 단계가 만든 결과를 검사하는 도우미(SPIR-V 검증, GL·ES 용 GLSL 컴파일 검사)가 있습니다.
// 오류는 전부 표준 오류로 출력하고 false 를 돌려줍니다.

#include <cstdint>
#include <string>
#include <vector>

#include "yr_shader_format.h"

namespace yrsc {

    struct CompileInput {
        std::string path;
        yr::ShaderStage stage = yr::ShaderStage::VERTEX;
        std::vector<std::string> includeDirs;
    };

    struct CompileOutput {
        std::vector<uint32_t> spirv;
        /// 원본과 include 한 파일 전부(중복 없음, 처음 만난 순서).
        std::vector<std::string> dependencies;
        /// 원본과 include 내용 전부(만난 순서)의 FNV-1a 64비트.
        uint64_t contentHash = 0;
        /// #pragma yr_backends 가 있었는지와 그 대상(ShaderTarget 비트). 없으면 모든 대상.
        bool hasBackendPragma = false;
        uint32_t pragmaTargetMask = 0;
        /// samplerShadow 를 선언한 세트 비트(쓰지 않아도 — 링커 객체에서). WGSL 에서 그 세트의 텍스처·샘플러를 깊이·비교로 적습니다.
        uint32_t comparisonSetMask = 0;
    };

    /// 확장자로 단계를 정합니다. 모르는 확장자면 false.
    bool stageFromPath(const std::string& path, yr::ShaderStage* stage);

    /// glslang 전역 초기화. main 에서 한 번씩 부릅니다.
    void initializeCompiler();
    void finalizeCompiler();

    bool compileGlsl(const CompileInput& in, CompileOutput* out);

    /// Vulkan 1.0 규칙으로 SPIR-V 를 검증합니다(spirv-val 과 같음).
    bool validateSpirv(const std::vector<uint32_t>& spirv, const std::string& what);

    /// 만들어 낸 GL·ES 용 GLSL 을 glslang 으로 다시 컴파일해 봅니다(Vulkan 아닌 OpenGL 규칙).
    bool validateGlGlsl(const std::string& source, yr::ShaderStage stage, const std::string& what);
}

#endif
