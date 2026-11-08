#include "yr_ui_binding.h"

namespace yr::ui {

    AssetBinding::~AssetBinding() = default;

    void AssetBinding::add(AssetType type, const std::string& path, const void* object, detail::ErasedRef* owner) {
        entries_.push_back(Entry{ type, path, object });
        owners_.emplace_back(owner);
    }

    const void* AssetBinding::find(AssetType type, std::string_view path) const {
        // 의존은 문서마다 몇 개뿐이라 차례로 봅니다. 관리자가 경로를 ASCII 소문자로 접으므로 같은 규칙으로 비교합니다.
        for (const Entry& e : entries_) {
            if (e.type != type || e.path.size() != path.size()) { continue; }
            size_t i = 0;
            for (; i < path.size(); ++i) {
                char a = e.path[i], b = path[i];
                if (a >= 'A' && a <= 'Z') { a = char(a - 'A' + 'a'); }
                if (b >= 'A' && b <= 'Z') { b = char(b - 'A' + 'a'); }
                if (a != b) { break; }
            }
            if (i == path.size()) { return e.object; }
        }
        return nullptr;
    }
}
