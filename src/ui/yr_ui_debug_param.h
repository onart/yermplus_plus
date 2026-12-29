#ifndef YR_UI_DEBUG_PARAM_H_
#define YR_UI_DEBUG_PARAM_H_

// Debug Parameter 의 UI 미러링(spec-11 M3, Q9). 표(core/yr_debug_param.h)를 UI 성분 트리로 그대로 비추고, 고친 값은 표의 바꾸기 줄로
// 넣습니다(프레임 맨 앞 반영 — 한 프레임 늦게 표에 들어감).
//
//   DebugParamView view;
//   view.attach(root.find("debug"));   // 윗단이 고른 그릇 성분(어느 루트·층이든). 글꼴·색 등은 그릇에서 물려받음
//   ... 매 프레임 root.update() 앞에: view.update();
//
// 트리: 경로 성분 하나 = 접는 묶음(머리 button "+ 이름"/"- 이름" + 세로 쌓기 몸), 잎 = 한 줄(이름 text + UI 유형 성분). 순서는 표의 순서
//   (order → 이름). 접힌 묶음은 처음 펼칠 때 만듭니다. 표가 바뀌면(revision) 만든 묶음마다 자식 목록을 다시 보고, 바뀐 묶음의 몸만 다시
//   만듭니다(같은 묶음의 성분·포커스는 그대로). 값은 update 마다 표에서 읽어 성분에 맞춥니다(이 view 가 보낸 바꾸기가 반영되기 전은 건너뜀).
// UI 유형 → 성분: UiSlider(Ranged) slider(값 글은 slider 의 value-place end·always — spec-28 UV, 직접 입력도 slider 것) ·
//   UiInput 수 number(정수는 소수 0 자리, uint 는 min 0), vec2~4 는 number 여럿 · UiCheck check · UiDropdown dropdown(이름 표, 범위 밖으로
//   내린 열거형은 number) · UiText input · UiTrigger button(누르면 requestTrigger) · UiColor 채널 slider 넷(R·G·B·A 0~1 선형, 소수 3 자리) +
//   미리보기 panel(sRGB 로 바꾼 배경) + 16진 input #RRGGBBAA(sRGB, Enter·포커스 잃음에 읽어 선형으로 네 채널에 — spec-28 축 5).
//   색만 세 줄: dp-color(세로) 안에 dp-row 셋 — 이름·미리보기·16진 / R·G / B·A. 채널의 너비는 그릇에 맞춤(스타일의 dp-slider 너비를 안 씀).
// 잠금(spec-27, DebugParam::lock·lockOption): 통째 잠금은 값 성분 enabled="false"(클래스 disabled), 값 하나 잠금은 드롭다운 항목을 끔
//   (Dropdown::setOptionEnabled), 이유는 그 줄 다음 형제 text(dp-reason — 잠금이 없으면 숨김). 매 update 에 표에서 읽습니다.
// 스타일 클래스(윗단 스타일이 모양을 정함): dp-root·dp-group·dp-group-header·dp-group-body·dp-row·dp-label·dp-reason·dp-color·dp-color-preview·dp-color-hex·
//   dp-color-r(·g·b·a, 채널 slider 에 dp-slider 와 함께),
//   그리고 성분마다 dp-<종류>(dp-slider 등). 스타일이 주지 않은 크기·배치만 코드가 기본값으로 둡니다(스타일이 주면 그것).
// 그릇(과 그 루트)은 view 보다 오래 살거나, 먼저 사라지면 그 전에 detach 해야 합니다. tick 스레드 전용(표와 같음).
// 빌드 스위치로 표를 끄면(YR_DEBUG_PARAM 0) attach 는 false 이고 아무것도 만들지 않습니다.

namespace yr {

    namespace ui {
        class Element;
    }

    class DebugParamView {
    public:
        DebugParamView();
        ~DebugParamView();
        DebugParamView(const DebugParamView&) = delete;
        DebugParamView& operator=(const DebugParamView&) = delete;

        /// container 의 끝 자식으로 맨 위 묶음(dp-root, 늘 펼침)을 만듭니다. 이미 붙어 있으면 떼고 다시. container 가 nullptr·루트에 들지
        /// 않았거나 표를 끈 빌드면 false.
        bool attach(ui::Element* container);
        /// 만든 성분을 버립니다(붙어 있지 않으면 아무것도 안 함).
        void detach();
        bool attached() const noexcept { return impl_ != nullptr; }
        /// 표가 바뀐 묶음을 다시 만들고 값을 맞춥니다. 매 프레임 그 루트의 update 앞에 부릅니다.
        void update();

    private:
        struct Impl;
        Impl* impl_ = nullptr;
    };

}

#endif
