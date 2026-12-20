#include "yr_stage_record.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "yr_log.h"
#include "yr_hash_map.h"
#include "yr_json.h"
#include "yr_unique_ptr.h"

namespace yr {

    StageRecord::StageRecord(const StageRecord& r) : version(r.version), nodes(r.nodes.clone()), embeds(r.embeds.clone()), holderNodes(r.holderNodes.clone()) {
        holders.reserve(r.holders.size());
        for (const auto& h : r.holders) { holders.emplaceBack(h->clone()); }
    }

    StageRecord& StageRecord::operator=(const StageRecord& r) {
        if (this == &r) { return *this; }
        StageRecord copy(r);
        *this = std::move(copy);
        return *this;
    }

    StageRecord::~StageRecord() = default;

    const char* StageRecord::resultName(Result r) {
        switch (r) {
            case Result::OK: return "OK";
            case Result::SYNTAX: return "SYNTAX";
            case Result::NOT_OBJECT: return "NOT_OBJECT";
            case Result::NO_VERSION: return "NO_VERSION";
            case Result::BAD_VERSION: return "BAD_VERSION";
            case Result::BAD_NODE: return "BAD_NODE";
            case Result::BAD_KEY: return "BAD_KEY";
            case Result::DUPLICATE_KEY: return "DUPLICATE_KEY";
            case Result::BAD_PART: return "BAD_PART";
            case Result::BAD_VALUE: return "BAD_VALUE";
            case Result::BAD_OVERRIDE: return "BAD_OVERRIDE";
            case Result::UNKNOWN_MEMBER: return "UNKNOWN_MEMBER";
            case Result::BAD_EMBED: return "BAD_EMBED";
            case Result::BAD_ID: return "BAD_ID";
        }
        return "?";
    }

    StageRecord::Result StageRecord::parse(const char* text, size_t size, StageRecord* out, uint32_t* line) {
        *out = StageRecord{};
        if (line) { *line = 0; }

        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) {
                uint32_t l = 1;
                const size_t end = errorAt < size ? errorAt : size;
                for (size_t i = 0; i < end; ++i) { if (text[i] == '\n') { ++l; } }
                *line = l;
            }
            return Result::SYNTAX;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        for (size_t i = 0; i < doc.size(); ++i) {
            if (std::strcmp(doc.keyAt(i), "stage") != 0 && std::strcmp(doc.keyAt(i), "nodes") != 0) { return Result::UNKNOWN_MEMBER; }
        }
        const Json* versionIt = doc.find("stage");
        if (!versionIt || !(versionIt->isInteger() || versionIt->isUnsigned())) { return Result::NO_VERSION; }
        const int64_t version = versionIt->asInt64();
        if (version < 1 || version > int64_t(STAGE_FILE_VERSION)) { return Result::BAD_VERSION; }

        StageRecord r;
        r.version = uint32_t(version);

        // 칸 값은 구조를 다 펼친 뒤 한 고리에서 읽습니다(부품과 덮어쓰기가 같은 꼴).
        struct FieldWork {
            const Json* object;
            uint32_t node;
            uint32_t index;
            bool isOverride;
        };
        Array<FieldWork> fieldWork;

