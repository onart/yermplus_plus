#include "yr_gui.h"
#include "yr_gui_internal.h"

// 입력 상태의 플랫폼 공통 부분. 플랫폼 구현은 이벤트를 공통 키 코드로 바꿔 아래 input* 함수에 넘기고,
// 응용단 질의(Window::isKeyDown 등)는 전부 여기서 답합니다.

namespace yr {

    namespace {
        /// 입력 프레임 번호. 1 부터(0 은 '한 번도 아님'과 겹치므로 쓰지 않음).
        int32_t inputFrame = 1;
        /// 터치에 매기는 번호. 재사용하지 않습니다.
        int64_t touchSerial = 0;

        void press(detail::InputState::Press& s, bool down) {
            const int32_t f = inputFrame;
            if (down) {
                if (s.frame > 0) { return; }        // 이미 눌림(놓친 떼기 없이 중복으로 온 경우)
                s.count = s.frame == -f ? s.count + 1 : 0;
                s.frame = f;
            }
            else {
                if (s.frame <= 0) { return; }
                s.count = s.frame == f ? s.count + 1 : 0;
                s.frame = -f;
            }
        }

        bool isDown(const detail::InputState::Press& s) { return s.frame > 0; }
        bool isDownNow(const detail::InputState::Press& s) {
            return s.frame == inputFrame || (s.frame == -inputFrame && s.count);
        }
        bool isUpNow(const detail::InputState::Press& s) {
            return s.frame == -inputFrame || (s.frame == inputFrame && s.count);
        }

        const detail::InputState::Press* keyOf(const Window& w, Key key) {
            const detail::InputState* s = detail::inputState(w);
            const size_t i = static_cast<size_t>(key);
            return s && i < static_cast<size_t>(Key::COUNT) ? &s->keys[i] : nullptr;
        }

        const detail::InputState::Press* buttonOf(const Window& w, MouseButton button) {
            const detail::InputState* s = detail::inputState(w);
            const size_t i = static_cast<size_t>(button);
            return s && i < static_cast<size_t>(MouseButton::COUNT) ? &s->mouse[i] : nullptr;
        }
    }

    // ---- 플랫폼 구현이 부르는 쪽 -----------------------------------------------------------------

    void detail::beginInputFrame() {
        ++inputFrame;
    }

    void detail::inputKey(InputState& s, Key key, bool down) {
        const size_t i = static_cast<size_t>(key);
        if (i >= static_cast<size_t>(Key::COUNT)) { return; }
        const int32_t before = s.keys[i].frame;
        press(s.keys[i], down);
        if (s.keys[i].frame == before) { return; }   // 바뀐 것이 없으면 목록에도 콜백에도 안 넣음
        if (s.frameKeysFrame != inputFrame) {
            s.frameKeys.clear();
            s.frameKeysFrame = inputFrame;
        }
        const uint32_t textIndex = s.frameTextFrame == inputFrame ? uint32_t(s.frameText.size()) : 0u;
        s.frameKeys.push_back(KeyInput{ key, down, textIndex, false });
        if (auto& cbs = s.keyCallbacks[i]) {
            cbs->forEach([key, down](KeyCallback& f) { f(key, down); });
        }
    }

    void detail::inputKeyRepeat(InputState& s, Key key) {
        if (static_cast<size_t>(key) >= static_cast<size_t>(Key::COUNT)) { return; }
        if (s.frameKeysFrame != inputFrame) {
            s.frameKeys.clear();
            s.frameKeysFrame = inputFrame;
        }
        const uint32_t textIndex = s.frameTextFrame == inputFrame ? uint32_t(s.frameText.size()) : 0u;
        s.frameKeys.push_back(KeyInput{ key, true, textIndex, true });
    }

    void detail::inputComposition(InputState& s, const char32_t* text, size_t size, uint32_t cursor) {
        s.composing.assign(text, text + size);
        s.composingCursor = cursor < size ? cursor : uint32_t(size);
    }

    void detail::inputMouseButton(InputState& s, MouseButton button, bool down) {
        const size_t i = static_cast<size_t>(button);
        if (i >= static_cast<size_t>(MouseButton::COUNT)) { return; }
        press(s.mouse[i], down);
    }

    void detail::inputCursor(InputState& s, vec2 pos) {
        s.cursor = pos;
    }

    void detail::inputScroll(InputState& s, vec2 delta) {
        if (s.scrollFrame != inputFrame) {
            s.scroll = {};
            s.scrollFrame = inputFrame;
        }
        s.scroll.x += delta.x;
        s.scroll.y += delta.y;
    }

