#ifndef YR_SHADERC_COMPILE_H_
#define YR_SHADERC_COMPILE_H_

// GLSL(Vulkan) → SPIR-V. include 추적·내용 해시·대상 좁히기 표시(#pragma yr_backends)도 여기서 읽습니다.
// 그리고 다른 단계가 만든 결과를 검사하는 도우미(SPIR-V 검증, GL·ES 용 GLSL 컴파일 검사)가 있습니다.
// 오류는 전부 표준 오류로 출력하고 false 를 돌려줍니다.

#include <cstdint>
#include <utility>

#include "yr_array.h"
#include "yr_pair.h"
#include "yr_shader_format.h"
#include "yr_string.h"

namespace yrsc {

    /// 입력 첨부(YR_INPUT_ATTACHMENTS·YR_INPUT_ATTACHMENT_LOAD)를 무엇으로 펼칠지. 입력 첨부를 쓰지 않는 셰이더는 셋이 같습니다.
    enum class InputVariant {
        /// subpassInput 배열(SPIR-V 블롭과 레이아웃).
        VULKAN,
        /// 같은 자리의 texture2D 배열 + texelFetch(gl_FragCoord)(GLSL·ESSL·DXBC·DXIL·WGSL 블롭).
        TEXTURE,
        /// 첨부 번호 a 마다 layout(location = a) 출력 변수를 읽음(ESSL_FETCH 블롭, 뒤에서 inout 으로 고침).
        FETCH,
    };

    struct CompileInput {
        yr::DeepCopyString path;
        yr::ShaderStage stage = yr::ShaderStage::VERTEX;
        yr::DeepCopyArray<yr::DeepCopyString> includeDirs;
        InputVariant variant = InputVariant::VULKAN;
    };

    struct CompileOutput {
        yr::Array<uint32_t> spirv;
        /// 원본과 include 한 파일 전부(중복 없음, 처음 만난 순서).
        yr::Array<yr::String> dependencies;
        /// 원본과 include 내용 전부(만난 순서)의 FNV-1a 64비트.
        uint64_t contentHash = 0;
        /// #pragma yr_backends 가 있었는지와 그 대상(ShaderTarget 비트). 없으면 모든 대상.
        bool hasBackendPragma = false;
        uint32_t pragmaTargetMask = 0;
        /// #pragma yr_ray_query 가 있었는지(SPIR-V 1.4·DXC SM 6.5, 대상은 SPIR-V·DXIL 만).
        bool rayQuery = false;
        /// #pragma yr_input_multisample 가 있었는지(spec-04q G9c — 입력 첨부를 표본마다 읽는 판: subpassInputMS·texture2DMS·gl_SampleID).
        bool inputMultisample = false;
        /// #pragma yr_texture_table 가 있었는지(spec-34 IBc — 자원 표 판: YR_TEXTURE_TABLE 을 펼치고 대상은 SPIR-V·DXIL 만).
        bool textureTable = false;
        /// #pragma yr_depth_load(set, binding) 로 적은 자리들(spec-09c RT4b, ShaderSetLayout::depthLoadTextures — applyDepthLoads 가 옮김).
        yr::Array<yr::Pair<uint32_t, uint32_t>> depthLoads;
        /// samplerShadow 를 선언한 세트 비트(쓰지 않아도 — 링커 객체에서). WGSL 에서 그 세트의 텍스처·샘플러를 깊이·비교로 적습니다.
        uint32_t comparisonSetMask = 0;
        /// 원본이 YR_INPUT_ATTACHMENTS(set, mask) 를 썼는지와 그 값(전처리 결과에서 읽음).
        bool hasInputAttachments = false;
        uint32_t inputAttachmentSet = 0;
        uint32_t inputAttachmentMask = 0;
    };

    /// 확장자로 단계를 정합니다. 모르는 확장자면 false.
    bool stageFromPath(const yr::String& path, yr::ShaderStage* stage);

    /// glslang 전역 초기화. main 에서 한 번씩 부릅니다.
    void initializeCompiler();
    void finalizeCompiler();

    bool compileGlsl(const CompileInput& in, CompileOutput* out);
    /// 입력 첨부 배열(이름 yr_input_attachments)의 Binding 장식을 타이트 팩 자리로 고칩니다. 원본 매크로는 자리를 모르고 0 을 씁니다.
    /// 그 세트에서 INPUT_ATTACHMENT 보다 앞 타입(STATIC_UBO·DYNAMIC_UBO·COMBINED_SAMPLER) 중 있는 것의 수가 자리입니다. 배열이 없으면 그대로.
    bool fixInputAttachmentBinding(const yr::String& path, yr::Array<uint32_t>* spirv);

    /// Vulkan 1.0 규칙(rayQuery 면 1.2)으로 SPIR-V 를 검증합니다(spirv-val 과 같음).
    bool validateSpirv(const yr::Array<uint32_t>& spirv, const yr::String& what, bool rayQuery);

    /// 만들어 낸 GL·ES 용 GLSL 을 glslang 으로 다시 컴파일해 봅니다(Vulkan 아닌 OpenGL 규칙).
    bool validateGlGlsl(yr::StringView source, yr::ShaderStage stage, const yr::String& what);
}

#endif
