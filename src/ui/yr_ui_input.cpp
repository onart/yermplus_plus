#include "yr_ui_input.h"
#include "yr_ui_components.h"
#include "yr_ui_root.h"

#include "../core/yr_algorithm.h"

namespace yr::ui {

    void Input::add(Root* root) {
        if (!root || yr::find(roots_.begin(), roots_.end(), root) != roots_.end()) { return; }
        roots_.pushBack(root);
    }

    void Input::remove(Root* root) {
        roots_.erase(yr::removeIf(roots_.begin(), roots_.end(), [&](const auto& e_) { return e_ == root; }), roots_.end());
        owners_.erase(yr::removeIf(owners_.begin(), owners_.end(), [root](const Owner& o) { return o.root == root; }), owners_.end());
    }

    void Input::feed(Window& window) {
        // 높은 층부터, 같은 층이면 나중에 add 한 것부터.
        Array<Root*> order;
        order.reserve(roots_.size());
        for (size_t i = roots_.size(); i-- > 0;) { order.pushBack(roots_[i]); }
        yr::stableSort(order.begin(), order.end(), [](const Root* a, const Root* b) { return a->layer() > b->layer(); });

        // ---- 포인터 동작을 들어온 꼴대로 모읍니다 ----
        enum class Act : uint8_t { DOWN, MOVE, UP, LEAVE };
        struct Action {
            Act act;
            int64_t pointer;
            vec2 pos;
        };
        Array<Action> acts;
        const vec2 cursor = window.cursorPos();
        const bool moved = !hasCursor_ || cursor.x != cursor_.x || cursor.y != cursor_.y;
        cursor_ = cursor;
        hasCursor_ = true;
        if (moved) { acts.pushBack(Action{ Act::MOVE, -1, cursor }); }
        static const MouseButton BUTTONS[3] = { MouseButton::LEFT, MouseButton::RIGHT, MouseButton::MIDDLE };
        for (int b = 0; b < 3; ++b) {
            const int64_t id = -1 - b;
            const bool down = window.isKeyDown(BUTTONS[b]), downNow = window.isKeyDownNow(BUTTONS[b]), upNow = window.isKeyUpNow(BUTTONS[b]);
            if (b > 0 && moved && down && !downNow) { acts.pushBack(Action{ Act::MOVE, id, cursor }); }
            if (downNow && upNow) {
                // 같은 프레임에 둘 다: 지금 눌려 있으면 뗌 → 누름, 아니면 누름 → 뗌.
                acts.pushBack(Action{ down ? Act::UP : Act::DOWN, id, cursor });
                acts.pushBack(Action{ down ? Act::DOWN : Act::UP, id, cursor });
            }
            else if (downNow) { acts.pushBack(Action{ Act::DOWN, id, cursor }); }
            else if (upNow) { acts.pushBack(Action{ Act::UP, id, cursor }); }
            if (b > 0 && upNow && !down) { acts.pushBack(Action{ Act::LEAVE, id, cursor }); }
        }
        const ConstRange<Touch> touches = window.touches();
        for (size_t i = 0; i < touches.size() && i < size_t(Touch::MAX_TOUCHES); ++i) {
            const Touch& t = touches.first[i];
            if (t.isPressed()) {
                if (touchIds_[i] != t.id) {
                    // 새 터치(이 칸의 옛 터치는 뗌을 못 본 채 끝남)
                    if (touchIds_[i] >= 0) {
                        acts.pushBack(Action{ Act::UP, touchIds_[i], touchPos_[i] });
                        acts.pushBack(Action{ Act::LEAVE, touchIds_[i], touchPos_[i] });
                    }
                    acts.pushBack(Action{ Act::DOWN, t.id, t.pos });
                }
                else if (t.pos.x != touchPos_[i].x || t.pos.y != touchPos_[i].y) { acts.pushBack(Action{ Act::MOVE, t.id, t.pos }); }
                touchIds_[i] = t.id;
                touchPos_[i] = t.pos;
            }
            else if (t.isUpNow() || touchIds_[i] >= 0) {
                // 끝남. 누름을 준 터치가 뗌을 못 보고 끝났으면(또는 다른 터치로 바뀌었으면) 마지막 자리에서 뗌.
                const bool upSeen = t.isUpNow() && touchIds_[i] == t.id;
                if (touchIds_[i] >= 0 && !upSeen) {
                    acts.pushBack(Action{ Act::UP, touchIds_[i], touchPos_[i] });
                    acts.pushBack(Action{ Act::LEAVE, touchIds_[i], touchPos_[i] });
                }
                if (t.isUpNow()) {
                    // 이번 프레임에 눌렀다 뗀 터치는 누름부터.
                    if (!upSeen) { acts.pushBack(Action{ Act::DOWN, t.id, t.pos }); }
                    acts.pushBack(Action{ Act::UP, t.id, t.pos });
                    acts.pushBack(Action{ Act::LEAVE, t.id, t.pos });
                }
                touchIds_[i] = -1;
            }
        }

        // ---- 포인터 동작을 루트들에 ----
        for (const Action& a : acts) {
            auto own = yr::findIf(owners_.begin(), owners_.end(), [&a](const Owner& o) { return o.pointer == a.pointer; });
            if (a.act == Act::LEAVE) {
                for (Root* r : order) { r->pointerLeave(a.pointer); }
                if (own != owners_.end()) { owners_.erase(own); }
                continue;
            }
            if (own != owners_.end()) {
                // 누름을 먹은 루트만 받습니다. 다른 루트에는 이 포인터의 상태가 없습니다(누름을 줄 때 위 루트는 맞지 않아 상태를
                // 지웠고 아래 루트는 pointerLeave 를 받았으며, 그 뒤로는 이 포인터를 받지 않음).
                Root* owner = own->root;
                if (a.act == Act::UP) { owners_.erase(own); }
                if (a.act == Act::DOWN) { owner->pointerDown(a.pointer, a.pos); }
                else if (a.act == Act::MOVE) { owner->pointerMove(a.pointer, a.pos); }
                else { owner->pointerUp(a.pointer, a.pos); }
                continue;
            }
            bool eaten = false;
            for (Root* r : order) {
                if (eaten) {
                    r->pointerLeave(a.pointer);
                    continue;
                }
                if (a.act == Act::DOWN) {
                    eaten = r->pointerDown(a.pointer, a.pos);
                    if (eaten) { owners_.pushBack(Owner{ a.pointer, r }); }
                }
                else if (a.act == Act::MOVE) { eaten = r->pointerMove(a.pointer, a.pos); }
                else { eaten = r->pointerUp(a.pointer, a.pos); }
            }
        }

        // ---- 휠·키·문자 ----
        const vec2 scroll = window.scroll();
        if (scroll.x != 0 || scroll.y != 0) {
            for (Root* r : order) {
                if (r->wheel(cursor, scroll)) { break; }
            }
        }
        // 키와 문자는 들어온 차례로: 키 앞의 문자(textIndex 개)를 먼저 줍니다.
        const ConstRange<char32_t> texts = window.frameTextInputs();
        size_t given = 0;
        for (const KeyInput& k : window.frameKeyInputs()) {
            for (; given < k.textIndex && given < texts.size(); ++given) {
                for (Root* r : order) {
                    if (r->text(texts.first[given])) { break; }
                }
            }
            bool eaten = false;
            for (Root* r : order) {
                if (r->key(k.key, k.down && !k.repeat, k.repeat)) {
                    eaten = true;
                    break;
                }
            }
            if (eaten || !k.down || k.repeat) { continue; }
            Navigation n;
            if (k.key == Key::LEFT) { n = Navigation::LEFT; }
            else if (k.key == Key::RIGHT) { n = Navigation::RIGHT; }
            else if (k.key == Key::UP) { n = Navigation::UP; }
            else if (k.key == Key::DOWN) { n = Navigation::DOWN; }
            else if (k.key == Key::ENTER || k.key == Key::NUMPAD_ENTER) { n = Navigation::CONFIRM; }
            else if (k.key == Key::ESCAPE || k.key == Key::BACK) { n = Navigation::CANCEL; }
            else { continue; }
            for (Root* r : order) {
                if (r->navigate(n)) { break; }
            }
        }
        for (; given < texts.size(); ++given) {
            for (Root* r : order) {
                if (r->text(texts.first[given])) { break; }
            }
        }

        // ---- 입력칸(P6): 글을 받는 루트의 입력칸이 바뀌었는지 ----
        Root* fieldRoot = nullptr;
        TextInput* field = nullptr;
        for (Root* r : order) {
            if (TextInput* f = dynamic_cast<TextInput*>(r->focus())) {
                fieldRoot = r;
                field = f;
                break;
            }
        }
        if (field != field_ || fieldRoot != fieldRoot_) {
            if (field_) { window.cancelComposition(); }   // 옛 입력칸은 BLUR 때 보이던 조합을 확정으로 넣었음
            if (field) { window.showSoftKeyboard(); }
            else if (field_) { window.hideSoftKeyboard(); }
            field_ = field;
            fieldRoot_ = fieldRoot;
        }
        // 조합 중 글이 바뀌었으면 줌(취소한 뒤면 빈 글로).
        const ConstRange<char32_t> comp = window.composingText();
        const uint32_t compCursor = window.composingCursor();
        if (compCursor != composingCursor_ || comp.size() != composing_.size() || !yr::equal(comp.begin(), comp.end(), composing_.begin())) {
            composing_.assign(comp.begin(), comp.size());
            composingCursor_ = compCursor;
            for (Root* r : order) {
                if (r->compose(composing_.data(), uint32_t(composing_.size()), composingCursor_)) { break; }
            }
        }
        // 붙이기 결과(앞 pollEvents 에서 옴) — 같은 입력칸이 아직 그 루트의 포커스일 때만
        if (paste_ && paste_->ready) {
            const SharedPtrMT<Paste> p = std::move(paste_);
            if (yr::find(roots_.begin(), roots_.end(), p->root) != roots_.end() && p->root->focus() == p->field) {
                static_cast<TextInput*>(p->root->focus())->pasteText(p->text);
            }
        }
        if (field) {
            // 복사·붙이기 요청(입력칸이 키 처리에서 남김)
            if (field->hasClipboardOut_) {
                field->hasClipboardOut_ = false;
                window.setClipboardText(field->clipboardOut_.cStr());
            }
            if (field->pasteWanted_) {
                field->pasteWanted_ = false;
                if (!paste_) {
                    paste_ = makeSharedMT<Paste>();
                    paste_->root = fieldRoot;
                    paste_->field = field;
                    SharedPtrMT<Paste> box = paste_;
                    window.requestClipboardText([box](const char* textu8, size_t length) {
                        box->text.assign(textu8, length);
                        box->ready = true;
                    });
                }
            }
            const Rect c = field->caretRect();
            window.setTextCaret(vec2{ c.x, c.y }, vec2{ c.width, c.height });
            // IME 버퍼를 입력칸 글로(android R2 — 이미 있던 글을 소프트 키보드로 지울 수 있게)
            const char32_t* ctx = nullptr;
            size_t ctxCount = 0;
            uint32_t ctxAnchor = 0, ctxCaret = 0;
            field->textContext(&ctx, &ctxCount, &ctxAnchor, &ctxCaret);
            window.setTextContext(ctx, ctxCount, ctxAnchor, ctxCaret);
        }
    }
}
