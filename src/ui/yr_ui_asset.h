#ifndef YR_UI_ASSET_H_
#define YR_UI_ASSET_H_

// UI 애셋(문서·스타일·아틀라스 구획)의 애셋 로더(spec-08a P2, Q2).
//
//   assets.addLoader<Font>(); assets.addLoader<StringTable>(); assets.addLoader<Texture>();   // 의존이 쓰는 형식
//   assets.addLoader<ui::StyleSheet>(); assets.addLoader<ui::Atlas>(); assets.addLoader<ui::Document>();
//   assets.load<ui::Document>("ui/menu.uixml", [](AssetRef<ui::Document> d, AssetLoadResult r, uint32_t detail) { ... });
//
// 세 형식 모두 텍스트를 런타임에 바로 읽습니다(굽지 않음, 축 3). 작업 스레드에서 의존 목록을 내려고 한 번, 디코드로 한 번 읽습니다.
// 관리자 스레드(create)는 의존 핸들을 쥐고(AssetBinding) 스타일·문자열 표·텍스처를 찾습니다(아틀라스는 여기서 uv 를 셈).
// 실패의 세부 값: 낮은 8 비트가 그 형식의 Result, 그 위가 실패한 줄(1 부터, 줄을 모르면 0)입니다.

#include <cstdint>
#include <utility>
#include <vector>

#include "../core/yr_asset_manager.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_log.h"
#include "../font/yr_font.h"
#include "../font/yr_string_table.h"
#include "yr_ui_atlas.h"
#include "yr_ui_binding.h"
#include "yr_ui_document.h"
#include "yr_ui_style.h"

namespace yr {

    template<bool MT> bool ui::AssetBinding::bind(const detail::AssetDepsOf<MT>& deps) {
        for (size_t i = 0; i < deps.size(); ++i) {
            const AssetId& id = deps.id(i);
            if (id.type == AssetType::FONT) {
                auto r = deps.template get<Font>(i);
                if (!r.get()) { return false; }
                const void* object = r.get();   // 인자 평가 순서가 정해져 있지 않아 옮기기 전에 꺼냄
                add(id.type, id.path, object, new detail::RefHolder<Font, MT>(std::move(r)));
            }
            else if (id.type == AssetType::STRING_TABLE) {
                auto r = deps.template get<StringTable>(i);
                if (!r.get()) { return false; }
                const void* object = r.get();   // 인자 평가 순서가 정해져 있지 않아 옮기기 전에 꺼냄
                add(id.type, id.path, object, new detail::RefHolder<StringTable, MT>(std::move(r)));
            }
            else if (id.type == AssetType::TEXTURE) {
                auto r = deps.template get<Texture>(i);
                if (!r.get()) { return false; }
                const void* object = r.get();   // 인자 평가 순서가 정해져 있지 않아 옮기기 전에 꺼냄
                add(id.type, id.path, object, new detail::RefHolder<Texture, MT>(std::move(r)));
            }
            else if (id.type == AssetType::UI_STYLE) {
                auto r = deps.template get<ui::StyleSheet>(i);
                if (!r.get()) { return false; }
                const void* object = r.get();   // 인자 평가 순서가 정해져 있지 않아 옮기기 전에 꺼냄
                add(id.type, id.path, object, new detail::RefHolder<ui::StyleSheet, MT>(std::move(r)));
            }
            else if (id.type == AssetType::UI_ATLAS) {
                auto r = deps.template get<ui::Atlas>(i);
                if (!r.get()) { return false; }
                const void* object = r.get();   // 인자 평가 순서가 정해져 있지 않아 옮기기 전에 꺼냄
                add(id.type, id.path, object, new detail::RefHolder<ui::Atlas, MT>(std::move(r)));
            }
            else {
                YR_DEBUG_ALERT("ui asset: unexpected dependency type", uint32_t(id.type));
                return false;
            }
        }
        return true;
    }

    template<> struct AssetLoader<ui::StyleSheet> {
        static constexpr AssetType TYPE = AssetType::UI_STYLE;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = ui::StyleSheet;
        static bool dependencies(const std::vector<uint8_t>& bytes, std::vector<AssetId>* out, uint32_t* detail) {
            ui::StyleSheet s;
            uint32_t line = 0;
            const ui::StyleSheet::Result r = ui::StyleSheet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &s, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != ui::StyleSheet::Result::OK) { return false; }
            s.dependencies(out);
            return true;
        }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const ui::StyleSheet::Result r = ui::StyleSheet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == ui::StyleSheet::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, ui::StyleSheet* out, uint32_t* detail) {
            *out = std::move(staged);
            *detail = 0;
            return out->binding().bind(deps);
        }
    };

    template<> struct AssetLoader<ui::Atlas> {
        static constexpr AssetType TYPE = AssetType::UI_ATLAS;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = ui::Atlas;
        static bool dependencies(const std::vector<uint8_t>& bytes, std::vector<AssetId>* out, uint32_t* detail) {
            ui::Atlas a;
            uint32_t line = 0;
            const ui::Atlas::Result r = ui::Atlas::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &a, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != ui::Atlas::Result::OK) { return false; }
            a.dependencies(out);
            return true;
        }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const ui::Atlas::Result r = ui::Atlas::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == ui::Atlas::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, ui::Atlas* out, uint32_t* detail) {
            *out = std::move(staged);
            *detail = 0;
            if (!out->binding().bind(deps)) { return false; }
            const ui::Atlas::Result r = out->attachTexture();
            *detail = uint32_t(r);
            return r == ui::Atlas::Result::OK;
        }
    };

    template<> struct AssetLoader<ui::Document> {
        static constexpr AssetType TYPE = AssetType::UI_DOCUMENT;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = ui::Document;
        static bool dependencies(const std::vector<uint8_t>& bytes, std::vector<AssetId>* out, uint32_t* detail) {
            ui::Document d;
            uint32_t line = 0;
            const ui::Document::Result r = ui::Document::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &d, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != ui::Document::Result::OK) { return false; }
            d.dependencies(out);
            return true;
        }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const ui::Document::Result r = ui::Document::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == ui::Document::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, ui::Document* out, uint32_t* detail) {
            *out = std::move(staged);
            *detail = 0;
            if (!out->binding().bind(deps)) { return false; }
            const ui::Document::Result r = out->attachDependencies();
            *detail = uint32_t(r);
            return r == ui::Document::Result::OK;
        }
    };
}

#endif // YR_UI_ASSET_H_
