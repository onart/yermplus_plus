#include "yr_ui_xml.h"

#include <cstring>

namespace yr::ui {

    namespace {
        /// 글 조각과 속성 값의 문자 해석(엔티티·문자 참조 풀기, 줄 세기). 두 자리가 같은 규칙이라 한 곳에 둡니다.
        class CharData {
        public:
            // 이름 글자: ASCII 영숫자와 _ : . -, 그리고 비 ASCII 바이트(UTF-8 이름). 첫 글자에 숫자·. · - 는 안 됨.
            static bool isNameStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80; }
            static bool isNameChar(unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '.' || c == '-' || c >= 0x80;
            }
            static bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

            /// p 부터 stop 앞까지(stop 은 먹지 않음) 풀어 out 뒤에 붙입니다. stop 을 못 만나고 끝나면 UNCLOSED.
            /// 글 조각(stop '<')에는 '>' 가 와도 되고, 속성 값(stop 따옴표)에는 '<' 가 오면 SYNTAX 입니다(XML 과 같음).
            static XmlTree::Result decode(const char** pp, const char* end, char stop, std::string* out, uint32_t* line) {
                const char* p = *pp;
                while (p < end && *p != stop) {
                    const char c = *p;
                    if (c == '\n') { ++*line; }
                    if (c == '<') { *pp = p; return XmlTree::Result::SYNTAX; }   // 속성 값 안(글 조각은 stop 이 '<')
                    if (c != '&') {
                        out->push_back(c);
                        ++p;
                        continue;
                    }
                    const char* semi = static_cast<const char*>(std::memchr(p, ';', size_t(end - p)));
                    if (!semi || semi - p > 12) { *pp = p; return XmlTree::Result::ENTITY; }
                    const std::string_view name(p + 1, size_t(semi - p - 1));
                    if (name == "lt") { out->push_back('<'); }
                    else if (name == "gt") { out->push_back('>'); }
                    else if (name == "amp") { out->push_back('&'); }
                    else if (name == "quot") { out->push_back('"'); }
                    else if (name == "apos") { out->push_back('\''); }
                    else if (name.size() >= 2 && name[0] == '#') {
                        const bool hex = name[1] == 'x';
                        size_t i = hex ? 2 : 1;
                        if (i >= name.size()) { *pp = p; return XmlTree::Result::ENTITY; }
                        uint32_t v = 0;
                        for (; i < name.size(); ++i) {
                            const char d = name[i];
                            uint32_t digit;
                            if (d >= '0' && d <= '9') { digit = uint32_t(d - '0'); }
                            else if (hex && d >= 'a' && d <= 'f') { digit = uint32_t(d - 'a' + 10); }
                            else if (hex && d >= 'A' && d <= 'F') { digit = uint32_t(d - 'A' + 10); }
                            else { *pp = p; return XmlTree::Result::ENTITY; }
                            v = v * (hex ? 16 : 10) + digit;
                            if (v > 0x10FFFF) { *pp = p; return XmlTree::Result::ENTITY; }
                        }
                        if (v == 0 || (v >= 0xD800 && v <= 0xDFFF)) { *pp = p; return XmlTree::Result::ENTITY; }
                        // UTF-8 로
                        if (v < 0x80) { out->push_back(char(v)); }
                        else if (v < 0x800) { out->push_back(char(0xC0 | (v >> 6))); out->push_back(char(0x80 | (v & 0x3F))); }
                        else if (v < 0x10000) {
                            out->push_back(char(0xE0 | (v >> 12)));
                            out->push_back(char(0x80 | ((v >> 6) & 0x3F)));
                            out->push_back(char(0x80 | (v & 0x3F)));
                        }
                        else {
                            out->push_back(char(0xF0 | (v >> 18)));
                            out->push_back(char(0x80 | ((v >> 12) & 0x3F)));
                            out->push_back(char(0x80 | ((v >> 6) & 0x3F)));
                            out->push_back(char(0x80 | (v & 0x3F)));
                        }
                    }
                    else { *pp = p; return XmlTree::Result::ENTITY; }
                    p = semi + 1;
                }
                *pp = p;
                return p < end ? XmlTree::Result::OK : XmlTree::Result::UNCLOSED;
            }
        };
    }

    std::string_view XmlTree::attributeValue(uint32_t i, std::string_view name, bool* found) const {
        const Node& n = nodes_[i];
        for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
            if (str(attributes_[a].name) == name) {
                *found = true;
                return str(attributes_[a].value);
            }
        }
        *found = false;
        return {};
    }

    XmlTree::Result XmlTree::parse(const char* text, size_t size, uint32_t* errorLine) {
        nodes_.clear();
        attributes_.clear();
        pool_.clear();
        const char* p = text;
        const char* const end = text + (text ? size : 0);
        uint32_t line = 1;
        Result result = Result::OK;

        using C = CharData;
        // 열린 요소들. 요소마다 글 조각을 모으는 버퍼와 마지막 자식.
        struct Open {
            uint32_t node;
            uint32_t lastChild;
            std::string text;
        };
        std::vector<Open> open;
        bool rootDone = false;

        if (end - p >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) { p += 3; }
        // 맨 앞의 선언. 공백도 앞에 올 수 없습니다(XML 과 같음).
        if (end - p >= 5 && std::memcmp(p, "<?xml", 5) == 0 && (end - p == 5 || C::isSpace(p[5]) || p[5] == '?')) {
            const char* q = p + 5;
            while (q + 1 < end && !(q[0] == '?' && q[1] == '>')) {
                if (*q == '\n') { ++line; }
                ++q;
            }
            if (q + 1 >= end) { result = Result::UNCLOSED; p = end; }
            else { p = q + 2; }
        }

        while (result == Result::OK && p < end) {
            // ---- 글 조각 ----
            if (*p != '<') {
                if (open.empty()) {
                    // 요소 밖에는 공백만
                    if (!C::isSpace(*p)) { result = rootDone ? Result::TRAILING : Result::SYNTAX; break; }
                    if (*p == '\n') { ++line; }
                    ++p;
                    continue;
                }
                result = CharData::decode(&p, end, '<', &open.back().text, &line);
                if (result == Result::UNCLOSED) { break; }   // 요소가 닫히지 않은 채 끝남
                continue;
            }
            // ---- 주석 ----
            if (end - p >= 4 && std::memcmp(p, "<!--", 4) == 0) {
                const char* q = p + 4;
                while (q + 2 < end && !(q[0] == '-' && q[1] == '-' && q[2] == '>')) {
                    if (*q == '\n') { ++line; }
                    ++q;
                }
                if (q + 2 >= end) { result = Result::UNCLOSED; break; }
                p = q + 3;
                continue;
            }
            // ---- 닫는 태그 ----
            if (end - p >= 2 && p[1] == '/') {
                const char* q = p + 2;
                const char* nameBegin = q;
                while (q < end && C::isNameChar((unsigned char)*q)) { ++q; }
                const std::string_view name(nameBegin, size_t(q - nameBegin));
                while (q < end && C::isSpace(*q)) {
                    if (*q == '\n') { ++line; }
                    ++q;
                }
                if (q >= end) { result = Result::UNCLOSED; break; }
                if (*q != '>') { result = Result::SYNTAX; break; }
                if (open.empty()) { result = rootDone ? Result::TRAILING : Result::SYNTAX; break; }
                Node& n = nodes_[open.back().node];
                if (str(n.name) != name) { result = Result::MISMATCH; break; }
                // 글: 앞뒤 공백을 깎아 저장소에
                std::string& t = open.back().text;
                size_t b = 0, e = t.size();
                while (b < e && C::isSpace(t[b])) { ++b; }
                while (e > b && C::isSpace(t[e - 1])) { --e; }
                n.text = Str{ uint32_t(pool_.size()), uint32_t(e - b) };
                pool_.append(t, b, e - b);
                open.pop_back();
                if (open.empty()) { rootDone = true; }
                p = q + 1;
                continue;
            }
            // ---- 여는 태그 ----
            if (end - p >= 2 && (p[1] == '!' || p[1] == '?')) { result = Result::SYNTAX; break; }   // DTD·CDATA·처리 명령
            if (rootDone) { result = Result::TRAILING; break; }
            const char* q = p + 1;
            if (q >= end) { result = Result::UNCLOSED; break; }
            if (!C::isNameStart((unsigned char)*q)) { result = Result::SYNTAX; break; }
            const char* nameBegin = q;
            while (q < end && C::isNameChar((unsigned char)*q)) { ++q; }
            const uint32_t index = uint32_t(nodes_.size());
            {
                Node n;
                n.name = Str{ uint32_t(pool_.size()), uint32_t(q - nameBegin) };
                pool_.append(nameBegin, size_t(q - nameBegin));
                n.firstAttribute = uint32_t(attributes_.size());
                n.line = line;
                if (!open.empty()) {
                    n.parent = open.back().node;
                    if (open.back().lastChild == NONE) { nodes_[n.parent].firstChild = index; }
                    else { nodes_[open.back().lastChild].nextSibling = index; }
                    open.back().lastChild = index;
                }
                nodes_.push_back(n);
            }
            // 속성들
            bool selfClosed = false;
            for (;;) {
                const char* before = q;
                while (q < end && C::isSpace(*q)) {
                    if (*q == '\n') { ++line; }
                    ++q;
                }
                if (q >= end) { result = Result::UNCLOSED; break; }
                if (*q == '>') { ++q; break; }
                if (*q == '/') {
                    if (q + 1 >= end) { result = Result::UNCLOSED; break; }
                    if (q[1] != '>') { result = Result::SYNTAX; break; }
                    q += 2;
                    selfClosed = true;
                    break;
                }
                // 속성 앞에는 공백이 있어야 합니다
                if (q == before || !C::isNameStart((unsigned char)*q)) { result = Result::SYNTAX; break; }
                const char* an = q;
                while (q < end && C::isNameChar((unsigned char)*q)) { ++q; }
                const std::string_view attrName(an, size_t(q - an));
                while (q < end && C::isSpace(*q)) {
                    if (*q == '\n') { ++line; }
                    ++q;
                }
                if (q >= end) { result = Result::UNCLOSED; break; }
                if (*q != '=') { result = Result::SYNTAX; break; }
                ++q;
                while (q < end && C::isSpace(*q)) {
                    if (*q == '\n') { ++line; }
                    ++q;
                }
                if (q >= end) { result = Result::UNCLOSED; break; }
                if (*q != '"' && *q != '\'') { result = Result::SYNTAX; break; }
                const char quote = *q++;
                Node& n = nodes_[index];
                for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                    if (str(attributes_[a].name) == attrName) { result = Result::DUPLICATE_ATTRIBUTE; break; }
                }
                if (result != Result::OK) { break; }
                Attribute attr;
                attr.name = Str{ uint32_t(pool_.size()), uint32_t(attrName.size()) };
                pool_.append(attrName.data(), attrName.size());
                const size_t valueBegin = pool_.size();
                result = CharData::decode(&q, end, quote, &pool_, &line);
                if (result != Result::OK) { break; }
                attr.value = Str{ uint32_t(valueBegin), uint32_t(pool_.size() - valueBegin) };
                attributes_.push_back(attr);
                ++n.attributeCount;
                ++q;   // 닫는 따옴표
            }
            if (result != Result::OK) { break; }
            p = q;
            if (selfClosed) {
                nodes_[index].text = Str{};
                if (open.empty()) { rootDone = true; }
            }
            else {
                open.push_back(Open{ index, NONE, std::string() });
            }
        }
        if (result == Result::OK && !open.empty()) { result = Result::UNCLOSED; }
        if (result == Result::OK && nodes_.empty()) { result = Result::EMPTY; }
        if (result != Result::OK) {
            nodes_.clear();
            attributes_.clear();
            pool_.clear();
            if (errorLine) { *errorLine = line; }
        }
        return result;
    }
}
