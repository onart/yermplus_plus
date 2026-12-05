#include "yr_input_record.h"
#include "../core/yr_log.h"

#include <cstring>

// 녹화 자료 저장·읽기(spec-42 IG-1). 꼴(작은 끝, 엔진이 도는 플랫폼은 모두 작은 끝이라 메모리 그대로 씀):
//   머리 40 바이트: 표식 "YRIG", 판 u32, width i32, height i32, seed u64, 레코드 수·글자 수·utf8 수·프레임 수 u32 넷
//   레코드 44 바이트씩: type u8, kind u8, button u8, 0 u8, key u16, 0 u16, touchId i64, pos f32 둘, codepoint u32,
//                       textStart·textSize·cursor·frame u32 넷
//   그다음 글자 u32 씩, utf8 바이트, 프레임 dt u64 씩.

namespace yr {

    namespace {
        constexpr uint32_t RECORD_MAGIC = 0x47495259u;   // "YRIG"
        constexpr uint32_t RECORD_VERSION = 1;
        constexpr size_t HEADER_SIZE = 40;
        constexpr size_t RECORD_SIZE = 44;
    }

    void InputRecording::clear() {
        width = 0;
        height = 0;
        seed = 0;
        records.clear();
        chars.clear();
        utf8.clear();
        frameDts.clear();
    }

    void InputRecording::save(Array<uint8_t>* out) const {
        if (!out) { return; }
        const size_t total = HEADER_SIZE + records.size() * RECORD_SIZE + chars.size() * 4 + utf8.size() + frameDts.size() * 8;
        out->assign(total, 0);
        uint8_t* p = out->data();
        auto put = [&p](const void* v, size_t n) { std::memcpy(p, v, n); p += n; };
        const uint32_t head[2] = { RECORD_MAGIC, RECORD_VERSION };
        put(head, 8);
        put(&width, 4);
        put(&height, 4);
        put(&seed, 8);
        const uint32_t counts[4] = { uint32_t(records.size()), uint32_t(chars.size()), uint32_t(utf8.size()), uint32_t(frameDts.size()) };
        put(counts, 16);
        for (const InputRecord& r : records) {
            const uint8_t bytes[4] = { uint8_t(r.type), uint8_t(r.event.kind), uint8_t(r.event.button), 0 };
            put(bytes, 4);
            const uint16_t key[2] = { uint16_t(r.event.key), 0 };
            put(key, 4);
            put(&r.event.touchId, 8);
            put(&r.event.pos.x, 4);
            put(&r.event.pos.y, 4);
            const uint32_t rest[5] = { uint32_t(r.event.codepoint), r.textStart, r.textSize, r.cursor, r.frame };
            put(rest, 20);
        }
        for (char32_t c : chars) { const uint32_t v = uint32_t(c); put(&v, 4); }
        if (!utf8.empty()) { put(utf8.data(), utf8.size()); }
        if (!frameDts.empty()) { put(frameDts.data(), frameDts.size() * 8); }
    }

    InputRecording::LoadResult InputRecording::load(const uint8_t* data, size_t size) {
        if (!data || size < HEADER_SIZE) { return LoadResult::TRUNCATED; }
        const uint8_t* p = data;
        auto get = [&p](void* v, size_t n) { std::memcpy(v, p, n); p += n; };
        uint32_t head[2];
        get(head, 8);
        if (head[0] != RECORD_MAGIC) { return LoadResult::MAGIC; }
        if (head[1] != RECORD_VERSION) { return LoadResult::VERSION; }
        int32_t w, h;
        uint64_t sd;
        uint32_t counts[4];
        get(&w, 4);
        get(&h, 4);
        get(&sd, 8);
        get(counts, 16);
        // 32 비트 size_t(웹)에서도 넘치지 않게 64 비트로 셉니다.
        const uint64_t total = uint64_t(HEADER_SIZE) + uint64_t(counts[0]) * RECORD_SIZE + uint64_t(counts[1]) * 4 + uint64_t(counts[2])
                             + uint64_t(counts[3]) * 8;
        if (total != uint64_t(size)) { return LoadResult::TRUNCATED; }

        Array<InputRecord> rs;
        rs.resize(counts[0]);
        uint32_t lastFrame = 0;
        for (InputRecord& r : rs) {
            uint8_t bytes[4];
            uint16_t key[2];
            uint32_t rest[5];
            get(bytes, 4);
            get(key, 4);
            get(&r.event.touchId, 8);
            get(&r.event.pos.x, 4);
            get(&r.event.pos.y, 4);
            get(rest, 20);
            if (bytes[0] > uint8_t(InputRecord::Type::RELEASE_ALL)) { return LoadResult::RANGE; }
            r.type = InputRecord::Type(bytes[0]);
            r.event.kind = InputEvent::Kind(bytes[1]);
            r.event.button = MouseButton(bytes[2]);
            r.event.key = Key(key[0]);
            r.event.codepoint = char32_t(rest[0]);
            r.textStart = rest[1];
            r.textSize = rest[2];
            r.cursor = rest[3];
            r.frame = rest[4];
            if (r.frame < lastFrame || r.frame > counts[3]) { return LoadResult::RANGE; }
            lastFrame = r.frame;
            switch (r.type) {
                case InputRecord::Type::EVENT:
                    switch (r.event.kind) {
                        case InputEvent::Kind::KEY_DOWN:
                        case InputEvent::Kind::KEY_UP:
                        case InputEvent::Kind::KEY_REPEAT:
                            if (key[0] >= uint16_t(Key::COUNT)) { return LoadResult::RANGE; }
                            break;
                        case InputEvent::Kind::MOUSE_DOWN:
                        case InputEvent::Kind::MOUSE_UP:
                            if (bytes[2] >= uint8_t(MouseButton::COUNT)) { return LoadResult::RANGE; }
                            break;
                        case InputEvent::Kind::TOUCH_DOWN:
                        case InputEvent::Kind::TOUCH_MOVE:
                        case InputEvent::Kind::TOUCH_UP:
                            if (r.event.touchId < 0 || r.event.touchId >= (int64_t(1) << 62)) { return LoadResult::RANGE; }
                            break;
                        case InputEvent::Kind::CURSOR:
                        case InputEvent::Kind::SCROLL:
                        case InputEvent::Kind::TEXT:
                            break;
                        default:
                            return LoadResult::RANGE;
                    }
                    break;
                case InputRecord::Type::COMPOSITION:
                    if (uint64_t(r.textStart) + r.textSize > counts[1]) { return LoadResult::RANGE; }
                    break;
                case InputRecord::Type::CLIPBOARD:
                    if (uint64_t(r.textStart) + r.textSize > counts[2]) { return LoadResult::RANGE; }
                    break;
                case InputRecord::Type::RELEASE_ALL:
                    break;
            }
        }
        Array<char32_t> cs;
        cs.resize(counts[1]);
        for (char32_t& c : cs) { uint32_t v; get(&v, 4); c = char32_t(v); }
        Array<char> u8;
        u8.resize(counts[2]);
        if (counts[2]) { get(u8.data(), counts[2]); }
        Array<uint64_t> dts;
        dts.resize(counts[3]);
        if (counts[3]) { get(dts.data(), size_t(counts[3]) * 8); }

        width = w;
        height = h;
        seed = sd;
        records.swap(rs);
        chars.swap(cs);
        utf8.swap(u8);
        frameDts.swap(dts);
        return LoadResult::OK;
    }

