#include "yr_string_table.h"

#include "../core/yr_log.h"

#include <algorithm>

namespace yr {

    StringTable::Result StringTable::create(const void* data, size_t size, StringTable* out, uint32_t* errorLine) {
        if(errorLine) { *errorLine = 0; }
        if((!data && size > 0) || uint64_t(size) >= 0xFFFFFFFFu) { return Result::INVALID_ARGUMENT; }
        const char* p = static_cast<const char*>(data);
        size_t at = 0;
        if(size >= 3 && static_cast<unsigned char>(p[0]) == 0xEF && static_cast<unsigned char>(p[1]) == 0xBB && static_cast<unsigned char>(p[2]) == 0xBF) { at = 3; }

        StringTable t;
        t.created_ = true;
        uint32_t lineNumber = 0;
        std::vector<uint32_t> entryLines;   // 항목마다 줄 번호(겹친 키를 알릴 때)
        while(at < size) {
            // 줄 하나 [at, lineEnd), 끝의 '\r' 은 뺌.
            ++lineNumber;
            size_t lineEnd = at;
            while(lineEnd < size && p[lineEnd] != '\n') { ++lineEnd; }
            const size_t next = lineEnd + 1;
            if(lineEnd > at && p[lineEnd - 1] == '\r') { --lineEnd; }
            size_t b = at;
            while(b < lineEnd && (p[b] == ' ' || p[b] == '\t')) { ++b; }
            if(b == lineEnd || p[b] == '#') {
                at = next;
                continue;
            }

            // 키
            size_t eq = b;
            while(eq < lineEnd && p[eq] != '=') { ++eq; }
            if(eq == lineEnd) {
                if(errorLine) { *errorLine = lineNumber; }
                return Result::SYNTAX;
            }
            size_t keyEnd = eq;
            while(keyEnd > b && (p[keyEnd - 1] == ' ' || p[keyEnd - 1] == '\t')) { --keyEnd; }
            bool keyOk = keyEnd > b;
            for(size_t k = b; k < keyEnd && keyOk; ++k) {
                const char c = p[k];
                keyOk = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
            }
            if(!keyOk) {
                if(errorLine) { *errorLine = lineNumber; }
                return Result::SYNTAX;
            }

            // 값: 앞뒤 공백·탭을 버리고 이스케이프를 풂.
            size_t vb = eq + 1, ve = lineEnd;
            while(vb < ve && (p[vb] == ' ' || p[vb] == '\t')) { ++vb; }
            while(ve > vb && (p[ve - 1] == ' ' || p[ve - 1] == '\t')) { --ve; }
            Entry e{};
            e.keyOffset = uint32_t(t.blob_.size());
            e.keyLength = uint32_t(keyEnd - b);
            t.blob_.append(p + b, keyEnd - b);
            e.valueOffset = uint32_t(t.blob_.size());
            for(size_t k = vb; k < ve; ++k) {
                const unsigned char c = static_cast<unsigned char>(p[k]);
                if(c == '\\') {
                    const char x = k + 1 < ve ? p[k + 1] : '\0';
                    if(x == 'n') { t.blob_.push_back('\n'); }
                    else if(x == 't') { t.blob_.push_back('\t'); }
                    else if(x == '\\') { t.blob_.push_back('\\'); }
                    else if(x == 's') { t.blob_.push_back(' '); }
                    else {
                        if(errorLine) { *errorLine = lineNumber; }
                        return Result::SYNTAX;
                    }
                    ++k;
                    continue;
                }
                if(c < 0x80u) {
                    t.blob_.push_back(char(c));
                    continue;
                }
                // UTF-8 한 글자를 검사해 그대로 옮김(넘친 꼴·대리 쌍·0x10FFFF 넘음·잘린 끝은 거절).
                const uint32_t len = c >= 0xC2u && c <= 0xDFu ? 2u : c >= 0xE0u && c <= 0xEFu ? 3u : c >= 0xF0u && c <= 0xF4u ? 4u : 0u;
                bool ok = len != 0 && k + len <= ve;
                uint32_t v = ok ? (c & (0x7Fu >> len)) : 0u;
                for(uint32_t m = 1; ok && m < len; ++m) {
                    const unsigned char cc = static_cast<unsigned char>(p[k + m]);
                    ok = (cc & 0xC0u) == 0x80u;
                    v = (v << 6) | (cc & 0x3Fu);
                }
                ok = ok && v >= (len == 2 ? 0x80u : len == 3 ? 0x800u : 0x10000u) && v <= 0x10FFFFu && (v < 0xD800u || v > 0xDFFFu);
                if(!ok) {
                    if(errorLine) { *errorLine = lineNumber; }
                    return Result::SYNTAX;
                }
                t.blob_.append(p + k, len);
                k += len - 1;
            }
            e.valueLength = uint32_t(t.blob_.size()) - e.valueOffset;
            t.entries_.push_back(e);
            entryLines.push_back(lineNumber);
            at = next;
        }

        // 키 오름차순, 같은 키는 거절.
        std::vector<uint32_t> order(t.entries_.size());
        for(uint32_t i = 0; i < order.size(); ++i) { order[i] = i; }
        const std::string& blob = t.blob_;
        const std::vector<Entry>& entries = t.entries_;
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            return std::string_view(blob.data() + entries[a].keyOffset, entries[a].keyLength) < std::string_view(blob.data() + entries[b].keyOffset, entries[b].keyLength);
        });
        for(size_t i = 1; i < order.size(); ++i) {
            const Entry& a = entries[order[i - 1]];
            const Entry& b = entries[order[i]];
            if(std::string_view(blob.data() + a.keyOffset, a.keyLength) == std::string_view(blob.data() + b.keyOffset, b.keyLength)) {
                if(errorLine) { *errorLine = entryLines[std::max(order[i - 1], order[i])]; }   // 뒤에 나온 줄
                return Result::DUPLICATE_KEY;
            }
        }
        std::vector<Entry> sorted;
        sorted.reserve(order.size());
        for(uint32_t i : order) { sorted.push_back(entries[i]); }
        t.entries_ = std::move(sorted);
        *out = std::move(t);
        return Result::OK;
    }

    bool StringTable::find(std::string_view key, std::string_view* text) const {
        auto it = std::lower_bound(entries_.begin(), entries_.end(), key, [this](const Entry& e, std::string_view k) {
            return std::string_view(blob_.data() + e.keyOffset, e.keyLength) < k;
        });
        if(it == entries_.end() || std::string_view(blob_.data() + it->keyOffset, it->keyLength) != key) { return false; }
        *text = std::string_view(blob_.data() + it->valueOffset, it->valueLength);
        return true;
    }

    std::string_view StringTable::resolve(std::string_view text) const {
        if(text.size() < 1 || text[0] != '@') { return text; }
        if(text.size() >= 2 && text[1] == '@') { return text.substr(1); }
        std::string_view value;
        if(find(text.substr(1), &value)) { return value; }
        LOGWITH("StringTable: no key", std::string(text.substr(1)));
        return text;
    }

    void StringTable::format(std::string_view pattern, const std::string_view* args, uint32_t argCount, std::string* out) {
        out->clear();
        size_t i = 0;
        while(i < pattern.size()) {
            const char c = pattern[i];
            if(c == '{' && i + 1 < pattern.size() && pattern[i + 1] == '{') {
                out->push_back('{');
                i += 2;
                continue;
            }
            if(c == '}' && i + 1 < pattern.size() && pattern[i + 1] == '}') {
                out->push_back('}');
                i += 2;
                continue;
            }
            if(c == '{') {
                // {숫자} 이고 번호가 args 안이면 바꿈, 아니면 '{' 를 그대로 두고 다음 글자로.
                size_t j = i + 1;
                uint64_t n = 0;
                while(j < pattern.size() && pattern[j] >= '0' && pattern[j] <= '9' && n <= 0xFFFFFFFFu) {
                    n = n * 10 + uint64_t(pattern[j] - '0');
                    ++j;
                }
                if(j > i + 1 && j < pattern.size() && pattern[j] == '}' && n < argCount && args) {
                    out->append(args[n].data(), args[n].size());
                    i = j + 1;
                    continue;
                }
            }
            out->push_back(c);
            ++i;
        }
    }
}
