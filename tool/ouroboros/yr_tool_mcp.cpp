#include "yr_tool_mcp.h"
#include "yr_tool_pipe.h"

#include "../../src/core/yr_json.h"

#include <cstring>

namespace yr::tool {

    String McpBridge::handle(const String& line) {
        const Json m = Json::parse(line.data(), line.size());
        auto dump = [](const Json& j) { return j.dump(); };
        auto error = [&](const Json& id, int code, const String& message, Json data) {
            Json e = Json{ { "code", code }, { "message", message.cStr() } };
            if (!data.isNull()) { e["data"] = std::move(data); }
            return dump(Json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", std::move(e) } });
        };
        if (m.isDiscarded()) { return error(nullptr, -32700, "parse error", nullptr); }
        if (!m.isObject() || !m.contains("jsonrpc") || m["jsonrpc"] != "2.0" || !m.contains("method") || !m["method"].isString()) {
            return error(m.isObject() && m.contains("id") ? m["id"] : Json(nullptr), -32600, "invalid request", nullptr);
        }
        const bool notification = !m.contains("id");
        const Json id = notification ? Json(nullptr) : m["id"];
        const String method = m["method"].asString();
        const Json params = m.contains("params") && m["params"].isObject() ? m["params"] : Json::object();
        // 판: 2026-07-28 은 요청마다 _meta 에(핸드셰이크 없음)
        const char* VERSION_KEY = "io.modelcontextprotocol/protocolVersion";
        bool stateless = false;
        if (params.contains("_meta") && params["_meta"].isObject() && params["_meta"].contains(VERSION_KEY)) {
            const Json& v = params["_meta"][VERSION_KEY];
            if (!v.isString() || std::strcmp(v.asString(), STATELESS) != 0) {
                if (notification) { return String(); }
                return error(id, -32022, "unsupported protocol version", Json{ { "supported", Json::array({ STATELESS }) }, { "requested", v } });
            }
            stateless = true;
        }
        const Json serverInfo = Json{ { "name", "ouroboros" }, { "version", "1.0.0" } };
        auto result = [&](Json r) {
            if (stateless) {
                r["resultType"] = "complete";
                r["_meta"] = Json{ { "io.modelcontextprotocol/serverInfo", serverInfo } };
            }
            return dump(Json{ { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(r) } });
        };
        const char* instructions =
            "Ouroboros stage editor. Read with stage_query (query.tree, query.node, query.parts, query.selection, query.history, query.log, "
            "query.status), edit with stage_command (command JSON: setField/setKey/addNode/addPart/insert/remove/move/replace/group — one call = one undo step, "
            "all or nothing), operate with stage_operate (op.open/new/save/undo/redo/select/pick/capture/camera/export), look with viewport_capture. "
            "Node ids are hex strings from query.tree; field kinds and UI hints come from query.node and query.parts.";

        if (method == "initialize") {
            // 판 맞춤: 받는 판이면 그대로, 아니면 가장 새 핸드셰이크 판
            String v = LATEST_HANDSHAKE;
            if (params.contains("protocolVersion") && params["protocolVersion"].isString()) {
                const String asked = params["protocolVersion"].asString();
                if (asked == "2025-11-25" || asked == "2025-06-18" || asked == "2025-03-26") { v = asked.clone(); }
            }
            if (notification) { return String(); }
            return result(Json{ { "protocolVersion", v.cStr() },
                                { "capabilities", Json{ { "tools", Json{ { "listChanged", false } } } } },
                                { "serverInfo", serverInfo },
                                { "instructions", instructions } });
        }
        if (method.startsWith("notifications/") || notification) { return String(); }
        if (method == "ping") { return result(Json::object()); }
        if (method == "server/discover") {
            return result(Json{ { "supportedVersions", Json::array({ STATELESS, "2025-11-25", "2025-06-18", "2025-03-26" }) },
                                { "capabilities", Json{ { "tools", Json{ { "listChanged", false } } } } },
                                { "instructions", instructions },
                                { "ttlMs", 3600000 },
                                { "cacheScope", "private" } });
        }
        if (method == "tools/list") {
            const Json queryOps = Json::array({ "query.tree", "query.node", "query.parts", "query.selection", "query.history", "query.log", "query.status" });
            const Json opOps = Json::array({ "op.open", "op.new", "op.save", "op.undo", "op.redo", "op.select", "op.pick", "op.capture", "op.camera", "op.camera2d", "op.drag2d", "op.export" });
            Json tools = Json::array();
            tools.pushBack(Json{
                { "name", "stage_query" },
                { "description",
                  "Read the open stage without changing it. query.tree: nodes (id, scope, key, path, parent index, parts, readOnly). "
                  "query.node {id, scope?} or {path}: parts with field values, types, enum names and UI hints. query.parts: registered parts "
                  "and their fields. query.selection, query.history (undo list with sources), query.log {lines?}, query.status." },
                { "inputSchema", Json{ { "type", "object" },
                                       { "properties", Json{ { "op", Json{ { "type", "string" }, { "enum", queryOps } } },
                                                             { "args", Json{ { "type", "object" } } } } },
                                       { "required", Json::array({ "op" }) } } } });
            tools.pushBack(Json{
                { "name", "stage_command" },
                { "description",
                  "Apply edit commands as one undo step (all or nothing; the person sees it at once). Each command is an object: "
                  "{cmd:'setField', node, part, field, after} | {cmd:'setKey', node, after} | {cmd:'insert', parent?, position?, fragment} | "
                  "{cmd:'remove', node} | {cmd:'move', node, toParent, toPosition?} | {cmd:'replace', node, after} | {cmd:'group', commands} | "
                  "{cmd:'addNode', parent?, position?, key?, parts:[{type:'Transform2D', position:[10,20]}, "
                  "{type:'Shape', shape:'ELLIPSE', size:[30,40]}], children?:[{key?, parts, children?}]} "
                  "(the easy way to add a node; it and its children get fresh ids) | {cmd:'addPart', node, part:{type:'Shape', color:[1,0,0,1]}}. "
                  "node/parent are hex ids from query.tree ('' = top). Values use the stage file form: number, [numbers], bool, string, "
                  "'@path' for a node reference. 'before' values may be left out. fragment is a stage file {stage:1, nodes:[one root]}, "
                  "as an object or a JSON string; fields go straight on each part object (no 'fields' object) and id may be left out "
                  "(a fresh one is given), e.g. {cmd:'insert', parent:'', fragment:{stage:1, nodes:[{key:'box', parts:["
                  "{type:'Transform2D', position:[0,0]}, {type:'Shape', color:[1,0,0,1]}]}]}}. "
                  "An unknown part, unknown field or a value of the wrong kind fails the call. A failed call says why (the first failing command and "
                  "the reason) and applies nothing; 'warnings' in a good answer lists what was dropped while placing (a missing asset, an unknown '@path')." },
                { "inputSchema", Json{ { "type", "object" },
                                       { "properties", Json{ { "commands", Json{ { "type", "array" }, { "items", Json{ { "type", "object" } } } } } } },
                                       { "required", Json::array({ "commands" }) } } } });
            tools.pushBack(Json{
                { "name", "stage_operate" },
                { "description",
                  "Operate the tool (not in the undo list). op.open/op.new {path (under assets), discard?}, op.save, op.undo, op.redo "
                  "(undoes the top step whoever made it and says what), op.select {nodes:[{id, scope?}|{path}]}, op.pick {x, y, ctrl?, shift?, alt?} "
                  "(viewport pixels), op.capture {path? (png in the project), base64?}, op.camera {position?, rotation? [yaw, pitch] degrees, "
                  "pivot?, distance?, flySpeed?} or {frame: true}, op.camera2d {on? (2D view), position? [x, y] world at the top left, zoom? "
                  "(pixels per unit), frame?}, op.drag2d {from: [x, y], to: [x, y], ctrl?, shift?, snap?, mode? (move|rotate|scale, "
                  "kept like W/E/R)} (2D view: drag a gizmo handle, a selected node's body or its pivot as one undo step; otherwise just picks), "
                  "op.export {target? ('windows'), backend? (vulkan|d3d12|d3d11)} (build the game exe from the saved stages; waits until done, "
                  "minutes the first time, and returns each step's result and exportDir — save first)." },
                { "inputSchema", Json{ { "type", "object" },
                                       { "properties", Json{ { "op", Json{ { "type", "string" }, { "enum", opOps } } },
                                                             { "args", Json{ { "type", "object" } } } } },
                                       { "required", Json::array({ "op" }) } } } });
            tools.pushBack(Json{ { "name", "viewport_capture" },
                                  { "description", "Capture the viewport (stage, grid, icons, selection outline, gizmo) as a PNG image." },
                                  { "inputSchema", Json{ { "type", "object" }, { "properties", Json::object() } } } });
            Json r = Json{ { "tools", std::move(tools) } };
            if (stateless) {
                r["ttlMs"] = 3600000;
                r["cacheScope"] = "private";
            }
            return result(std::move(r));
        }
        if (method == "tools/call") {
            if (!params.contains("name") || !params["name"].isString()) { return error(id, -32602, "tools/call needs \"name\"", nullptr); }
            const String name = params["name"].asString();
            const Json args = params.contains("arguments") && params["arguments"].isObject() ? params["arguments"] : Json::object();
            Json env = Json{ { "id", next_++ }, { "from", "mcp" } };
            auto toolError = [&](const String& text) {
                return result(Json{ { "content", Json::array({ Json{ { "type", "text" }, { "text", text.cStr() } } }) }, { "isError", true } });
            };
            if (name == "stage_query" || name == "stage_operate") {
                const String prefix = name == "stage_query" ? "query." : "op.";
                if (!args.contains("op") || !args["op"].isString() || std::strncmp(args["op"].asString(), prefix.cStr(), prefix.size()) != 0) {
                    return toolError("\"op\" must be one of the " + prefix + "* operations");
                }
                env["op"] = args["op"];
                env["args"] = args.contains("args") && args["args"].isObject() ? args["args"] : Json::object();
            }
            else if (name == "stage_command") {
                if (!args.contains("commands") || !args["commands"].isArray()) { return toolError("\"commands\" must be an array"); }
                env["op"] = "command.apply";
                env["args"] = Json{ { "commands", args["commands"] } };
            }
            else if (name == "viewport_capture") {
                env["op"] = "op.capture";
                env["args"] = Json{ { "base64", true } };
            }
            else { return error(id, -32602, "unknown tool " + name, nullptr); }
            String reply;
            if (!call_(dump(env), &reply)) { return toolError("the tool is not reachable (closed?)"); }
            Json r = Json::parse(reply.data(), reply.size());
            if (r.isDiscarded() || !r.isObject() || !r.contains("ok")) { return toolError("bad reply from the tool: " + reply.substr(0, 200)); }
            if (r["ok"] != true) { return toolError(dump(r.contains("error") ? r["error"] : r)); }
            Json res = r.contains("result") ? r["result"] : Json::object();
            if (name == "viewport_capture" && res.isObject() && res.contains("png") && res["png"].isString()) {
                Json content = Json::array();
                content.pushBack(Json{ { "type", "image" }, { "data", res["png"] }, { "mimeType", "image/png" } });
                content.pushBack(Json{ { "type", "text" }, { "text", dump(Json{ { "width", res.value("width", 0) }, { "height", res.value("height", 0) } }).cStr() } });
                return result(Json{ { "content", std::move(content) }, { "isError", false } });
            }
            return result(Json{ { "content", Json::array({ Json{ { "type", "text" }, { "text", dump(res).cStr() } } }) },
                                { "structuredContent", res.isObject() ? res : Json{ { "value", res } } },
                                { "isError", false } });
        }
        return error(id, -32601, "method not found: " + method, nullptr);
    }

    int McpBridge::runStdio() {
        String line;
        while (ResultOut::readLine(&line)) {
            if (line.empty()) { continue; }
            const String out = handle(line);
            if (!out.empty() && !ResultOut::write(out)) { return 1; }
        }
        return 0;
    }
}
