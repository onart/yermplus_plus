#include "yr_tool_command.h"
#include "yr_tool_stage.h"

#include "../../src/core/yr_log.h"
#include "../../externals/nlohmann_json/json.hpp"

#include <cstdio>
#include <utility>

namespace yr::tool {

    namespace {
        using Json = nlohmann::ordered_json;
    }

    // ---------------------------------------------------------------- SetFieldCommand

    SetFieldCommand::SetFieldCommand(uint64_t n, std::string p, std::string f, StageValue b, StageValue a)
        : node(n), part(std::move(p)), field(std::move(f)), before(std::move(b)), after(std::move(a)) {}

    std::unique_ptr<SetFieldCommand> SetFieldCommand::reference(uint64_t n, std::string p, std::string f, uint64_t bs, uint64_t b, uint64_t as,
                                                                uint64_t a) {
        auto c = std::make_unique<SetFieldCommand>(n, std::move(p), std::move(f), StageValue{}, StageValue{});
        c->isReference = true;
        c->beforeScope = bs;
        c->beforeTarget = b;
        c->afterScope = as;
        c->afterTarget = a;
        return c;
    }

    bool SetFieldCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) {
            LOGWARN("[tool] setField: node not found", node);
            return false;
        }
        StageValue v = after;
        if (isReference) {
            v = StageValue{};
            v.kind = StageValue::Kind::ENTITY;
            if (afterTarget != 0) {
                const uint32_t t = s.findId(afterScope, afterTarget);
                if (t == Stage::NONE) {
                    LOGWARN("[tool] setField: reference target not found", afterTarget);
                    return false;
                }
                v.entity = s.nodeView(t).entity;
            }
        }
        const bool ok = s.setField(at, part, field, v, doc.registry(), doc.assets());
        doc.assignIds();   // 애셋 칸은 노드를 다시 놓음(품은 안쪽 노드 번호)
        if (!ok) {
            LOGWARN("[tool] setField failed", part, field, "reason", unsigned(s.lastReason()));
            return false;
        }
        return true;
    }

    bool SetFieldCommand::revert(StageDoc& doc) {
        // 전·후를 바꿔 하고 되돌려 둠
        std::swap(before, after);
        std::swap(beforeScope, afterScope);
        std::swap(beforeTarget, afterTarget);
        const bool ok = apply(doc);
        std::swap(before, after);
        std::swap(beforeScope, afterScope);
        std::swap(beforeTarget, afterTarget);
        return ok;
    }

    std::string SetFieldCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "setField";
        j["node"] = hex;
        j["part"] = part;
        j["field"] = field;
        const char* names[2] = { "before", "after" };
        const StageValue* values[2] = { &before, &after };
        const uint64_t targets[2] = { beforeTarget, afterTarget };
        const uint64_t scopes[2] = { beforeScope, afterScope };
        for (int k = 0; k < 2; ++k) {
            const StageValue& v = *values[k];
            if (isReference) {
                // 대상: "범위/번호"(범위 0 이면 번호만), 빈 참조는 빈 글자
                std::string t;
                if (targets[k]) {
                    if (scopes[k]) {
                        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(scopes[k]));
                        t = std::string(hex) + "/";
                    }
                    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(targets[k]));
                    t += hex;
                }
                j[names[k]] = t;
            }
            else if (v.kind == StageValue::Kind::NUMBERS) {
                Json a = Json::array();
                for (uint8_t c = 0; c < v.count && c < 4; ++c) { a.push_back(v.numbers[c]); }
                if (v.count == 1) { j[names[k]] = a[0]; }
                else { j[names[k]] = std::move(a); }
            }
            else if (v.kind == StageValue::Kind::BOOL) { j[names[k]] = v.flag; }
            else if (v.kind == StageValue::Kind::STRING) { j[names[k]] = (!v.text.empty() && v.text[0] == '@') ? "@" + v.text : v.text; }
            else if (v.kind == StageValue::Kind::REF) { j[names[k]] = "@" + v.text; }
            else { j[names[k]] = nullptr; }
        }
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    bool SetFieldCommand::merge(const Command& next) {
        const auto* n = dynamic_cast<const SetFieldCommand*>(&next);
        if (!n || n->node != node || n->part != part || n->field != field || n->isReference != isReference) { return false; }
        after = n->after;
        afterScope = n->afterScope;
        afterTarget = n->afterTarget;
        return true;
    }

    // ---------------------------------------------------------------- SetKeyCommand

    SetKeyCommand::SetKeyCommand(uint64_t n, std::string b, std::string a) : node(n), before(std::move(b)), after(std::move(a)) {}

    bool SetKeyCommand::apply(StageDoc& doc) {
        const uint32_t at = doc.stage().findId(0, node);
        if (at == Stage::NONE || !doc.stage().setKey(at, after)) {
            LOGWARN("[tool] key rejected (empty node, '/' or '@', or already used in the stage):", after);
            return false;
        }
        return true;
    }

    bool SetKeyCommand::revert(StageDoc& doc) {
        std::swap(before, after);
        const bool ok = apply(doc);
        std::swap(before, after);
        return ok;
    }

    std::string SetKeyCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "setKey";
        j["node"] = hex;
        j["before"] = before;
        j["after"] = after;
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    // ---------------------------------------------------------------- InsertCommand

    std::unique_ptr<InsertCommand> InsertCommand::insert(uint64_t parent, uint32_t position, std::string fragment, uint64_t node) {
        auto c = std::make_unique<InsertCommand>();
        c->parent = parent;
        c->position = position;
        c->fragment = std::move(fragment);
        c->node = node;
        return c;
    }

    std::unique_ptr<InsertCommand> InsertCommand::remove(uint64_t node) {
        auto c = std::make_unique<InsertCommand>();
        c->removing = true;
        c->node = node;
        return c;
    }

    bool InsertCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        if (removing) {
            // 빼기: 자리(부모 번호·차례)와 조각·참조를 적어 둠
            const uint32_t at = s.findId(0, node);
            if (at == Stage::NONE) { return false; }
            const Stage::NodeView v = s.nodeView(at);
            parent = v.parent == Stage::NONE ? 0 : s.nodeView(v.parent).id;
            position = 0;
            for (uint32_t i = 0; i < at; ++i) {
                const Stage::NodeView o = s.nodeView(i);
                if (o.parent == v.parent && o.editable()) { ++position; }
            }
            StageCut cut;
            if (!s.remove(at, doc.registry(), &cut)) { return false; }
            fragment = std::move(cut.fragment);
            links = std::move(cut.links);
            return true;
        }
        StageRecord record;
        std::string error;
        if (!doc.parseBound(fragment, &record, &error)) {
            LOGERROR("[tool] insert: fragment", error);
            return false;
        }
        const uint32_t p = parent ? s.findId(0, parent) : Stage::NONE;
        if (parent && p == Stage::NONE) { return false; }
        if (s.insert(p, position, record, doc.registry(), doc.assets(), &links) == Stage::NONE) {
            LOGERROR("[tool] insert failed, reason", unsigned(s.lastReason()));
            return false;
        }
        doc.assignIds();
        return true;
    }

    bool InsertCommand::revert(StageDoc& doc) {
        removing = !removing;
        const bool ok = apply(doc);
        removing = !removing;
        return ok;
    }

    std::string InsertCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = removing ? "remove" : "insert";
        j["node"] = hex;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(parent));
        j["parent"] = parent ? std::string(hex) : std::string();
        j["position"] = position;
        j["fragment"] = fragment;
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    // ---------------------------------------------------------------- MoveCommand

    MoveCommand::MoveCommand(uint64_t n, uint64_t fp, uint32_t fpos, uint64_t tp, uint32_t tpos)
        : node(n), fromParent(fp), toParent(tp), fromPosition(fpos), toPosition(tpos) {}

    bool MoveCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        const uint32_t p = toParent ? s.findId(0, toParent) : Stage::NONE;
        if (at == Stage::NONE || (toParent && p == Stage::NONE)) { return false; }
        if (s.move(at, p, toPosition, doc.registry(), doc.assets()) == Stage::NONE) {
            LOGWARN("[tool] move failed (under itself or not editable), reason", unsigned(s.lastReason()));
            return false;
        }
        doc.assignIds();
        return true;
    }

    bool MoveCommand::revert(StageDoc& doc) {
        std::swap(fromParent, toParent);
        std::swap(fromPosition, toPosition);
        const bool ok = apply(doc);
        std::swap(fromParent, toParent);
        std::swap(fromPosition, toPosition);
        return ok;
    }

    std::string MoveCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        j["cmd"] = "move";
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["node"] = hex;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(fromParent));
        j["fromParent"] = fromParent ? std::string(hex) : std::string();
        j["fromPosition"] = fromPosition;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(toParent));
        j["toParent"] = toParent ? std::string(hex) : std::string();
        j["toPosition"] = toPosition;
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    // ---------------------------------------------------------------- ReplaceCommand

    ReplaceCommand::ReplaceCommand(uint64_t n, std::string w, std::string b, std::string a)
        : node(n), what(std::move(w)), before(std::move(b)), after(std::move(a)) {}

    bool ReplaceCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) { return false; }
        StageRecord record;
        std::string error;
        if (!doc.parseBound(after, &record, &error)) {
            LOGERROR("[tool] replace: fragment", error);
            return false;
        }
        const Stage::NodeView v = s.nodeView(at);
        const uint32_t parentSlot = v.parent;
        uint32_t position = 0;
        for (uint32_t i = 0; i < at; ++i) {
            const Stage::NodeView o = s.nodeView(i);
            if (o.parent == v.parent && o.editable()) { ++position; }
        }
        // 부모는 노드보다 앞이라 빼도 칸 번호가 그대로
        StageCut cut;
        if (!s.remove(at, doc.registry(), &cut)) { return false; }
        if (s.insert(parentSlot, position, record, doc.registry(), doc.assets(), &cut.links) == Stage::NONE) {
            LOGERROR("[tool] replace failed, reason", unsigned(s.lastReason()), "- restoring");
            StageRecord old;
            if (doc.parseBound(cut.fragment, &old, &error)) { s.insert(parentSlot, position, old, doc.registry(), doc.assets(), &cut.links); }
            doc.assignIds();
            return false;
        }
        doc.assignIds();
        return true;
    }

    bool ReplaceCommand::revert(StageDoc& doc) {
        std::swap(before, after);
        const bool ok = apply(doc);
        std::swap(before, after);
        return ok;
    }

    std::string ReplaceCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "replace";
        j["node"] = hex;
        j["what"] = what;
        j["before"] = before;
        j["after"] = after;
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    // ---------------------------------------------------------------- GroupCommand

    bool GroupCommand::apply(StageDoc& doc) {
        for (size_t i = 0; i < commands.size(); ++i) {
            if (commands[i]->prepare(doc) && commands[i]->apply(doc)) { continue; }
            // 중간 실패: 앞의 것을 거꾸로 되돌림(묶음은 전부 아니면 없음 — 축 12-2)
            failedAt = i;
            for (size_t k = i; k-- > 0;) { commands[k]->revert(doc); }
            return false;
        }
        return true;
    }

    bool GroupCommand::revert(StageDoc& doc) {
        for (size_t i = commands.size(); i-- > 0;) {
            if (!commands[i]->revert(doc)) { return false; }
        }
        return true;
    }

    std::string GroupCommand::toJson() const {
        Json j = Json::object();
        j["cmd"] = "group";
        j["what"] = what;
        j["commands"] = Json::array();
        for (const std::unique_ptr<Command>& c : commands) {
            j["commands"].push_back(Json::parse(c->toJson(), nullptr, false));
        }
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    }

    // ---------------------------------------------------------------- prepare(외부 명령의 빠진 전 값, T7)

    bool SetFieldCommand::prepare(StageDoc& doc) {
        if (hasBefore && !afterByPath) { return true; }
        const Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) {
            LOGWARN("[tool] setField: node not found", node);
            return false;
        }
        if (afterByPath) {
            // "@경로" → 대상 (범위, 번호). 빈 경로 = 빈 참조
            afterScope = afterTarget = 0;
            if (!afterPath.empty()) {
                uint32_t t = Stage::NONE;
                for (uint32_t i = 0; i < s.nodeSlots() && t == Stage::NONE; ++i) {
                    const Stage::NodeView v = s.nodeView(i);
                    if (v.path == afterPath && !detail::EntityInternal::isEmpty(v.entity)) { t = i; }
                }
                if (t == Stage::NONE || !s.nodeView(t).id) {
                    LOGWARN("[tool] setField: reference target not found (or has no id)", afterPath);
                    return false;
                }
                afterScope = s.nodeView(t).scope;
                afterTarget = s.nodeView(t).id;
            }
            afterByPath = false;
        }
        if (!hasBefore) {
            StageValue v;
            if (!s.getField(at, part, field, &v)) {
                LOGWARN("[tool] setField: no such field", part, field);
                return false;
            }
            if (isReference) {
                // 지금 대상 엔티티 → (범위, 번호)(장 밖·번호 없는 대상이면 빈 참조로 되돌림)
                beforeScope = beforeTarget = 0;
                if (!detail::EntityInternal::isEmpty(v.entity)) {
                    for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                        const Stage::NodeView o = s.nodeView(i);
                        if (o.entity == v.entity && o.id) {
                            beforeScope = o.scope;
                            beforeTarget = o.id;
                            break;
                        }
                    }
                }
            }
            else { before = v; }
            hasBefore = true;
        }
        return true;
    }

    bool SetKeyCommand::prepare(StageDoc& doc) {
        if (hasBefore) { return true; }
        const uint32_t at = doc.stage().findId(0, node);
        if (at == Stage::NONE) { return false; }
        before = std::string(doc.stage().nodeView(at).key);
        hasBefore = true;
        return true;
    }

    bool InsertCommand::prepare(StageDoc& doc) {
        if (removing) { return true; }
        // 뿌리 하나인 조각인지 보고, 뿌리 번호가 없으면 node(없으면 새 번호)를 조각에 씀. 뿌리 번호와 node 가 다르면 틀림
        StageRecord record;
        if (StageRecord::parse(fragment.data(), fragment.size(), &record) != StageRecord::Result::OK) {
            LOGWARN("[tool] insert: fragment does not parse");
            return false;
        }
        uint32_t roots = 0;
        for (const StageNodeRecord& n : record.nodes) { roots += n.parent < 0 ? 1u : 0u; }
        if (roots != 1) {
            LOGWARN("[tool] insert: the fragment needs exactly one root node, got", roots);
            return false;
        }
        if (record.nodes[0].id == 0) {
            record.nodes[0].id = node ? node : doc.freshId();
            fragment = record.write();
        }
        if (node && record.nodes[0].id != node) {
            LOGWARN("[tool] insert: node differs from the fragment root id", node, record.nodes[0].id);
            return false;
        }
        if (doc.stage().findId(0, record.nodes[0].id) != Stage::NONE) {
            LOGWARN("[tool] insert: the id is already in the stage", record.nodes[0].id);
            return false;
        }
        node = record.nodes[0].id;
        return true;
    }

    bool MoveCommand::prepare(StageDoc& doc) {
        if (hasFrom) { return true; }
        const Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) { return false; }
        const Stage::NodeView v = s.nodeView(at);
        fromParent = v.parent == Stage::NONE ? 0 : s.nodeView(v.parent).id;
        fromPosition = 0;
        for (uint32_t i = 0; i < at; ++i) {
            const Stage::NodeView o = s.nodeView(i);
            if (o.parent == v.parent && o.editable()) { ++fromPosition; }
        }
        hasFrom = true;
        return true;
    }

    bool ReplaceCommand::prepare(StageDoc& doc) {
        if (hasBefore) { return true; }
        const uint32_t at = doc.stage().findId(0, node);
        if (at == Stage::NONE) { return false; }
        before = doc.stage().write(doc.registry(), at);
        if (before.empty()) { return false; }
        hasBefore = true;
        return true;
    }

    // ---------------------------------------------------------------- fromJson(T7 — toJson 꼴 그대로)

    std::unique_ptr<Command> Command::fromJson(const std::string& line, const StageRegistry& registry, std::string* error) {
        const Json j = Json::parse(line.begin(), line.end(), nullptr, false, true);
        if (j.is_discarded()) {
            *error = "command is not JSON";
            return nullptr;
        }
        return fromJson(j, registry, error);
    }

    std::unique_ptr<Command> Command::fromJson(const Json& j, const StageRegistry& registry, std::string* error) {
        if (!j.is_object() || !j.contains("cmd") || !j["cmd"].is_string()) {
            *error = "command needs \"cmd\"";
            return nullptr;
        }
        const std::string cmd = j["cmd"].get<std::string>();
        // 노드 번호: 소문자·대문자 16진 1~16 자(빈 글자는 empty 가 참일 때만 0)
        auto hexId = [&](const char* name, bool required, bool empty, uint64_t* out) {
            *out = 0;
            if (!j.contains(name)) {
                if (required) { *error = cmd + ": missing \"" + name + "\""; }
                return !required;
            }
            if (!j[name].is_string()) {
                *error = cmd + ": \"" + name + "\" must be a hex string";
                return false;
            }
            const std::string t = j[name].get<std::string>();
            if (t.empty()) {
                if (!empty) { *error = cmd + ": \"" + name + "\" is empty"; }
                return empty;
            }
            if (t.size() > 16) {
                *error = cmd + ": \"" + name + "\" is too long";
                return false;
            }
            uint64_t v = 0;
            for (char c : t) {
                const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) {
                    *error = cmd + ": \"" + name + "\" is not hex: " + t;
                    return false;
                }
                v = (v << 4) | uint64_t(d);
            }
            if (v == 0 && !empty) {
                *error = cmd + ": \"" + name + "\" is 0";
                return false;
            }
            *out = v;
            return true;
        };
        auto text = [&](const char* name, bool required, std::string* out) {
            if (!j.contains(name)) {
                if (required) { *error = cmd + ": missing \"" + name + "\""; }
                return !required;
            }
            if (!j[name].is_string()) {
                *error = cmd + ": \"" + name + "\" must be a string";
                return false;
            }
            *out = j[name].get<std::string>();
            return true;
        };
        // 조각: 글자(장 파일 글) 또는 그 JSON 객체
        auto fragment = [&](const char* name, bool required, std::string* out) {
            if (j.contains(name) && j[name].is_object()) {
                *out = j[name].dump(-1, ' ', false, Json::error_handler_t::replace);
                return true;
            }
            return text(name, required, out);
        };
        auto position = [&](const char* name, uint32_t* out) {
            *out = 0xFFFFFFFFu;
            if (!j.contains(name)) { return true; }
            if (!j[name].is_number_unsigned() && !(j[name].is_number_integer() && j[name].get<int64_t>() >= 0)) {
                *error = cmd + ": \"" + name + "\" must be a non-negative integer";
                return false;
            }
            const uint64_t v = j[name].get<uint64_t>();
            *out = v > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(v);
            return true;
        };
        uint64_t node = 0;
        if (cmd == "setField") {
            std::string part, field;
            if (!hexId("node", true, false, &node) || !text("part", true, &part) || !text("field", true, &field)) { return nullptr; }
            const StageRegistry::Part* p = registry.find(part);
            const StageFieldDesc* desc = nullptr;
            for (size_t i = 0; p && i < p->fields.size() && !desc; ++i) {
                if (p->fields[i].name == field) { desc = &p->fields[i]; }
            }
            if (!desc) {
                *error = "setField: no field " + part + "." + field;
                return nullptr;
            }
            if (!j.contains("after")) {
                *error = "setField: missing \"after\"";
                return nullptr;
            }
            if (desc->type == StageFieldType::NODE_REF) {
                // 참조: "범위/번호" 16진(빈 글자 = 빈 참조) 또는 "@경로"
                uint64_t ids[2][2] = {};
                bool byPath = false;
                std::string path;
                const char* names[2] = { "before", "after" };
                for (int k = 0; k < 2; ++k) {
                    if (!j.contains(names[k])) { continue; }
                    if (!j[names[k]].is_string()) {
                        *error = std::string("setField: reference \"") + names[k] + "\" must be a string";
                        return nullptr;
                    }
                    const std::string t = j[names[k]].get<std::string>();
                    if (k == 1 && !t.empty() && t[0] == '@') {
                        byPath = true;
                        path = t.substr(1);
                        continue;
                    }
                    const size_t slash = t.find('/');
                    const std::string parts[2] = { slash == std::string::npos ? std::string() : t.substr(0, slash),
                                                   slash == std::string::npos ? t : t.substr(slash + 1) };
                    for (int q = 0; q < 2; ++q) {
                        if (parts[q].empty() && (q == 0 || slash == std::string::npos)) { continue; }
                        if (parts[q].empty() || parts[q].size() > 16) {
                            *error = "setField: bad reference " + t;
                            return nullptr;
                        }
                        uint64_t v = 0;
                        for (char c : parts[q]) {
                            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                            if (d < 0) {
                                *error = "setField: bad reference " + t;
                                return nullptr;
                            }
                            v = (v << 4) | uint64_t(d);
                        }
                        ids[k][q] = v;
                    }
                }
                auto c = SetFieldCommand::reference(node, part, field, ids[0][0], ids[0][1], ids[1][0], ids[1][1]);
                c->hasBefore = j.contains("before");
                c->afterByPath = byPath;
                c->afterPath = path;
                return c;
            }
            // 값: 수·수 배열(1~4)·불·글자("@@…" = '@' 로 시작하는 글자, "@…" = REF)·null
            StageValue values[2];
            const char* names[2] = { "before", "after" };
            for (int k = 0; k < 2; ++k) {
                if (!j.contains(names[k])) { continue; }
                const Json& v = j[names[k]];
                StageValue& out = values[k];
                if (v.is_number()) {
                    out.kind = StageValue::Kind::NUMBERS;
                    out.count = 1;
                    out.numbers[0] = v.get<double>();
                }
                else if (v.is_array()) {
                    if (v.empty() || v.size() > 4) {
                        *error = std::string("setField: \"") + names[k] + "\" needs 1 to 4 numbers";
                        return nullptr;
                    }
                    out.kind = StageValue::Kind::NUMBERS;
                    out.count = uint8_t(v.size());
                    for (size_t i = 0; i < v.size(); ++i) {
                        if (!v[i].is_number()) {
                            *error = std::string("setField: \"") + names[k] + "\" needs numbers";
                            return nullptr;
                        }
                        out.numbers[i] = v[i].get<double>();
                    }
                }
                else if (v.is_boolean()) {
                    out.kind = StageValue::Kind::BOOL;
                    out.flag = v.get<bool>();
                }
                else if (v.is_string()) {
                    const std::string t = v.get<std::string>();
                    if (t.size() >= 2 && t[0] == '@' && t[1] == '@') {
                        out.kind = StageValue::Kind::STRING;
                        out.text = t.substr(1);
                    }
                    else if (!t.empty() && t[0] == '@') {
                        out.kind = StageValue::Kind::REF;
                        out.text = t.substr(1);
                    }
                    else {
                        out.kind = StageValue::Kind::STRING;
                        out.text = t;
                    }
                }
                else if (!v.is_null()) {
                    *error = std::string("setField: \"") + names[k] + "\" is not a field value";
                    return nullptr;
                }
            }
            auto c = std::make_unique<SetFieldCommand>(node, part, field, values[0], values[1]);
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "setKey") {
            std::string before, after;
            if (!hexId("node", true, false, &node) || !text("before", false, &before) || !text("after", true, &after)) { return nullptr; }
            auto c = std::make_unique<SetKeyCommand>(node, before, after);
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "insert") {
            uint64_t parent = 0;
            uint32_t pos = 0;
            std::string frag;
            if (!hexId("node", false, true, &node) || !hexId("parent", false, true, &parent) || !position("position", &pos) || !fragment("fragment", true, &frag)) {
                return nullptr;
            }
            return InsertCommand::insert(parent, pos, std::move(frag), node);
        }
        if (cmd == "remove") {
            if (!hexId("node", true, false, &node)) { return nullptr; }
            return InsertCommand::remove(node);
        }
        if (cmd == "move") {
            uint64_t fromParent = 0, toParent = 0;
            uint32_t fromPos = 0, toPos = 0;
            if (!hexId("node", true, false, &node) || !hexId("fromParent", false, true, &fromParent) || !position("fromPosition", &fromPos)
                || !hexId("toParent", false, true, &toParent) || !position("toPosition", &toPos)) {
                return nullptr;
            }
            auto c = std::make_unique<MoveCommand>(node, fromParent, fromPos, toParent, toPos);
            c->hasFrom = j.contains("fromParent") && j.contains("fromPosition");
            return c;
        }
        if (cmd == "replace") {
            std::string what = "replace", before, after;
            if (!hexId("node", true, false, &node) || !text("what", false, &what) || !fragment("before", false, &before) || !fragment("after", true, &after)) {
                return nullptr;
            }
            auto c = std::make_unique<ReplaceCommand>(node, what, before, after);
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "group") {
            std::string what = "group";
            if (!text("what", false, &what)) { return nullptr; }
            if (!j.contains("commands") || !j["commands"].is_array()) {
                *error = "group: \"commands\" must be an array";
                return nullptr;
            }
            auto g = std::make_unique<GroupCommand>(what);
            for (const Json& c : j["commands"]) {
                std::unique_ptr<Command> one = fromJson(c, registry, error);
                if (!one) { return nullptr; }
                g->commands.push_back(std::move(one));
            }
            return g;
        }
        *error = "unknown cmd " + cmd;
        return nullptr;
    }

    // ---------------------------------------------------------------- History

    void History::push(std::unique_ptr<Command> command, bool mergeable, CommandSource source) {
        if (!command) { return; }
        if (mergeable && open_ && at_ > 0 && at_ == list_.size() && sources_[at_ - 1] == source && list_[at_ - 1]->merge(*command)) {
            if (saved_ == at_) { saved_ = LOST; }   // 저장한 뒤의 명령에 합침: 저장한 것과 다름
            return;
        }
        if (at_ < list_.size()) {
            list_.erase(list_.begin() + ptrdiff_t(at_), list_.end());
            sources_.resize(at_);
            if (saved_ != LOST && saved_ > at_) { saved_ = LOST; }
            while (!boundaries_.empty() && boundaries_.back() > at_) { boundaries_.pop_back(); }
        }
        list_.push_back(std::move(command));
        sources_.push_back(source);
        ++at_;
        open_ = mergeable;
    }

    void History::markBoundary() {
        if (boundaries_.empty() || boundaries_.back() != at_) { boundaries_.push_back(at_); }
    }

    bool History::undo(StageDoc& doc) {
        open_ = false;
        if (at_ == 0) { return false; }
        if (!list_[at_ - 1]->revert(doc)) { return false; }
        --at_;
        return true;
    }

    bool History::redo(StageDoc& doc) {
        open_ = false;
        if (at_ >= list_.size()) { return false; }
        if (!list_[at_]->apply(doc)) { return false; }
        ++at_;
        return true;
    }

    void History::clear() noexcept {
        list_.clear();
        sources_.clear();
        boundaries_.clear();
        at_ = 0;
        saved_ = 0;
        open_ = false;
    }
}
