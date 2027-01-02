#ifndef YR_HAIR_STYLE_ASSET_H_
#define YR_HAIR_STYLE_ASSET_H_

// 머리 스타일 애셋(spec-33 H3g, STRUCTURE 노드 HAIR_STYLE_ASSET): 머리 모양을 기르는 값과 가닥의 모양·움직임의 성질·색을 적은 JSON 텍스트
// (.yrhair, 애셋 종류 HAIR_STYLE — 굽지 않고 팩에 그대로)입니다. 길러진 점은 적지 않습니다 — 같은 값이면 같은 머리가 나옵니다.
//
//   {
//     "head": { "radii": [0.88, 1.05, 1], "hairline": [여덟 수] },                          // HairGroom
//     "grow": { "guides": 170, "length": 2.5, "frontLength": 1, "gravity": 5.5, "lift": 0, "volume": 0.18, "part": 0 },
//     "bangs": { "enabled": true, "start": 0.5, "width": 0.55, "length": 1.2, "sweep": 0.75, "guides": 3, "clumps": 4 },
//     "ties": [ { "region": [0, 0, -1, -0.62], "region2": [0, 0, 0, -1], "position": [0, 0.55, -1.12], "axis": [0, 0.35, -1], "radius": 0.17, "spread": 0.6 } ],
//     "cuts": [ { "at": [0.1, 0.2, -0.97], "length": 0.6 } ],                               // 길이를 따로 정한 다발(HairCut)
//     "plants": [ { "at": [0, 0.8, -0.6], "radius": 0.15, "strands": 48, "form": "round", "length": 1, "comb": [0.5, 0, 0] } ],  // 손으로 심은 다발(HairPlant) — "scatter" 의 "planted" 가 참일 때
//     "scatter": { "strands": 9000, "clumps": 190, "seed": 3 },
//     "shape": { "clump": 0.86, ... },                                                      // HairShape 의 칸 그대로
//     "motion": { "drag": 3, "hold": 400, "bend": 100, "follow": 0.9, "inertia": 1 },       // HairMotion 가운데 머리카락의 성질
//     "look": { "form": "strands", "hairColor": [0.47, 0.26, 0.15], "bandColor": [...], "clumpTone": 0.25, ... },  // HairView 가운데 머리카락의 겉보기(색은 sRGB). form 은 "strands"·"clumps"·"locks"(HairForm)
//     "toon": { "enabled": true, "shadow": [-1, -1, -1], ..., "outlineColor": [...], "outlineWidth": 1.5, "outlineDepth": 0.06 },  // HairToon 과 외곽선의 겉보기(-1 = 자동)
//     "paint": { "enabled": false, "bristle": 1, "variety": 1, "dry": 1 }                   // HairPaint(그림체) — 켜면 form 은 "locks" 로
//   }
//
//   없는 칸은 그 구조체의 기본값입니다(write 는 모든 칸을 적으므로 나중에 기본값이 바뀌어도 그대로). 모르는 칸은 NOT_OBJECT,
//   꼴·범위가 틀린 값은 BAD_VALUE 입니다. 주석을 쓸 수 있습니다.
//   장면의 것(바람·중력·시뮬 한 단계의 길이·카메라·빛·피부색·외곽선을 그리는 방식)은 담지 않습니다: motion·view 의 그 칸들은 기본값이니 복사해서 채워 씁니다.
//
//   쓰기   style = batch.addStyle(asset->groom);  batch.setShape(head, asset->shape);
//          HairMotion m = asset->motion;  m.wind = ...;  batch.setMotion(head, m);
//          HairView v = asset->view;  v.eye = ...;  v.hairColor = 머리마다 다른 색;  batch.show(head, v);
//
// 스레드: 로더가 기르기까지 작업 스레드에서 끝냅니다(가닥 수천이면 수십 ms). 다 만든 뒤에는 읽기만.
// 빌드 옵션 YERM_HAIR 를 끄면 이 파일만 남아 모든 머리 스타일을 NOT_BUILT 로 거절합니다(write 는 빈 글, build 는 false).
// 실패의 세부 값: 낮은 8 비트가 Result, 그 위가 JSON 문법 오류의 줄(1 부터, 그 밖은 0).

#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "yr_hair_batch.h"
#include "yr_hair_groom.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace yr {

    class HairStyleAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위나 묶음 칸이 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// 값의 꼴·범위가 틀림.
            BAD_VALUE,
            /// 값은 맞지만 머리가 길러지지 않음(두피가 너무 좁음 등, 로더 decode).
            GROOM,
            /// 헤어를 뺀 빌드(YERM_HAIR).
            NOT_BUILT,
        };

        /// JSON 을 읽습니다(기르지는 않음 — build). 실패하면 out 을 기본값으로 두고, line 이 있으면 JSON 문법 오류의 줄을 넣습니다(그 밖은 0).
        static Result parse(const char* text, size_t size, HairStyleAsset* out, uint32_t* line);
        /// 모든 칸을 적은 JSON. 다시 읽으면 float 까지 같은 값입니다.
        String write() const;
        /// groom 을 기르고 뿌립니다. 실패는 알리고 false.
        bool build();

        /// 입력 칸(머리 반지름·두피 끝·묶음·앞머리·가르마)은 파일의 것, 기준 가닥·뿌리는 build 뒤에.
        HairGroom groom;
        HairGrowOptions grow;
        HairScatterOptions scatter;
        HairShape shape;
        HairMotion motion;
        HairView view;
    };

    template<> struct AssetLoader<HairStyleAsset> {
        static constexpr AssetType TYPE = AssetType::HAIR_STYLE;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = HairStyleAsset;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            HairStyleAsset::Result r = HairStyleAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            if (r == HairStyleAsset::Result::OK && !out->build()) { r = HairStyleAsset::Result::GROOM; }
            *detail = uint32_t(r) | (line << 8);
            return r == HairStyleAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, HairStyleAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif
