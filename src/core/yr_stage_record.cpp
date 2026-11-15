#include "yr_stage_record.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "yr_log.h"
#include "yr_json.h"

namespace yr {

    StageRecord::StageRecord(const StageRecord& r) : version(r.version), nodes(r.nodes), embeds(r.embeds), holderNodes(r.holderNodes) {
        holders.reserve(r.holders.size());
        for (const auto& h : r.holders) { holders.emplace_back(h->clone()); }
    }

    StageRecord& StageRecord::operator=(const StageRecord& r) {
        if (this == &r) { return *this; }
        StageRecord copy(r);
        *this = std::move(copy);
        return *this;
    }

    StageRecord::~StageRecord() = default;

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
        std::vector<FieldWork> fieldWork;

        const Json* nodesIt = doc.find("nodes");
        if (nodesIt) {
            if (!nodesIt->isArray()) { return Result::NOT_OBJECT; }
            // 전위 순으로 펼칩니다. children 은 그 노드 바로 뒤에 들어갑니다.
            struct Frame {
                const Json* array;
                size_t next;
                int32_t parent;
            };
            std::vector<Frame> stack;
            stack.push_back({ nodesIt, 0, -1 });
            while (!stack.empty()) {
                Frame& frame = stack.back();
                if (frame.next >= frame.array->size()) {
                    stack.pop_back();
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
                    const std::string& name = n.keyAt(m);
                    const Json& v = n.at(m);
                    if (name == "key") {
                        if (!v.isString()) { return Result::BAD_KEY; }
                        node.key = v.asString();
                        if (node.key.find_first_of("/@") != std::string::npos) { return Result::BAD_KEY; }
                    }
                    else if (name == "id") {
                        // 변하지 않는 노드 번호(툴이 매김): 소문자 16진 글자 1~16 자, 0 이 아님. 런타임은 읽고 버립니다(Stage 는 write 용으로만 듦).
                        if (!v.isString()) { return Result::BAD_ID; }
                        const std::string& t = v.asString();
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
                            node.parts.push_back({ t->asString(), {} });
                            fieldWork.push_back({ &p, nodeIndex, uint32_t(node.parts.size() - 1), false });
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
                            node.overrides.push_back({ target->asString(), t->asString(), {} });
                            fieldWork.push_back({ &o, nodeIndex, uint32_t(node.overrides.size() - 1), true });
                        }
                    }
                    else {
                        return Result::UNKNOWN_MEMBER;
                    }
                }
                if (!node.overrides.empty() && node.embed.empty()) { return Result::BAD_OVERRIDE; }
                r.nodes.push_back(std::move(node));
                if (children && !children->empty()) { stack.push_back({ children, 0, int32_t(nodeIndex) }); }
            }
        }

        // 열쇠는 장 안에서 유일합니다. 해시가 같으면(충돌 포함) 오류입니다.
        std::unordered_map<uint64_t, uint32_t> keys;
        for (uint32_t i = 0; i < r.nodes.size(); ++i) {
            if (r.nodes[i].key.empty()) { continue; }
            if (!keys.emplace(StageKey(r.nodes[i].key).hash, i).second) { return Result::DUPLICATE_KEY; }
        }

        for (const FieldWork& w : fieldWork) {
            std::vector<StageFieldRecord>& dst = w.isOverride ? r.nodes[w.node].overrides[w.index].fields : r.nodes[w.node].parts[w.index].fields;
            for (size_t m = 0; m < w.object->size(); ++m) {
                const std::string& name = w.object->keyAt(m);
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
                    const std::string s(chars, length);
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
                    if (v.empty() || v.size() > 4) { return Result::BAD_VALUE; }
                    f.value.kind = StageValue::Kind::NUMBERS;
                    f.value.count = uint8_t(v.size());
                    for (size_t k = 0; k < v.size(); ++k) {
                        if (!v.at(k).isNumber()) { return Result::BAD_VALUE; }
                        f.value.numbers[k] = v.at(k).asDouble();
                    }
                }
                else {
                    return Result::BAD_VALUE;
                }
                dst.push_back(std::move(f));
            }
        }

        *out = std::move(r);
        return Result::OK;
    }

    std::string StageRecord::write() const {
        const size_t count = nodes.size();
        std::vector<std::vector<uint32_t>> children(count);
        std::vector<uint32_t> roots;
        for (uint32_t i = 0; i < count; ++i) {
            const int32_t p = nodes[i].parent;
            if (p >= 0 && uint32_t(p) < i) { children[size_t(p)].push_back(i); }
            else { roots.push_back(i); }
        }

        // 뒤에서부터 지으면 자식(번호가 더 큼)이 먼저 지어져 있어 되부름 없이 겹칩니다.
        std::vector<Json> built(count);
        for (size_t i = count; i-- > 0;) {
            const StageNodeRecord& n = nodes[i];
            Json j = Json::object();
            if (!n.key.empty()) { j["key"] = n.key.c_str(); }
            if (n.id != 0) {
                char hex[17];
                std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(n.id));
                j["id"] = hex;
            }
            if (!n.embed.empty()) { j["embed"] = n.embed.c_str(); }
            Json parts = Json::array();
            Json overrides = Json::array();
            for (size_t k = 0; k < n.parts.size() + n.overrides.size(); ++k) {
                const bool isOverride = k >= n.parts.size();
                const std::vector<StageFieldRecord>& fields = isOverride ? n.overrides[k - n.parts.size()].fields : n.parts[k].fields;
                Json o = Json::object();
                if (isOverride) {
                    o["node"] = n.overrides[k - n.parts.size()].node.c_str();
                    o["type"] = n.overrides[k - n.parts.size()].type.c_str();
                }
                else {
                    o["type"] = n.parts[k].type.c_str();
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
                        if (v.count == 1) { o[f.name.c_str()] = numbers.at(0); }
                        else { o[f.name.c_str()] = std::move(numbers); }
                    }
                    else if (v.kind == StageValue::Kind::BOOL) {
                        o[f.name.c_str()] = v.flag;
                    }
                    else if (v.kind == StageValue::Kind::STRING) {
                        const std::string written = (!v.text.empty() && v.text[0] == '@') ? "@" + v.text : v.text;
                        o[f.name.c_str()] = Json(written.data(), written.size());
                    }
                    else if (v.kind == StageValue::Kind::REF) {
                        o[f.name.c_str()] = ("@" + v.text).c_str();
                    }
                    else if (v.kind == StageValue::Kind::ENTITY) {
                        o[f.name.c_str()] = "@";   // 런타임 엔티티는 파일에 적을 수 없습니다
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

    void StageRecord::dependencies(std::vector<AssetId>* out) const {
        for (const StageNodeRecord& n : nodes) {
            if (n.embed.empty()) { continue; }
            bool seen = false;
            for (const AssetId& id : *out) { if (id.type == AssetType::STAGE && id.path == n.embed) { seen = true; break; } }
            if (!seen) { out->push_back({ AssetType::STAGE, n.embed }); }
        }
    }

    void StageRecord::bindEmbed(size_t node, const AssetRef<StageRecord>& record) {
        if (node >= nodes.size() || !record.get()) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record.get();
        holders.emplace_back(new detail::RefHolder<StageRecord, false>(record));
        holderNodes.push_back(uint32_t(node));
    }

    void StageRecord::bindEmbed(size_t node, const AssetRefMT<StageRecord>& record) {
        if (node >= nodes.size() || !record.get()) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record.get();
        holders.emplace_back(new detail::RefHolder<StageRecord, true>(record));
        holderNodes.push_back(uint32_t(node));
    }

    void StageRecord::bindEmbed(size_t node, const StageRecord* record, const detail::ErasedRef& hold) {
        if (node >= nodes.size() || !record) {
            YR_DEBUG_ALERT("stage: bindEmbed out of range or empty", node);
            return;
        }
        if (embeds.size() < nodes.size()) { embeds.resize(nodes.size(), nullptr); }
        embeds[node] = record;
        holders.emplace_back(hold.clone());
        holderNodes.push_back(uint32_t(node));
    }

    std::unique_ptr<detail::ErasedRef> StageRecord::embeddedHold(size_t node) const {
        // 같은 노드를 여러 번 이었으면 마지막 것(embedded 가 가리키는 것)
        for (size_t i = holders.size(); i-- > 0;) {
            if (holderNodes[i] == node) { return std::unique_ptr<detail::ErasedRef>(holders[i]->clone()); }
        }
        return nullptr;
    }

    // ---------------------------------------------------------------- StageBuilder

    int32_t StageBuilder::addNode(std::string_view key, int32_t parent) {
        if (parent < -1 || parent >= int32_t(record.nodes.size())) {
            YR_DEBUG_ALERT("stage builder: parent out of range", parent);
            return -1;
        }
        if (key.find_first_of("/@") != std::string_view::npos) {
            YR_DEBUG_ALERT("stage builder: key has '/' or '@'", std::string(key));
            return -1;
        }
        StageNodeRecord n;
        n.key = std::string(key);
        n.parent = parent;
        record.nodes.push_back(std::move(n));
        target = nullptr;   // nodes 가 다시 잡혀 앞서 가리킨 칸 목록이 무효
        return int32_t(record.nodes.size() - 1);
    }

    StageBuilder& StageBuilder::addPart(int32_t node, std::string_view type) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || type.empty()) {
            YR_DEBUG_ALERT("stage builder: addPart node out of range or empty type", node);
            target = nullptr;
            return *this;
        }
        std::vector<StagePartRecord>& parts = record.nodes[size_t(node)].parts;
        parts.push_back({ std::string(type), {} });
        target = &parts.back().fields;
        return *this;
    }

    StageBuilder& StageBuilder::embed(int32_t node, std::string_view path, const AssetRef<StageRecord>& inner) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || !inner.get()) {
            YR_DEBUG_ALERT("stage builder: embed node out of range or empty record", node);
            return *this;
        }
        record.nodes[size_t(node)].embed = std::string(path);
        record.bindEmbed(size_t(node), inner);
        return *this;
    }

    StageBuilder& StageBuilder::addOverride(int32_t node, std::string_view innerNode, std::string_view type) {
        if (node < 0 || node >= int32_t(record.nodes.size()) || innerNode.empty() || type.empty()) {
            YR_DEBUG_ALERT("stage builder: addOverride node out of range or empty name", node);
            target = nullptr;
            return *this;
        }
        std::vector<StageOverrideRecord>& overrides = record.nodes[size_t(node)].overrides;
        overrides.push_back({ std::string(innerNode), std::string(type), {} });
        target = &overrides.back().fields;
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, bool v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::BOOL;
        f.value.flag = v;
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, int32_t v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, uint32_t v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, float v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 1;
        f.value.numbers[0] = double(v);
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const vec2& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 2;
        for (int k = 0; k < 2; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const vec3& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 3;
        for (int k = 0; k < 3; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const vec4& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 4;
        for (int k = 0; k < 4; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const quat& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::NUMBERS;
        f.value.count = 4;
        for (int k = 0; k < 4; ++k) { f.value.numbers[k] = double(v.entry[k]); }
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const char* v) {
        return set(field, std::string_view(v ? v : ""));
    }

    StageBuilder& StageBuilder::set(std::string_view field, std::string_view v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::STRING;
        f.value.text = std::string(v);
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::set(std::string_view field, const Entity& v) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::ENTITY;
        f.value.entity = v;
        target->push_back(std::move(f));
        return *this;
    }

    StageBuilder& StageBuilder::setRef(std::string_view field, std::string_view key) {
        if (!target) { YR_DEBUG_ALERT("stage builder: set before addPart/addOverride", std::string(field)); return *this; }
        StageFieldRecord f;
        f.name = std::string(field);
        f.value.kind = StageValue::Kind::REF;
        f.value.text = std::string(key);
        target->push_back(std::move(f));
        return *this;
    }

    StageRecord StageBuilder::build() {
        StageRecord out = std::move(record);
        record = StageRecord{};
        target = nullptr;
        return out;
    }
}
