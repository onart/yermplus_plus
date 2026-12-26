#ifndef YR_UI_DRIVE_H_
#define YR_UI_DRIVE_H_

// UI 를 위치 없이 조작하기(spec-66 UD): 단추는 그냥 누르고 게이지는 값을 바로 정합니다. UI 자동 시험·튜토리얼·봇·앱의 단축키에 씁니다.
//
//   ui::setDriveEnabled(true);                                          // 프로그램 전체 스위치. 시작할 때는 꺼짐
//   root.drive("start", ui::DriveCommand::press());                     // CLICK 이 남
//   root.drive("volume", ui::DriveCommand::setNumber(0.3f), MY_TAG);    // 값이 바뀌면 CHANGE 가 남(Event::driveTag == MY_TAG)
//   if (input.canDrive("ok", ui::DriveCommand::press()) == ui::DriveResult::OK) { ... }   // 위 루트의 모달까지 봄
//
// 이벤트: 사람이 했을 때의 CLICK·CHANGE·SUBMIT·CLOSE 를 같은 차례로 냅니다. 누름·뗌(POINTER_*)과 안쪽 단추(탭·드롭다운 항목·창 단추)의 CLICK 은
//   내지 않습니다. 이 기능으로 난 이벤트는 Event::source 가 DRIVE 이고 부른 쪽이 준 번호가 Event::driveTag 에 있습니다. 조작하는 동안 그 루트에서
//   나는 이벤트에 모두 붙습니다(다른 루트는 그 루트를 조작한 호출의 것). 합성 입력(spec-42)은 사람(USER)입니다.
// 되는 조건: 지금 사람이 누를 수 있는 UI. 자리는 보지 않습니다 — 스크롤·클립 밖이어도 되고, 다른 성분이 우연히 덮고 있어도 됩니다.
//   자리를 시험하려면 합성 입력을 쓰십시오. 탭의 고르지 않은 쪽은 첫 update 뒤부터 숨은 것으로 봅니다(tabs 가 그때 숨김).
// 포커스는 옮기지 않습니다. 예외: 펼친 드롭다운은 사람이 고른 것처럼 닫히며 포커스가 드롭다운으로 가고, 직접 입력 중인 slider·number 는
//   치던 글을 버리므로 포커스가 그 성분으로 돌아옵니다.
// 성분마다 받는 동작(그 밖은 UNSUPPORTED):
//   button    PRESS → CLICK
//   check     PRESS(뒤집음)·SET_CHECKED → CHANGE
//   slider    SET_NUMBER → CHANGE(범위로 자르고 step 에 맞춤)
//   number    SET_NUMBER → CHANGE, 이어서 늘 SUBMIT(범위로 자름)
//   dropdown  SELECT → CHANGE. 접혀 있으면 펴지 않습니다. 끈 항목은 DISABLED
//   tabs      SELECT → CHANGE. 끈 탭 버튼은 DISABLED
//   tree      SELECT(항목 번호) → CHANGE. 접힌 항목도 펴지 않고 고릅니다
//   menu      SELECT → 닫고 CHANGE(열려 있을 때)
//   input     SET_TEXT → CHANGE, SUBMIT → SUBMIT.   textarea  SET_TEXT → CHANGE(되돌리기 하나)
//   window    SET_COLLAPSED → CHANGE, CLOSE → CLOSE(그 단추가 있을 때만). 창을 앞으로 가져오지 않습니다
//   값이 그대로면 CHANGE 를 내지 않습니다(menu 와 PRESS 는 늘 냄). 성분의 set*(이벤트 없음)은 그대로입니다.
// 사용자 성분은 Element::onDrive 를 채우면 같은 길로 움직입니다.
// 사람이 한 것을 이 동작들로 녹화하고 다시 재생하기는 yr_ui_drive_record.h.
// 스레드: 다른 UI 함수와 같습니다(루트를 쓰는 스레드). setDriveEnabled·driveEnabled 만 어디서나 부를 수 있습니다.
// 빌드 스위치: CMake YERM_UI_DRIVE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_UI_DRIVE 1·0. 끄면 성분의 구현이 빠지고 drive·canDrive 는 늘
//   NOT_BUILT 입니다(앱 코드와 onDrive 를 채운 성분은 그대로 지어짐). 배포본에서 쓰려면 ON 을 주십시오.

