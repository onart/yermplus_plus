#include "yr_tool_request.h"
#include "yr_tool_journal.h"
#include "yr_tool_stage.h"

#include "../../src/core/yr_log.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

#include "../../src/core/yr_hash_map.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_algorithm.h"

namespace yr::tool {

    namespace {
        namespace fs = std::filesystem;
    }

    // ---------------------------------------------------------------- Reply·Request

    Reply Reply::success(Json id, Json result) {
        Reply r;
        r.id = std::move(id);
        r.result = std::move(result);
        return r;
    }

    Reply Reply::failure(Json id, RequestError error, String message) {
        Reply r;
        r.id = std::move(id);
        r.ok = false;
        r.error = error;
        r.message = std::move(message);
        return r;
    }

    const char* Reply::codeName(RequestError e) {
        switch (e) {
            case RequestError::NONE: return "none";
            case RequestError::BAD_REQUEST: return "bad_request";
            case RequestError::UNKNOWN_OP: return "unknown_op";
            case RequestError::BAD_ARGS: return "bad_args";
            case RequestError::NOT_FOUND: return "not_found";
            case RequestError::NO_STAGE: return "no_stage";
            case RequestError::COMMAND_FAILED: return "command_failed";
            case RequestError::OUTSIDE_PROJECT: return "outside_project";
            case RequestError::HUMAN_EDITING: return "human_editing";
            case RequestError::IO_ERROR: return "io_error";
            case RequestError::STAGE_OPEN: return "stage_open";
        }
        return "unknown";
    }

    String Reply::toJson() const {
        Json j = Json::object();
        j["id"] = id;
        j["ok"] = ok;
        if (ok) { j["result"] = result.isNull() ? Json::object() : result; }
        else { j["error"] = Json{ { "code", codeName(error) }, { "message", message.cStr() } }; }
        return j.dump();
    }

    bool Request::parse(StringView line, CommandSource source, Request* out, Reply* error) {
        *out = Request();
        out->source = source;
        const Json j = Json::parse(line.data(), line.size(), true);
        if (j.isDiscarded() || !j.isObject()) {
            *error = Reply::failure(nullptr, RequestError::BAD_REQUEST, "request is not a JSON object");
            return false;
        }
        if (j.contains("id")) { out->id = j["id"]; }
        if (!j.contains("op") || !j["op"].isString() || j["op"].asString()[0] == '\0') {
            *error = Reply::failure(out->id, RequestError::BAD_REQUEST, "request needs \"op\" (a string)");
            return false;
        }
        out->op = j["op"].asString();
        out->args = Json::object();
        if (j.contains("args")) {
            if (!j["args"].isObject()) {
                *error = Reply::failure(out->id, RequestError::BAD_REQUEST, "\"args\" must be an object");
                return false;
            }
            out->args = j["args"];
        }
        if (j.contains("from") && j["from"].isString()) {
            const String f = j["from"].asString();
            if (f == "mcp") { out->source = CommandSource::MCP; }
            else if (f == "cli") { out->source = CommandSource::CLI; }
        }
        return true;
    }

    bool Request::waitsForHuman() const {
        return op == "command.apply" || op == "op.undo" || op == "op.redo" || op == "op.open" || op == "op.new" || op == "op.save" || op == "op.consolidate" || op == "notify.changed"
            || op == "op.reload" || op == "op.drag2d" || op == "op.export";
    }

    // ---------------------------------------------------------------- ProjectPaths

    void ProjectPaths::setRoot(const String& folder) { root_ = folder.clone(); }

    bool ProjectPaths::inside(const String& path, const String& base, String* out) const {
        if (root_.empty() || path.empty()) { return false; }
        fs::path p = fs::u8path(path.cStr());
        if (p.is_relative()) { p = fs::u8path((base.empty() ? root_ : base).cStr()) / p; }
        std::error_code ec;
        // 있는 앞부분은 심볼릭 링크·정션을 풀고, 없는 뒷부분은 글자로 정규화(.. 포함)
        const fs::path c = fs::weakly_canonical(p, ec);
        if (ec) { return false; }
        const fs::path r = fs::weakly_canonical(fs::u8path(root_.cStr()), ec);
        if (ec) { return false; }
        auto ci = c.begin();
        for (auto ri = r.begin(); ri != r.end(); ++ri) {
            if (ri->empty()) { continue; }   // 끝 구분자
            if (ci == c.end()) { return false; }
            std::wstring a = ri->wstring(), b = ci->wstring();
            if (a.size() != b.size()) { return false; }
            for (size_t i = 0; i < a.size(); ++i) {
                if (std::towlower(a[i]) != std::towlower(b[i])) { return false; }
            }
            ++ci;
        }
        *out = String(c.u8string().c_str());
        return true;
    }

    // ---------------------------------------------------------------- RequestQueue

    void RequestQueue::push(uint64_t client, String line, CommandSource source) {
        items_.push(Item{ client, std::move(line), source, TimePoint::now() });
    }

    void RequestQueue::drain(Array<Item>* out) {
        items_.drain(out);
    }

    bool RequestQueue::empty() const {
        return items_.empty();
    }

    // ---------------------------------------------------------------- Requests

    const char* Requests::sourceName(CommandSource s) {
        return s == CommandSource::CLI ? "cli" : s == CommandSource::MCP ? "mcp" : "human";
    }

    void Requests::submit(String line, CommandSource source, TimePoint arrived, Done done) {
        Waiting w;
        w.parsed = Request::parse(line, source, &w.request, &w.parseError);
        w.arrived = arrived;
        w.done = std::move(done);
        waiting_.pushBack(std::move(w));
    }