        const Json* nodesIt = doc.find("nodes");
        if (nodesIt) {
            if (!nodesIt->isArray()) { return Result::NOT_OBJECT; }
            // 전위 순으로 펼칩니다. children 은 그 노드 바로 뒤에 들어갑니다.
            struct Frame {
                const Json* array;
                size_t next;
                int32_t parent;
            };
            Array<Frame> stack;
            stack.pushBack({ nodesIt, 0, -1 });
            while (!stack.empty()) {
                Frame& frame = stack.back();
                if (frame.next >= frame.array->size()) {
                    stack.popBack();
                    continue;
                }
                const Json& n = frame.array->at(frame.next++);
                const int32_t parent = frame.parent;   // 아래 push_back 이 frame 을 무효로 만들 수 있어 미리 읽음
                if (!n.isObject()) { return Result::BAD_NODE; }

                StageNodeRecord node;
                node.parent = parent;
                const uint32_t nodeIndex = uint32_t(r.nodes.size());
                const Json* children = nullptr;
                for (size_t m = 0; m < n.size(); ++m) {
                    const StringView name = n.keyAt(m);
                    const Json& v = n.at(m);
                    if (name == "key") {
                        if (!v.isString()) { return Result::BAD_KEY; }
                        node.key = v.asString();
                        if (node.key.findFirstOf("/@") != String::NPOS) { return Result::BAD_KEY; }
                    }
                    else if (name == "id") {
                        // 변하지 않는 노드 번호(툴이 매김): 소문자 16진 글자 1~16 자, 0 이 아님. 런타임은 읽고 버립니다(Stage 는 write 용으로만 듦).
                        if (!v.isString()) { return Result::BAD_ID; }
                        const StringView t = v.asString();
                        if (t.empty() || t.size() > 16) { return Result::BAD_ID; }
                        uint64_t id = 0;
                        for (char c : t) {
                            if (c >= '0' && c <= '9') { id = (id << 4) | uint64_t(c - '0'); }
                            else if (c >= 'a' && c <= 'f') { id = (id << 4) | uint64_t(c - 'a' + 10); }
                            else { return Result::BAD_ID; }
                        }
                        if (id == 0) { return Result::BAD_ID; }
                        node.id = id;
                    }
                    else if (name == "parts") {
                        if (!v.isArray()) { return Result::BAD_NODE; }
                        for (size_t q = 0; q < v.size(); ++q) {
                            const Json& p = v.at(q);
                            if (!p.isObject()) { return Result::BAD_PART; }
                            const Json* t = p.find("type");
                            if (!t || !t->isString() || t->asString()[0] == '\0') { return Result::BAD_PART; }
                            node.parts.pushBack({ t->asString(), {} });
                            fieldWork.pushBack({ &p, nodeIndex, uint32_t(node.parts.size() - 1), false });
                        }
                    }
                    else if (name == "children") {
                        if (!v.isArray()) { return Result::BAD_NODE; }
                        children = &v;
                    }
                    else if (name == "embed") {
                        if (!v.isString() || v.asString()[0] == '\0') { return Result::BAD_EMBED; }
                        node.embed = v.asString();
                    }
                    else if (name == "override") {
                        if (!v.isArray()) { return Result::BAD_NODE; }
                        for (size_t q = 0; q < v.size(); ++q) {
                            const Json& o = v.at(q);
                            if (!o.isObject()) { return Result::BAD_OVERRIDE; }
                            const Json* target = o.find("node");
                            const Json* t = o.find("type");
                            if (!target || !target->isString() || target->asString()[0] == '\0' ||
                                std::strchr(target->asString(), '@') != nullptr ||
                                !t || !t->isString() || t->asString()[0] == '\0') {
                                return Result::BAD_OVERRIDE;
                            }
                            node.overrides.pushBack({ target->asString(), t->asString(), {} });
                            fieldWork.pushBack({ &o, nodeIndex, uint32_t(node.overrides.size() - 1), true });
                        }
                    }
                    else {
                        return Result::UNKNOWN_MEMBER;
                    }
                }
                if (!node.overrides.empty() && node.embed.empty()) { return Result::BAD_OVERRIDE; }
                r.nodes.pushBack(std::move(node));
                if (children && !children->empty()) { stack.pushBack({ children, 0, int32_t(nodeIndex) }); }
            }
        }

        // 열쇠는 장 안에서 유일합니다. 해시가 같으면(충돌 포함) 오류입니다.
        HashMap<uint64_t, uint32_t> keys;
        for (uint32_t i = 0; i < r.nodes.size(); ++i) {
            if (r.nodes[i].key.empty()) { continue; }
            if (!keys.tryEmplace(StageKey(r.nodes[i].key).hash, i).second) { return Result::DUPLICATE_KEY; }
        }

