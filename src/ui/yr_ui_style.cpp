#include "yr_ui_style.h"

#include <cstring>

namespace yr::ui {

    void StyleSheet::collectAssetPaths(std::string_view name, std::string_view value, std::vector<AssetId>* out) {
        AssetType type;
        if (name == "font") { type = AssetType::FONT; }
        else if (name == "image") {
            // 아틀라스 경로#구획
            const size_t hash = value.find('#');
            value = value.substr(0, hash);
            type = AssetType::UI_ATLAS;
        }
        else { return; }
        // 공백으로 나눈 경로들(글꼴은 대체 사슬, 이미지는 하나)
        size_t i = 0;
        while (i < value.size()) {
            while (i < value.size() && (value[i] == ' ' || value[i] == '\t' || value[i] == '\r' || value[i] == '\n')) { ++i; }
            size_t j = i;
            while (j < value.size() && !(value[j] == ' ' || value[j] == '\t' || value[j] == '\r' || value[j] == '\n')) { ++j; }
            if (j > i) {
                const std::string_view path = value.substr(i, j - i);
                bool seen = false;
                for (const AssetId& id : *out) { seen = seen || (id.type == type && id.path == path); }
                if (!seen) { out->push_back(AssetId{ type, std::string(path) }); }
            }
            i = j;
        }
    }

    void StyleSheet::dependencies(std::vector<AssetId>* out) const {
        for (const Rule& r : rules_) {
            const XmlTree::Node& n = tree_.node(r.node);
            for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                const XmlTree::Attribute& attr = tree_.attribute(a);
                collectAssetPaths(tree_.str(attr.name), tree_.str(attr.value), out);
            }
        }
    }

    StyleSheet::Result StyleSheet::parse(const char* text, size_t size, StyleSheet* out, uint32_t* line) {
        *out = StyleSheet{};
        StyleSheet s;
        if (s.tree_.parse(text, size, line) != XmlTree::Result::OK) { return Result::XML; }
        const XmlTree& t = s.tree_;
        Result result = Result::OK;
        uint32_t failLine = 0;
        if (t.str(t.node(0).name) != "style") {
            result = Result::NOT_STYLE;
            failLine = t.node(0).line;
        }
        for (uint32_t c = t.node(0).firstChild; result == Result::OK && c != XmlTree::NONE; c = t.node(c).nextSibling) {
            const XmlTree::Node& n = t.node(c);
            failLine = n.line;
            if (t.str(n.name) != "rule") { result = Result::NOT_RULE; break; }
            // select 값의 저장소 자리(선택자 이름들은 이 값 안의 자리입니다)
            XmlTree::Str select{};
            bool found = false;
            for (uint32_t a = n.firstAttribute; a < n.firstAttribute + n.attributeCount; ++a) {
                if (t.str(t.attribute(a).name) == "select") {
                    select = t.attribute(a).value;
                    found = true;
                }
            }
            if (!found) { result = Result::NO_SELECT; break; }
            Rule rule;
            rule.node = c;
            rule.firstSelector = uint32_t(s.selectors_.size());
            const std::string_view v = t.str(select);
            size_t i = 0;
            // 쉼표로 나눈 복합 선택자들
            for (;;) {
                while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\r' || v[i] == '\n')) { ++i; }
                Selector sel;
                sel.firstClass = uint32_t(s.classes_.size());
                uint32_t ids = 0, types = 0;
                bool any = false;
                // 종류·.클래스·#id 를 차례로. 종류는 맨 앞에만 올 수 있습니다: 이름은 이름 글자가 끝나는 데서 끝나므로, 뒤에 오는 것은
                // . # , 공백이거나 모르는 글자(아래의 빈 이름)뿐입니다.
                while (i < v.size() && v[i] != ',' && !(v[i] == ' ' || v[i] == '\t' || v[i] == '\r' || v[i] == '\n')) {
                    char kind = 't';
                    if (v[i] == '.' || v[i] == '#') { kind = v[i]; ++i; }
                    size_t j = i;
                    while (j < v.size() && ((v[j] >= 'a' && v[j] <= 'z') || (v[j] >= 'A' && v[j] <= 'Z') || (v[j] >= '0' && v[j] <= '9') || v[j] == '_' || v[j] == '-')) { ++j; }
                    if (j == i) { result = Result::BAD_SELECTOR; break; }   // 빈 이름이거나 모르는 글자
                    const XmlTree::Str name{ select.offset + uint32_t(i), uint32_t(j - i) };
                    if (kind == 't') {
                        sel.type = name;
                        ++types;
                    }
                    else if (kind == '.') {
                        s.classes_.push_back(name);
                        ++sel.classCount;
                    }
                    else if (kind == '#') {
                        if (ids) { result = Result::BAD_SELECTOR; break; }
                        sel.id = name;
                        ++ids;
                    }
                    any = true;
                    i = j;
                }
                if (result != Result::OK) { break; }
                if (!any) { result = Result::BAD_SELECTOR; break; }   // 빈 선택자(", ," 나 빈 값)
                sel.specificity = (ids << 20) | (sel.classCount << 10) | types;
                s.selectors_.push_back(sel);
                ++rule.selectorCount;
                while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\r' || v[i] == '\n')) { ++i; }
                if (i >= v.size()) { break; }
                if (v[i] != ',') { result = Result::BAD_SELECTOR; break; }   // 공백으로 이은 두 선택자(자손 결합자는 없음)
                ++i;
            }
            if (result != Result::OK) { break; }
            s.rules_.push_back(rule);
        }
        if (result != Result::OK) {
            if (line) { *line = failLine; }
            return result;
        }
        *out = std::move(s);
        return Result::OK;
    }
}