#include <cstdint>
#include "../core/yr_string.h"

#ifndef YR_UI_DRIVE
#   ifdef NDEBUG
#       define YR_UI_DRIVE 0
#   else
#       define YR_UI_DRIVE 1
#   endif
#endif

namespace yr::ui {

    enum class DriveAction : uint8_t { PRESS, SET_NUMBER, SET_CHECKED, SELECT, SET_TEXT, SUBMIT, SET_COLLAPSED, CLOSE };

    enum class DriveResult : uint8_t {
        OK,
        /// 빌드에서 꺼짐(YR_UI_DRIVE 0).
        NOT_BUILT,
        /// 런타임에서 꺼짐(setDriveEnabled).
        TURNED_OFF,
        /// 없는 id, 빈 포인터, 다른 루트의 성분, 버리기로 한 성분. ui::Input 이면 넣지 않은 루트의 성분도.
        NOT_FOUND,
        /// 자기나 조상이 숨음(visible·투명도 0·배율 0), 또는 hit 이 꺼져 누를 수 없음.
        HIDDEN,
        /// 성분이나 고르려는 항목이 꺼짐(enabled).
        DISABLED,
        /// 막는 층(모달) 아래. ui::Input 이면 위 루트에 막혔을 때도.
        BLOCKED,
        /// 성분이 모르는 동작.
        UNSUPPORTED,
        /// 유한하지 않은 수, 없는 항목 번호.
        BAD_VALUE,
        /// 글 조합(IME) 중인 입력칸 — 글을 바꾸면 뒤늦게 확정된 글자가 붙으므로 하지 않음. 조합이 끝난 뒤 다시 부르십시오.
        COMPOSING,
        /// 그 루트의 이벤트 처리 중(핸들러·onEvent 안). 다른 루트는 됩니다.
        BUSY,
    };

    /// 동작 하나와 그 값(동작이 쓰는 칸만 봄).
    struct DriveCommand {
        DriveAction action = DriveAction::PRESS;
        /// SET_CHECKED·SET_COLLAPSED.
        bool on = false;
        /// SET_NUMBER.
        float number = 0;
        /// SELECT.
        uint32_t index = 0;
        /// SET_TEXT(UTF-8, 부르는 동안만 봄).
        StringView text;

        static DriveCommand press() { return DriveCommand{}; }
        static DriveCommand setNumber(float v) {
            DriveCommand c;
            c.action = DriveAction::SET_NUMBER;
            c.number = v;
            return c;
        }
        static DriveCommand setChecked(bool on) {
            DriveCommand c;
            c.action = DriveAction::SET_CHECKED;
            c.on = on;
            return c;
        }
        static DriveCommand select(uint32_t index) {
            DriveCommand c;
            c.action = DriveAction::SELECT;
            c.index = index;
            return c;
        }
        static DriveCommand setText(StringView textu8) {
            DriveCommand c;
            c.action = DriveAction::SET_TEXT;
            c.text = textu8;
            return c;
        }
        static DriveCommand submit() {
            DriveCommand c;
            c.action = DriveAction::SUBMIT;
            return c;
        }
        static DriveCommand setCollapsed(bool on) {
            DriveCommand c;
            c.action = DriveAction::SET_COLLAPSED;
            c.on = on;
            return c;
        }
        static DriveCommand close() {
            DriveCommand c;
            c.action = DriveAction::CLOSE;
            return c;
        }
    };

    /// 프로그램 전체 스위치. 시작할 때는 꺼짐. 빌드에서 껐으면 켜도 꺼진 채입니다.
    void setDriveEnabled(bool enabled) noexcept;
    bool driveEnabled() noexcept;
}

#endif // YR_UI_DRIVE_H_
