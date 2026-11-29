#ifndef YR_SHADERC_LAYOUT_H_
#define YR_SHADERC_LAYOUT_H_

// SPIR-V 반영으로 레이아웃을 읽고 타이트 팩 규칙을 검증합니다. 대상별 지원 판정의 재료(쓰는 기능)도 모읍니다.

#include <cstdint>
#include <utility>

#include "yr_array.h"
#include "yr_pair.h"
#include "yr_shader_format.h"
#include "yr_string.h"

namespace yrsc {

    /// 리소스 변수 하나.
    struct LayoutResource {
        /// SPIR-V 변수 id.
        uint32_t id = 0;
        /// 블록이면 블록 구조체 타입 id(이름 바꾸기에 씀), 아니면 0.
        uint32_t blockTypeId = 0;
        uint32_t set = 0;
        uint32_t binding = 0;
        uint32_t arraySize = 1;
        /// 세트 안 같은 타입 원소 가운데 이 변수의 첫 원소(변수가 하나면 0, yr_shader_format.h "바인딩 모델"). checkTightPack 이 채움.
        uint32_t elementOffset = 0;
        yr::ShaderResourceType type = yr::ShaderResourceType::STATIC_UBO;
        bool readonly = false;
        /// 저장 텍스처만: 원본의 writeonly(NonReadable).
        bool writeonly = false;
        /// 저장 텍스처만: 포맷 한정자.
        yr::ShaderImageFormat imageFormat = yr::ShaderImageFormat::NONE;
        /// 저장 텍스처만: image2DArray(spec-04r G10, ShaderSetLayout::storageArray).
        bool storageArray = false;
        /// 샘플 텍스처·결합 샘플러만: 읽는 값의 기본 타입(ShaderBaseType, spec-04r G10c, ShaderSetLayout::sampleType).
        yr::ShaderBaseType sampleType = yr::ShaderBaseType::FLOAT;
        /// UBO 만: 블록의 선언 크기(바이트).
        uint32_t blockSize = 0;
        yr::String name;
    };

    struct Layout {
        yr::ShaderStage stage = yr::ShaderStage::VERTEX;
        /// 개수·읽기 전용 표시만 채웁니다. 레지스터는 대상을 만들 때 채웁니다(SHADER_NO_REGISTER 로 시작).
        yr::ShaderSetLayout sets[yr::SHADER_SET_COUNT] = {};
        uint32_t pushConstantSize = 0;
        /// push 블록 변수 id(없으면 0)와 그 블록 타입 id.
        uint32_t pushId = 0;
        uint32_t pushBlockTypeId = 0;
        yr::Array<LayoutResource> resources;
        yr::Array<yr::ShaderVertexInput> vertexInputs;
        /// 쓰는 세트 비트.
        uint32_t usedSetMask = 0;
        /// samplerShadow 를 선언한 세트 비트(CompileOutput::comparisonSetMask, main 이 옮김).
        uint32_t comparisonSetMask = 0;
    };

    /// 반영 + 검증. 규칙을 어기면 무엇이 몇이어야 하는지 표준 오류로 알리고 false.
    /// checkPack 이 거짓이면 타이트 팩 검사를 건너뜁니다(입력 첨부의 fetch 판: 입력 첨부 자리가 빠져 뒤 바인딩이 비어 있음).
    /// textureTable 이면(#pragma yr_texture_table, spec-34 IBc) 크기 없는 texture2D 배열을 자원 표(TEXTURE_TABLE)로 받습니다. 아니면 거절.
    bool reflectLayout(const yr::String& path, const yr::Array<uint32_t>& spirv, yr::ShaderStage stage, Layout* out, bool checkPack = true,
                       bool textureTable = false);

    /// 쓰는 기능으로 갈 수 있는 대상(ShaderTarget 비트). why 에는 빠진 대상마다 이유를 적습니다.
    uint32_t supportedTargets(const Layout& layout, yr::Array<yr::String>* why);

    bool usesType(const Layout& layout, yr::ShaderResourceType type);

    /// #pragma yr_depth_load(set, binding) 자리들(CompileOutput::depthLoads)을 세트 레이아웃의 depthLoadTextures 비트로 옮깁니다(spec-09c RT4b).
    /// 그 자리는 이 단계에서 쓰는 float 샘플 텍스처(texture2D)여야 하고 원소가 SHADER_SPLIT_ELEMENT_MAX 안이어야 합니다. 아니면 알리고 false.
    bool applyDepthLoads(const yr::String& path, const yr::Array<yr::Pair<uint32_t, uint32_t>>& loads, Layout* layout);
}

#endif
