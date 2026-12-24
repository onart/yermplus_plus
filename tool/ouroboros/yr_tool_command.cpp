#include "yr_tool_command.h"
#include "yr_tool_stage.h"

#include "../../src/core/yr_log.h"
#include "../../src/core/yr_json.h"

#include <cmath>
#include <cstdio>
#include <utility>
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    // ---------------------------------------------------------------- 값 꼴(앱 요청 E24·E26)

    namespace {
        /// 배열 칸의 원소 너비(배열 칸이 아니면 0).
        uint8_t listWidth(StageFieldType t) {
            return t == StageFieldType::FLOAT_ARRAY ? 1 : t == StageFieldType::VEC2_ARRAY ? 2 : t == StageFieldType::VEC4_ARRAY ? 4 : 0;
        }

        /// 값의 꼴이 칸 형식에 맞는지(Stage 의 놓기·setField 와 같은 판정). 참조가 풀리는지·접근자가 받는지는 보지 않습니다.
        bool fits(const StageFieldDesc& fd, const StageValue& v) {
            const bool one = v.kind == StageValue::Kind::NUMBERS && v.count == 1;
            const double n = v.numbers[0];
            switch (fd.type) {
                case StageFieldType::BOOL: return v.kind == StageValue::Kind::BOOL;
                case StageFieldType::INT32: return one && std::floor(n) == n && n >= -2147483648.0 && n <= 2147483647.0;
                case StageFieldType::UINT32: return one && std::floor(n) == n && n >= 0.0 && n <= 4294967295.0;
                case StageFieldType::FLOAT: return one;
                case StageFieldType::VEC2: return v.kind == StageValue::Kind::NUMBERS && v.count == 2;
                case StageFieldType::VEC3: return v.kind == StageValue::Kind::NUMBERS && v.count == 3;
                case StageFieldType::VEC4:
                case StageFieldType::QUAT: return v.kind == StageValue::Kind::NUMBERS && v.count == 4;
                case StageFieldType::STRING:
                case StageFieldType::ASSET: return v.kind == StageValue::Kind::STRING;
                case StageFieldType::ENUM:
                    if (v.kind != StageValue::Kind::STRING) { return false; }
                    for (const StageEnumName& e : fd.enumNames) { if (v.text == e.name) { return true; } }
                    return false;
                case StageFieldType::NODE_REF: return v.kind == StageValue::Kind::REF || v.kind == StageValue::Kind::ENTITY;
                case StageFieldType::FLOAT_ARRAY:
                case StageFieldType::VEC2_ARRAY:
                case StageFieldType::VEC4_ARRAY:
                    return (v.kind == StageValue::Kind::LIST && (v.count == listWidth(fd.type) || v.list.empty()))
                        || (fd.type == StageFieldType::FLOAT_ARRAY && v.kind == StageValue::Kind::NUMBERS);
                default: return true;   // 모르는 형식은 장이 가림
            }
        }

        /// 칸이 받는 값(영어). command 면 setField 의 꼴(배열 칸이 조각과 다름).
        String wanted(const StageFieldDesc& fd, bool command) {
            switch (fd.type) {
                case StageFieldType::BOOL: return "true or false";
                case StageFieldType::INT32: return "a whole number";
                case StageFieldType::UINT32: return "a whole number, 0 or more";
                case StageFieldType::FLOAT: return "a number";
                case StageFieldType::VEC2: return "an array of 2 numbers";
                case StageFieldType::VEC3: return "an array of 3 numbers";
                case StageFieldType::VEC4: return "an array of 4 numbers";
                case StageFieldType::QUAT: return "an array of 4 numbers (quaternion)";
                case StageFieldType::STRING: return "a string";
                case StageFieldType::ASSET: return "an asset path string";
                case StageFieldType::NODE_REF: return "a node reference string '@path'";
                case StageFieldType::ENUM: {
                    String out = "one of";
                    bool first = true;
                    for (const StageEnumName& e : fd.enumNames) {
                        out += first ? " '" : ", '";
                        out += e.name;
                        out += "'";
                        first = false;
                    }
                    return out;
                }
                default: break;
            }
            const uint8_t w = listWidth(fd.type);
            if (!w) { return "another kind of value"; }
            if (command) { return "{list:" + String::number(unsigned(w)) + ", values:[" + (w == 1 ? "a, b" : w == 2 ? "x0, y0, x1, y1" : "x0, y0, z0, w0") + ", ...]}"; }
            return w == 1 ? "an array of numbers" : "an array of arrays of " + String::number(unsigned(w)) + " numbers";
        }

        String numbersText(size_t n) { return n == 1 ? String("a number") : "an array of " + String::number(n) + " numbers"; }

        /// 받은 값(영어).
        String given(const StageValue& v) {
            switch (v.kind) {
                case StageValue::Kind::NUMBERS: return v.count == 1 ? String::number(v.numbers[0]) : numbersText(v.count);
                case StageValue::Kind::BOOL: return "true or false";
                case StageValue::Kind::STRING: return String("the string '") + v.text.cStr() + "'";
                case StageValue::Kind::REF: return String("the node reference '@") + v.text.cStr() + "'";
                case StageValue::Kind::LIST:
                    if (v.list.empty()) { return "an empty array"; }
                    return v.count <= 1 ? numbersText(v.list.size()) : "an array of arrays of " + String::number(unsigned(v.count)) + " numbers";
                default: return "null";
            }
        }

        String misfit(const StageRegistry::Part& part, const StageFieldDesc& fd, const StageValue& v, bool command) {
            return part.name + "." + fd.name.cStr() + " needs " + wanted(fd, command) + ", got " + given(v);
        }

        String fieldNames(const StageRegistry::Part& part) {
            String out;
            for (const StageFieldDesc& f : part.fields) {
                if (!out.empty()) { out += ", "; }
                out += f.name.cStr();
            }
            return out;
        }

        /// 조각의 부품·칸·값을 모두 맞춰 봅니다. 문제마다 한 토막(앞의 여섯까지), 없으면 빈 글. 읽히지 않는 조각도 빈 글(prepare 가 까닭을 냄).
        String problems(StringView fragment, const StageRegistry& registry) {
            StageRecord record;
            uint32_t line = 0;
            if (StageRecord::parse(fragment.data(), fragment.size(), &record, &line) != StageRecord::Result::OK) { return String(); }
            String out;
            size_t count = 0;
            auto add = [&](const String& one) {
                if (++count > 6) { return; }
                if (!out.empty()) { out += "; "; }
                out += one;
            };
            auto fieldsOf = [&](StringView type, const auto& fields) {
                const StageRegistry::Part* part = registry.find(type);
                if (!part) {
                    add("no part type '" + String(type) + "' (query.parts lists them)");
                    return;
                }
                for (const StageFieldRecord& f : fields) {
                    const StageFieldDesc* fd = nullptr;
                    for (const StageFieldDesc& c : part->fields) {
                        if (c.name == f.name) { fd = &c; }
                        for (const auto& old : c.oldNames) { if (old == f.name) { fd = &c; } }
                    }
                    if (!fd) { add("no field " + part->name + "." + f.name.cStr() + " (fields: " + fieldNames(*part) + ")"); }
                    else if (!fits(*fd, f.value)) { add(misfit(*part, *fd, f.value, false)); }
                }
            };
            for (const StageNodeRecord& n : record.nodes) {
                for (const StagePartRecord& p : n.parts) { fieldsOf(p.type, p.fields); }
                for (const StageOverrideRecord& o : n.overrides) { fieldsOf(o.type, o.fields); }
            }
            if (count > 6) { out += "; and " + String::number(count - 6) + " more"; }
            return out;
        }

        /// 놓으면서 버려진 것이 있으면 그 글(Stage::insert 바로 뒤에 부름).
        String dropped(const Stage& s) {
            if (!s.failures()) { return String(); }
            return String::number(s.failures()) + " problem(s) while placing, last: " + Stage::reasonName(s.lastReason())
                 + " - a part or value was dropped (missing asset, unknown '@path' or a value the part refused; see query.log)";
        }
    }

    String partNames(StageDoc& doc, uint64_t node) {
        const uint32_t at = doc.stage().findId(0, node);
        String out;
        if (at == Stage::NONE) { return out; }
        const Stage::NodeView v = doc.stage().nodeView(at);
        for (uint32_t k = 0; k < v.partCount; ++k) {
            if (!out.empty()) { out += ", "; }
            out += v.part(k)->name;
        }
        return out;
    }

    bool InsertCommand::check(const StageRegistry& registry) {
        if (removing) { return true; }
        why = problems(fragment, registry);
        return why.empty();
    }

    bool ReplaceCommand::check(const StageRegistry& registry) {
        why = problems(partToAdd.empty() ? after.clone() : "{\"stage\":1,\"nodes\":[{\"parts\":[" + partToAdd + "]}]}", registry);
        return why.empty();
    }

    bool GroupCommand::check(const StageRegistry& registry) {
        for (size_t i = 0; i < commands.size(); ++i) {
            if (commands[i]->check(registry)) { continue; }
            failedAt = i;
            why = commands[i]->why.clone();
            return false;
        }
        return true;
    }

    // ---------------------------------------------------------------- SetFieldCommand

    SetFieldCommand::SetFieldCommand(uint64_t n, String p, String f, StageValue b, StageValue a)
        : node(n), part(std::move(p)), field(std::move(f)), before(std::move(b)), after(std::move(a)) {}

    UniquePtr<SetFieldCommand> SetFieldCommand::reference(uint64_t n, String p, String f, uint64_t bs, uint64_t b, uint64_t as,
                                                                uint64_t a) {
        auto c = makeUnique<SetFieldCommand>(n, std::move(p), std::move(f), StageValue{}, StageValue{});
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
            why = "node not found (ids come from query.tree)";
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
                    why = "reference target node not found";
                    return false;
                }
                v.entity = s.nodeView(t).entity;
            }
        }
        // 꼴이 안 맞는 값은 장에 닿기 전에 막습니다(다시 놓는 칸은 안 맞는 값이면 그 칸을 버린 채 노드를 놓음 — 앱 요청 E24·E26)
        if (const StageRegistry::Part* desc = doc.registry().find(part)) {
            for (const StageFieldDesc& fd : desc->fields) {
                if (fd.name != field || fits(fd, v)) { continue; }
                why = misfit(*desc, fd, v, true);
                LOGWARN("[tool] setField:", why);
                return false;
            }
        }
        const bool ok = s.setField(at, part, field, v, doc.registry(), doc.assets());
        doc.assignIds();   // 애셋 칸은 노드를 다시 놓음(품은 안쪽 노드 번호)
        if (!ok) {
            LOGWARN("[tool] setField failed", part, field, "reason", unsigned(s.lastReason()));
            why = "setField " + part + "." + field + " failed: " + Stage::reasonName(s.lastReason())
                  + " (part and field names and value kinds come from query.node or query.parts)";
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

    String SetFieldCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "setField";
        j["node"] = hex;
        j["part"] = part.cStr();
        j["field"] = field.cStr();
        const char* names[2] = { "before", "after" };
        const StageValue* values[2] = { &before, &after };
        const uint64_t targets[2] = { beforeTarget, afterTarget };
        const uint64_t scopes[2] = { beforeScope, afterScope };
        for (int k = 0; k < 2; ++k) {
            const StageValue& v = *values[k];
            if (isReference) {
                // 대상: "범위/번호"(범위 0 이면 번호만), 빈 참조는 빈 글자
                String t;
                if (targets[k]) {
                    if (scopes[k]) {
                        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(scopes[k]));
                        t = String(hex) + "/";
                    }
                    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(targets[k]));
                    t += hex;
                }
                j[names[k]] = t.cStr();
            }
            else if (v.kind == StageValue::Kind::NUMBERS) {
                Json a = Json::array();
                for (uint8_t c = 0; c < v.count && c < 4; ++c) { a.pushBack(v.numbers[c]); }
                if (v.count == 1) { j[names[k]] = a.at(0); }
                else { j[names[k]] = std::move(a); }
            }
            else if (v.kind == StageValue::Kind::BOOL) { j[names[k]] = v.flag; }
            else if (v.kind == StageValue::Kind::STRING) { j[names[k]] = ((!v.text.empty() && v.text[0] == '@') ? "@" + v.text : v.text.clone()).cStr(); }
            else if (v.kind == StageValue::Kind::REF) { j[names[k]] = ("@" + v.text).cStr(); }
            else if (v.kind == StageValue::Kind::LIST) {
                // 배열 칸(spec-53): {"list": 너비, "values": [펼친 수]} — 수 배열과 헷갈리지 않게 객체로
                Json o = Json::object();
                o["list"] = int64_t(v.count);
                Json a = Json::array();
                for (const double x : v.list) { a.pushBack(x); }
                o["values"] = std::move(a);
                j[names[k]] = std::move(o);
            }
            else { j[names[k]] = nullptr; }
        }
        return j.dump();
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

    SetKeyCommand::SetKeyCommand(uint64_t n, String b, String a) : node(n), before(std::move(b)), after(std::move(a)) {}

    bool SetKeyCommand::apply(StageDoc& doc) {
        const uint32_t at = doc.stage().findId(0, node);
        if (at == Stage::NONE || !doc.stage().setKey(at, after)) {
            LOGWARN("[tool] key rejected (empty node, '/' or '@', or already used in the stage):", after);
            why = at == Stage::NONE ? String("node not found (ids come from query.tree)")
                                    : "key '" + after + "' rejected (empty, has '/' or '@', or already used next to it)";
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

    String SetKeyCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "setKey";
        j["node"] = hex;
        j["before"] = before.cStr();
        j["after"] = after.cStr();
        return j.dump();
    }

    // ---------------------------------------------------------------- InsertCommand

    UniquePtr<InsertCommand> InsertCommand::insert(uint64_t parent, uint32_t position, String fragment, uint64_t node) {
        auto c = makeUnique<InsertCommand>();
        c->parent = parent;
        c->position = position;
        c->fragment = std::move(fragment);
        c->node = node;
        return c;
    }

    UniquePtr<InsertCommand> InsertCommand::remove(uint64_t node) {
        auto c = makeUnique<InsertCommand>();
        c->removing = true;
        c->node = node;
        return c;
    }

    bool InsertCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        if (removing) {
            // 빼기: 자리(부모 번호·차례)와 조각·참조를 적어 둠
            const uint32_t at = s.findId(0, node);
            if (at == Stage::NONE) {
                why = "node not found (ids come from query.tree)";
                return false;
            }
            const Stage::NodeView v = s.nodeView(at);
            parent = v.parent == Stage::NONE ? 0 : s.nodeView(v.parent).id;
            position = 0;
            for (uint32_t i = 0; i < at; ++i) {
                const Stage::NodeView o = s.nodeView(i);
                if (o.parent == v.parent && o.editable()) { ++position; }
            }
            StageCut cut;
            if (!s.remove(at, doc.registry(), &cut)) {
                why = String("remove failed: ") + Stage::reasonName(s.lastReason()) + " (read-only node?)";
                return false;
            }
            fragment = std::move(cut.fragment);
            links = std::move(cut.links);
            return true;
        }
        StageRecord record;
        String error;
        if (!doc.parseBound(fragment, &record, &error)) {
            LOGERROR("[tool] insert: fragment", error);
            why = "insert: fragment " + error;
            return false;
        }
        const uint32_t p = parent ? s.findId(0, parent) : Stage::NONE;
        if (parent && p == Stage::NONE) {
            why = "parent node not found (ids come from query.tree, '' = top)";
            return false;
        }
        if (s.insert(p, position, record, doc.registry(), doc.assets(), &links) == Stage::NONE) {
            LOGERROR("[tool] insert failed, reason", unsigned(s.lastReason()));
            why = String("insert failed: ") + Stage::reasonName(s.lastReason()) + " (key already used next to it, or the parent is read-only?)";
            return false;
        }
        warning = dropped(s);
        doc.assignIds();
        return true;
    }

    bool InsertCommand::revert(StageDoc& doc) {
        removing = !removing;
        const bool ok = apply(doc);
        removing = !removing;
        return ok;
    }

    String InsertCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = removing ? "remove" : "insert";
        j["node"] = hex;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(parent));
        j["parent"] = parent ? hex : "";
        j["position"] = position;
        j["fragment"] = fragment.cStr();
        // 되살릴 참조(빼기에서 적은 것 — 저널의 거꾸로 줄이 바깥 참조까지 되살리게, T6). 번호 없는 대상(엔티티만)은 적지 못함
        if (!links.empty()) {
            Json list = Json::array();
            for (const StageLink& l : links) {
                if (l.targetId == 0 && !detail::EntityInternal::isEmpty(l.entity)) { continue; }
                char b[40];
                Json one = Json::object();
                if (l.sourceScope) { std::snprintf(b, sizeof(b), "%016llx/%016llx", static_cast<unsigned long long>(l.sourceScope), static_cast<unsigned long long>(l.sourceId)); }
                else { std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(l.sourceId)); }
                one["source"] = b;
                one["part"] = l.part.cStr();
                one["field"] = l.field.cStr();
                if (l.targetScope) { std::snprintf(b, sizeof(b), "%016llx/%016llx", static_cast<unsigned long long>(l.targetScope), static_cast<unsigned long long>(l.targetId)); }
                else if (l.targetId) { std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(l.targetId)); }
                else { b[0] = 0; }
                one["target"] = b;
                list.pushBack(std::move(one));
            }
            if (!list.empty()) { j["links"] = std::move(list); }
        }
        return j.dump();
    }

    // ---------------------------------------------------------------- MoveCommand

    MoveCommand::MoveCommand(uint64_t n, uint64_t fp, uint32_t fpos, uint64_t tp, uint32_t tpos)
        : node(n), fromParent(fp), toParent(tp), fromPosition(fpos), toPosition(tpos) {}

    bool MoveCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        const uint32_t p = toParent ? s.findId(0, toParent) : Stage::NONE;
        if (at == Stage::NONE || (toParent && p == Stage::NONE)) {
            why = at == Stage::NONE ? "node not found (ids come from query.tree)" : "toParent node not found (ids come from query.tree, '' = top)";
            return false;
        }
        if (s.move(at, p, toPosition, doc.registry(), doc.assets()) == Stage::NONE) {
            LOGWARN("[tool] move failed (under itself or not editable), reason", unsigned(s.lastReason()));
            why = String("move failed: ") + Stage::reasonName(s.lastReason()) + " (under itself, or not editable)";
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

    String MoveCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        j["cmd"] = "move";
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["node"] = hex;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(fromParent));
        j["fromParent"] = fromParent ? hex : "";
        j["fromPosition"] = fromPosition;
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(toParent));
        j["toParent"] = toParent ? hex : "";
        j["toPosition"] = toPosition;
        return j.dump();
    }

    // ---------------------------------------------------------------- ReplaceCommand

    ReplaceCommand::ReplaceCommand(uint64_t n, String w, String b, String a)
        : node(n), what(std::move(w)), before(std::move(b)), after(std::move(a)) {}

    bool ReplaceCommand::apply(StageDoc& doc) {
        Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) {
            why = "node not found (ids come from query.tree)";
            return false;
        }
        StageRecord record;
        String error;
        if (!doc.parseBound(after, &record, &error)) {
            LOGERROR("[tool] replace: fragment", error);
            why = "replace: fragment " + error;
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
        if (!s.remove(at, doc.registry(), &cut)) {
            why = String("replace failed: ") + Stage::reasonName(s.lastReason()) + " (read-only node?)";
            return false;
        }
        if (s.insert(parentSlot, position, record, doc.registry(), doc.assets(), &cut.links) == Stage::NONE) {
            LOGERROR("[tool] replace failed, reason", unsigned(s.lastReason()), "- restoring");
            why = String("replace failed: ") + Stage::reasonName(s.lastReason());
            StageRecord old;
            if (doc.parseBound(cut.fragment, &old, &error)) { s.insert(parentSlot, position, old, doc.registry(), doc.assets(), &cut.links); }
            doc.assignIds();
            return false;
        }
        warning = dropped(s);
        doc.assignIds();
        return true;
    }

    bool ReplaceCommand::revert(StageDoc& doc) {
        std::swap(before, after);
        const bool ok = apply(doc);
        std::swap(before, after);
        return ok;
    }

    String ReplaceCommand::toJson() const {
        Json j = Json::object();
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(node));
        j["cmd"] = "replace";
        j["node"] = hex;
        j["what"] = what.cStr();
        j["before"] = before.cStr();
        j["after"] = after.cStr();
        return j.dump();
    }

    // ---------------------------------------------------------------- GroupCommand

    bool GroupCommand::apply(StageDoc& doc) {
        warning = String();
        for (size_t i = 0; i < commands.size(); ++i) {
            if (commands[i]->prepare(doc) && commands[i]->apply(doc)) {
                if (!commands[i]->warning.empty()) {
                    if (!warning.empty()) { warning += "; "; }
                    warning += "command " + String::number(i) + ": " + commands[i]->warning;
                }
                continue;
            }
            // 중간 실패: 앞의 것을 거꾸로 되돌림(묶음은 전부 아니면 없음 — 축 12-2)
            failedAt = i;
            why = commands[i]->why.clone();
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

    String GroupCommand::toJson() const {
        Json j = Json::object();
        j["cmd"] = "group";
        j["what"] = what.cStr();
        j["commands"] = Json::array();
        for (const UniquePtr<Command>& c : commands) {
            const String one = c->toJson();
            j["commands"].pushBack(Json::parse(one.data(), one.size()));
        }
        return j.dump();
    }

    // ---------------------------------------------------------------- prepare(외부 명령의 빠진 전 값, T7)

    bool SetFieldCommand::prepare(StageDoc& doc) {
        if (hasBefore && !afterByPath) { return true; }
        const Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) {
            LOGWARN("[tool] setField: node not found", node);
            why = "node not found (ids come from query.tree)";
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
                    why = "reference target '@" + afterPath + "' not found (or has no id)";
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
                why = "the node has no field " + part + "." + field + " (parts of this node: " + partNames(doc, node) + ")";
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
        if (at == Stage::NONE) {
            why = "node not found (ids come from query.tree)";
            return false;
        }
        before = String(doc.stage().nodeView(at).key);
        hasBefore = true;
        return true;
    }

    bool InsertCommand::prepare(StageDoc& doc) {
        if (removing) { return true; }
        // 뿌리 하나인 조각인지 보고, 뿌리 번호가 없으면 node(없으면 새 번호)를 조각에 씀. 뿌리 번호와 node 가 다르면 틀림
        StageRecord record;
        uint32_t line = 0;
        const StageRecord::Result parsed = StageRecord::parse(fragment.data(), fragment.size(), &record, &line);
        if (parsed != StageRecord::Result::OK) {
            LOGWARN("[tool] insert: fragment does not parse");
            // 까닭 + 흔한 실수의 바른 꼴(앱 요청 E18 — 작은 모델이 query.parts 답을 따라 {type, fields:{…}} 로 씀)
            why = String("insert: fragment does not parse: ") + StageRecord::resultName(parsed);
            if (line) { why += " at line " + String::number(line); }
            if (parsed == StageRecord::Result::BAD_VALUE) {
                why += ". Field values are a number, [numbers], [[numbers], ...] (vec arrays), bool or string, written straight on the part object: "
                       "{type:'Shape', color:[1,0,0,1]} - no 'fields' object";
            }
            else if (parsed == StageRecord::Result::UNKNOWN_MEMBER) {
                why += ". The fragment top has only 'stage' and 'nodes'; part fields go on the part object, not on the node";
            }
            else if (parsed == StageRecord::Result::BAD_PART) {
                why += ". A part is an object with a non-empty 'type': {type:'Transform2D', position:[0,0]}";
            }
            else if (parsed == StageRecord::Result::NOT_OBJECT || parsed == StageRecord::Result::NO_VERSION) {
                why += ". The fragment is {stage:1, nodes:[{key, parts:[...], children?:[...]}]}";
            }
            return false;
        }
        uint32_t roots = 0;
        for (const StageNodeRecord& n : record.nodes) { roots += n.parent < 0 ? 1u : 0u; }
        if (roots != 1) {
            LOGWARN("[tool] insert: the fragment needs exactly one root node, got", roots);
            why = "insert: the fragment needs exactly one root node in 'nodes', got " + String::number(roots) + " (use one insert per node, or children)";
            return false;
        }
        // 번호 없는 노드마다 번호를 조각에 적습니다. 자식을 비워 두면 놓을 때마다 새 번호가 되어, 저널을 다시 할 때 뒤 명령이 못 찾음(E23)
        bool numbered = false;
        for (size_t i = 0; i < record.nodes.size(); ++i) {
            if (record.nodes[i].id) { continue; }
            record.nodes[i].id = i == 0 && node ? node : doc.freshId();
            numbered = true;
        }
        if (numbered) { fragment = record.write(); }
        if (node && record.nodes[0].id != node) {
            LOGWARN("[tool] insert: node differs from the fragment root id", node, record.nodes[0].id);
            why = "insert: 'node' differs from the fragment root id (leave both out for a fresh id)";
            return false;
        }
        if (doc.stage().findId(0, record.nodes[0].id) != Stage::NONE) {
            LOGWARN("[tool] insert: the id is already in the stage", record.nodes[0].id);
            why = "insert: the root id is already in the stage (leave 'id' out for a fresh one)";
            return false;
        }
        // 겹친 자식 번호도 놓은 뒤 새로 매겨져 저널과 어긋남
        for (size_t i = 1; i < record.nodes.size(); ++i) {
            bool used = doc.stage().findId(0, record.nodes[i].id) != Stage::NONE;
            for (size_t k = 0; k < i && !used; ++k) { used = record.nodes[k].id == record.nodes[i].id; }
            if (!used) { continue; }
            LOGWARN("[tool] insert: a child id is already used", record.nodes[i].id);
            why = "insert: a child id is already used (leave 'id' out for fresh ones)";
            return false;
        }
        node = record.nodes[0].id;
        return true;
    }

    bool MoveCommand::prepare(StageDoc& doc) {
        if (hasFrom) { return true; }
        const Stage& s = doc.stage();
        const uint32_t at = s.findId(0, node);
        if (at == Stage::NONE) {
            why = "node not found (ids come from query.tree)";
            return false;
        }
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
        if (partToAdd.empty()) {
            // 외부 replace 의 번호 없는 노드도 조각에 번호를 적음(뿌리 = 바꾸는 노드 그대로 — insert 와 같은 까닭, E23). 안 읽히면 apply 가 까닭을 냄
            StageRecord record;
            uint32_t line = 0;
            if (StageRecord::parse(after.data(), after.size(), &record, &line) == StageRecord::Result::OK) {
                bool numbered = false;
                for (size_t i = 0; i < record.nodes.size(); ++i) {
                    if (record.nodes[i].id) { continue; }
                    record.nodes[i].id = i == 0 ? node : doc.freshId();
                    numbered = true;
                }
                if (numbered) { after = record.write(); }
            }
        }
        if (hasBefore && partToAdd.empty()) { return true; }
        const uint32_t at = doc.stage().findId(0, node);
        if (at == Stage::NONE) {
            why = "node not found (ids come from query.tree)";
            return false;
        }
        before = doc.stage().write(doc.registry(), at);
        if (before.empty()) {
            why = "replace: the node cannot be written (read-only?)";
            return false;
        }
        hasBefore = true;
        if (!partToAdd.empty()) {
            // addPart(E19): 지금 갈래의 뿌리 부품 목록 끝에 더함
            Json frag = Json::parse(before.data(), before.size(), true);
            const Json part = Json::parse(partToAdd.data(), partToAdd.size());
            if (frag.isDiscarded() || !frag.contains("nodes") || !frag["nodes"].isArray() || frag["nodes"].size() == 0 || part.isDiscarded()) {
                why = "addPart: could not read the node";
                return false;
            }
            Json& root = frag["nodes"].at(0);
            if (!root.contains("parts")) { root["parts"] = Json::array(); }
            for (size_t i = 0; i < root["parts"].size(); ++i) {
                if (root["parts"].at(i).isObject() && root["parts"].at(i).contains("type") && root["parts"].at(i)["type"] == part["type"]) {
                    why = String("addPart: the node already has ") + part["type"].asString() + " (use setField to change it)";
                    return false;
                }
            }
            root["parts"].pushBack(part);
            after = frag.dump();
            partToAdd = String();
        }
        return true;
    }

    // ---------------------------------------------------------------- reverseJson(T6 — 저널의 거꾸로 줄)

    String Command::reverseJson() const {
        if (const auto* g = dynamic_cast<const GroupCommand*>(this)) {
            // 묶음: 거꾸로 하는 명령들을 거꾸로 차례로
            Json out = Json::object();
            out["cmd"] = "group";
            out["what"] = g->what.cStr();
            out["commands"] = Json::array();
            for (size_t i = g->commands.size(); i-- > 0;) {
                const String one = g->commands[i]->reverseJson();
                out["commands"].pushBack(Json::parse(one.data(), one.size()));
            }
            return out.dump();
        }
        const String line = toJson();
        Json j = Json::parse(line.data(), line.size());
        auto swap = [&j](const char* a, const char* b) {
            Json t = j[a];
            j[a] = j[b];
            j[b] = std::move(t);
        };
        const String cmd = j["cmd"].asString();
        if (cmd == "insert") { j["cmd"] = "remove"; }
        else if (cmd == "remove") { j["cmd"] = "insert"; }
        else if (cmd == "move") {
            swap("fromParent", "toParent");
            swap("fromPosition", "toPosition");
        }
        else { swap("before", "after"); }   // setField·setKey·replace
        return j.dump();
    }

    // ---------------------------------------------------------------- fromJson(T7 — toJson 꼴 그대로)

    UniquePtr<Command> Command::fromJson(const String& line, const StageRegistry& registry, String* error) {
        const Json j = Json::parse(line.data(), line.size(), true);
        if (j.isDiscarded()) {
            *error = "command is not JSON";
            return nullptr;
        }
        return fromJson(j, registry, error);
    }

    UniquePtr<Command> Command::fromJson(const Json& j, const StageRegistry& registry, String* error) {
        if (!j.isObject() || !j.contains("cmd") || !j["cmd"].isString()) {
            *error = "command needs \"cmd\"";
            return nullptr;
        }
        const String cmd = j["cmd"].asString();
        // 노드 번호: 소문자·대문자 16진 1~16 자(빈 글자는 empty 가 참일 때만 0)
        auto hexId = [&](const char* name, bool required, bool empty, uint64_t* out) {
            *out = 0;
            if (!j.contains(name)) {
                if (required) { *error = cmd + ": missing \"" + name + "\""; }
                return !required;
            }
            if (!j[name].isString()) {
                *error = cmd + ": \"" + name + "\" must be a hex string";
                return false;
            }
            const String t = j[name].asString();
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
        auto text = [&](const char* name, bool required, String* out) {
            if (!j.contains(name)) {
                if (required) { *error = cmd + ": missing \"" + name + "\""; }
                return !required;
            }
            if (!j[name].isString()) {
                *error = cmd + ": \"" + name + "\" must be a string";
                return false;
            }
            *out = j[name].asString();
            return true;
        };
        // 조각: 글자(장 파일 글) 또는 그 JSON 객체
        auto fragment = [&](const char* name, bool required, String* out) {
            if (j.contains(name) && j[name].isObject()) {
                *out = j[name].dump();
                return true;
            }
            return text(name, required, out);
        };
        auto position = [&](const char* name, uint32_t* out) {
            *out = 0xFFFFFFFFu;
            if (!j.contains(name)) { return true; }
            if (!j[name].isUnsigned() && !(j[name].isInteger() && j[name].asInt64() >= 0)) {
                *error = cmd + ": \"" + name + "\" must be a non-negative integer";
                return false;
            }
            const uint64_t v = j[name].asUint64();
            *out = v > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(v);
            return true;
        };
        uint64_t node = 0;
        if (cmd == "setField") {
            String part, field;
            if (!hexId("node", true, false, &node) || !text("part", true, &part) || !text("field", true, &field)) { return nullptr; }
            const StageRegistry::Part* p = registry.find(part);
            const StageFieldDesc* desc = nullptr;
            for (size_t i = 0; p && i < p->fields.size() && !desc; ++i) {
                if (p->fields[i].name == field) { desc = &p->fields[i]; }
            }
            if (!desc) {
                *error = "setField: no field " + part + "." + field;
                if (p) { *error += " (fields: " + fieldNames(*p) + ")"; }
                else { *error += " ('part' is a part type name)"; }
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
                String path;
                const char* names[2] = { "before", "after" };
                for (int k = 0; k < 2; ++k) {
                    if (!j.contains(names[k])) { continue; }
                    if (!j[names[k]].isString()) {
                        *error = String("setField: reference \"") + names[k] + "\" must be a string";
                        return nullptr;
                    }
                    const String t = j[names[k]].asString();
                    if (k == 1 && !t.empty() && t[0] == '@') {
                        byPath = true;
                        path = t.substr(1);
                        continue;
                    }
                    const size_t slash = t.find('/');
                    const String parts[2] = { slash == String::NPOS ? String() : t.substr(0, slash),
                                                   slash == String::NPOS ? t.clone() : t.substr(slash + 1) };
                    for (int q = 0; q < 2; ++q) {
                        if (parts[q].empty() && (q == 0 || slash == String::NPOS)) { continue; }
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
                auto c = SetFieldCommand::reference(node, std::move(part), std::move(field), ids[0][0], ids[0][1], ids[1][0], ids[1][1]);
                c->hasBefore = j.contains("before");
                c->afterByPath = byPath;
                c->afterPath = std::move(path);
                return c;
            }
            // 값: 수·수 배열(1~4)·불·글자("@@…" = '@' 로 시작하는 글자, "@…" = REF)·null
            StageValue values[2];
            const char* names[2] = { "before", "after" };
            for (int k = 0; k < 2; ++k) {
                if (!j.contains(names[k])) { continue; }
                const Json& v = j[names[k]];
                StageValue& out = values[k];
                if (v.isNumber()) {
                    out.kind = StageValue::Kind::NUMBERS;
                    out.count = 1;
                    out.numbers[0] = v.asDouble();
                }
                else if (v.isArray()) {
                    if (v.empty() || v.size() > 4) {
                        *error = String("setField: \"") + names[k] + "\": " + part + "." + field + " needs " + wanted(*desc, true) + ", got an array of " + String::number(v.size());
                        return nullptr;
                    }
                    out.kind = StageValue::Kind::NUMBERS;
                    out.count = uint8_t(v.size());
                    for (size_t i = 0; i < v.size(); ++i) {
                        if (!v.at(i).isNumber()) {
                            *error = String("setField: \"") + names[k] + "\": " + part + "." + field + " needs " + wanted(*desc, true) + ", got an array with something else in it";
                            return nullptr;
                        }
                        out.numbers[i] = v.at(i).asDouble();
                    }
                }
                else if (v.isBool()) {
                    out.kind = StageValue::Kind::BOOL;
                    out.flag = v.asBool();
                }
                else if (v.isObject() && v.contains("list") && v.contains("values") && v["list"].isNumber() && v["values"].isArray()) {
                    // 배열 칸 값(위 write 의 꼴): 너비 0~4, 수 개수가 너비의 배수(너비 0 이면 빈 것)
                    const double width = v["list"].asDouble();
                    const Json& a = v["values"];
                    if (!(width == 0 || width == 1 || width == 2 || width == 3 || width == 4) || (width == 0 && !a.empty()) ||
                        (width > 0 && (a.empty() || a.size() % size_t(width) != 0))) {
                        *error = String("setField: \"") + names[k] + "\" has a bad list";
                        return nullptr;
                    }
                    out.kind = StageValue::Kind::LIST;
                    out.count = uint8_t(width);
                    for (size_t i = 0; i < a.size(); ++i) {
                        if (!a.at(i).isNumber()) {
                            *error = String("setField: \"") + names[k] + "\" needs numbers";
                            return nullptr;
                        }
                        out.list.pushBack(a.at(i).asDouble());
                    }
                }
                else if (v.isString()) {
                    const String t = v.asString();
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
                else if (!v.isNull()) {
                    *error = String("setField: \"") + names[k] + "\": " + part + "." + field + " needs " + wanted(*desc, true) + ", got an object";
                    return nullptr;
                }
            }
            auto c = makeUnique<SetFieldCommand>(node, std::move(part), std::move(field), values[0], values[1]);
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "setKey") {
            String before, after;
            if (!hexId("node", true, false, &node) || !text("before", false, &before) || !text("after", true, &after)) { return nullptr; }
            auto c = makeUnique<SetKeyCommand>(node, std::move(before), std::move(after));
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "addNode") {
            // E19: 조각 {stage:1, nodes:[{key?, parts, children?}]} 을 만들어 insert 로(새 번호)
            uint64_t parent = 0;
            uint32_t pos = 0;
            String key;
            if (!hexId("parent", false, true, &parent) || !position("position", &pos) || !text("key", false, &key)) { return nullptr; }
            if (!j.contains("parts") || !j["parts"].isArray()) {
                *error = "addNode: \"parts\" must be an array of part objects like {type:'Transform2D', position:[0,0]}";
                return nullptr;
            }
            if (j.contains("children") && !j["children"].isArray()) {
                *error = "addNode: \"children\" must be an array of nodes {key?, parts, children?}";
                return nullptr;
            }
            Json n = Json::object();
            if (!key.empty()) { n["key"] = key.cStr(); }
            n["parts"] = j["parts"];
            if (j.contains("children")) { n["children"] = j["children"]; }
            Json frag = Json::object();
            frag["stage"] = 1;
            frag["nodes"] = Json::array({ std::move(n) });
            return InsertCommand::insert(parent, pos, String(frag.dump()), 0);
        }
        if (cmd == "addPart") {
            // E19: 지금 갈래에 부품 하나를 더한 replace(prepare 가 before·after 를 채움)
            if (!hexId("node", true, false, &node)) { return nullptr; }
            if (!j.contains("part") || !j["part"].isObject() || !j["part"].contains("type") || !j["part"]["type"].isString()
                || j["part"]["type"].asString()[0] == '\0') {
                *error = "addPart: \"part\" must be a part object like {type:'Shape', color:[1,0,0,1]}";
                return nullptr;
            }
            auto c = makeUnique<ReplaceCommand>(node, String("addPart ") + j["part"]["type"].asString(), String(), String());
            c->hasBefore = false;
            c->partToAdd = String(j["part"].dump());
            return c;
        }
        if (cmd == "insert") {
            uint64_t parent = 0;
            uint32_t pos = 0;
            String frag;
            if (!hexId("node", false, true, &node) || !hexId("parent", false, true, &parent) || !position("position", &pos) || !fragment("fragment", true, &frag)) {
                return nullptr;
            }
            auto c = InsertCommand::insert(parent, pos, std::move(frag), node);
            // 되살릴 참조(저널의 거꾸로 줄 — 빼기를 되돌린 넣기): {"source":"[범위/]번호","part","field","target":"[범위/]번호" 또는 ""}
            if (j.contains("links")) {
                const Json& list = j["links"];
                if (!list.isArray()) {
                    *error = "insert: \"links\" must be an array";
                    return nullptr;
                }
                auto scoped = [&](const Json& v, uint64_t* scope, uint64_t* id) {
                    *scope = *id = 0;
                    if (!v.isString()) { return false; }
                    const String t = v.asString();
                    uint64_t acc = 0;
                    size_t digits = 0;
                    for (char ch : t) {
                        if (ch == '/') {
                            if (*scope || !digits) { return false; }
                            *scope = acc;
                            acc = 0;
                            digits = 0;
                            continue;
                        }
                        const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
                        if (d < 0 || ++digits > 16) { return false; }
                        acc = (acc << 4) | uint64_t(d);
                    }
                    *id = acc;
                    return true;
                };
                for (size_t i = 0; i < list.size(); ++i) {
                    const Json& o = list.at(i);
                    StageLink l;
                    if (!o.isObject() || !scoped(o["source"], &l.sourceScope, &l.sourceId) || !l.sourceId || !o["part"].isString() || !o["field"].isString()
                        || !scoped(o["target"], &l.targetScope, &l.targetId)) {
                        *error = "insert: bad \"links\"";
                        return nullptr;
                    }
                    l.part = o["part"].asString();
                    l.field = o["field"].asString();
                    c->links.pushBack(std::move(l));
                }
            }
            return c;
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
            auto c = makeUnique<MoveCommand>(node, fromParent, fromPos, toParent, toPos);
            c->hasFrom = j.contains("fromParent") && j.contains("fromPosition");
            return c;
        }
        if (cmd == "replace") {
            String what = "replace", before, after;
            if (!hexId("node", true, false, &node) || !text("what", false, &what) || !fragment("before", false, &before) || !fragment("after", true, &after)) {
                return nullptr;
            }
            auto c = makeUnique<ReplaceCommand>(node, std::move(what), std::move(before), std::move(after));
            c->hasBefore = j.contains("before");
            return c;
        }
        if (cmd == "group") {
            String what = "group";
            if (!text("what", false, &what)) { return nullptr; }
            if (!j.contains("commands") || !j["commands"].isArray()) {
                *error = "group: \"commands\" must be an array";
                return nullptr;
            }
            auto g = makeUnique<GroupCommand>(std::move(what));
            const Json& list = j["commands"];
            for (size_t i = 0; i < list.size(); ++i) {
                UniquePtr<Command> one = fromJson(list.at(i), registry, error);
                if (!one) { return nullptr; }
                g->commands.pushBack(std::move(one));
            }
            return g;
        }
        *error = "unknown cmd " + cmd;
        return nullptr;
    }

    // ---------------------------------------------------------------- History

    void History::push(UniquePtr<Command> command, bool mergeable, CommandSource source) {
        if (!command) { return; }
        // 저널에 적은 칸에는 합치지 않음(적은 줄과 달라짐 — T6)
        if (mergeable && open_ && at_ > journaled_ && at_ == list_.size() && sources_[at_ - 1] == source && list_[at_ - 1]->merge(*command)) {
            if (saved_ == at_) { saved_ = LOST; }   // 저장한 뒤의 명령에 합침: 저장한 것과 다름
            return;
        }
        if (at_ < list_.size()) {
            // 저널에 적은 칸을 버림: 그 거꾸로 줄을 미리 적어 둠(저널 끝 → 지금 자리, 다음 저장이 붙임 — T6 P2)
            for (size_t k = journaled_; k > at_; --k) { unjournaled_.pushBack(withFrom(list_[k - 1]->reverseJson(), sources_[k - 1])); }
            if (journaled_ > at_) { journaled_ = at_; }
            list_.erase(list_.begin() + ptrdiff_t(at_), list_.end());
            sources_.resize(at_);
            if (saved_ != LOST && saved_ > at_) { saved_ = LOST; }
            while (!boundaries_.empty() && boundaries_.back() > at_) { boundaries_.popBack(); }
        }
        list_.pushBack(std::move(command));
        sources_.pushBack(source);
        ++at_;
        open_ = mergeable;
    }

    void History::markBoundary() {
        if (boundaries_.empty() || boundaries_.back() != at_) { boundaries_.pushBack(at_); }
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

    String History::withFrom(String line, CommandSource source) {
        // toJson 은 객체 한 줄: 끝 '}' 앞에 출처 칸
        static const char* const names[3] = { "human", "cli", "mcp" };
        if (!line.empty() && line[line.size() - 1] == '}') {
            const bool emptyObject = line.size() == 2;
            line.resize(line.size() - 1);
            line += String(emptyObject ? "" : ",") + "\"from\":\"" + names[uint8_t(source) < 3 ? uint8_t(source) : 0] + "\"}";
        }
        return line;
    }

    Array<String> History::journalLines() const {
        Array<String> out;
        for (const String& l : unjournaled_) { out.pushBack(l.clone()); }
        for (size_t k = journaled_; k > at_; --k) { out.pushBack(withFrom(list_[k - 1]->reverseJson(), sources_[k - 1])); }
        for (size_t k = journaled_; k < at_; ++k) { out.pushBack(withFrom(list_[k]->toJson(), sources_[k])); }
        return out;
    }

    void History::clear() noexcept {
        journaled_ = 0;
        unjournaled_.clear();
        list_.clear();
        sources_.clear();
        boundaries_.clear();
        at_ = 0;
        saved_ = 0;
        open_ = false;
    }
}
