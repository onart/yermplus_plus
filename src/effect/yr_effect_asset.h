#ifndef YR_EFFECT_ASSET_H_
#define YR_EFFECT_ASSET_H_

// 이펙트 JSON 애셋(spec-68 FX1c). 애셋 종류 EFFECT(.yreffect, JSON 텍스트를 팩에 그대로, 런타임에 읽음).
//
//   {
//     "offscreen": "continue",                          // continue(기본) | pause — 장 부품이 화면 밖에서 멈출지
//     "signals": [ { "name": "hit", "ms": 0 } ],
//     "emitters": [ {
//       "name": "flame", "max": 64, "space": "world",   // world(기본) | local
//       "duration_ms": 1000, "loop": true, "prewarm_ms": 0,
//       "spawn": { "rate": 60, "per_distance": 0, "bursts": [ { "ms": 0, "count": 5 } ],
//                  "shape": { "type": "circle", "radius": 10 } },
//       "start": { "life_ms": { "range": [500, 900] }, "direction_deg": -90, "speed": 80, "size": [28, 44],
//                  "rotation_deg": 0, "spin_deg": 0, "color": [1, 1, 1, 1], "user": [0, 0, 0, 0] },
//       "modules": [ { "type": "drag", "amount": 1.2 } ],
//       "draw": { "type": "sprite", "sheet": "fx/basic.sheet", "sprite": "soft", "frames": 1, "additive": 1,
//                 "sort": "none", "stretch": 0, "pivot": [0.5, 0.5], "priority": 0,
//                 "flow": { "type": "map", "texture": "fx/swirl.tex", "strength": 0.2, "period_ms": 1000, "scale": 1 },
//                 "dissolve": { "texture": "fx/noise.tex", "scale": 1, "softness": 0.1, "edge": 0.05, "edge_color": [1, 0.6, 0.2, 1] } }
//     } ]
//   }
//
//   꼭 있어야 하는 칸은 emitters(하나 이상)·이미터의 name·draw·draw 의 type·신호의 name·ms·burst 의 ms·count 와 모듈의 표에 * 로 적은
//   칸이고, 나머지는 EffectEmitterDesc 등의 기본값입니다. 모르는 칸은 모두 거절합니다.
//   값      수(상수) / [수, …](벡터·색 상수) / { "range": [a, b] } / { "curve": [[t, v], …] } / { "curves": [곡선, 곡선] }. a·b·v 는
//           수나 배열입니다. size·크기 배율은 수 하나(가로세로 같게)나 둘, 색·user 는 늘 넷, 그 밖은 수 하나. 곡선의 가로축은 EffectValue.
//           수명 값 모듈과 start 의 칸, draw 의 additive 가 값입니다.
//   단위    픽셀·초, 시간 칸은 _ms(또는 ms), 각도 칸은 _deg(0 = 오른쪽, −90 = 위).
//   shape   point | circle(radius·inner_radius·outward) | box(half) | line(end) | cone(radius·inner_radius·angle_deg·spread_deg),
//           모두 center. 점은 [x, y] 나 [x, y, z](z 는 그리는 순서만).
//   모듈    gravity(force*·frame) drag(amount*) speed_limit(speed*) attract(point·strength*·radius·frame)
//           vortex(center·strength*·radius·frame) noise_wind(strength*(수 또는 [x, y])·scale*·speed)
//           collide_plane(point·normal*·…) collide_circle(center·radius*·inside·…) collide_box(center·half*·angle_deg·…)
//             …: bounce·friction·particle_radius·kill·frame
//           size_over_life(scale*) color_over_life(color*) rotation_over_life(speed_deg*) frame_over_life(frame*) dissolve_over_life(amount*)
//           frame 은 emitter | world(gravity 만 기본이 world), 적은 순서대로 돕니다.
//   sub_emitters  이미터의 칸: [ { "on"*: "birth" | "death" | "collide" | "distance", "emitter"*: 이름, "count"*, "inherit_velocity": 0,
//             "inherit_color": 0 } ]. distance 는 count 대신 per_distance*(부모가 움직인 1 px 당), collide 는 min_speed(px/s, 기본 50)도.
//             자식은 목록에서 부모보다 뒤이고 rate·per_distance·bursts 를 갖지 않습니다. 뜻은 yr_effect.h "하위 이미터".
//             파티클마다의 꼬리 = distance + 자식의 draw 가 ribbon(trail 이면 부모에 붙음).
//   draw    type 은 sprite·ribbon·beam·afterimage(화면을 읽는 계열은 아직 없음 — UNKNOWN_DRAW). sheet·sprite 가 없으면 흰 네모. frames 는 시트에서 sprite 부터
//           이어진 컷 수, priority 는 이미터끼리 앞뒤를 정하는 값(장 부품의 sortPriority 에 더함).
//           flow·dissolve 의 뜻은 yr_effect_draw2d.h "흐름"·"녹음". 텍스처는 TEXTURE 애셋이고 없어도 됩니다.
//             flow { type: flipbook, texture, strength(texture 가 있으면 꼭) } — frames 가 2 이상이어야 함
//             flow { type: map, texture, strength*, period_ms*(0 보다 큼), scale }
//             dissolve { texture, scale, softness, edge, edge_color } — 정도는 dissolve_over_life 모듈이 정함(dissolve 칸이 없으면 안 보임)
//             scroll { patterns*: [ { texture, tile_px*: [x, y], speed: [x, y](px/s) } ](하나나 둘, 서로 곱함), distort, gradient: [[밝기, 색], …](2~8) }
//               — sprite 가 모양 마스크, 뜻은 yr_effect_draw2d.h "무늬". flow 와 함께 쓰지 못함(BAD_VALUE)
//           ribbon(띠, yr_effect_strip2d.h): sheet·sprite·additive·priority·dissolve·scroll 과 trail(머리를 이미터에 붙임, 기본 false)·smooth(1~16, 기본 4)·
//             tile_px(되풀이 길이, 기본 0 = 띠 하나에 한 번)·edge([[x, y], [x, y]] — 칼자국의 두 끝, 이미터 좌표, 둘째가 그림의 위).
//             폭은 size 의 세로이고, edge 가 있으면 size 는 배율(기본 1)입니다.
//           beam(빔·번개, yr_effect_strip2d.h "빔"): ribbon 의 칸에서 trail·edge 를 빼고 end*([x, y] — 이미터 좌표, 코드로는 EffectPlayer::setTarget)·
//             points(2~256, 기본 16)·jitter(px, 기본 0 = 곧음)·jitter_ms(모양을 새로 뽑는 사이, 기본 50, 0 이면 그대로)·
//             width_jitter(0~1, 기본 0: 점마다 굵기를 이만큼까지 가늘게). smooth 의 기본은 1(꺾인 선).
//             파티클 하나 = 빔 하나. 노드를 따라가게 하려면 space 를 local 로.
//           afterimage(2D 잔상, yr_afterimage2d.h): silhouette·additive·priority·dissolve 만. space 는 world, start 의 size 는 찍은 모습에
//             곱하는 배율(기본 1). 찍을 모습은 앱이 StageEffect2D::setLook 으로 줍니다.
//   이름    이미터·신호의 id = timelineId(이름)(scene/yr_timeline.h). 이미터끼리·신호끼리 다른 이름이 같은 id 면 거절, 이미터는 같은
//           이름도 거절합니다. 신호는 같은 이름을 여러 번 써도 됩니다.
//   의존    SPRITE_SHEET, 그 뒤 TEXTURE(저마다 나온 순서, 겹치지 않음).
//
// 실패: 이유는 Result, 자리는 parse 의 where("emitters[0].modules[2].strenght"). 로더는 둘을 로그로 남기고, 세부 값은 낮은 8 비트가
// Result, 그 위가 JSON 문법 오류의 줄(JSON)이나 빌더의 결과(BUILD)입니다.
//
// 빌드 옵션 YERM_EFFECT 를 끄면 이 파일만 남아 모든 이펙트 애셋을 NOT_BUILT 로 거절합니다.

