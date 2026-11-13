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
        for (const std::unique_ptr<Command>& c : commands) {
            if (!c->apply(doc)) { return false; }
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

    // ---------------------------------------------------------------- History

    void History::push(std::unique_ptr<Command> command, bool mergeable) {
        if (!command) { return; }
        if (mergeable && open_ && at_ > 0 && at_ == list_.size() && list_[at_ - 1]->merge(*command)) {
            if (saved_ == at_) { saved_ = LOST; }   // 저장한 뒤의 명령에 합침: 저장한 것과 다름
            return;
        }
        if (at_ < list_.size()) {
            list_.erase(list_.begin() + ptrdiff_t(at_), list_.end());
            if (saved_ != LOST && saved_ > at_) { saved_ = LOST; }
        }
        list_.push_back(std::move(command));
        ++at_;
        open_ = mergeable;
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
        at_ = 0;
        saved_ = 0;
        open_ = false;
    }
}
