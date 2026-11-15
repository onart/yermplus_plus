#ifndef YR_TOOL_INSPECTOR_H_
#define YR_TOOL_INSPECTOR_H_

// 인스펙터(spec-17 T2, 축 4): 고른 노드의 열쇠·번호·품은 경로와 부품마다 칸 편집기를 칸 기술 + UI 힌트로 코드에서 짓습니다
// (P 요소를 addChild·setProperty — 축 2).
//   힌트 없음  수 → 끌어 바꾸는 숫자 칸(int 는 정수), 불 → 체크, vec2~4 → 숫자 칸 여럿, 쿼터니언 → 오일러(도) 숫자 칸 셋, 문자열 → 입력칸,
//              enum → 드롭다운(enumNames), 노드 참조 → 드롭다운(장 안 열쇠 있는 노드) + 트리에서 끌어다 놓기, 애셋 → 경로 입력칸 + assets
//              목록 드롭다운 + 탐색기에서 파일 놓기.
//   UiSlider   슬라이더(최소·최대·단계), UiColor → 숫자 칸 넷 + 색 판(sRGB 로 보임), 그 밖의 꼬리표는 기본과 같음.
// 보이는 이름 = 칸 이름. 품은 장의 안쪽 노드·모델 펼치기 노드는 읽기만(P5). 편집은 명령으로 하고 기록에 쌓습니다(숫자 끌기는 합침,
// 글은 Enter·포커스 잃기에 한 번).

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include "../../src/core/yr_array.h"

#include "../../src/math/yr_math.h"

namespace yr::ui {
    class Element;
}

namespace yr::tool {

    class StageDoc;

    class Inspector {
    public:
        /// 편집한 뒤(명령을 쌓은 뒤) 부름. structure 면 트리(열쇠·부품·차례)와 인스펙터를 다시 지어야 함.
        std::function<void(bool structure)> onEdited;
        /// 트리 끌기 짐(트리 항목 번호 글자) → 노드 (범위, 번호). 트리에서 온 것이 아니면 false.
        std::function<bool(std::string_view payload, uint64_t* scope, uint64_t* id)> nodeOfPayload;

        /// panel 은 인스펙터 패널(아이를 지우고 다시 지음). 둘 다 인스펙터보다 오래 삶.
        void bind(ui::Element* panel, StageDoc* doc);
        /// 고른 노드(id 0 = 없음)로 다시 짓습니다.
        void show(uint64_t scope, uint64_t id);
        /// 지금 고른 것으로 다시 짓습니다(되돌리기 뒤 등). 노드가 사라졌으면 "No selection".
        void rebuild();
        uint64_t scope() const noexcept { return scope_; }
        uint64_t id() const noexcept { return id_; }
        /// 탐색기에서 놓인 파일(창 좌표 pos, 절대 경로): 그 자리의 애셋 칸에 assets 기준 상대 경로로 넣습니다. assets 밖이면 거절하고 알림.
        /// 애셋 칸이 아닌 곳이면 false.
        bool dropFile(vec2 pos, const std::string& path);

    private:
        struct AssetField {
            ui::Element* input;
            std::string part, field;
        };
        ui::Element* panel_ = nullptr;
        StageDoc* doc_ = nullptr;
        uint64_t scope_ = 0, id_ = 0;
        Array<AssetField> assetFields_;
    };
}

#endif // YR_TOOL_INSPECTOR_H_