        for (const FieldWork& w : fieldWork) {
            Array<StageFieldRecord>& dst = w.isOverride ? r.nodes[w.node].overrides[w.index].fields : r.nodes[w.node].parts[w.index].fields;
            for (size_t m = 0; m < w.object->size(); ++m) {
                const StringView name = w.object->keyAt(m);
                if (name == "type" || (w.isOverride && name == "node")) { continue; }
                const Json& v = w.object->at(m);
                StageFieldRecord f;
                f.name = name;
                if (v.isBool()) {
                    f.value.kind = StageValue::Kind::BOOL;
                    f.value.flag = v.asBool();
                }
                else if (v.isNumber()) {
                    f.value.kind = StageValue::Kind::NUMBERS;
                    f.value.count = 1;
                    f.value.numbers[0] = v.asDouble();
                }
                else if (v.isString()) {
                    size_t length = 0;
                    const char* chars = v.asString(&length);
                    const String s(chars, length);
                    if (!s.empty() && s[0] == '@') {
                        if (s.size() >= 2 && s[1] == '@') {
                            f.value.kind = StageValue::Kind::STRING;
                            f.value.text = s.substr(1);
                        }
                        else {
                            f.value.kind = StageValue::Kind::REF;
                            f.value.text = s.substr(1);
                        }
                    }
                    else {
                        f.value.kind = StageValue::Kind::STRING;
                        f.value.text = s;
                    }
                }
                else if (v.isArray()) {
                    if (v.empty()) {
                        f.value.kind = StageValue::Kind::LIST;
                        f.value.count = 0;
                    }
                    else if (v.at(0).isArray()) {
                        // 수 배열들의 배열(배열 칸): 안쪽 길이가 모두 같아야 함
                        const size_t width = v.at(0).size();
                        if (width == 0 || width > 4) { return Result::BAD_VALUE; }
                        f.value.kind = StageValue::Kind::LIST;
                        f.value.count = uint8_t(width);
                        f.value.list.reserve(v.size() * width);
                        for (size_t k = 0; k < v.size(); ++k) {
                            const Json& e = v.at(k);
                            if (!e.isArray() || e.size() != width) { return Result::BAD_VALUE; }
                            for (size_t c = 0; c < width; ++c) {
                                if (!e.at(c).isNumber()) { return Result::BAD_VALUE; }
                                f.value.list.pushBack(e.at(c).asDouble());
                            }
                        }
                    }
                    else if (v.size() <= 4) {
                        f.value.kind = StageValue::Kind::NUMBERS;
                        f.value.count = uint8_t(v.size());
                        for (size_t k = 0; k < v.size(); ++k) {
                            if (!v.at(k).isNumber()) { return Result::BAD_VALUE; }
                            f.value.numbers[k] = v.at(k).asDouble();
                        }
                    }
                    else {
                        // 수 다섯 이상: 평평한 목록(FLOAT_ARRAY)
                        f.value.kind = StageValue::Kind::LIST;
                        f.value.count = 1;
                        f.value.list.reserve(v.size());
                        for (size_t k = 0; k < v.size(); ++k) {
                            if (!v.at(k).isNumber()) { return Result::BAD_VALUE; }
                            f.value.list.pushBack(v.at(k).asDouble());
                        }
                    }
                }
                else {
                    return Result::BAD_VALUE;
                }
                dst.pushBack(std::move(f));
            }
        }

