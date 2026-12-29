#ifndef HB_SHELF_H_
#define HB_SHELF_H_

// 스타일 저작(spec-33 C1): 앱 데이터 폴더의 스타일 파일들 — storageFolder(DATA)/styles/<이름>.yrhair. 이름은 UTF-8.

#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr::hb {

    class StyleShelf {
    public:
        /// 폴더를 만들고 목록을 읽음. 못 하면 false.
        bool refresh();
        /// 가나다 차례의 이름들.
        const Array<String>& names() const { return list; }
        bool has(StringView name) const;
        String pathOf(StringView name) const { return folder + String(name).cStr() + ".yrhair"; }
        /// 파일 이름으로 쓸 수 있는가.
        static bool isName(StringView name);

    private:
        String folder;
        Array<String> list;
    };
}

#endif