    // ---- 각본 빌더(spec-42 IG-2) ----------------------------------------------------------------

    void InputScriptBuilder::wait(uint64_t ns) {
        if (ns) { rec.frameDts.pushBack(ns); }
    }

    void InputScriptBuilder::input(const InputEvent& event) {
        switch (event.kind) {
            case InputEvent::Kind::KEY_DOWN:
            case InputEvent::Kind::KEY_UP:
            case InputEvent::Kind::KEY_REPEAT:
            case InputEvent::Kind::MOUSE_DOWN:
            case InputEvent::Kind::MOUSE_UP:
            case InputEvent::Kind::CURSOR:
            case InputEvent::Kind::SCROLL:
            case InputEvent::Kind::TEXT:
                break;
            case InputEvent::Kind::TOUCH_DOWN:
            case InputEvent::Kind::TOUCH_MOVE:
            case InputEvent::Kind::TOUCH_UP:
                if (event.touchId < 0 || event.touchId >= (int64_t(1) << 62)) {
                    YR_DEBUG_ALERT("InputScriptBuilder::input: touchId out of range", event.touchId);
                    return;
                }
                break;
            default:
                YR_DEBUG_ALERT("InputScriptBuilder::input: unknown kind", int(event.kind));
                return;
        }
        InputRecord r;
        r.type = InputRecord::Type::EVENT;
        r.event = event;
        r.frame = uint32_t(rec.frameDts.size());
        rec.records.pushBack(r);
    }

    void InputScriptBuilder::composition(const char32_t* text, size_t size, uint32_t cursor) {
        if (!text) { size = 0; }
        InputRecord r;
        r.type = InputRecord::Type::COMPOSITION;
        r.textStart = uint32_t(rec.chars.size());
        r.textSize = uint32_t(size);
        r.cursor = cursor < size ? cursor : uint32_t(size);
        r.frame = uint32_t(rec.frameDts.size());
        for (size_t i = 0; i < size; ++i) { rec.chars.pushBack(text[i]); }
        rec.records.pushBack(r);
    }

    void InputScriptBuilder::clipboard(const char* textu8, size_t length) {
        if (!textu8) { length = 0; }
        InputRecord r;
        r.type = InputRecord::Type::CLIPBOARD;
        r.textStart = uint32_t(rec.utf8.size());
        r.textSize = uint32_t(length);
        r.frame = uint32_t(rec.frameDts.size());
        for (size_t i = 0; i < length; ++i) { rec.utf8.pushBack(textu8[i]); }
        rec.records.pushBack(r);
    }

    void InputScriptBuilder::releaseAll() {
        InputRecord r;
        r.type = InputRecord::Type::RELEASE_ALL;
        r.frame = uint32_t(rec.frameDts.size());
        rec.records.pushBack(r);
    }

    void InputScriptBuilder::tap(Key key) {
        InputEvent e;
        e.kind = InputEvent::Kind::KEY_DOWN;
        e.key = key;
        input(e);
        e.kind = InputEvent::Kind::KEY_UP;
        input(e);
    }

    void InputScriptBuilder::click(vec2 pos, MouseButton button) {
        InputEvent e;
        e.kind = InputEvent::Kind::CURSOR;
        e.pos = pos;
        input(e);
        e.kind = InputEvent::Kind::MOUSE_DOWN;
        e.button = button;
        input(e);
        e.kind = InputEvent::Kind::MOUSE_UP;
        input(e);
    }

    void InputScriptBuilder::text(const char32_t* text, size_t size) {
        if (!text) { return; }
        InputEvent e;
        e.kind = InputEvent::Kind::TEXT;
        for (size_t i = 0; i < size; ++i) {
            e.codepoint = text[i];
            input(e);
        }
    }

    void InputScriptBuilder::build(InputRecording* out) {
        if (!out) { return; }
        out->clear();
        out->records.swap(rec.records);
        out->chars.swap(rec.chars);
        out->utf8.swap(rec.utf8);
        out->frameDts.swap(rec.frameDts);   // 빌더는 out 이 비운 것을 받아 빈 것이 됨
    }
}
