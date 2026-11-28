#ifndef YR_SPRITE_SHEET_H_
#define YR_SPRITE_SHEET_H_

// 2D 스프라이트 시트(spec-31 OS1c, 자원 2차): 텍스처 하나 + 이름 붙은 스프라이트 여럿(픽셀 사각형·원점). 애니메이션과 따로 서는
// 애셋입니다(SPRITE_SHEET, JSON 텍스트를 팩에 그대로 담고 런타임에 읽음 — 굽지 않음).
//
//   {
//     "texture": "sprites/hero.ktx2",
//     "sprites": {
//       "idle0": { "rect": [0, 0, 16, 24], "origin": [8, 24] },   // 픽셀: 왼쪽 위 x y, 오른쪽 아래 x y / 원점(그린 스프라이트의 왼쪽 위 기준)
//       "idle0.left": { "rect": [16, 0, 0, 24], "origin": [8, 24] },  // 왼쪽 위가 오른쪽 아래보다 오른쪽이면 좌우로 뒤집혀 그려짐
//       "panel": { "rect": [0, 32, 24, 56], "slice": [6, 6, 6, 6] }  // 9-slice 여백(픽셀): 왼 위 오른 아래
//     }
//   }
//
//   뒤집기  따로 칸이 없습니다. rect 의 왼쪽 위(LT)·오른쪽 아래(RB)가 거꾸로면 uv 도 거꾸로라 뒤집혀 그려집니다(x·y 따로).
//   원점    그린 스프라이트의 왼쪽 위에서 잰 픽셀(뒤집혀도 그린 쪽 기준). 객체 자리에 오는 점이고 회전의 중심입니다. 기본 (0, 0).
//           외부 도구의 sourceSize·trim 은 (가져오기 도구가 생기면) 이 원점으로 바꿔 넣습니다 — 원본 크기 칸은 두지 않습니다(축 4).
//   9-slice "slice" 는 텍스처 위 그림의 왼·위·오른·아래 여백(픽셀, 0 이상, 마주 보는 둘의 합 ≤ 그 축 크기, 없으면 0)입니다(spec-31 OS1d).
//           텍스처 기준이라 rect 를 거꾸로 준 뒤집기에서는 여백도 거울처럼 따라갑니다. nineSlice 가 NineSlice(yr_nine_slice.h)로 줍니다.
//   크기    1 픽셀 = 1 지역 단위(SpriteSheet::sprite 가 Sprite 의 size 로 줌). 확대는 항목 Transform 으로.
//   의존    TEXTURE 하나(texture 경로). uv 는 의존이 묶일 때(애셋 관리자의 create) 텍스처 크기로 셉니다. 사각형이 텍스처 밖이면 실패.
//   스레드  parse·dependencies 는 작업 스레드, 묶기는 관리자 스레드. 다 만든 뒤에는 읽기만.
//
// 실패의 세부 값: 낮은 8 비트가 Result, 그 위가 JSON 문법 오류의 줄(1 부터, 그 밖은 0).

#include <cstddef>
#include <cstdint>
#include <utility>
#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "yr_sprite.h"

namespace yr {
    class Texture;
    struct NineSlice;

    class SpriteSheet {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// texture 가 없거나 글이 아님.
            NO_TEXTURE,
            /// sprites 가 없거나 객체가 아님(빈 객체는 됨).
            NO_SPRITES,
            /// 스프라이트의 rect·origin·slice 가 없거나 꼴이 틀림(rect·slice 는 수 넷, origin 은 수 둘, 유한), 너비·높이 0, 이름이 빔, 모르는 칸,
            /// slice 가 음수이거나 마주 보는 둘의 합이 그 축 크기보다 큼.
            BAD_SPRITE,
            /// 같은 이름이 둘.
            DUPLICATE_SPRITE,
            /// 묶을 때: 텍스처가 없거나 사각형이 텍스처 밖.
            TEXTURE,
        };