    void Requests::pump(TimePoint now) {
        auto hex = [](uint64_t v) {
            char b[17];
            std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(v));
            return String(b);
        };
        // 16진 번호(1~16 자). 틀리면 false
        auto parseHex = [](const Json& v, uint64_t* out) {
            if (!v.isString()) { return false; }
            const String t = v.asString();
            if (t.empty() || t.size() > 16) { return false; }
            uint64_t x = 0;
            for (char c : t) {
                const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) { return false; }
                x = (x << 4) | uint64_t(d);
            }
            *out = x;
            return true;
        };
        // 칸 값 → JSON(장 파일 꼴: 수·수 배열·불·글자, 참조 "@경로")
        auto valueJson = [](const StageValue& v) -> Json {
            if (v.kind == StageValue::Kind::NUMBERS) {
                if (v.count == 1) { return v.numbers[0]; }
                Json a = Json::array();
                for (uint8_t c = 0; c < v.count && c < 4; ++c) { a.pushBack(v.numbers[c]); }
                return a;
            }
            if (v.kind == StageValue::Kind::BOOL) { return v.flag; }
            if (v.kind == StageValue::Kind::STRING) { return ((!v.text.empty() && v.text[0] == '@') ? "@" + v.text : v.text.clone()).cStr(); }
            if (v.kind == StageValue::Kind::REF || v.kind == StageValue::Kind::ENTITY) { return ("@" + v.text).cStr(); }
            if (v.kind == StageValue::Kind::LIST) {
                // 배열 칸(spec-53): 명령의 setField 와 같은 {"list": 너비, "values": [펼친 수]}
                Json o = Json::object();
                o["list"] = int64_t(v.count);
                Json a = Json::array();
                for (const double x : v.list) { a.pushBack(x); }
                o["values"] = std::move(a);
                return o;
            }
            return nullptr;
        };
        const char* typeNames[] = { "bool", "int32", "uint32", "float", "vec2", "vec3", "vec4", "quat", "string", "enum", "node_ref", "asset",
                                    "float_array", "vec2_array", "vec4_array" };
        const char* hintNames[] = { "default", "slider", "input", "check", "dropdown", "text", "trigger", "color", "angle" };
        auto fieldJson = [&](const StageFieldDesc& f) {
            Json d = Json::object();
            d["name"] = f.name.cStr();
            d["type"] = size_t(f.type) < sizeof(typeNames) / sizeof(typeNames[0]) ? typeNames[size_t(f.type)] : "unknown";
            if (f.type == StageFieldType::ENUM) {
                Json e = Json::array();
                for (const StageEnumName& n : f.enumNames) { e.pushBack(n.name); }
                d["enum"] = std::move(e);
            }
            if (f.hint.kind != UiHintKind::DEFAULT) {
                Json h = Json::object();
                h["kind"] = size_t(f.hint.kind) < sizeof(hintNames) / sizeof(hintNames[0]) ? hintNames[size_t(f.hint.kind)] : "unknown";
                if (f.hint.kind == UiHintKind::SLIDER) {
                    h["min"] = f.hint.min;
                    h["max"] = f.hint.max;
                    h["step"] = f.hint.step;
                }
                d["hint"] = std::move(h);
            }
            return d;
        };
        // 노드 하나({"id", "scope"?} 또는 {"path"}) → 칸 번호(없으면 NONE)
        auto findNode = [&](const Stage& s, const Json& a) {
            if (a.contains("path") && a["path"].isString()) {
                const String p = a["path"].asString();
                for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
                    const Stage::NodeView v = s.nodeView(i);
                    if (v.path == p && !detail::EntityInternal::isEmpty(v.entity)) { return i; }
                }
                return Stage::NONE;
            }
            uint64_t id = 0, scope = 0;
            if (!a.contains("id") || !parseHex(a["id"], &id)) { return Stage::NONE; }
            if (a.contains("scope") && !parseHex(a["scope"], &scope)) { return Stage::NONE; }
            return s.findId(scope, id);
        };
        auto nodeRef = [&](const Stage& s, const Selection::Node& n) {
            Json o = Json::object();
            o["id"] = hex(n.second).cStr();
            o["scope"] = hex(n.first).cStr();
            const uint32_t k = s.findId(n.first, n.second);
            o["path"] = k == Stage::NONE ? Json(nullptr) : Json(String(s.nodeView(k).path).cStr());
            return o;
        };

        bool blocked = false;
        for (size_t i = 0; i < waiting_.size();) {
            {
                Waiting& w = waiting_[i];
                if (w.parsed && !w.request.isQuery()) {
                    if (busy_ || blocked) {
                        blocked = true;
                        ++i;
                        continue;
                    }
                    if (w.request.waitsForHuman() && host_.humanEditing()) {
                        if (float((now - w.arrived).seconds()) <= humanWaitSeconds) {
                            blocked = true;
                            ++i;
                            continue;
                        }
                        Waiting late = std::move(w);
                        waiting_.erase(waiting_.begin() + ptrdiff_t(i));
                        char m[96];
                        std::snprintf(m, sizeof(m), "a person is editing (dragging) - waited %g s", double(humanWaitSeconds));
                        late.done(Reply::failure(late.request.id, RequestError::HUMAN_EDITING, m));
                        continue;
                    }
                }
            }
            // 꺼내서 함(done 이 새 요청을 넣어도 됨)
            Waiting w = std::move(waiting_[i]);
            waiting_.erase(waiting_.begin() + ptrdiff_t(i));
            if (!w.parsed) {
                w.done(w.parseError);
                continue;
            }
            const Request& r = w.request;
            const Json& a = r.args;
            Done done = w.done;
            auto fail = [&](RequestError e, String m) { done(Reply::failure(r.id, e, std::move(m))); };
            auto ok = [&](Json result) { done(Reply::success(r.id, std::move(result))); };
            StageDoc* doc = host_.stageDoc();
            const bool open = doc && doc->isOpen();

            // ---- 질의 ----
            if (r.op == "query.status") {
                Json st = host_.status();
                if (!st.isObject()) { st = Json::object(); }
                st["stage"] = open ? Json(doc->path().cStr()) : Json(nullptr);
                st["dirty"] = open && doc->history().dirty();
                st["nodes"] = open ? Json(doc->stage().nodeCount()) : Json(0);
                ok(std::move(st));
            }
            else if (r.op == "query.log") {
                size_t n = 50;
                if (a.contains("lines")) {
                    if (!a["lines"].isUnsigned() && !(a["lines"].isInteger() && a["lines"].asInt64() > 0)) {
                        fail(RequestError::BAD_ARGS, "\"lines\" must be a positive integer");
                        continue;
                    }
                    n = size_t(yr::min<uint64_t>(a["lines"].asUint64(), 5000));
                }
                ok(Json{ { "lines", host_.logTail(n) } });
            }
            else if (r.op == "query.parts") {
                if (!doc) {
                    fail(RequestError::NO_STAGE, "no stage registry");
                    continue;
                }
                Json parts = Json::array();
                const StageRegistry& reg = doc->registry();
                for (size_t k = 0; reg.partAt(k); ++k) {
                    const StageRegistry::Part* p = reg.partAt(k);
                    Json pj = Json::object();
                    pj["type"] = p->name.cStr();
                    pj["builtin"] = p->context != nullptr;
                    Json fl = Json::array();
                    for (const StageFieldDesc& f : p->fields) { fl.pushBack(fieldJson(f)); }
                    pj["fields"] = std::move(fl);
                    parts.pushBack(std::move(pj));
                }
                ok(Json{ { "parts", std::move(parts) } });
            }
            else if (r.op == "query.tree" || r.op == "query.node" || r.op == "query.selection" || r.op == "query.history") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                const Stage& s = doc->stage();
                if (r.op == "query.tree") {
                    // 부모는 이 배열의 차례(-1 = 맨 위)
                    Json nodes = Json::array();
                    Array<int64_t> index(s.nodeSlots(), -1);
                    for (uint32_t k = 0; k < s.nodeSlots(); ++k) {
                        const Stage::NodeView v = s.nodeView(k);
                        if (detail::EntityInternal::isEmpty(v.entity)) { continue; }
                        Json n = Json::object();
                        n["id"] = v.id ? Json(hex(v.id).cStr()) : Json("");
                        n["scope"] = hex(v.scope).cStr();
                        n["key"] = String(v.key).cStr();
                        n["path"] = String(v.path).cStr();
                        n["parent"] = v.parent != Stage::NONE ? index[v.parent] : -1;
                        Json ps = Json::array();
                        for (uint32_t q = 0; q < v.partCount; ++q) { ps.pushBack(v.part(q)->name.cStr()); }
                        n["parts"] = std::move(ps);
                        if (!v.embed.empty()) { n["embed"] = String(v.embed).cStr(); }
                        n["readOnly"] = !v.editable();
                        index[k] = int64_t(nodes.size());
                        nodes.pushBack(std::move(n));
                    }
                    ok(Json{ { "stage", doc->path().cStr() }, { "nodes", std::move(nodes) } });
                }
                else if (r.op == "query.node") {
                    const uint32_t k = findNode(s, a);
                    if (k == Stage::NONE) {
                        fail(RequestError::NOT_FOUND, "no such node (give {\"id\", \"scope\"?} or {\"path\"})");
                        continue;
                    }
                    const Stage::NodeView v = s.nodeView(k);
                    Json n = Json::object();
                    n["id"] = v.id ? Json(hex(v.id).cStr()) : Json("");
                    n["scope"] = hex(v.scope).cStr();
                    n["key"] = String(v.key).cStr();
                    n["path"] = String(v.path).cStr();
                    if (!v.embed.empty()) { n["embed"] = String(v.embed).cStr(); }
                    n["readOnly"] = !v.editable();
                    Json ps = Json::array();
                    for (uint32_t q = 0; q < v.partCount; ++q) {
                        const StageRegistry::Part* p = v.part(q);
                        Json pj = Json::object();
                        pj["type"] = p->name.cStr();
                        Json fl = Json::array();
                        for (const StageFieldDesc& f : p->fields) {
                            Json fj = fieldJson(f);
                            StageValue val;
                            fj["value"] = s.getField(k, p->name, f.name, &val) ? valueJson(val) : Json(nullptr);
                            fl.pushBack(std::move(fj));
                        }
                        pj["fields"] = std::move(fl);
                        ps.pushBack(std::move(pj));
                    }
                    n["parts"] = std::move(ps);
                    ok(std::move(n));
                }
                else if (r.op == "query.selection") {
                    Json list = Json::array();
                    for (const Selection::Node& n : host_.selected().nodes()) { list.pushBack(nodeRef(s, n)); }
                    ok(Json{ { "nodes", std::move(list) } });
                }
                else {
                    const History& h = doc->history();
                    Json entries = Json::array();
                    for (size_t k = 0; k < h.size(); ++k) {
                        const String line = h.at(k)->toJson();
                        const Json c = Json::parse(line.data(), line.size());
                        entries.pushBack(Json{ { "index", k }, { "source", sourceName(h.source(k)) }, { "command", c } });
                    }
                    Json boundaries = Json::array();
                    for (size_t b : h.boundaries()) { boundaries.pushBack(b); }
                    ok(Json{ { "position", h.position() },
                             { "saved", h.savedPosition() == History::LOST ? Json(nullptr) : Json(h.savedPosition()) },
                             { "dirty", h.dirty() },
                             { "boundaries", std::move(boundaries) },
                             { "entries", std::move(entries) } });
                }
            }
            else if (r.isQuery()) { fail(RequestError::UNKNOWN_OP, "unknown query " + r.op); }

            // ---- 명령 ----
            else if (r.op == "command.apply") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                if (!a.contains("commands") || !a["commands"].isArray() || a["commands"].empty()) {
                    fail(RequestError::BAD_ARGS, "\"commands\" must be a non-empty array of command JSON");
                    continue;
                }
                auto group = makeUnique<GroupCommand>(String("external ") + sourceName(r.source));
                String error;
                bool bad = false;
                for (size_t k = 0; k < a["commands"].size() && !bad; ++k) {
                    UniquePtr<Command> c = Command::fromJson(a["commands"].at(k), doc->registry(), &error);
                    if (!c) {
                        // 없는 부품·칸이면 그 노드가 든 부품을 알려 줌(앱 요청 E26)
                        const Json& one = a["commands"].at(k);
                        uint64_t id = 0;
                        if (one.isObject() && one["cmd"].isString() && String(one["cmd"].asString()) == "setField" && one["node"].isString() && parseHex(one["node"], &id)) {
                            const String names = partNames(*doc, id);
                            if (!names.empty()) { error += "; parts of this node: " + names; }
                        }
                        fail(RequestError::BAD_ARGS, "command " + String::number(k) + ": " + error);
                        bad = true;
                    }
                    else if (!c->check(doc->registry())) {
                        // 모르는 부품·칸, 안 맞는 값: 버리고 놓지 않고 거절(앱 요청 E24)
                        fail(RequestError::COMMAND_FAILED, "command " + String::number(k) + " (" + a["commands"].at(k)["cmd"].asString() + ") failed: " + c->why + "; nothing was applied");
                        bad = true;
                    }
                    else { group->commands.pushBack(std::move(c)); }
                }
                if (bad) { continue; }
                if (!group->apply(*doc)) {
                    const size_t at = group->failedAt;
                    fail(RequestError::COMMAND_FAILED, "command " + String::number(at) + " (" + a["commands"].at(at)["cmd"].asString()
                                                           + ") failed: " + (group->why.empty() ? String("see query.log") : group->why.clone())
                                                           + "; nothing was applied");
                    host_.changed();
                    continue;
                }
                Array<uint64_t> touched;
                group->touches(&touched);
                for (uint64_t t : touched) { pending_.insert(t); }
                const String warning = group->warning.clone();
                const size_t n = group->commands.size();
                if (n == 1) { doc->history().push(std::move(group->commands[0]), false, r.source); }
                else { doc->history().push(std::move(group), false, r.source); }
                Json ids = Json::array();
                Set<uint64_t> unique;   // 차례대로·한 번씩
                for (uint64_t t : touched) { unique.insert(t); }
                for (uint64_t t : unique) { ids.pushBack(hex(t).cStr()); }
                host_.changed();
                Json done = Json{ { "applied", n }, { "nodes", std::move(ids) }, { "position", doc->history().position() } };
                if (!warning.empty()) { done["warnings"] = Json::array({ warning.cStr() }); }
                ok(std::move(done));
            }
            else if (r.op.startsWith("command.")) { fail(RequestError::UNKNOWN_OP, "unknown command op " + r.op); }

            // ---- 조작 ----
            else if (r.op == "op.undo" || r.op == "op.redo") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                History& h = doc->history();
                const bool undo = r.op == "op.undo";
                if (undo ? !h.canUndo() : !h.canRedo()) {
                    fail(RequestError::NOT_FOUND, undo ? "nothing to undo" : "nothing to redo");
                    continue;
                }
                // 맨 위가 남의 출처여도 되돌리고 무엇을 했는지 돌려줌(12-6)
                const size_t k = undo ? h.position() - 1 : h.position();
                const String line = h.at(k)->toJson();
                const Json c = Json::parse(line.data(), line.size());
                const CommandSource from = h.source(k);
                Array<uint64_t> touched;
                h.at(k)->touches(&touched);
                if (!(undo ? h.undo(*doc) : h.redo(*doc))) {
                    fail(RequestError::COMMAND_FAILED, String(undo ? "undo" : "redo") + " failed (see query.log)");
                    host_.changed();
                    continue;
                }
                for (uint64_t t : touched) { pending_.insert(t); }
                host_.changed();
                ok(Json{ { undo ? "undone" : "redone", c }, { "source", sourceName(from) }, { "position", h.position() } });
            }
            else if (r.op == "op.save") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                if (host_.stageOpenElsewhere(doc->path())) {
                    fail(RequestError::STAGE_OPEN, "the stage is open in the tool: use --attach");
                    continue;
                }
                String error;
                if (!doc->save(&error)) {
                    fail(RequestError::IO_ERROR, "save: " + error);
                    continue;
                }
                Set<uint64_t>* savedAt = saved_.find(doc->path());
                if (!savedAt) { savedAt = saved_.tryEmplace(doc->path().clone()).first; }
                for (uint64_t t : pending_) { savedAt->insert(t); }
                pending_.clear();
                ok(Json{ { "path", doc->path().cStr() } });
            }
            else if (r.op == "op.consolidate") {
                // 정리(T6 P5): 저장 안 한 변경을 저널에 붙인 뒤 바탕을 다시 쓰고 저널 지움(장 파일만 — 12-5 범위)
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                if (host_.stageOpenElsewhere(doc->path())) {
                    fail(RequestError::STAGE_OPEN, "the stage is open in the tool: use --attach");
                    continue;
                }
                String error;
                if (!doc->consolidate(&error)) {
                    fail(RequestError::IO_ERROR, "consolidate: " + error);
                    continue;
                }
                Set<uint64_t>* savedAt = saved_.find(doc->path());
                if (!savedAt) { savedAt = saved_.tryEmplace(doc->path().clone()).first; }
                for (uint64_t t : pending_) { savedAt->insert(t); }
                pending_.clear();
                ok(Json{ { "path", doc->path().cStr() } });
            }
            else if (r.op == "op.open" || r.op == "op.new") {
                if (!doc) {
                    fail(RequestError::NO_STAGE, "no project is open");
                    continue;
                }
                if (!a.contains("path") || !a["path"].isString() || a["path"].asString()[0] == '\0') {
                    fail(RequestError::BAD_ARGS, "\"path\" (a stage path under assets) is needed");
                    continue;
                }
                DeepCopyString path(a["path"].asString());
                String full;
                if (!paths.inside(path, doc->assetsDir(), &full)) {
                    fail(RequestError::OUTSIDE_PROJECT, "path is outside the project: " + path);
                    continue;
                }
                const bool create = r.op == "op.new";
                if (create && (path.size() < 8 || path.substr(path.size() - 8) != ".yrstage")) { path += ".yrstage"; }
                const bool discard = a.contains("discard") && a["discard"].isBool() && a["discard"].asBool();
                busy_ = true;
                SharedPtrMT<bool> alive = alive_;
                const Json id = r.id;
                host_.openStage(path, create, discard, [this, alive, id, done, path](bool success, const String& error) {
                    if (!*alive) { return; }
                    busy_ = false;
                    if (!success) {
                        done(Reply::failure(id, RequestError::IO_ERROR, error.clone()));
                        return;
                    }
                    pending_.clear();
                    StageDoc* d = host_.stageDoc();
                    done(Reply::success(id, Json{ { "path", path.cStr() }, { "nodes", d ? d->stage().nodeCount() : 0 } }));
                });
            }
            else if (r.op == "op.select") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                if (!a.contains("nodes") || !a["nodes"].isArray()) {
                    fail(RequestError::BAD_ARGS, "\"nodes\" must be an array of {\"id\", \"scope\"?} or {\"path\"}");
                    continue;
                }
                const Stage& s = doc->stage();
                Array<Selection::Node> picked;
                bool missing = false;
                for (size_t q = 0; q < a["nodes"].size(); ++q) {
                    const Json& n = a["nodes"].at(q);
                    const uint32_t k = n.isObject() ? findNode(s, n) : Stage::NONE;
                    if (k == Stage::NONE || !s.nodeView(k).id) {
                        fail(RequestError::NOT_FOUND, "no such node: " + n.dump());
                        missing = true;
                        break;
                    }
                    picked.pushBack({ s.nodeView(k).scope, s.nodeView(k).id });
                }
                if (missing) { continue; }
                Selection& sel = host_.selected();
                sel.clear();
                for (const Selection::Node& n : picked) { sel.add(n); }
                host_.changed();
                Json list = Json::array();
                for (const Selection::Node& n : sel.nodes()) { list.pushBack(nodeRef(s, n)); }
                ok(Json{ { "nodes", std::move(list) } });
            }
            else if (r.op == "op.pick") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                if (!a.contains("x") || !a.contains("y") || !a["x"].isNumber() || !a["y"].isNumber()) {
                    fail(RequestError::BAD_ARGS, "\"x\" and \"y\" (viewport pixels) are needed");
                    continue;
                }
                auto flag = [&](const char* name) { return a.contains(name) && a[name].isBool() && a[name].asBool(); };
                SharedPtrMT<bool> alive = alive_;
                const Json id = r.id;
                busy_ = true;
                const bool started = host_.pick(a["x"].asFloat(), a["y"].asFloat(), flag("ctrl"), flag("shift"), flag("alt"),
                                                [this, alive, id, done](Selection::Node n) {
                                                    if (!*alive) { return; }
                                                    busy_ = false;
                                                    StageDoc* d = host_.stageDoc();
                                                    Json node = nullptr;
                                                    if (n.second && d && d->isOpen()) {
                                                        char b[2][17];
                                                        std::snprintf(b[0], sizeof(b[0]), "%016llx", static_cast<unsigned long long>(n.second));
                                                        std::snprintf(b[1], sizeof(b[1]), "%016llx", static_cast<unsigned long long>(n.first));
                                                        const uint32_t k = d->stage().findId(n.first, n.second);
                                                        node = Json{ { "id", b[0] }, { "scope", b[1] },
                                                                     { "path", k == Stage::NONE ? Json(nullptr) : Json(String(d->stage().nodeView(k).path).cStr()) } };
                                                    }
                                                    done(Reply::success(id, Json{ { "node", std::move(node) } }));
                                                });
                if (!started) {
                    busy_ = false;
                    fail(RequestError::NO_STAGE, "no viewport to pick in");
                    continue;
                }
            }
            else if (r.op == "op.capture") {
                const bool base64 = a.contains("base64") && a["base64"].isBool() && a["base64"].asBool();
                DeepCopyString full;
                if (a.contains("path")) {
                    if (!a["path"].isString() || !paths.inside(a["path"].asString(), "", &full)) {
                        fail(RequestError::OUTSIDE_PROJECT, "\"path\" must be a file in the project");
                        continue;
                    }
                }
                if (full.empty() && !base64) {
                    fail(RequestError::BAD_ARGS, "give \"path\" (a .png in the project) and/or \"base64\": true");
                    continue;
                }
                SharedPtrMT<bool> alive = alive_;
                const Json id = r.id;
                busy_ = true;
                const bool started = host_.captureView([this, alive, id, done, full, base64](bool success, uint32_t width, uint32_t height, Array<uint8_t> png) {
                    if (!*alive) { return; }
                    busy_ = false;
                    if (!success) {
                        done(Reply::failure(id, RequestError::IO_ERROR, "viewport capture failed"));
                        return;
                    }
                    Json res = Json{ { "width", width }, { "height", height } };
                    if (!full.empty()) {
                        std::error_code ec;
                        fs::create_directories(fs::u8path(full.cStr()).parent_path(), ec);
                        std::ofstream o(fs::u8path(full.cStr()), std::ios::binary | std::ios::trunc);
                        if (!o || !o.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) {
                            done(Reply::failure(id, RequestError::IO_ERROR, "cannot write " + full));
                            return;
                        }
                        res["path"] = full.cStr();
                    }
                    if (base64) {
                        static const char* base64Digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                        String b;
                        b.reserve((png.size() + 2) / 3 * 4);
                        for (size_t k = 0; k < png.size(); k += 3) {
                            const uint32_t v = uint32_t(png[k]) << 16 | (k + 1 < png.size() ? uint32_t(png[k + 1]) << 8 : 0u) | (k + 2 < png.size() ? uint32_t(png[k + 2]) : 0u);
                            b += base64Digits[(v >> 18) & 63];
                            b += base64Digits[(v >> 12) & 63];
                            b += k + 1 < png.size() ? base64Digits[(v >> 6) & 63] : '=';
                            b += k + 2 < png.size() ? base64Digits[v & 63] : '=';
                        }
                        res["png"] = b.cStr();
                    }
                    done(Reply::success(id, std::move(res)));
                });
                if (!started) {
                    busy_ = false;
                    fail(RequestError::NO_STAGE, "no viewport to capture (open a stage)");
                    continue;
                }
            }
            else if (r.op == "op.camera") {
                ToolCamera* cam = host_.viewCamera();
                if (!open || !cam) {
                    fail(RequestError::NO_STAGE, !open ? "no stage is open" : "the viewport looks through the stage camera");
                    continue;
                }
                if (a.contains("frame") && a["frame"].isBool() && a["frame"].asBool()) { host_.frameView(); }
                else {
                    ToolCamera::State st = cam->state();
                    bool bad = false;
                    auto vec = [&](const char* name, float* out, size_t n) {
                        if (!a.contains(name)) { return; }
                        const Json& v = a[name];
                        if (!v.isArray() || v.size() != n) {
                            bad = true;
                            return;
                        }
                        for (size_t k = 0; k < n; ++k) {
                            if (!v.at(k).isNumber() || !std::isfinite(v.at(k).asDouble())) {
                                bad = true;
                                return;
                            }
                            out[k] = v.at(k).asFloat();
                        }
                    };
                    float pos[3] = { st.position.x, st.position.y, st.position.z }, piv[3] = { st.pivot.x, st.pivot.y, st.pivot.z };
                    float rot[2] = { st.rotation.x * 57.2957795f, st.rotation.y * 57.2957795f };
                    vec("position", pos, 3);
                    vec("pivot", piv, 3);
                    vec("rotation", rot, 2);
                    float dist[1] = { st.distance }, speed[1] = { st.flySpeed };
                    for (const char* name : { "distance", "flySpeed" }) {
                        if (!a.contains(name)) { continue; }
                        if (!a[name].isNumber() || !(a[name].asDouble() > 0) || !std::isfinite(a[name].asDouble())) { bad = true; }
                        else { (name[0] == 'd' ? dist : speed)[0] = a[name].asFloat(); }
                    }
                    if (bad) {
                        fail(RequestError::BAD_ARGS, "camera: position/pivot [x, y, z], rotation [yaw, pitch] degrees, distance/flySpeed > 0");
                        continue;
                    }
                    st.position = vec3(pos[0], pos[1], pos[2]);
                    st.pivot = vec3(piv[0], piv[1], piv[2]);
                    st.rotation = vec2(rot[0] / 57.2957795f, rot[1] / 57.2957795f);
                    st.distance = dist[0];
                    st.flySpeed = speed[0];
                    cam->setState(st);
                    // 툴 카메라의 위치는 중심·거리·회전에서 나옴: 위치만 주면 그 자리에서 그 방향을 보게 중심을 앞으로 옮김
                    if (a.contains("position") && !a.contains("pivot")) {
                        ToolCamera::State moved = cam->state();
                        moved.pivot = vec3(pos[0], pos[1], pos[2]) + cam->forward() * moved.distance;
                        moved.position = vec3(pos[0], pos[1], pos[2]);
                        cam->setState(moved);
                    }
                }
                const ToolCamera::State st = cam->state();
                ok(Json{ { "position", { st.position.x, st.position.y, st.position.z } },
                         { "rotation", { st.rotation.x * 57.2957795f, st.rotation.y * 57.2957795f } },
                         { "pivot", { st.pivot.x, st.pivot.y, st.pivot.z } },
                         { "distance", st.distance },
                         { "flySpeed", st.flySpeed },
                         { "framing", a.contains("frame") } });
            }
            else if (r.op == "op.camera2d") {
                ToolCamera2D* cam = host_.viewCamera2D();
                if (!open || !cam) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                bool bad = false;
                if (a.contains("on")) {
                    if (!a["on"].isBool()) { bad = true; }
                    else { host_.setView2D(a["on"].asBool()); }
                }
                ToolCamera2D::State st = cam->state();
                if (a.contains("position")) {
                    const Json& v = a["position"];
                    if (!v.isArray() || v.size() != 2 || !v.at(0).isNumber() || !v.at(1).isNumber()) { bad = true; }
                    else { st.position = vec2(v.at(0).asFloat(), v.at(1).asFloat()); }
                }
                if (a.contains("zoom")) {
                    if (!a["zoom"].isNumber() || !(a["zoom"].asDouble() > 0)) { bad = true; }
                    else { st.zoom = a["zoom"].asFloat(); }
                }
                if (bad) {
                    fail(RequestError::BAD_ARGS, "camera2d: on bool, position [x, y], zoom > 0, frame true");
                    continue;
                }
                const bool framing = a.contains("frame") && a["frame"].isBool() && a["frame"].asBool();
                if (!cam->setState(st)) {
                    fail(RequestError::BAD_ARGS, "camera2d: position must be finite and zoom within 1/64..64");
                    continue;
                }
                const bool framed = framing && host_.frameView2D();
                host_.changed();
                const ToolCamera2D::State now = cam->state();
                ok(Json{ { "on", host_.view2D() }, { "position", { now.position.x, now.position.y } }, { "zoom", now.zoom }, { "framed", framed } });
            }
            else if (r.op == "op.drag2d") {
                if (!open) {
                    fail(RequestError::NO_STAGE, "no stage is open");
                    continue;
                }
                auto point = [&](const char* name, vec2* out) {
                    if (!a.contains(name)) { return false; }
                    const Json& v = a[name];
                    if (!v.isArray() || v.size() != 2 || !v.at(0).isNumber() || !v.at(1).isNumber()) { return false; }
                    *out = vec2(v.at(0).asFloat(), v.at(1).asFloat());
                    return std::isfinite(out->x) && std::isfinite(out->y);
                };
                vec2 from, to;
                if (!point("from", &from) || !point("to", &to)) {
                    fail(RequestError::BAD_ARGS, "\"from\" and \"to\" [x, y] (viewport pixels) are needed");
                    continue;
                }
                int mode = -1;
                if (a.contains("mode")) {
                    const Json& m = a["mode"];
                    mode = !m.isString() ? -2 : !std::strcmp(m.asString(), "move") ? 0 : !std::strcmp(m.asString(), "rotate") ? 1 : !std::strcmp(m.asString(), "scale") ? 2 : -2;
                }
                if (mode == -2) {
                    fail(RequestError::BAD_ARGS, "\"mode\" is \"move\", \"rotate\" or \"scale\"");
                    continue;
                }
                auto flag = [&](const char* name) { return a.contains(name) && a[name].isBool() && a[name].asBool(); };
                String handle;
                if (!host_.drag2D(from, to, flag("ctrl"), flag("shift"), flag("snap"), mode, &handle)) {
                    fail(RequestError::NO_STAGE, "drag2d needs the 2D view on (op.camera2d {on: true}) and no drag in progress");
                    continue;
                }
                ok(Json{ { "handle", handle.cStr() } });
            }
            else if (r.op == "op.export") {
                // 게임 내보내기(앱 요청 E20): CLI --export 와 같은 사슬. 끝날 때까지 답을 미룸(몇 분 — 처음엔 엔진 Release 빌드)
                String target = "windows", backend;
                if (a.contains("target")) {
                    if (!a["target"].isString()) {
                        fail(RequestError::BAD_ARGS, "\"target\" must be a string (windows)");
                        continue;
                    }
                    target = a["target"].asString();
                }
                if (target != "windows") {
                    fail(RequestError::BAD_ARGS, "target " + target + " is not supported yet (windows)");
                    continue;
                }
                if (a.contains("backend")) {
                    if (!a["backend"].isString()) {
                        fail(RequestError::BAD_ARGS, "\"backend\" must be a string (vulkan, d3d12 or d3d11)");
                        continue;
                    }
                    backend = a["backend"].asString();
                }
                SharedPtrMT<bool> alive = alive_;
                const Json id = r.id;
                busy_ = true;
                host_.exportGame(backend, [this, alive, id, done](bool ok, Json res, const String& error) {
                    if (!*alive) { return; }
                    busy_ = false;
                    done(ok ? Reply::success(id, std::move(res)) : Reply::failure(id, RequestError::COMMAND_FAILED, error.clone()));
                });
            }
            else if (r.op == "op.reload") {
                if (!doc) {
                    fail(RequestError::NO_STAGE, "no project is open");
                    continue;
                }
                Array<String> packs;
                if (a.contains("paths")) {
                    if (!a["paths"].isArray()) {
                        fail(RequestError::BAD_ARGS, "\"paths\" must be an array of pack paths");
                        continue;
                    }
                    bool stop = false;
                    for (size_t q = 0; q < a["paths"].size(); ++q) {
                        const Json& p = a["paths"].at(q);
                        String full;
                        if (!p.isString()) {
                            fail(RequestError::BAD_ARGS, "\"paths\" must be an array of pack paths");
                            stop = true;
                            break;
                        }
                        if (!paths.inside(p.asString(), doc->assetsDir(), &full)) {
                            fail(RequestError::OUTSIDE_PROJECT, "path is outside the project: " + String(p.asString()));
                            stop = true;
                            break;
                        }
                        packs.pushBack(std::move(full));
                    }
                    if (stop) { continue; }
                }
                SharedPtrMT<bool> alive = alive_;
                const Json id = r.id;
                busy_ = true;
                host_.reloadAssets(packs, [this, alive, id, done](Json res) {
                    if (!*alive) { return; }
                    busy_ = false;
                    done(Reply::success(id, std::move(res)));
                });
            }
            else if (r.op == "notify.changed") {
                if (!a.contains("stage") || !a["stage"].isString()) {
                    fail(RequestError::BAD_ARGS, "\"stage\" is needed");
                    continue;
                }
                Array<uint64_t> ids;
                bool bad = !a.contains("nodes") || !a["nodes"].isArray();
                for (size_t k = 0; !bad && k < a["nodes"].size(); ++k) {
                    uint64_t v = 0;
                    if (!parseHex(a["nodes"].at(k), &v) || !v) { bad = true; }
                    else { ids.pushBack(v); }
                }
                if (bad) {
                    fail(RequestError::BAD_ARGS, "\"nodes\" must be an array of node ids (hex)");
                    continue;
                }
                if (a.contains("settings") && a["settings"].isBool() && a["settings"].asBool()) { host_.reloadProject(); }
                if (a.contains("assets") && a["assets"].isArray() && !a["assets"].empty() && doc) {
                    // 고쳐 쓰기 길로(프로젝트 안 팩만)
                    Array<String> packs;
                    for (size_t q = 0; q < a["assets"].size(); ++q) {
                        const Json& p = a["assets"].at(q);
                        String full;
                        if (p.isString() && paths.inside(p.asString(), doc->assetsDir(), &full)) { packs.pushBack(std::move(full)); }
                    }
                    if (!packs.empty()) { host_.reloadAssets(packs, [](Json) {}); }
                }
                ok(reload(a["stage"].asString(), ids));
            }
            else { fail(RequestError::UNKNOWN_OP, "unknown op " + r.op); }
        }
    }

    Json Requests::reload(const String& stage, const Array<uint64_t>& ids) {
        Json out = Json{ { "reloaded", Json::array() }, { "kept", Json::array() } };
        StageDoc* doc = host_.stageDoc();
        auto norm = [](String p) {
            for (char& c : p) {
                if (c == '\\') { c = '/'; }
                else if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); }
            }
            return p;
        };
        if (!doc || !doc->isOpen() || norm(stage.clone()) != norm(doc->path().clone()) || ids.empty()) {
            out["ignored"] = true;
            return out;
        }
        auto hex = [](uint64_t v) {
            char b[17];
            std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(v));
            return String(b);
        };
        std::ifstream f(fs::u8path(doc->assetsDir().cStr()) / fs::u8path(doc->path().cStr()), std::ios::binary);
        std::stringstream ss;
        if (f) { ss << f.rdbuf(); }
        StageRecord record;
        String error;
        const std::string text = ss.str();
        if (!f || !doc->parseBound(StringView(text.data(), text.size()), &record, &error)) {
            host_.notice("the stage changed outside the tool but cannot be read: " + error);
            out["error"] = error.empty() ? "cannot read the stage" : error.cStr();
            return out;
        }
        Stage& s = doc->stage();
        const StageRegistry& reg = doc->registry();
        History& h = doc->history();
        // 저널(T6 P7): 바탕이 그대로면 남이 저널에 붙인 줄만 다시 함(파일 노드 다시 읽기는 건너뜀), 바탕이 바뀌었으면(남이 정리) 바탕에서
        // 다시 읽은 뒤 새 저널이 있으면 그 줄도
        const bool baseSame = StageJournal::hash(text.data(), text.size()) == doc->baseHash();
        // 저장 안 한 변경이 바꾼 노드(저장 지점과 지금 자리 사이, 저장 지점을 잃었으면 기록 전부)
        Set<uint64_t> dirty;
        {
            size_t from = 0, to = h.size();
            if (h.savedPosition() != History::LOST) {
                from = yr::min(h.savedPosition(), h.position());
                to = yr::max(h.savedPosition(), h.position());
            }
            Array<uint64_t> t;
            for (size_t k = from; k < to; ++k) { h.at(k)->touches(&t); }
            for (uint64_t x : t) { dirty.insert(x); }
        }
        Set<uint64_t> wanted;
        for (uint64_t id : ids) { wanted.insert(id); }
        const size_t count = record.nodes.size();
        // 파일 갈래 끝(전위 순이라 이어져 있음)
        auto subtreeEnd = [&](size_t i) {
            size_t j = i + 1;
            while (j < count) {
                int32_t p = record.nodes[j].parent;
                while (p >= 0 && size_t(p) > i) { p = record.nodes[size_t(p)].parent; }
                if (p != int32_t(i)) { break; }
                ++j;
            }
            return j;
        };
        // 살아 있는 갈래의 번호들
        auto liveIds = [&](uint32_t slot, Array<uint64_t>* o) {
            for (uint32_t k = 0; k < s.nodeSlots(); ++k) {
                bool in = k == slot;
                for (uint32_t p = s.nodeView(k).parent; !in && p != Stage::NONE; p = s.nodeView(p).parent) { in = p == slot; }
                if (in && s.nodeView(k).id && s.nodeView(k).scope == 0) { o->pushBack(s.nodeView(k).id); }
            }
        };
        auto overlaps = [&](const Array<uint64_t>& v) {
            for (uint64_t x : v) {
                if (dirty.contains(x)) { return true; }
            }
            return false;
        };
        HashMap<uint64_t, size_t> inFile;
        for (size_t i = 0; i < count; ++i) {
            if (record.nodes[i].id) { inFile[record.nodes[i].id] = i; }
        }
        // 파일에 없는 것: 뺌
        for (uint64_t id : wanted) {
            if (baseSame) { break; }
            if (inFile.contains(id)) { continue; }
            const uint32_t slot = s.findId(0, id);
            if (slot == Stage::NONE) { continue; }
            Array<uint64_t> live;
            liveIds(slot, &live);
            if (overlaps(live)) {
                out["kept"].pushBack(hex(id).cStr());
                continue;
            }
            StageCut cut;
            if (s.remove(slot, reg, &cut)) { out["reloaded"].pushBack(hex(id).cStr()); }
            else { out["kept"].pushBack(hex(id).cStr()); }
        }
        // 파일에 있는 것: 전위 순, 조상이 함께 바뀌었으면 그 갈래가 덮음
        for (size_t i = 0; i < count && !baseSame; ++i) {
            const uint64_t id = record.nodes[i].id;
            if (!id || !wanted.contains(id)) { continue; }
            bool covered = false;
            for (int32_t p = record.nodes[i].parent; p >= 0 && !covered; p = record.nodes[size_t(p)].parent) { covered = wanted.contains(record.nodes[size_t(p)].id); }
            if (covered) { continue; }
            const size_t end = subtreeEnd(i);
            Array<uint64_t> touched;
            for (size_t k = i; k < end; ++k) {
                if (record.nodes[k].id) { touched.pushBack(record.nodes[k].id); }
            }
            const uint32_t live = s.findId(0, id);
            if (live != Stage::NONE) { liveIds(live, &touched); }
            const int32_t parentRec = record.nodes[i].parent;
            const uint64_t parentId = parentRec >= 0 ? record.nodes[size_t(parentRec)].id : 0;
            if (overlaps(touched) || (parentRec >= 0 && (!parentId || s.findId(0, parentId) == Stage::NONE))) {
                out["kept"].pushBack(hex(id).cStr());
                continue;
            }
            uint32_t position = 0;
            for (size_t k = 0; k < i; ++k) { position += record.nodes[k].parent == parentRec ? 1u : 0u; }
            // 그 갈래만 기록으로(부모 번호를 옮기고 품은 기록을 이음)
            StageRecord sub;
            sub.version = record.version;
            for (size_t k = i; k < end; ++k) {
                StageNodeRecord n = record.nodes[k];
                n.parent = k == i ? -1 : n.parent - int32_t(i);
                sub.nodes.pushBack(std::move(n));
            }
            for (size_t k = i; k < end; ++k) {
                if (const StageRecord* e = record.embedded(k)) {
                    const UniquePtr<detail::ErasedRef> hold = record.embeddedHold(k);
                    if (hold) { sub.bindEmbed(k - i, e, *hold); }
                }
            }
            StageCut cut;
            if (live != Stage::NONE && !s.remove(live, reg, &cut)) {
                out["kept"].pushBack(hex(id).cStr());
                continue;
            }
            const uint32_t parentSlot = parentId ? s.findId(0, parentId) : Stage::NONE;
            if (s.insert(parentSlot, position, sub, reg, doc->assets(), live != Stage::NONE ? &cut.links : nullptr) == Stage::NONE) {
                LOGERROR("[tool] reload: insert failed, reason", unsigned(s.lastReason()), "- restoring", id);
                StageRecord old;
                if (live != Stage::NONE && doc->parseBound(cut.fragment, &old, &error)) { s.insert(parentSlot, position, old, reg, doc->assets(), &cut.links); }
                out["kept"].pushBack(hex(id).cStr());
                continue;
            }
            out["reloaded"].pushBack(hex(id).cStr());
        }
        if (!baseSame) { doc->rebase(StageJournal::hash(text.data(), text.size())); }
        // 남이 붙인 저널 줄: 저장 안 한 변경과 겹치는 줄은 건너뜀(덮지 않음), 나머지는 다시 하기 길로(기록에는 넣지 않음 — 경계)
        Array<String> tail;
        if (doc->journalTail(&tail)) {
            for (const String& line : tail) {
                String reason;
                UniquePtr<Command> c = Command::fromJson(line, reg, &reason);
                if (!c) {
                    host_.notice("Journal stopped at a line from outside: " + reason);
                    break;
                }
                Array<uint64_t> t;
                c->touches(&t);
                const bool clash = overlaps(t);
                const bool done = !clash && c->apply(*doc);
                for (uint64_t x : t) { out[done ? "reloaded" : "kept"].pushBack(hex(x).cStr()); }
            }
        }
        doc->assignIds();
        h.markBoundary();
        host_.changed();
        if (!out["kept"].empty()) {
            host_.notice("the stage was saved outside the tool; " + String::number(out["kept"].size())
                         + " changed node(s) overlap your unsaved edits and were kept as they are (save or reopen to take the file)");
        }
        LOGWITH("[tool] reloaded from outside", stage, "nodes", out["reloaded"].size(), "kept", out["kept"].size());
        return out;
    }
}