        *out = std::move(r);
        return Result::OK;
    }

    String StageRecord::write() const {
        const size_t count = nodes.size();
        Array<Array<uint32_t>> children(count);
        Array<uint32_t> roots;
        for (uint32_t i = 0; i < count; ++i) {
            const int32_t p = nodes[i].parent;
            if (p >= 0 && uint32_t(p) < i) { children[size_t(p)].pushBack(i); }
            else { roots.pushBack(i); }
        }

        // 뒤에서부터 지으면 자식(번호가 더 큼)이 먼저 지어져 있어 되부름 없이 겹칩니다.
        Array<Json> built(count);
        for (size_t i = count; i-- > 0;) {
            const StageNodeRecord& n = nodes[i];
            Json j = Json::object();
            if (!n.key.empty()) { j["key"] = n.key.cStr(); }
            if (n.id != 0) {
                char hex[17];
                std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(n.id));
                j["id"] = hex;
            }
            if (!n.embed.empty()) { j["embed"] = n.embed.cStr(); }
            Json parts = Json::array();
            Json overrides = Json::array();
            for (size_t k = 0; k < n.parts.size() + n.overrides.size(); ++k) {
                const bool isOverride = k >= n.parts.size();
                const Array<StageFieldRecord>& fields = isOverride ? n.overrides[k - n.parts.size()].fields : n.parts[k].fields;
                Json o = Json::object();
                if (isOverride) {
                    o["node"] = n.overrides[k - n.parts.size()].node.cStr();
                    o["type"] = n.overrides[k - n.parts.size()].type.cStr();
                }
                else {
                    o["type"] = n.parts[k].type.cStr();
                }
                for (const StageFieldRecord& f : fields) {
                    const StageValue& v = f.value;
                    if (v.kind == StageValue::Kind::NUMBERS) {
                        Json numbers = Json::array();
                        for (uint8_t c = 0; c < v.count && c < 4; ++c) {
                            const double x = v.numbers[c];
                            // 정수 값은 정수로 씁니다(int 칸이 "3.0" 이 되지 않게). 2^53 안쪽만 정확합니다.
                            if (std::floor(x) == x && std::fabs(x) <= 9007199254740992.0) { numbers.pushBack(int64_t(x)); }
                            else { numbers.pushBack(x); }
                        }
                        if (v.count == 1) { o[f.name.cStr()] = numbers.at(0); }
                        else { o[f.name.cStr()] = std::move(numbers); }
                    }
                    else if (v.kind == StageValue::Kind::BOOL) {
                        o[f.name.cStr()] = v.flag;
                    }
                    else if (v.kind == StageValue::Kind::STRING) {
                        const String written = (!v.text.empty() && v.text[0] == '@') ? "@" + v.text : v.text.clone();
                        o[f.name.cStr()] = Json(written.data(), written.size());
                    }
                    else if (v.kind == StageValue::Kind::REF) {
                        o[f.name.cStr()] = ("@" + v.text).cStr();
                    }
                    else if (v.kind == StageValue::Kind::ENTITY) {
                        o[f.name.cStr()] = "@";   // 런타임 엔티티는 파일에 적을 수 없습니다
                    }
                    else if (v.kind == StageValue::Kind::LIST) {
                        // count 1 은 평평하게, 2~4 는 원소마다 배열로(정수 값은 NUMBERS 처럼 정수로)
                        Json list = Json::array();
                        const size_t width = v.count == 0 ? 1 : v.count;
                        for (size_t at = 0; at + width <= v.list.size(); at += width) {
                            Json element = Json::array();
                            for (size_t c = 0; c < width; ++c) {
                                const double x = v.list[at + c];
                                if (std::floor(x) == x && std::fabs(x) <= 9007199254740992.0) { element.pushBack(int64_t(x)); }
                                else { element.pushBack(x); }
                            }
                            if (width == 1) { list.pushBack(std::move(element.at(0))); }
                            else { list.pushBack(std::move(element)); }
                        }
                        o[f.name.cStr()] = std::move(list);
                    }
                    else {
                        // NONE: 쓸 값이 없음
                    }
                }
                (isOverride ? overrides : parts).pushBack(std::move(o));
            }
            if (!overrides.empty()) { j["override"] = std::move(overrides); }
            if (!parts.empty()) { j["parts"] = std::move(parts); }
            if (!children[i].empty()) {
                Json c = Json::array();
                for (uint32_t ci : children[i]) { c.pushBack(std::move(built[ci])); }
                j["children"] = std::move(c);
            }
            built[i] = std::move(j);
        }

        Json doc = Json::object();
        doc["stage"] = version;
        Json top = Json::array();
        for (uint32_t ri : roots) { top.pushBack(std::move(built[ri])); }
        doc["nodes"] = std::move(top);
        return doc.dump(2) + "\n";
    }

    void StageRecord::dependencies(Array<AssetId>* out) const {
        for (const StageNodeRecord& n : nodes) {
            if (n.embed.empty()) { continue; }
            bool seen = false;
            for (const AssetId& id : *out) { if (id.type == AssetType::STAGE && id.path == n.embed) { seen = true; break; } }
            if (!seen) { out->pushBack({ AssetType::STAGE, n.embed.clone() }); }
        }
    }

    void StageRecord::bindEmbed(size_t node, const AssetRef<StageRecord>& record) {
        if (node >= nodes.size() || !record.get()) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record.get();
        holders.emplaceBack(new detail::RefHolder<StageRecord, false>(record));
        holderNodes.pushBack(uint32_t(node));
    }

    void StageRecord::bindEmbed(size_t node, const AssetRefMT<StageRecord>& record) {
        if (node >= nodes.size() || !record.get()) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record.get();
        holders.emplaceBack(new detail::RefHolder<StageRecord, true>(record));
        holderNodes.pushBack(uint32_t(node));
    }

    void StageRecord::bindEmbed(size_t node, const StageRecord* record, const detail::ErasedRef& hold) {
        if (node >= nodes.size() || !record) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record;
        holders.emplaceBack(hold.clone());
        holderNodes.pushBack(uint32_t(node));
    }

    UniquePtr<detail::ErasedRef> StageRecord::embeddedHold(size_t node) const {
        // 같은 노드를 여러 번 이었으면 마지막 것(embedded 가 가리키는 것)
        for (size_t i = holders.size(); i-- > 0;) {
            if (holderNodes[i] == node) { return UniquePtr<detail::ErasedRef>(holders[i]->clone()); }
        }
        return nullptr;
    }

    // ---------------------------------------------------------------- StageBuilder

    int32_t StageBuilder::addNode(StringView key, int32_t parent) {
        if (parent < -1 || parent >= int32_t(record.nodes.size())) {
            YR_DEBUG_ALERT("stage builder: parent out of range", parent);
            return -1;
        }
        if (key.findFirstOf("/@") != StringView::NPOS) {
            YR_DEBUG_ALERT("stage builder: key has '/' or '@'", String(key));
            return -1;
        }
        StageNodeRecord n;
        n.key = String(key);
        n.parent = parent;
        record.nodes.pushBack(std::move(n));
        target = nullptr;   // nodes 가 다시 잡혀 앞서 가리킨 칸 목록이 무효
        return int32_t(record.nodes.size() - 1);
    }

    StageBuilder& StageBuilder::addPart(int32_t node, StringView type) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || type.empty()) {
            YR_DEBUG_ALERT("stage builder: addPart node out of range or empty type", node);
            target = nullptr;
            return *this;
        }
        Array<StagePartRecord>& parts = record.nodes[size_t(node)].parts;
        parts.pushBack({ String(type), {} });
        target = &parts.back().fields;
        return *this;
    }

    StageBuilder& StageBuilder::embed(int32_t node, StringView path, const AssetRef<StageRecord>& inner) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || !inner.get()) {
            YR_DEBUG_ALERT("stage builder: embed node out of range or empty record", node);
            return *this;
        }
        record.nodes[size_t(node)].embed = String(path);
        record.bindEmbed(size_t(node), inner);
        return *this;
    }

    StageBuilder& StageBuilder::addOverride(int32_t node, StringView innerNode, StringView type) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || innerNode.empty() || type.empty()) {
            YR_DEBUG_ALERT("stage builder: addOverride node out of range or empty name", node);
            target = nullptr;
            return *this;
        }
        Array<StageOverrideRecord>& overrides = record.nodes[size_t(node)].overrides;
        overrides.pushBack({ String(innerNode), String(type), {} });
        target = &overrides.back().fields;
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, bool v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::BOOL;
        f.value.flag = v;
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, int32_t v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, uint32_t v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, float v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec2& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 2;
        for (int k = 0; k < 2; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec3& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 3;
        for (int k = 0; k < 3; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec4& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 4;
        for (int k = 0; k < 4; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const quat& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 4;
        for (int k = 0; k < 4; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const float* v, size_t count) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::LIST;
        f.value.count = count ? 1 : 0;
        f.value.list.reserve(count);
        for (size_t k = 0; k < count; ++k) { f.value.list.pushBack(double(v[k])); }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec2* v, size_t count) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::LIST;
        f.value.count = count ? 2 : 0;
        f.value.list.reserve(count * 2);
        for (size_t k = 0; k < count; ++k) { for (int c = 0; c < 2; ++c) { f.value.list.pushBack(double(v[k].entry[c])); } }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec3* v, size_t count) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::LIST;
        f.value.count = count ? 3 : 0;
        f.value.list.reserve(count * 3);
        for (size_t k = 0; k < count; ++k) { for (int c = 0; c < 3; ++c) { f.value.list.pushBack(double(v[k].entry[c])); } }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const vec4* v, size_t count) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::LIST;
        f.value.count = count ? 4 : 0;
        f.value.list.reserve(count * 4);
        for (size_t k = 0; k < count; ++k) { for (int c = 0; c < 4; ++c) { f.value.list.pushBack(double(v[k].entry[c])); } }
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const char* v) {
        return set(field, StringView(v ? v : ""));
    }

    StageBuilder& StageBuilder::set(StringView field, StringView v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::STRING;
        f.value.text = String(v);
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(StringView field, const Entity& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::ENTITY;
        f.value.entity = v;
        target->pushBack(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::setRef(StringView field, StringView key) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", String(field)); return *this; }
        StageFieldRecord f;
        f.name = String(field);
        f.value.kind = StageValue::Kind::REF;
        f.value.text = String(key);
        target->pushBack(std::move(f));
        return *this;
    }

    StageRecord StageBuilder::build() {
        StageRecord out = std::move(record);
        record = StageRecord{};
        target = nullptr;
        return out;
    }
}
