#include "yr_input_behavior.h"

namespace yr {

    InputBoard& InputBoard::operator=(InputBoard&& o) noexcept {
        if (this != &o) {
            unbindAll();
            holds = static_cast<Array<Hold>&&>(o.holds);
            cursors = static_cast<Array<Cursor>&&>(o.cursors);
            taps = static_cast<Array<Tap>&&>(o.taps);
        }
        return *this;
    }

    InputBoard::~InputBoard() { unbindAll(); }

    void InputBoard::bindKey(BlackboardSlot<bool> from, Key key) {
        holds.pushBack(Hold{ from, key, MouseButton::LEFT, true, false });
    }

    void InputBoard::bindButton(BlackboardSlot<bool> from, MouseButton button) {
        holds.pushBack(Hold{ from, Key::A, button, false, false });
    }

    void InputBoard::bindCursor(BlackboardSlot<float> x, BlackboardSlot<float> y) {
        cursors.pushBack(Cursor{ x, y, 0.0f, 0.0f, false });
    }

    void InputBoard::bindTap(BlackboardSlot<int32_t> from, Key key) {
        taps.pushBack(Tap{ from, key, 0, false });
    }

    void InputBoard::apply(const Blackboard& board) {
        Window& w = Window::getMainWindow();
        if (!w.isValid()) { return; }
        InputEvent e;
        for (Hold& h : holds) {
            const bool v = board.get(h.from);
            if (v == h.held) { continue; }
            h.held = v;
            if (h.isKey) {
                e.kind = v ? InputEvent::Kind::KEY_DOWN : InputEvent::Kind::KEY_UP;
                e.key = h.key;
            }
            else {
                e.kind = v ? InputEvent::Kind::MOUSE_DOWN : InputEvent::Kind::MOUSE_UP;
                e.button = h.button;
            }
            w.injectInput(e);
        }
        for (Cursor& c : cursors) {
            const float x = board.get(c.x), y = board.get(c.y);
            if (c.seen && x == c.lastX && y == c.lastY) { continue; }
            c.seen = true;
            c.lastX = x;
            c.lastY = y;
            e.kind = InputEvent::Kind::CURSOR;
            e.pos = vec2(x, y);
            w.injectInput(e);
        }
        for (Tap& t : taps) {
            const int32_t v = board.get(t.from);
            const bool fire = t.seen && v > t.last;
            t.seen = true;
            t.last = v;
            if (!fire) { continue; }
            e.key = t.key;
            e.kind = InputEvent::Kind::KEY_DOWN;
            w.injectInput(e);
            e.kind = InputEvent::Kind::KEY_UP;
            w.injectInput(e);
        }
    }

    void InputBoard::unbindAll() {
        Window& w = Window::getMainWindow();
        if (w.isValid()) {
            InputEvent e;
            for (const Hold& h : holds) {
                if (!h.held) { continue; }
                if (h.isKey) {
                    e.kind = InputEvent::Kind::KEY_UP;
                    e.key = h.key;
                }
                else {
                    e.kind = InputEvent::Kind::MOUSE_UP;
                    e.button = h.button;
                }
                w.injectInput(e);
            }
        }
        holds.clear();
        cursors.clear();
        taps.clear();
    }
}
