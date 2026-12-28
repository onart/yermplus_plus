#ifndef YR_UI_ATLAS_H_
#define YR_UI_ATLAS_H_

// UI 아틀라스 구획(spec-08a Q2). 아틀라스 텍스처 옆에 두는 텍스트 애셋 하나입니다. 굽는 도구는 없습니다.
//
//   <atlas texture="ui/atlas.ktx2">
//     <region name="button" rect="0 0 64 32" slice="8 8 8 8"/>   <!-- 픽셀: x y 너비 높이, 9-slice 여백: 왼 위 오른 아래 -->
//     <region name="icon.ok" rect="64 0 24 24"/>
//   </atlas>
//
// 텍스처가 미리 곱한 알파면 <atlas texture="…" pma="true"> 로 적습니다(없으면 false — 곱하지 않은 알파). 그 아틀라스의 구획을 모두 그렇게 그립니다.
// 마크업·스타일에서는 image="ui/atlas.uiatlas#button" 처럼 이 애셋의 경로와 구획 이름을 # 로 이어 씁니다.
// 텍스처(TEXTURE)는 이 애셋의 의존입니다. uv 는 의존이 묶일 때(애셋 관리자의 create) 텍스처 크기로 셉니다.

#include <cstddef>
#include <cstdint>
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"

#include "yr_ui_binding.h"

namespace yr {
    class Texture;
}

namespace yr::ui {

    class Atlas {
    public:
        enum class Result : uint32_t {
            OK,
            /// XML 로 읽지 못함.
            XML,
            /// 최상위 요소가 atlas 가 아님.
            NOT_ATLAS,
            /// atlas 에 texture 가 없음.
            NO_TEXTURE,
            /// atlas 아래에 region 이 아닌 요소가 있음.
            NOT_REGION,
            /// region 의 name·rect 가 없거나, 수가 아니거나 개수가 틀림, 크기 0, 여백이 크기를 넘음.
            BAD_REGION,
            /// 같은 이름의 region 이 둘.
            DUPLICATE_REGION,
            /// 묶을 때: 텍스처가 없거나, 구획이 텍스처 밖으로 나감.
            TEXTURE,
            /// atlas 의 pma 가 true·false 가 아님.
            BAD_PMA,
        };

        struct Region {
            /// 텍스처 안의 픽셀 사각형.
            uint32_t x = 0, y = 0, width = 0, height = 0;
            /// 9-slice 여백(픽셀). 모두 0 이면 늘이기만 합니다.
            uint32_t sliceLeft = 0, sliceTop = 0, sliceRight = 0, sliceBottom = 0;
            /// 텍스처 좌표(0~1, 왼쪽 위·오른쪽 아래). 묶인 뒤에만 뜻이 있습니다.
            float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        };

        /// 읽습니다. 실패하면 out 을 비우고 line 이 있으면 실패한 줄을 넣습니다.
        static Result parse(const char* text, size_t size, Atlas* out, uint32_t* line);

        /// 의존(텍스처 하나).
        void dependencies(Array<AssetId>* out) const;
        /// 의존을 묶은 뒤(binding 이 찼을 때) 텍스처를 찾고 uv 를 셉니다. 실패하면 TEXTURE.
        Result attachTexture();

        const String& texturePath() const noexcept { return texturePath_; }
        /// 텍스처가 미리 곱한 알파인지(pma 속성).
        bool pma() const noexcept { return pma_; }
        /// 묶인 텍스처. 묶기 전에는 nullptr.
        const Texture* texture() const noexcept { return texture_; }
        /// 이름으로 구획. 없으면 nullptr.
        const Region* region(StringView name) const;
        const Array<Region>& regions() const noexcept { return regions_; }
        AssetBinding& binding() noexcept { return binding_; }

    private:
        String texturePath_;
        Array<Region> regions_;
        HashMap<String, uint32_t> names_;
        const Texture* texture_ = nullptr;
        bool pma_ = false;
        AssetBinding binding_;
    };
}

#endif // YR_UI_ATLAS_H_
