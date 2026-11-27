#ifndef YR_SHADER_BLOB_H_
#define YR_SHADER_BLOB_H_

// 구운 셰이더 컨테이너(.yrsh)를 읽습니다. 임베드 배열이든 asset 파일을 읽은 바이트든 같은 길입니다.
// 바이트를 복사하지 않는 보기(view)라, 바이트가 ShaderBlob 보다 오래 살아야 합니다.
//
//   ShaderBlob blob;
//   if(ShaderBlob::open(basic_vert_yrsh, basic_vert_yrsh_size, &blob) != ShaderBlob::Result::OK) { ... }
//   size_t size;
//   const void* code = blob.code(ShaderTarget::SPIRV, &size);   // 없으면 nullptr(미지원)
//
// 형식은 yr_shader_format.h, 굽는 도구는 tools/yr_shaderc 입니다.

#include <cstddef>
#include <cstdint>

#include "yr_shader_format.h"

namespace yr {

    class ShaderBlob {
    public:
        enum class Result {
            OK,
            /// 머리보다 짧거나 머리의 파일 크기와 다름.
            TRUNCATED,
            /// 매직이 다름(컨테이너가 아님).
            BAD_MAGIC,
            /// 형식 버전이 다름(도구와 엔진의 형식이 어긋남). 다시 구우십시오.
            BAD_VERSION,
            /// 리소스 타입 나열 순서가 다름(낡은 산출물). 다시 구우십시오.
            ORDER_MISMATCH,
            /// 단계·표·블롭 자리가 파일 밖이거나 엉뚱함.
            CORRUPT,
        };

        /// data 를 검사하고 보기로 엽니다. 실패하면 out 은 건드리지 않습니다.
        static Result open(const void* data, size_t size, ShaderBlob* out);

        ShaderStage stage() const;
        uint64_t contentHash() const;
        uint32_t pushConstantSize() const;
        /// 입력 첨부(YR_INPUT_ATTACHMENTS)의 세트 번호와 마스크(비트 a = 사슬 색 첨부 a). 입력 첨부가 없으면 마스크 0.
        uint32_t inputAttachmentSet() const;
        uint32_t inputAttachmentMask() const;
        /// ray query 셰이더(원본의 #pragma yr_ray_query, SHADER_FLAG_RAY_QUERY)인가.
        bool rayQuery() const;
        /// 다중 표본 입력 판(원본의 #pragma yr_input_multisample, SHADER_FLAG_INPUT_MULTISAMPLE — spec-04q G9c)인가.
        bool inputMultisample() const;
        /// 세트의 레이아웃(개수·D3D 레지스터·읽기 전용 표시). set 이 범위 밖이면 nullptr.
        const ShaderSetLayout* setLayout(uint32_t set) const;
        /// 그 대상의 블롭. 없으면(미지원·굽지 않음) nullptr 이고 size 는 0. 텍스트 블롭은 NUL 로 끝납니다(size 에는 안 듦).
        const void* code(ShaderTarget target, size_t* size) const;
        bool hasCode(ShaderTarget target) const;
        /// 그 대상의 블롭을 벗긴 컨테이너인가(spec-26, SHADER_FLAG_STRIPPED — 남긴 집합 밖). 블롭이 없을 때 "벗겨서 없음"과 "원래 그 대상으로
        /// 굽지 못함"을 가릅니다(백엔드가 NO_SHADER_BLOB 에 GfxReason::BLOB_STRIPPED 를 남김).
        bool stripped(ShaderTarget target) const;
        const ShaderVertexInput* vertexInputs(uint32_t* count) const;
        const ShaderCombinedPair* combinedPairs(uint32_t* count) const;

    private:
        const uint8_t* data_ = nullptr;
        const ShaderFileHeader* header_ = nullptr;
    };
}

#endif
