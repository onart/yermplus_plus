#include "yr_script_bundle.h"

#include <cstring>

namespace yr {

    namespace {
        void putU32(Array<uint8_t>* out, uint32_t v) {
            for (uint32_t i = 0; i < 4; i++) { out->pushBack(uint8_t(v >> (i * 8))); }
        }
        void putBytes(Array<uint8_t>* out, const char* p, size_t n) {
            for (size_t i = 0; i < n; i++) { out->pushBack(uint8_t(p[i])); }
        }
    }

    void ScriptBundle::add(StringView path, StringView text) {
        File f;
        f.path = String(path);
        f.text = String(text);
        files_.pushBack(static_cast<File&&>(f));
    }

    void ScriptBundle::write(Array<uint8_t>* out) const {
        out->clear();
        size_t total = 16;
        for (const File& f : files_) { total += 8 + f.path.size() + f.text.size(); }
        out->reserve(total);
        putU32(out, MAGIC);
        putU32(out, VERSION);
        putU32(out, uint32_t(files_.size()));
        putU32(out, 0);
        for (const File& f : files_) {
            putU32(out, uint32_t(f.path.size()));
            putU32(out, uint32_t(f.text.size()));
            putBytes(out, f.path.data(), f.path.size());
            putBytes(out, f.text.data(), f.text.size());
        }
    }

    bool ScriptBundle::read(const void* data, size_t size, String* error) {
        files_.clear();
        const uint8_t* const p = static_cast<const uint8_t*>(data);
        size_t at = 0;
        const char* why = nullptr;
        const auto u32 = [&](uint32_t* v) {
            if (size - at < 4) { return false; }
            *v = uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16 | uint32_t(p[at + 3]) << 24;
            at += 4;
            return true;
        };
        uint32_t magic = 0, version = 0, count = 0, signature = 0;
        if (!p && size) { why = "no data"; }
        else if (!u32(&magic) || !u32(&version) || !u32(&count) || !u32(&signature)) { why = "short header"; }
        else if (magic != MAGIC) { why = "not a script bundle"; }
        else if (version != VERSION) { why = "bundle version"; }
        for (uint32_t i = 0; !why && i < count; i++) {
            uint32_t pathLength = 0, textLength = 0;
            if (!u32(&pathLength) || !u32(&textLength)) { why = "short file header"; break; }
            if (size_t(pathLength) > size - at || size_t(textLength) > size - at - pathLength) { why = "file past the end"; break; }
            const char* path = reinterpret_cast<const char*>(p + at);
            const char* text = path + pathLength;
            at += size_t(pathLength) + textLength;
            if (pathLength == 0 || std::memchr(path, 0, pathLength)) { why = "bad path"; break; }
            if (std::memchr(text, 0, textLength)) { why = "NUL in text"; break; }
            const StringView pv(path, pathLength);
            for (const File& f : files_) {
                if (f.path.view() == pv) { why = "duplicate path"; }
            }
            if (why) { break; }
            add(pv, StringView(text, textLength));
        }
        if (!why && size - at != signature) { why = signature > size - at ? "signature past the end" : "trailing bytes"; }
        if (why) {
            files_.clear();
            if (error) { *error = String(why); }
            return false;
        }
        return true;
    }
}