    void detail::inputTouch(InputState& s, int64_t nativeId, TouchAction action, vec2 pos) {
        // 진행 중인 같은 터치의 칸
        for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
            Touch& t = s.touches[i];
            if (t.frame <= 0 || s.nativeTouchId[i] != nativeId) { continue; }
            t.pos = pos;
            if (action == TouchAction::UP) { t.frame = -inputFrame; }
            return;
        }
        if (action != TouchAction::DOWN) { return; }   // 모르는 터치의 이동·떼기(칸이 모자라 버린 것 등)
        // 빈 칸. 이번 프레임에 끝난 칸은 isUpNow 가 보이도록 이번 프레임 동안은 남겨 둡니다.
        for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
            Touch& t = s.touches[i];
            if (t.frame > 0 || t.frame == -inputFrame) { continue; }
            t.id = touchSerial++;
            t.pos = pos;
            t.frame = inputFrame;
            s.nativeTouchId[i] = nativeId;
            return;
        }
    }

    void detail::inputReleaseAll(InputState& s) {
        for (size_t i = 0; i < static_cast<size_t>(Key::COUNT); ++i) {
            if (isDown(s.keys[i])) { inputKey(s, static_cast<Key>(i), false); }
        }
        for (auto& b : s.mouse) { press(b, false); }
        for (Touch& t : s.touches) {
            if (t.frame > 0) { t.frame = -inputFrame; }
        }
    }

    void detail::notifyResize(InputState& s, int width, int height) {
        if (s.sizeKnown && s.lastWidth == width && s.lastHeight == height) { return; }
        const bool first = !s.sizeKnown;
        s.sizeKnown = true;
        s.lastWidth = width;
        s.lastHeight = height;
        if (first) { return; }
        s.resizeCallbacks.forEach([width, height](ResizeCallback& f) { f(width, height); });
    }

    void detail::inputText(InputState& s, char32_t c) {
        // 제어 문자 C0·DEL·C1, 서로게이트, 범위 밖
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F) || (c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) { return; }
        if (s.frameTextFrame != inputFrame) {
            s.frameText.clear();
            s.frameTextFrame = inputFrame;
        }
        s.frameText.push_back(c);
        s.textCallbacks.forEach([c](TextCallback& f) { f(c); });
    }

    void detail::deliverClipboard(InputState& s, const char* textu8, size_t length) {
        std::vector<ClipboardCallback> todo;
        todo.swap(s.clipboardRequests);
        for (ClipboardCallback& f : todo) { f(textu8, length); }
    }

    // ---- 응용단 질의 --------------------------------------------------------------------------

    bool Touch::isPressed() const { return frame > 0; }
    bool Touch::isPressedNow() const { return frame == inputFrame; }
    bool Touch::isUpNow() const { return frame == -inputFrame; }

    bool Window::isKeyDown(Key key) const { auto s = keyOf(*this, key); return s && isDown(*s); }
    bool Window::isKeyDownNow(Key key) const { auto s = keyOf(*this, key); return s && isDownNow(*s); }
    bool Window::isKeyUpNow(Key key) const { auto s = keyOf(*this, key); return s && isUpNow(*s); }
    bool Window::isKeyDown(MouseButton button) const { auto s = buttonOf(*this, button); return s && isDown(*s); }
    bool Window::isKeyDownNow(MouseButton button) const { auto s = buttonOf(*this, button); return s && isDownNow(*s); }
    bool Window::isKeyUpNow(MouseButton button) const { auto s = buttonOf(*this, button); return s && isUpNow(*s); }

    vec2 Window::cursorPos() const {
        const detail::InputState* s = detail::inputState(*this);
        return s ? s->cursor : vec2{};
    }

    vec2 Window::scroll() const {
        const detail::InputState* s = detail::inputState(*this);
        return s && s->scrollFrame == inputFrame ? s->scroll : vec2{};
    }

    ConstRange<KeyInput> Window::frameKeyInputs() const {
        const detail::InputState* s = detail::inputState(*this);
        if (!s || s->frameKeysFrame != inputFrame || s->frameKeys.empty()) { return { nullptr, nullptr }; }
        return { s->frameKeys.data(), s->frameKeys.data() + s->frameKeys.size() };
    }

    ConstRange<Touch> Window::touches() const {
        const detail::InputState* s = detail::inputState(*this);
        if (!s) { return { nullptr, nullptr }; }
        return { s->touches, s->touches + Touch::MAX_TOUCHES };
    }

    ConstRange<char32_t> Window::frameTextInputs() const {
        const detail::InputState* s = detail::inputState(*this);
        if (!s || s->frameTextFrame != inputFrame || s->frameText.empty()) { return { nullptr, nullptr }; }
        return { s->frameText.data(), s->frameText.data() + s->frameText.size() };
    }

    ConstRange<char32_t> Window::composingText() const {
        const detail::InputState* s = detail::inputState(*this);
        if (!s || s->composing.empty()) { return { nullptr, nullptr }; }
        return { s->composing.data(), s->composing.data() + s->composing.size() };
    }

    uint32_t Window::composingCursor() const {
        const detail::InputState* s = detail::inputState(*this);
        return s ? s->composingCursor : 0u;
    }

    bool Window::isHangulMode() const {
        const detail::InputState* s = detail::inputState(*this);
        return s && s->hangulMode;
    }

    void Window::takeDroppedFiles(std::vector<std::string>* out) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !out) { return; }
        for (std::string& f : s->droppedFiles) { out->push_back(std::move(f)); }
        s->droppedFiles.clear();
    }

    void Window::requestClipboardText(ClipboardCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return; }
        s->clipboardRequests.push_back(std::move(callback));
    }

    // ---- 콜백 등록 ----------------------------------------------------------------------------

    UniqueTicket Window::addTextCallback(TextCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return {}; }
        return s->textCallbacks.emplace(std::move(callback));
    }

    UniqueTicket Window::addKeyCallback(Key key, KeyCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        const size_t i = static_cast<size_t>(key);
        if (!s || i >= static_cast<size_t>(Key::COUNT) || !callback) { return {}; }
        auto& cbs = s->keyCallbacks[i];
        if (!cbs) { cbs = std::make_unique<TicketVector<KeyCallback, 4>>(); }
        return cbs->emplace(std::move(callback));
    }

    UniqueTicket Window::addResizeCallback(ResizeCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return {}; }
        return s->resizeCallbacks.emplace(std::move(callback));
    }
}
