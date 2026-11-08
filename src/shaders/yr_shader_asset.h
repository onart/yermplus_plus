#ifndef YR_SHADER_ASSET_H_
#define YR_SHADER_ASSET_H_

// 셰이더 컨테이너(.yrsh)의 애셋 로더(spec-07a K4). ShaderBlob 은 바이트를 들지 않는 보기이므로 바이트와 함께 듭니다.
//
//   assets.addLoader<ShaderAsset>();
//   assets.load<ShaderAsset>("scene/lit.vert", [](AssetRef<ShaderAsset> s, AssetLoadResult r, uint32_t detail) {
//       if (s) { use(s->blob); }   // 실패면 r == DECODE 이고 detail 은 ShaderBlob::Result
//   });
//
// 검사(ShaderBlob::open)는 작업 스레드에서 합니다. GPU 를 만지지 않습니다(셰이더 모듈은 파이프라인을 만들 때 쓰는 쪽이 만듦).

#include <cstdint>
#include <utility>
#include <vector>

#include "../core/yr_asset_manager.h"
#include "yr_shader_blob.h"

namespace yr {

    /// 구운 셰이더 하나: 바이트와 그 위의 보기. 옮길 수만 있습니다(벡터를 옮겨도 버퍼가 그대로라 보기가 유효).
    struct ShaderAsset {
        std::vector<uint8_t> bytes;
        ShaderBlob blob;

        ShaderAsset() = default;
        ShaderAsset(ShaderAsset&&) noexcept = default;
        ShaderAsset& operator=(ShaderAsset&&) noexcept = default;
        ShaderAsset(const ShaderAsset&) = delete;
        ShaderAsset& operator=(const ShaderAsset&) = delete;
    };

    /// 실패의 세부 값은 ShaderBlob::Result.
    template<> struct AssetLoader<ShaderAsset> {
        static constexpr AssetType TYPE = AssetType::SHADER;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = ShaderAsset;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            out->bytes = std::move(bytes);
            const ShaderBlob::Result r = ShaderBlob::open(out->bytes.data(), out->bytes.size(), &out->blob);
            *detail = uint32_t(r);
            return r == ShaderBlob::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, ShaderAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_SHADER_ASSET_H_