        /// 스프라이트 하나.
        struct Entry {
            String name;
            /// 텍스처 픽셀: 왼쪽 위 (x0, y0), 오른쪽 아래 (x1, y1). 거꾸로면 뒤집힘.
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            /// 원점(그린 스프라이트의 왼쪽 위 기준 픽셀).
            float originX = 0, originY = 0;
            /// 9-slice 여백(텍스처 위 그림의 왼·위·오른·아래 픽셀). 모두 0 이면 9-slice 가 아닙니다.
            float sliceLeft = 0, sliceTop = 0, sliceRight = 0, sliceBottom = 0;
            /// (u0, v0, u1, v1): 그린 왼쪽 위·오른쪽 아래의 텍스처 좌표. 묶인 뒤에만 뜻이 있습니다.
            vec4 uv{ 0, 0, 0, 0 };
            /// 9-slice 안쪽 사각형(여백을 뺀 것)의 그린 왼쪽 위·오른쪽 아래 텍스처 좌표. 묶인 뒤에만 뜻이 있습니다.
            vec4 innerUv{ 0, 0, 0, 0 };
        };

        static constexpr uint32_t NONE = ~0u;

        SpriteSheet() = default;
        SpriteSheet(SpriteSheet&&) noexcept = default;
        SpriteSheet& operator=(SpriteSheet&&) noexcept = default;
        SpriteSheet(const SpriteSheet&) = delete;
        SpriteSheet& operator=(const SpriteSheet&) = delete;

        /// 읽습니다. 실패하면 out 을 비우고 line 이 있으면 JSON 문법 오류의 줄을 넣습니다(그 밖은 0).
        static Result parse(const char* text, size_t size, SpriteSheet* out, uint32_t* line);
        /// 의존(텍스처 하나).
        void dependencies(Array<AssetId>* out) const;
        /// 텍스처 크기로 uv 를 셉니다(관리자 스레드, 로더 create 가 부름). 사각형이 텍스처 밖이거나 크기 0 이면 TEXTURE.
        Result attachTexture(const Texture* texture, uint32_t width, uint32_t height);

        const String& texturePath() const noexcept { return texturePath_; }
        /// 묶인 텍스처. 묶기 전에는 nullptr.
        const Texture* texture() const noexcept { return texture_; }
        /// 이름으로 번호. 없으면 NONE.
        uint32_t find(StringView name) const;
        const Array<Entry>& sprites() const noexcept { return entries_; }
        /// 스프라이트 i 를 Sprite 로(자리 (0, 0) = 원점, 크기 = 픽셀, pivot = 원점 / 크기, uv, 흰색). i 가 범위 밖이면 기본 Sprite.
        Sprite sprite(uint32_t i) const;
        /// 스프라이트 i 를 크기 size(지역 단위)의 9-slice 로(자리 (0, 0) = 원점 — 원점은 그린 크기에 대한 비율로 옮김, uv·안쪽 uv,
        /// 그린 쪽 여백 = 텍스처 여백 × borderScale(뒤집힌 축은 마주 보는 여백과 바꿈), 흰색). i 가 범위 밖이면 기본 NineSlice.
        /// 쓰려면 yr_nine_slice.h 를 넣으십시오.
        NineSlice nineSlice(uint32_t i, const vec2& size, float borderScale = 1.0f) const;

        /// 의존 핸들(텍스처를 살려 둠, 로더가 채움).
        UniquePtr<detail::ErasedRef> textureRef;

    private:
        String texturePath_;
        Array<Entry> entries_;
        HashMap<String, uint32_t> names_;
        const Texture* texture_ = nullptr;
    };

    template<> struct AssetLoader<SpriteSheet> {
        static constexpr AssetType TYPE = AssetType::SPRITE_SHEET;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = SpriteSheet;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            SpriteSheet s;
            uint32_t line = 0;
            const SpriteSheet::Result r = SpriteSheet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &s, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != SpriteSheet::Result::OK) { return false; }
            s.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const SpriteSheet::Result r = SpriteSheet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == SpriteSheet::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, SpriteSheet* out, uint32_t* detail) {
            *out = std::move(staged);
            auto t = deps.template get<Texture>(0);
            const Texture* tex = t.get();
            const uint32_t w = tex ? tex->width() : 0, h = tex ? tex->height() : 0;
            if (tex) { out->textureRef = UniquePtr<detail::ErasedRef>(new detail::RefHolder<Texture, MT>(std::move(t))); }
            const SpriteSheet::Result r = out->attachTexture(tex, w, h);
            *detail = uint32_t(r);
            return r == SpriteSheet::Result::OK;
        }
    };
}

#endif // YR_SPRITE_SHEET_H_
