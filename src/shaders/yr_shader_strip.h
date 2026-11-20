#ifndef YR_SHADER_STRIP_H_
#define YR_SHADER_STRIP_H_

// 셰이더 컨테이너(.yrsh) 벗기기(spec-26 축 3): 한 번 구운 다 든 컨테이너에서 대상 집합의 블롭만 남긴 새 컨테이너를 만듭니다.
// 컴파일 없이 바이트만 옮기므로 남긴 블롭은 원본과 비트가 같습니다. 머리(단계·세트 레이아웃·push 크기·입력 첨부·내용 해시)와
// 정점 입력·결합 쌍 표도 그대로이고, 바뀌는 것은 블롭 자리·파일 크기와 flags 의 SHADER_FLAG_STRIPPED·남긴 집합 비트뿐입니다.
// 늘어놓기는 굽는 도구(tools/yr_shaderc 의 buildContainer)와 같아, 그 집합으로 구운 것과 flags 말고는 바이트가 같습니다.
//
// 엔진 런타임에는 넣지 않습니다. 쓰는 곳은 도구(yr_shaderc --strip — 배열, yr_pack --split — 팩의 SHADER 애셋)와 단위 시험입니다.
// 이미 벗긴 컨테이너를 다시 벗기면 남긴 집합은 둘의 교집합입니다.

#include <cstddef>
#include <cstdint>

#include "../core/yr_array.h"

namespace yr {

    class ShaderStrip {
    public:
        enum class Result {
            OK,
            /// 입력이 컨테이너가 아님(ShaderBlob::open 이 거절 — 매직·판·순서 해시·크기·자리).
            BAD_INPUT,
            /// targets 가 0 이거나 ShaderTarget 밖의 비트가 섬.
            BAD_TARGETS,
        };

        /// data 의 컨테이너에서 targets(1 << ShaderTarget 의 합) 블롭만 남긴 컨테이너를 out 에 씁니다(out 은 비워서 채움).
        /// 원본에 없는 대상은 결과에도 없습니다(실패 아님). 실패하면 out 은 건드리지 않습니다.
        static Result strip(const void* data, size_t size, uint32_t targets, Array<uint8_t>* out);
    };
}

#endif
