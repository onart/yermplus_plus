// 테스트 셰이더 임베드 확인. 실행 때 쓰는 코드는 없고, 플랫폼마다 구운 헤더가 컴파일되는지와
// 임베드된 머리(매직·형식 버전·리소스 타입 순서 해시)가 이 엔진의 yr_shader_format.h 와 맞는지를 컴파일 때 봅니다.
// 순서 해시가 다르면 낡은 산출물이 섞인 것이니 다시 구우십시오.

#include "../yr_shader_format.h"

#include "test/basic_vert_yrsh.h"
#include "test/basic_frag_yrsh.h"
#include "test/texture_array_frag_yrsh.h"
#include "test/storage_comp_yrsh.h"
#include "test/storage_image_comp_yrsh.h"

namespace {

    constexpr uint32_t readU32(const unsigned char* p, size_t offset) {
        return uint32_t(p[offset]) | (uint32_t(p[offset + 1]) << 8) | (uint32_t(p[offset + 2]) << 16) | (uint32_t(p[offset + 3]) << 24);
    }

    constexpr bool headerMatches(const unsigned char* p, size_t size) {
        return size >= sizeof(yr::ShaderFileHeader) && readU32(p, 0) == yr::SHADER_FILE_MAGIC &&
               readU32(p, 4) == yr::SHADER_FILE_VERSION && readU32(p, 8) == yr::SHADER_RESOURCE_ORDER_HASH && readU32(p, 16) == size;
    }

    static_assert(headerMatches(basic_vert_yrsh_head, basic_vert_yrsh_size), "basic.vert 산출물이 형식과 맞지 않습니다");
    static_assert(headerMatches(basic_frag_yrsh_head, basic_frag_yrsh_size), "basic.frag 산출물이 형식과 맞지 않습니다");
    static_assert(headerMatches(texture_array_frag_yrsh_head, texture_array_frag_yrsh_size), "texture_array.frag 산출물이 형식과 맞지 않습니다");
    static_assert(headerMatches(storage_comp_yrsh_head, storage_comp_yrsh_size), "storage.comp 산출물이 형식과 맞지 않습니다");
    static_assert(headerMatches(storage_image_comp_yrsh_head, storage_image_comp_yrsh_size), "storage_image.comp 산출물이 형식과 맞지 않습니다");
}
