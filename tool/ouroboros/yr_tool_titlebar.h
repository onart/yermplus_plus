#ifndef YR_TOOL_TITLEBAR_H_
#define YR_TOOL_TITLEBAR_H_

// 자체 제목 표시줄(spec-18 Y). 툴 창은 테두리 없이 만들고 제목 표시줄·가장자리 끌기를 툴이 직접 합니다(Dear ImGui 꼴 — OS 맞음 시험 없음).
//
// TitleBar    툴 성분 title-bar(ui::Text 를 이음 — 글은 제목, font·font-size·text-color). 오른쪽에 최소화·최대화(되돌리기)·닫기 단추를
//             스스로 그립니다(글꼴 없이 사각형으로). 단추를 누르고 그 단추 위에서 떼면 CLICK(value = Part)을 냅니다. 단추 밖(CAPTION)은
//             먹지 않으므로 끌어 옮기기는 툴이 창 입력으로 봅니다(partAt).
//   button-width  단추 너비(UI 단위, 기본 46).   glyph-color  기호 색(기본 text-color).   hover-color·press-color  단추 바탕.
//   close-hover-color  닫기 단추 호버·누름 바탕(기본 #c42b1c).   close-glyph-color  그때 기호 색(기본 #ffffff).
// WindowDrag  끌어 옮기기·가장자리 크기 바꾸기의 사각형 셈(창 시스템을 부르지 않음 — CPU 시험). 화면 커서는 Window::getPosition + cursorPos.

#include "../../src/ui/yr_ui_components.h"

#include <cstdint>

namespace yr::tool {

    class TitleBar : public ui::Text {
    public:
        enum class Part : uint8_t { NONE, CAPTION, MINIMIZE, MAXIMIZE, CLOSE };
        /// 대상 좌표(창 픽셀)의 점이 어느 부분인지. 제목 표시줄 밖이면 NONE.
        Part partAt(vec2 pos) const;
        /// 최대화 단추를 되돌리기 모양으로(창이 최대화·전체 화면 창일 때).
        void setMaximized(bool maximized);
        bool maximized() const noexcept { return maximized_; }

    protected:
        void onPropertiesResolved() override;
        void drawContent(ui::DrawList* list) const override;
        bool onEvent(const ui::Event& event) override;

    private:
        float buttonWidth_ = 46;
        uint32_t glyphColor_ = 0xFF000000u;
        uint32_t hoverColor_ = 0x18000000u, pressColor_ = 0x30000000u;
        uint32_t closeHoverColor_ = 0xFF1C2BC4u, closeGlyphColor_ = 0xFFFFFFFFu;
        bool hasGlyphColor_ = false;
        Part hover_ = Part::NONE, pressed_ = Part::NONE;
        int64_t pointer_ = 0;
        bool maximized_ = false;
    };

    class WindowDrag {
    public:
        /// 끄는 방식. 가장자리는 묶어 씀(LEFT | TOP = 왼쪽 위 모서리). MOVE 는 홀로.
        static constexpr uint8_t NONE = 0, LEFT = 1, RIGHT = 2, TOP = 4, BOTTOM = 8, MOVE = 16;
        struct Rect {
            int x = 0, y = 0, width = 0, height = 0;
        };
        /// 창 안의 점(창 좌표)이 가장자리 띠(band 픽셀) 어디에 있는지. 모서리는 두 가장자리를 묶어 냄. 띠 밖·창 밖이면 NONE.
        static uint8_t edgeAt(int x, int y, int width, int height, int band);
        /// 끌기를 시작합니다. 화면 커서와 그때의 창 사각형.
        void begin(uint8_t mode, int screenX, int screenY, const Rect& window);
        /// 지금 화면 커서에 맞는 창 사각형. 크기는 minWidth·minHeight 아래로 줄지 않고, 줄지 못한 만큼 반대쪽 가장자리가 고정됩니다.
        Rect update(int screenX, int screenY) const;
        void end() { mode_ = NONE; }
        bool active() const noexcept { return mode_ != NONE; }
        uint8_t mode() const noexcept { return mode_; }
        int minWidth = 400, minHeight = 300;

    private:
        uint8_t mode_ = NONE;
        int startX_ = 0, startY_ = 0;
        Rect start_{};
    };
}

#endif // YR_TOOL_TITLEBAR_H_
