#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "yr_input_record.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_log.h"
#include "../core/yr_app.h"

#include <cstring>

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

        // ---- 입력 녹화(spec-42 IG-1) ----

        /// 녹화 중이고 묶음 안이 아니면 레코드 하나를 더해 돌려줍니다(아니면 nullptr). frame 은 지금 녹화 프레임.
        InputRecord* addRecord(detail::InputState& s, InputRecord::Type type) {
            InputRecording* r = s.recording;
            if (!r || s.recordMute) { return nullptr; }
            InputRecord rec;
            rec.type = type;
            rec.frame = uint32_t(r->frameDts.size());
            r->records.pushBack(rec);
            return &r->records.back();
        }

        void recordEvent(detail::InputState& s, InputEvent::Kind kind, Key key, MouseButton button, int64_t touchId, vec2 pos, char32_t codepoint) {
            InputRecord* r = addRecord(s, InputRecord::Type::EVENT);
            if (!r) { return; }
            r->event.kind = kind;
            r->event.key = key;
            r->event.button = button;
            // 실제 번호는 2^61 아래로, 합성 번호(플랫폼 번호에 2^62 를 더한 것)는 2^61 을 더해 접음 — 재생(모두 합성)에서도 둘이 다른 터치
            const int64_t low = touchId & ((int64_t(1) << 61) - 1);
            r->event.touchId = (touchId & (int64_t(1) << 62)) ? low | (int64_t(1) << 61) : low;
            r->event.pos = pos;
            r->event.codepoint = codepoint;
        }

        /// 레코드 하나를 합성 입력 줄에 넣습니다(injectRecord·restoreInputState). 클립보드 레코드는 주입 클립보드로.
        void queueRecord(detail::InputState& s, const InputRecording& rec, uint32_t index) {
            if (index >= rec.records.size()) { return; }
            const InputRecord& r = rec.records[index];
            detail::InputState::Injected in;
            switch (r.type) {
                case InputRecord::Type::EVENT:
                    in.type = detail::InputState::Injected::Type::EVENT;
                    in.event = r.event;
                    s.injected.pushBack(in);
                    return;
                case InputRecord::Type::COMPOSITION:
                    if (uint64_t(r.textStart) + r.textSize > rec.chars.size()) { YR_DEBUG_ALERT("queueRecord: composition range", index); return; }
                    in.type = detail::InputState::Injected::Type::COMPOSITION;
                    in.textStart = uint32_t(s.injectedChars.size());
                    in.textSize = r.textSize;
                    in.cursor = r.cursor;
                    for (uint32_t i = 0; i < r.textSize; ++i) { s.injectedChars.pushBack(rec.chars[r.textStart + i]); }
                    s.injected.pushBack(in);
                    return;
                case InputRecord::Type::CLIPBOARD:
                    if (uint64_t(r.textStart) + r.textSize > rec.utf8.size()) { YR_DEBUG_ALERT("queueRecord: clipboard range", index); return; }
                    s.injectedClipboard = String(rec.utf8.data() + r.textStart, r.textSize);
                    s.hasInjectedClipboard = true;
                    return;
                case InputRecord::Type::RELEASE_ALL:
                    in.type = detail::InputState::Injected::Type::RELEASE_ALL;
                    s.injected.pushBack(in);
                    return;
            }
            YR_DEBUG_ALERT("queueRecord: unknown type", int(r.type));
        }
    }

    // ---- 플랫폼 구현이 부르는 쪽 -----------------------------------------------------------------

    void detail::beginInputFrame() {
        ++inputFrame;
    }

    void detail::inputKey(InputState& s, Key key, bool down) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        const size_t i = static_cast<size_t>(key);
        if (i >= static_cast<size_t>(Key::COUNT)) { return; }
        const int32_t before = s.keys[i].frame;
        press(s.keys[i], down);
        if (s.keys[i].frame == before) { return; }   // 바뀐 것이 없으면 목록에도 콜백에도 안 넣음
        if (s.recording) { recordEvent(s, down ? InputEvent::Kind::KEY_DOWN : InputEvent::Kind::KEY_UP, key, MouseButton::LEFT, 0, vec2(0.0f, 0.0f), 0); }
        if (s.frameKeysFrame != inputFrame) {
            s.frameKeys.clear();
            s.frameKeysFrame = inputFrame;
        }
        const uint32_t textIndex = s.frameTextFrame == inputFrame ? uint32_t(s.frameText.size()) : 0u;
        s.frameKeys.pushBack(KeyInput{ key, down, textIndex, false });
        if (auto& cbs = s.keyCallbacks[i]) {
            cbs->forEach([key, down](KeyCallback& f) { f(key, down); });
        }
    }

    void detail::inputKeyRepeat(InputState& s, Key key) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        if (static_cast<size_t>(key) >= static_cast<size_t>(Key::COUNT)) { return; }
        if (s.recording) { recordEvent(s, InputEvent::Kind::KEY_REPEAT, key, MouseButton::LEFT, 0, vec2(0.0f, 0.0f), 0); }
        if (s.frameKeysFrame != inputFrame) {
            s.frameKeys.clear();
            s.frameKeysFrame = inputFrame;
        }
        const uint32_t textIndex = s.frameTextFrame == inputFrame ? uint32_t(s.frameText.size()) : 0u;
        s.frameKeys.pushBack(KeyInput{ key, true, textIndex, true });
    }

    void detail::inputComposition(InputState& s, const char32_t* text, size_t size, uint32_t cursor) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        if (!text) { size = 0; }
        const uint32_t clamped = cursor < size ? cursor : uint32_t(size);
        if (s.recording && !s.recordMute
            && (s.composing.size() != size || s.composingCursor != clamped
                || (size && std::memcmp(s.composing.data(), text, size * sizeof(char32_t)) != 0))) {
            InputRecord* r = addRecord(s, InputRecord::Type::COMPOSITION);
            r->textStart = uint32_t(s.recording->chars.size());
            r->textSize = uint32_t(size);
            r->cursor = clamped;
            for (size_t i = 0; i < size; ++i) { s.recording->chars.pushBack(text[i]); }
        }
        s.composing.assign(text, size);
        s.composingCursor = clamped;
    }

    void detail::inputMouseButton(InputState& s, MouseButton button, bool down) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        const size_t i = static_cast<size_t>(button);
        if (i >= static_cast<size_t>(MouseButton::COUNT)) { return; }
        const int32_t before = s.mouse[i].frame;
        press(s.mouse[i], down);
        if (s.recording && s.mouse[i].frame != before) {
            recordEvent(s, down ? InputEvent::Kind::MOUSE_DOWN : InputEvent::Kind::MOUSE_UP, Key::A, button, 0, vec2(0.0f, 0.0f), 0);
        }
    }

    void detail::inputCursor(InputState& s, vec2 pos) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        if (s.recording && (s.cursor.x != pos.x || s.cursor.y != pos.y)) {
            recordEvent(s, InputEvent::Kind::CURSOR, Key::A, MouseButton::LEFT, 0, pos, 0);
        }
        s.cursor = pos;
    }

    void detail::inputScroll(InputState& s, vec2 delta) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        if (s.recording && (delta.x != 0.0f || delta.y != 0.0f)) {
            recordEvent(s, InputEvent::Kind::SCROLL, Key::A, MouseButton::LEFT, 0, delta, 0);
        }
        if (s.scrollFrame != inputFrame) {
            s.scroll = {};
            s.scrollFrame = inputFrame;
        }
        s.scroll.x += delta.x;
        s.scroll.y += delta.y;
    }

    void detail::inputTouch(InputState& s, int64_t nativeId, TouchAction action, vec2 pos) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        // 진행 중인 같은 터치의 칸
        for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
            Touch& t = s.touches[i];
            if (t.frame <= 0 || s.nativeTouchId[i] != nativeId) { continue; }
            if (s.recording) {
                const InputEvent::Kind k = action == TouchAction::UP ? InputEvent::Kind::TOUCH_UP
                                         : action == TouchAction::MOVE ? InputEvent::Kind::TOUCH_MOVE : InputEvent::Kind::TOUCH_DOWN;
                recordEvent(s, k, Key::A, MouseButton::LEFT, nativeId, pos, 0);
            }
            t.pos = pos;
            if (action == TouchAction::UP) { t.frame = -inputFrame; }
            return;
        }
        if (action != TouchAction::DOWN) { return; }   // 모르는 터치의 이동·떼기(칸이 모자라 버린 것 등)
        // 빈 칸. 이번 프레임에 끝난 칸은 isUpNow 가 보이도록 이번 프레임 동안은 남겨 둡니다.
        for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
            Touch& t = s.touches[i];
            if (t.frame > 0 || t.frame == -inputFrame) { continue; }
            if (s.recording) { recordEvent(s, InputEvent::Kind::TOUCH_DOWN, Key::A, MouseButton::LEFT, nativeId, pos, 0); }
            t.id = touchSerial++;
            t.pos = pos;
            t.frame = inputFrame;
            s.nativeTouchId[i] = nativeId;
            return;
        }
    }

    void detail::inputReleaseAll(InputState& s) {
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        if (s.recording) {   // 뗄 것이 있을 때만 한 레코드로(안쪽 떼기는 남기지 않음)
            bool any = false;
            for (const auto& k : s.keys) { any = any || isDown(k); }
            for (const auto& b : s.mouse) { any = any || isDown(b); }
            for (const Touch& t : s.touches) { any = any || t.frame > 0; }
            if (any) { addRecord(s, InputRecord::Type::RELEASE_ALL); }
        }
        ++s.recordMute;
        for (size_t i = 0; i < static_cast<size_t>(Key::COUNT); ++i) {
            if (isDown(s.keys[i])) { inputKey(s, static_cast<Key>(i), false); }
        }
        --s.recordMute;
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
        if (s.realInputBlocked && !s.injecting) { return; }   // 실제 입력 막기(spec-42 IG-0)
        // 제어 문자 C0·DEL·C1, 서로게이트, 범위 밖
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F) || (c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF) { return; }
        if (s.recording) { recordEvent(s, InputEvent::Kind::TEXT, Key::A, MouseButton::LEFT, 0, vec2(0.0f, 0.0f), c); }
        if (s.frameTextFrame != inputFrame) {
            s.frameText.clear();
            s.frameTextFrame = inputFrame;
        }
        s.frameText.pushBack(c);
        s.textCallbacks.forEach([c](TextCallback& f) { f(c); });
    }

    void detail::deliverClipboard(InputState& s, const char* textu8, size_t length) {
        Array<ClipboardCallback> todo;
        todo.swap(s.clipboardRequests);
        if (!todo.empty()) {
            if (InputRecord* r = addRecord(s, InputRecord::Type::CLIPBOARD)) {
                r->textStart = uint32_t(s.recording->utf8.size());
                r->textSize = textu8 ? uint32_t(length) : 0u;
                for (uint32_t i = 0; i < r->textSize; ++i) { s.recording->utf8.pushBack(textu8[i]); }
            }
        }
        for (ClipboardCallback& f : todo) { f(textu8, length); }
    }

    void detail::clearComposition(InputState& s) {
        s.composing.clear();
        s.composingCursor = 0;
    }

    void detail::applyInjected(InputState& s) {
        s.injecting = true;
        if (s.releasePending) {
            s.releasePending = false;
            inputReleaseAll(s);
            inputComposition(s, nullptr, 0, 0);
        }
        // 콜백이 줄에 더 넣을 수 있으므로 시작할 때의 끝까지만 보고, 칸은 값으로 꺼냅니다(넣기가 배열을 옮길 수 있음).
        const size_t end = s.injected.size();
        size_t i = s.injectedHead;
        while (i < end) {
            const InputState::Injected in = s.injected[i];
            ++i;
            if (in.type == InputState::Injected::Type::FRAME_BREAK) { break; }
            if (in.type == InputState::Injected::Type::RELEASE_ALL) {   // 녹화 재생(spec-42 IG-1)
                inputReleaseAll(s);
                continue;
            }
            if (in.type == InputState::Injected::Type::COMPOSITION) {
                inputComposition(s, s.injectedChars.data() + in.textStart, in.textSize, in.cursor);
                continue;
            }
            const InputEvent& e = in.event;
            // 종류는 injectInput 이 걸렀습니다.
            switch (e.kind) {
                case InputEvent::Kind::KEY_DOWN: inputKey(s, e.key, true); break;
                case InputEvent::Kind::KEY_UP: inputKey(s, e.key, false); break;
                case InputEvent::Kind::KEY_REPEAT: inputKeyRepeat(s, e.key); break;
                case InputEvent::Kind::MOUSE_DOWN: inputMouseButton(s, e.button, true); break;
                case InputEvent::Kind::MOUSE_UP: inputMouseButton(s, e.button, false); break;
                case InputEvent::Kind::CURSOR: inputCursor(s, e.pos); break;
                case InputEvent::Kind::SCROLL: inputScroll(s, e.pos); break;
                // 합성 터치의 플랫폼 번호는 2^62 를 더해 실제 포인터 번호(작은 음 아닌 수)와 겹치지 않게
                case InputEvent::Kind::TOUCH_DOWN: inputTouch(s, e.touchId | (int64_t(1) << 62), TouchAction::DOWN, e.pos); break;
                case InputEvent::Kind::TOUCH_MOVE: inputTouch(s, e.touchId | (int64_t(1) << 62), TouchAction::MOVE, e.pos); break;
                case InputEvent::Kind::TOUCH_UP: inputTouch(s, e.touchId | (int64_t(1) << 62), TouchAction::UP, e.pos); break;
                case InputEvent::Kind::TEXT: inputText(s, e.codepoint); break;
            }
        }
        s.injectedHead = i;
        if (s.injectedHead >= s.injected.size()) {
            s.injected.clear();
            s.injectedChars.clear();
            s.injectedHead = 0;
        }
        s.injecting = false;
        if (s.hasInjectedClipboard && !s.clipboardRequests.empty()) {
            s.hasInjectedClipboard = false;
            const String text = static_cast<String&&>(s.injectedClipboard);   // 콜백이 다시 주입할 수 있음
            s.injectedClipboard = String();
            deliverClipboard(s, text.cStr(), text.size());
        }
    }

    void detail::deliverOpenFile(InputState& s, const uint8_t* data, size_t size, const char* nameu8) {
        if (s.fileRequests.empty()) { return; }
        InputState::FileRequest req = std::move(s.fileRequests[0]);
        s.fileRequests.erase(s.fileRequests.data());
        if (req.save) {
            LOGWITH("맨 앞 파일 요청이 저장인데 열기로 끝냄");
            if (req.saveCallback) { req.saveCallback(false); }
            return;
        }
        if (!data) { size = 0; }
        if (req.openCallback) { req.openCallback(data, size, nameu8 ? nameu8 : ""); }
    }

    void detail::deliverSaveFile(InputState& s, bool saved) {
        if (s.fileRequests.empty()) { return; }
        InputState::FileRequest req = std::move(s.fileRequests[0]);
        s.fileRequests.erase(s.fileRequests.data());
        if (!req.save) {
            LOGWITH("맨 앞 파일 요청이 열기인데 저장으로 끝냄");
            if (req.openCallback) { req.openCallback(nullptr, 0, ""); }
            return;
        }
        if (req.saveCallback) { req.saveCallback(saved); }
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

    void Window::takeDroppedFiles(Array<String>* out) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !out) { return; }
        for (String& f : s->droppedFiles) { out->pushBack(std::move(f)); }
        s->droppedFiles.clear();
    }

    void Window::requestClipboardText(ClipboardCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return; }
        s->clipboardRequests.pushBack(std::move(callback));
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    // ---- 합성 입력(spec-42 IG-0) ----------------------------------------------------------------

    void Window::injectInput(const InputEvent& event) {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        if (event.kind != InputEvent::Kind::KEY_DOWN && event.kind != InputEvent::Kind::KEY_UP && event.kind != InputEvent::Kind::KEY_REPEAT
            && event.kind != InputEvent::Kind::MOUSE_DOWN && event.kind != InputEvent::Kind::MOUSE_UP && event.kind != InputEvent::Kind::CURSOR
            && event.kind != InputEvent::Kind::SCROLL && event.kind != InputEvent::Kind::TOUCH_DOWN && event.kind != InputEvent::Kind::TOUCH_MOVE
            && event.kind != InputEvent::Kind::TOUCH_UP && event.kind != InputEvent::Kind::TEXT) {
            YR_DEBUG_ALERT("injectInput: unknown kind", int(event.kind));
            return;
        }
        if ((event.kind == InputEvent::Kind::TOUCH_DOWN || event.kind == InputEvent::Kind::TOUCH_MOVE || event.kind == InputEvent::Kind::TOUCH_UP)
            && (event.touchId < 0 || event.touchId >= (int64_t(1) << 62))) {
            YR_DEBUG_ALERT("injectInput: touchId out of range", event.touchId);
            return;
        }
        detail::InputState::Injected in;
        in.type = detail::InputState::Injected::Type::EVENT;
        in.event = event;
        s->injected.pushBack(in);
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    void Window::injectComposition(const char32_t* text, size_t size, uint32_t cursor) {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        if (!text) { size = 0; }
        detail::InputState::Injected in;
        in.type = detail::InputState::Injected::Type::COMPOSITION;
        in.textStart = uint32_t(s->injectedChars.size());
        in.textSize = uint32_t(size);
        in.cursor = cursor;
        for (size_t i = 0; i < size; ++i) { s->injectedChars.pushBack(text[i]); }
        s->injected.pushBack(in);
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    void Window::injectClipboard(const char* textu8, size_t length) {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        s->injectedClipboard = textu8 ? String(textu8, length) : String();
        s->hasInjectedClipboard = true;
    }

    void Window::injectFrameBreak() {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        detail::InputState::Injected in;
        in.type = detail::InputState::Injected::Type::FRAME_BREAK;
        s->injected.pushBack(in);
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    void Window::blockRealInput(bool block) {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        if (block && !s->realInputBlocked) { s->releasePending = true; }
        if (!block) { s->releasePending = false; }
        s->realInputBlocked = block;
    }

    bool Window::isRealInputBlocked() const {
        const detail::InputState* s = detail::inputState(*this);
        return s && s->realInputBlocked;
    }

    // ---- 입력 녹화(spec-42 IG-1) ----------------------------------------------------------------

    void Window::startInputRecording(InputRecording* out) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !out) { return; }
        int w = 0, h = 0;
        getSize(&w, &h);
        out->width = w;
        out->height = h;
        s->recording = out;
    }

    void Window::stopInputRecording() {
        detail::InputState* s = detail::inputState(*this);
        if (s) { s->recording = nullptr; }
    }

    bool Window::isInputRecording() const {
        const detail::InputState* s = detail::inputState(*this);
        return s && s->recording;
    }

    void Window::endInputFrame(uint64_t dtNs) {
        detail::InputState* s = detail::inputState(*this);
        if (s && s->recording) { s->recording->frameDts.pushBack(dtNs); }
    }

    void Window::restoreInputState(const InputRecording& recording, uint32_t recordCount) {
        detail::InputState* s = detail::inputState(*this);
        if (!s) { return; }
        // 빈 상태에 같은 길(applyInjected)로 적용합니다. 그동안 입력 프레임 번호를 어느 실제 프레임과도 겹치지 않는 값으로 두어,
        // 덮어쓴 눌림이 '이번 프레임' 질의에 보이지 않게 합니다.
        detail::InputState scratch;
        const uint32_t n = recordCount < recording.records.size() ? recordCount : uint32_t(recording.records.size());
        for (uint32_t i = 0; i < n; ++i) { queueRecord(scratch, recording, i); }
        const int32_t savedFrame = inputFrame;
        inputFrame = INT32_MAX;
        detail::applyInjected(scratch);
        inputFrame = savedFrame;

        for (size_t i = 0; i < static_cast<size_t>(Key::COUNT); ++i) { s->keys[i] = scratch.keys[i]; }
        for (size_t i = 0; i < static_cast<size_t>(MouseButton::COUNT); ++i) { s->mouse[i] = scratch.mouse[i]; }
        s->cursor = scratch.cursor;
        s->scroll = scratch.scroll;
        s->scrollFrame = scratch.scrollFrame;
        s->frameKeys.swap(scratch.frameKeys);
        s->frameKeysFrame = scratch.frameKeysFrame;
        for (int i = 0; i < Touch::MAX_TOUCHES; ++i) {
            s->touches[i] = scratch.touches[i];
            s->nativeTouchId[i] = scratch.nativeTouchId[i];
        }
        s->frameText.swap(scratch.frameText);
        s->frameTextFrame = scratch.frameTextFrame;
        s->composing.swap(scratch.composing);
        s->composingCursor = scratch.composingCursor;
        s->injected.clear();
        s->injectedChars.clear();
        s->injectedHead = 0;
        s->injectedClipboard = String();
        s->hasInjectedClipboard = false;
        s->releasePending = false;
    }

    void detail::injectRecord(Window& window, const InputRecording& recording, uint32_t index) {
        detail::InputState* s = detail::inputState(window);
        if (s) { queueRecord(*s, recording, index); }
    }

    void detail::injectReleaseAll(Window& window) {
        detail::InputState* s = detail::inputState(window);
        if (!s) { return; }
        detail::InputState::Injected in;
        in.type = detail::InputState::Injected::Type::RELEASE_ALL;
        s->injected.pushBack(in);
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    void Window::requestOpenFile(const char* extensions, OpenFileCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return; }
        detail::InputState::FileRequest req;
        req.save = false;
        req.text = extensions ? extensions : "";
        req.openCallback = std::move(callback);
        s->fileRequests.pushBack(std::move(req));
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
    }

    void Window::requestSaveFile(const char* suggestedNameu8, const char* mime, const uint8_t* data, size_t size, SaveFileCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return; }
        detail::InputState::FileRequest req;
        req.save = true;
        req.text = suggestedNameu8 ? suggestedNameu8 : "";
        req.mime = mime ? mime : "application/octet-stream";
        if (data && size) {
            req.data.resize(size);
            std::memcpy(req.data.data(), data, size);
        }
        req.saveCallback = std::move(callback);
        s->fileRequests.pushBack(std::move(req));
        detail::wakeNextTick(WakeReason::ENGINE);   // 다음 pollEvents 가 전달(대기 꼴이면 자지 않음, spec-49 EL)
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
        if (!cbs) { cbs = makeUnique<TicketVector<KeyCallback, 4>>(); }
        return cbs->emplace(std::move(callback));
    }

    UniqueTicket Window::addResizeCallback(ResizeCallback callback) {
        detail::InputState* s = detail::inputState(*this);
        if (!s || !callback) { return {}; }
        return s->resizeCallbacks.emplace(std::move(callback));
    }
}
