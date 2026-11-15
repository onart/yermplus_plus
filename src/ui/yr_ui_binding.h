#ifndef YR_UI_BINDING_H_
#define YR_UI_BINDING_H_

// UI 애셋(문서·스타일·아틀라스)이 쥔 의존 애셋. 의존 목록의 경로로 만들어진 객체를 찾고, 그 핸들을 쥐어 의존을 살려 둡니다.
// 애셋 관리자의 create 가 bind 로 채웁니다(정의는 yr_ui_asset.h — 의존 타입이 모두 완전해야 해서). 채운 뒤에는 읽기만 합니다.

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include "../core/yr_array.h"

#include "../core/yr_asset_manager.h"

namespace yr::ui {

    class AssetBinding {
    public:
        AssetBinding() = default;
        AssetBinding(AssetBinding&&) noexcept = default;
        AssetBinding& operator=(AssetBinding&&) noexcept = default;
        ~AssetBinding();

        /// 의존 목록(dependencies 가 낸 순서)의 핸들을 모두 쥡니다. 의존 타입이 UI 가 모르는 것이거나 핸들이 비면 false.
        /// 정의는 yr_ui_asset.h 에 있습니다.
        template<bool MT> bool bind(const detail::AssetDepsOf<MT>& deps);

        /// (type, path) 로 묶인 객체. 없으면 nullptr. path 는 관리자처럼 ASCII 대소문자를 가리지 않고 비교합니다.
        const void* find(AssetType type, std::string_view path) const;

    private:
        struct Entry {
            AssetType type;
            std::string path;
            const void* object;
        };
        Array<Entry> entries_;
        Array<std::unique_ptr<detail::ErasedRef>> owners_;
        AssetBinding(const AssetBinding&) = delete;
        AssetBinding& operator=(const AssetBinding&) = delete;
        void add(AssetType type, const std::string& path, const void* object, detail::ErasedRef* owner);
    };
}

#endif // YR_UI_BINDING_H_
