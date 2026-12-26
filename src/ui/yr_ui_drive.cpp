// 위치 없는 조작(spec-66 UD): 기초 성분의 onDrive 와 ui::Input 을 거치는 길. 루트의 판정·출처 달기는 yr_ui_root.cpp, 계약은 yr_ui_drive.h.
#include "yr_ui_drive.h"
#include "yr_ui_input.h"
#include "yr_ui_root.h"
#if YR_UI_DRIVE
#include "yr_ui_components.h"

#include <cmath>
#endif

namespace yr::ui {

#if YR_UI_DRIVE

    DriveResult Input::drive(StringView id, Element* e, const DriveCommand& command, uint32_t tag, bool execute) {
        if (!driveEnabled()) { return DriveResult::TURNED_OFF; }
        // 위 루트 = 층이 높거나, 같은 층이면 나중에 넣은 것(feed 와 같은 차례).
        size_t at = roots_.size();
        for (size_t i = 0; i < roots_.size(); ++i) {
            if (e ? e->root() != roots_[i] : !roots_[i]->find(id)) { continue; }
            if (at == roots_.size() || roots_[i]->layer() >= roots_[at]->layer()) { at = i; }
        }
        if (at == roots_.size()) { return DriveResult::NOT_FOUND; }
        Root* root = roots_[at];
        if (!e) { e = root->find(id); }
        const DriveResult can = root->drive(e, command, tag, false);
        if (can != DriveResult::OK) { return can; }
        for (size_t i = 0; i < roots_.size(); ++i) {
            const Root* r = roots_[i];
            if (i == at || r->layer() < root->layer() || (r->layer() == root->layer() && i < at)) { continue; }
            if (r->blocks(*root)) { return DriveResult::BLOCKED; }
        }
        return execute ? root->drive(e, command, tag, true) : DriveResult::OK;
    }

    DriveResult Button::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::PRESS) { return DriveResult::UNSUPPORTED; }
        if (execute) { click(); }
        return DriveResult::OK;
    }

    DriveResult Check::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SET_CHECKED) { return Button::onDrive(command, execute); }
        if (execute) { change(command.on); }
        return DriveResult::OK;
    }

    DriveResult Slider::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SET_NUMBER) { return DriveResult::UNSUPPORTED; }
        if (!std::isfinite(command.number)) { return DriveResult::BAD_VALUE; }
        if (!execute) { return DriveResult::OK; }
        finishEdit(false);   // 직접 입력 중이면 치던 글을 버림
        const float old = value_;
        setValue(command.number);
        emitChange(old);
        return DriveResult::OK;
    }

    DriveResult NumberField::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SET_NUMBER) { return DriveResult::UNSUPPORTED; }
        if (!std::isfinite(command.number)) { return DriveResult::BAD_VALUE; }
        if (!execute) { return DriveResult::OK; }
        finishEdit(false, false);
        const float old = value_;
        setValue(command.number);
        emitChange(old, true);   // Enter 로 확정한 것처럼
        return DriveResult::OK;
    }

    DriveResult Dropdown::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SELECT) { return DriveResult::UNSUPPORTED; }
        if (hit() != HitMode::SELF) { return DriveResult::HIDDEN; }
        if (command.index >= options_.size()) { return DriveResult::BAD_VALUE; }
        if (optionOff_[command.index]) { return DriveResult::DISABLED; }
        if (execute) { choose(command.index); }
        return DriveResult::OK;
    }

    DriveResult TabGroup::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SELECT) { return DriveResult::UNSUPPORTED; }
        if (command.index >= pageCount()) { return DriveResult::BAD_VALUE; }
        if (bar_) {
            if (!bar_->layout().visible) { return DriveResult::HIDDEN; }   // 스타일로 머리줄을 숨긴 묶음은 사람이 못 고름
            if (command.index < bar_->childCount() && !bar_->child(command.index)->enabled()) { return DriveResult::DISABLED; }
        }
        if (execute) { choose(command.index); }
        return DriveResult::OK;
    }

    DriveResult TreeView::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SELECT) { return DriveResult::UNSUPPORTED; }
        if (hit() != HitMode::SELF) { return DriveResult::HIDDEN; }
        if (command.index >= items_.size() || !items_[command.index].alive) { return DriveResult::BAD_VALUE; }
        if (!execute) { return DriveResult::OK; }
        const uint32_t before = selected_;
        setSelected(command.index);
        emitChange(before);
        return DriveResult::OK;
    }

    DriveResult ContextMenu::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SELECT) { return DriveResult::UNSUPPORTED; }
        // 닫힌 메뉴는 visible 이 거짓이라 루트가 HIDDEN 으로 거릅니다. 남는 항목 단추는 숨겨 둔 것이라 없는 번호입니다.
        if (!open_) { return DriveResult::HIDDEN; }
        if (command.index >= childCount() || !child(command.index)->layout().visible) { return DriveResult::BAD_VALUE; }
        if (!child(command.index)->enabled()) { return DriveResult::DISABLED; }
        if (execute) { choose(command.index); }
        return DriveResult::OK;
    }

    DriveResult TextField::onDrive(const DriveCommand& command, bool execute) {
        if (command.action != DriveAction::SET_TEXT && command.action != DriveAction::SUBMIT) { return DriveResult::UNSUPPORTED; }
        if (!comp_.empty()) { return DriveResult::COMPOSING; }
        if (!execute) { return DriveResult::OK; }
        if (command.action == DriveAction::SET_TEXT) { change(command.text, true); }
        else {
            Event ev;
            ev.type = EventType::SUBMIT;
            emit(ev);
        }
        return DriveResult::OK;
    }

    DriveResult TextArea::onDrive(const DriveCommand& command, bool execute) {
        // Enter 가 줄바꿈이라 확정(SUBMIT)은 없습니다.
        if (command.action != DriveAction::SET_TEXT) { return DriveResult::UNSUPPORTED; }
        if (!comp_.empty()) { return DriveResult::COMPOSING; }
        if (execute) { change(command.text, true); }
        return DriveResult::OK;
    }

    DriveResult FloatingWindow::onDrive(const DriveCommand& command, bool execute) {
        if (command.action == DriveAction::SET_COLLAPSED) {
            if (!titled_ || !collapsible_) { return DriveResult::UNSUPPORTED; }
            if (execute) { change(command.on); }
            return DriveResult::OK;
        }
        if (command.action == DriveAction::CLOSE) {
            if (!titled_ || !closable_) { return DriveResult::UNSUPPORTED; }
            if (execute) {
                Event ev;
                ev.type = EventType::CLOSE;
                emit(ev);
            }
            return DriveResult::OK;
        }
        return DriveResult::UNSUPPORTED;
    }

#else

    DriveResult Input::drive(StringView, Element*, const DriveCommand&, uint32_t, bool) { return DriveResult::NOT_BUILT; }

#endif
}
