#ifndef YR_FONT_ASSET_H_
#define YR_FONT_ASSET_H_

// 구운 글꼴(.yrfont)의 애셋 로더(spec-07a K4).
//
//   assets.addLoader<Font>();
//   assets.load<Font>("ui/ko.yrfont", [](AssetRef<Font> f, AssetLoadResult r, uint32_t detail) { ... });
//
// Font::create 는 페이지를 텍스처로 올리므로(GPU) create 단계(관리자 스레드, 프레임 맨 앞)에서 합니다. 작업 스레드는 바이트만 읽습니다.
// 변환 대상 포맷은 기본 순서(FONT_DEFAULT_FORMATS·FONT_UASTC_DEFAULT_FORMATS)입니다. 다른 순서가 필요하면 BLOB 으로 받아
// Font::create 를 직접 부릅니다.

#include <cstdint>
#include <utility>
#include <vector>

#include "../core/yr_asset_manager.h"
#include "yr_font.h"

namespace yr {

    /// 실패의 세부 값은 Font::Result(GRAPHICS 면 Graphics::lastResult()·lastReason() 을 보십시오).
    template<> struct AssetLoader<Font> {
        static constexpr AssetType TYPE = AssetType::FONT;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = std::vector<uint8_t>;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t*) {
            *out = std::move(bytes);
            return true;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Font* out, uint32_t* detail) {
            FontCreationOptions o;
            o.data = staged.data();
            o.size = staged.size();
            const Font::Result r = Font::create(o, out);
            *detail = uint32_t(r);
            return r == Font::Result::OK;
        }
    };
}

#endif // YR_FONT_ASSET_H_
