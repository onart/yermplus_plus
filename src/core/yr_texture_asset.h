#ifndef YR_TEXTURE_ASSET_H_
#define YR_TEXTURE_ASSET_H_

// 텍스처(KTX2)의 애셋 로더(spec-07a K5). 결과는 gfx 의 Texture 그대로입니다.
//
//   assets.addLoader<Texture>();
//   assets.load<Texture>("ui/button.ktx2", [](AssetRef<Texture> t, AssetLoadResult r, uint32_t detail) { ... });
//
// 작업 스레드: 검사 + zstd 풀기(Ktx2File::open). 관리자 스레드(create, 프레임 맨 앞): 포맷 고르기(Graphics::supportsFormat 은 tick
// 전용) + basisu 변환 + Graphics::createTexture. 변환 대상은 기본 순서(TEXTURE_DEFAULT_FORMATS)입니다. 다른 순서가 필요하면 BLOB 으로
// 받아 Ktx2File 을 직접 씁니다.
// 실패의 세부 값은 Ktx2File::Result(GRAPHICS 면 Graphics::lastResult()·lastReason() 을 보십시오).

#include <cstdint>
#include <utility>
#include <vector>

#include "yr_asset_manager.h"
#include "yr_ktx2.h"

namespace yr {

    template<> struct AssetLoader<Texture> {
        static constexpr AssetType TYPE = AssetType::TEXTURE;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = Ktx2File;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const Ktx2File::Result r = Ktx2File::open(std::move(bytes), out);
            *detail = uint32_t(r);
            return r == Ktx2File::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Texture* out, uint32_t* detail) {
            const Ktx2File::Result r = staged.createTexture(out);
            *detail = uint32_t(r);
            return r == Ktx2File::Result::OK;
        }
    };
}

#endif // YR_TEXTURE_ASSET_H_