#include <cstddef>
#include <cstdint>
#include <utility>

#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "../scene/yr_sprite_sheet.h"
#include "yr_effect.h"
#include "yr_effect_strip2d.h"

namespace yr {

    /// 읽은 이펙트 애셋: 정의 + 이미터마다의 그리는 법.
    class EffectAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 모르는 칸.
            UNKNOWN_FIELD,
            /// 꼭 있어야 하는 칸이 없음.
            MISSING,
            /// 칸의 꼴·범위가 맞지 않음(글이 아님, 성분 수, 모르는 이름, 유한하지 않음 등).
            BAD_VALUE,
            /// 모르는 모듈.
            UNKNOWN_MODULE,
            /// 모르거나 아직 없는 그리기 종류.
            UNKNOWN_DRAW,
            /// 이미터 이름이 겹치거나 다른 이름이 같은 id.
            NAME_COLLISION,
            /// EffectBuilder 가 거절(builderResult()).
            BUILD,
            /// 묶을 때: 시트가 없거나 텍스처가 묶이지 않음.
            SHEET,
            /// 묶을 때: 시트에 그 이름의 스프라이트가 없거나 frames 가 시트를 넘음.
            SPRITE,
            /// 묶을 때: 흐름·녹음·무늬의 텍스처가 없음.
            TEXTURE,
            /// 이펙트를 뺀 빌드(YERM_EFFECT).
            NOT_BUILT,
        };

        static constexpr uint32_t NONE = ~0u;

        /// 이미터 하나의 그리기.
        struct Draw {
            /// sheet·firstSprite 는 attachSheets 가 채웁니다.
            EffectDraw2D draw;
            /// 잔상(draw 는 쓰지 않음).
            bool afterimage = false;
            /// 띠·빔(draw 대신 strip — sheet·sprite 는 attachSheets 가 채움). surface.strip 도 켜집니다.
            bool ribbon = false;
            EffectStripDraw2D strip;
            int32_t priority = 0;
            /// sheetPath 의 번호(없으면 NONE).
            uint32_t sheet = NONE;
            String sprite;
            /// 텍스처는 attachTextures 가 채웁니다.
            EffectSurface2D surface;
            /// texturePath 의 번호(없으면 NONE).
            uint32_t flowTexture = NONE, dissolveTexture = NONE, patternTextures[EffectScroll2D::MAX_PATTERNS] = { NONE, NONE };
        };

        EffectAsset() = default;
        EffectAsset(EffectAsset&&) noexcept = default;
        EffectAsset& operator=(EffectAsset&&) noexcept = default;
        EffectAsset(const EffectAsset&) = delete;
        EffectAsset& operator=(const EffectAsset&) = delete;

        /// 읽습니다. 실패하면 out 을 비우고, line 에 JSON 문법 오류의 줄(그 밖은 0), where 에 잘못된 칸의 자리를 넣습니다(각각 nullptr 가능).
        static Result parse(const char* text, size_t size, EffectAsset* out, uint32_t* line, String* where = nullptr);
        /// Result 의 이름("UNKNOWN_FIELD" 등).
        static const char* resultName(Result r);
        /// 의존(시트들, 텍스처들).
        void dependencies(Array<AssetId>* out) const;
        /// sheets[i] 가 sheetPath(i) 의 시트일 때 그리기를 묶습니다(관리자 스레드, 로더 create 가 부름). 시트는 이것보다 오래 살아야 합니다.
        Result attachSheets(const SpriteSheet* const* sheets, uint32_t count);
        /// textures[i] 가 texturePath(i) 의 텍스처일 때 흐름·녹음·무늬에 묶습니다(attachSheets 와 같은 조건).
        Result attachTextures(const Texture* const* textures, uint32_t count);

        const Effect& effect() const noexcept { return effect_; }
        /// 이미터 순서.
        const Array<Draw>& draws() const noexcept { return draws_; }
        /// 화면 밖에서 멈출지("offscreen").
        bool pausesOffscreen() const noexcept { return pausesOffscreen_; }
        uint32_t sheetCount() const noexcept { return uint32_t(sheetPaths_.size()); }
        const String& sheetPath(uint32_t i) const { return sheetPaths_[i]; }
        uint32_t textureCount() const noexcept { return uint32_t(texturePaths_.size()); }
        const String& texturePath(uint32_t i) const { return texturePaths_[i]; }
        /// parse 가 BUILD 였으면 빌더의 결과(그 밖은 OK).
        EffectBuilder::Result builderResult() const noexcept { return builderResult_; }

        /// 의존 핸들(시트·텍스처를 살려 둠, 로더가 채움).
        Array<UniquePtr<detail::ErasedRef>> refs;

    private:
        Effect effect_;
        Array<Draw> draws_;
        Array<String> sheetPaths_, texturePaths_;
        bool pausesOffscreen_ = false;
        EffectBuilder::Result builderResult_ = EffectBuilder::Result::OK;
    };

    template<> struct AssetLoader<EffectAsset> {
        static constexpr AssetType TYPE = AssetType::EFFECT;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = EffectAsset;
        /// 읽고 실패면 로그와 세부 값.
        static bool read(const Array<uint8_t>& bytes, EffectAsset* out, uint32_t* detail);
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            EffectAsset a;
            if (!read(bytes, &a, detail)) { return false; }
            a.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) { return read(bytes, out, detail); }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, EffectAsset* out, uint32_t* detail) {
            *out = std::move(staged);
            Array<const SpriteSheet*> sheets;
            Array<const Texture*> textures;
            for (size_t i = 0; i < deps.size(); ++i) {
                if (i < out->sheetCount()) {
                    auto s = deps.template get<SpriteSheet>(i);
                    sheets.pushBack(s.get());
                    if (s.get()) { out->refs.pushBack(UniquePtr<detail::ErasedRef>(new detail::RefHolder<SpriteSheet, MT>(std::move(s)))); }
                }
                else {
                    auto t = deps.template get<Texture>(i);
                    textures.pushBack(t.get());
                    if (t.get()) { out->refs.pushBack(UniquePtr<detail::ErasedRef>(new detail::RefHolder<Texture, MT>(std::move(t)))); }
                }
            }
            EffectAsset::Result r = out->attachSheets(sheets.data(), uint32_t(sheets.size()));
            if (r == EffectAsset::Result::OK) { r = out->attachTextures(textures.data(), uint32_t(textures.size())); }
            *detail = uint32_t(r);
            return r == EffectAsset::Result::OK;
        }
    };
}

#endif // YR_EFFECT_ASSET_H_
