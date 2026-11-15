#ifndef YR_STRING_TABLE_ASSET_H_
#define YR_STRING_TABLE_ASSET_H_

// 문자열 표의 애셋 로더(spec-07a K4). 읽기·검사·복사(StringTable::create)를 모두 작업 스레드에서 합니다.
//
//   assets.addLoader<StringTable>();
//   AssetReceipt<StringTable> strings;
//   assets.order<StringTable>("text/ko.txt", &strings);
//
// 실패의 세부 값: 낮은 8 비트가 StringTable::Result, 그 위 24 비트가 오류 줄(errorLine, detail >> 8).

#include "../core/yr_algorithm.h"
#include <cstdint>
#include <utility>
#include "../core/yr_array.h"

#include "../core/yr_asset_manager.h"
#include "yr_string_table.h"

namespace yr {

    template<> struct AssetLoader<StringTable> {
        static constexpr AssetType TYPE = AssetType::STRING_TABLE;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = StringTable;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const StringTable::Result r = StringTable::create(bytes.data(), bytes.size(), out, &line);
            *detail = uint32_t(r) | (yr::min<uint32_t>(line, 0xffffffu) << 8);
            return r == StringTable::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, StringTable* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_STRING_TABLE_ASSET_H_
