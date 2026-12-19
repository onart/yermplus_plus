#include "yr_tool_settings.h"
#include "../../src/core/yr_json.h"

#include "../../src/core/yr_algorithm.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

#include "../../src/core/yr_pair.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    namespace fs = std::filesystem;

    Settings::Settings() : layout(defaultLayout()) {}

    UniquePtr<DockNode> Settings::defaultLayout() {
        // tree | ((viewport / log) | inspector)
        auto top = makeUnique<DockNode>();
        top->kind = DockNode::Kind::SPLIT;
        top->ratio = 0.2f;
        top->first = makeUnique<DockNode>();
        top->first->panels.pushBack("tree");
        top->second = makeUnique<DockNode>();
        DockNode* right = top->second.get();
        right->kind = DockNode::Kind::SPLIT;
        right->ratio = 0.75f;
        right->second = makeUnique<DockNode>();
        right->second->panels.pushBack("inspector");
        right->first = makeUnique<DockNode>();
        DockNode* centre = right->first.get();
        centre->kind = DockNode::Kind::SPLIT;
        centre->column = true;
        centre->ratio = 0.7f;
        centre->first = makeUnique<DockNode>();
        centre->first->panels.pushBack("viewport");
        centre->second = makeUnique<DockNode>();
        centre->second->panels.pushBack("log");
        centre->second->panels.pushBack("game");
        centre->second->panels.pushBack("export");
        return top;
    }

    bool Settings::parse(StringView text, Array<String>* issues) {
        const Json j = Json::parse(text.data(), text.size());
        if (j.isDiscarded() || !j.isObject()) {
            issues->pushBack("json");
            *this = Settings();
            return false;
        }
        const size_t before = issues->size();
        for (size_t ki = 0; ki < j.size(); ++ki) {
            const StringView key = j.keyAt(ki);
            const Json& v = j.at(ki);
            if (key == "version") {
                if (!v.isInteger() || v.asInt64() < 1 || v.asInt64() > VERSION) { issues->pushBack("version"); }
            }
            else if (key == "window") {
                // width·height 는 꼭, x·y 는 둘 다 있거나 둘 다 없음, maximized·fullscreen 은 있으면 참거짓. 그 밖의 칸이 있으면 틀림.
                const Json* w = v.find("width");
                const Json* h = v.find("height");
                const Json* px = v.find("x");
                const Json* py = v.find("y");
                const Json* mx = v.find("maximized");
                const Json* fs = v.find("fullscreen");
                const bool hasPos = px && py;
                const size_t expected = 2 + (hasPos ? 2 : 0) + (mx ? 1 : 0) + (fs ? 1 : 0);
                const bool ok = v.isObject() && v.size() == expected && w && h && w->isInteger() && h->isInteger()
                    && w->asInt64() >= 200 && w->asInt64() <= 16384 && h->asInt64() >= 150 && h->asInt64() <= 16384
                    && (!hasPos || (px->isInteger() && py->isInteger() && std::abs(px->asInt64()) <= 100000
                                    && std::abs(py->asInt64()) <= 100000))
                    && (!mx || mx->isBool()) && (!fs || fs->isBool());
                if (ok) {
                    width = int(w->asInt64());
                    height = int(h->asInt64());
                    positioned = hasPos;
                    x = hasPos ? int(px->asInt64()) : 0;
                    y = hasPos ? int(py->asInt64()) : 0;
                    maximized = mx && mx->asBool();
                    fullscreen = fs && fs->asBool();
                }
                else { issues->pushBack("window"); }
            }
            else if (key == "recent") {
                Array<String> r;
                bool ok = v.isArray();
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    ok = v.at(i).isString() && v.at(i).asString()[0] != '\0';
                    if (ok && yr::find(r.begin(), r.end(), v.at(i).asString()) == r.end() && r.size() < MAX_RECENT) {
                        r.pushBack(v.at(i).asString());
                    }
                }
                if (ok) { recent = std::move(r); }
                else { issues->pushBack("recent"); }
            }
            else if (key == "log") {
                const Json* show = v.find("show");
                bool ok = v.isObject() && v.size() == 1 && show && show->isArray();
                bool info = false, warning = false, failure = false;
                for (size_t i = 0; ok && i < show->size(); ++i) {
                    const Json& s = show->at(i);
                    const String name = s.isString() ? s.asString() : String();
                    if (name == "info") { info = true; }
                    else if (name == "warning") { warning = true; }
                    else if (name == "failure") { failure = true; }
                    else { ok = false; }
                }
                if (ok) {
                    showInfo = info;
                    showWarning = warning;
                    showFailure = failure;
                }
                else { issues->pushBack("log"); }
            }
            else if (key == "theme") {
                if (v == "light") { theme = Theme::LIGHT; }
                else if (v == "dark") { theme = Theme::DARK; }
                else { issues->pushBack("theme"); }
            }
            else if (key == "lastStages") {
                // 항목마다 project·stage(빈 글 아님) 둘만. 틀린 항목이 있으면 통째로 버림. 같은 프로젝트는 앞 것만.
                Array<LastStage> list;
                bool ok = v.isArray();
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    const Json& c = v.at(i);
                    ok = c.isObject() && c.size() == 2 && c.contains("project") && c["project"].isString() && c["project"].asString()[0] != '\0'
                        && c.contains("stage") && c["stage"].isString() && c["stage"].asString()[0] != '\0';
                    if (!ok) { break; }
                    LastStage e{ c["project"].asString(), c["stage"].asString() };
                    if (list.size() < MAX_LAST_STAGES
                        && yr::findIf(list.begin(), list.end(), [&](const LastStage& x) { return x.project == e.project; }) == list.end()) {
                        list.pushBack(std::move(e));
                    }
                }
                if (ok) { lastStages = std::move(list); }
                else { issues->pushBack("lastStages"); }
            }
            else if (key == "palette") {
                if (v.isObject()) { palette = v.dump(); }
                else { issues->pushBack("palette"); }
            }
            else if (key == "cameras") {
                // 항목마다 칸 여섯이 다 있어야 하고 값이 맞아야 함. 틀린 항목이 있으면 통째로 버림.
                Array<CameraEntry> list;
                bool ok = v.isArray();
                auto numbers = [](const Json& a, size_t n, float* out) {
                    if (!a.isArray() || a.size() != n) { return false; }
                    for (size_t i = 0; i < n; ++i) {
                        if (!a.at(i).isNumber()) { return false; }
                        out[i] = float(a.at(i).asDouble());
                    }
                    return true;
                };
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    const Json& c = v.at(i);
                    float p[3] = {}, r[2] = {}, q[3] = {};
                    ok = c.isObject() && c.size() == 6 && c.contains("stage") && c["stage"].isString() && c["stage"].asString()[0] != '\0'
                        && c.contains("position") && numbers(c["position"], 3, p) && c.contains("rotation") && numbers(c["rotation"], 2, r)
                        && c.contains("pivot") && numbers(c["pivot"], 3, q) && c.contains("distance") && c["distance"].isNumber()
                        && c.contains("flySpeed") && c["flySpeed"].isNumber();
                    if (!ok) { break; }
                    CameraEntry e;
                    e.stage = c["stage"].asString();
                    e.state.position = vec3(p[0], p[1], p[2]);
                    e.state.rotation = vec2(r[0] * 0.0174532925f, r[1] * 0.0174532925f);
                    e.state.pivot = vec3(q[0], q[1], q[2]);
                    e.state.distance = float(c["distance"].asDouble());
                    e.state.flySpeed = float(c["flySpeed"].asDouble());
                    ToolCamera check;
                    ok = check.setState(e.state);
                    if (ok && list.size() < MAX_CAMERAS
                        && yr::findIf(list.begin(), list.end(), [&](const CameraEntry& x) { return x.stage == e.stage; }) == list.end()) {
                        list.pushBack(std::move(e));
                    }
                }
                if (ok) { cameras = std::move(list); }
                else { issues->pushBack("cameras"); }
            }
            else if (key == "snap") {
                const char* names[3] = { "move", "rotate", "scale" };
                float values[3] = {};
                bool ok = v.isObject() && v.size() == 3;
                for (int i = 0; ok && i < 3; ++i) {
                    ok = v.contains(names[i]) && v[names[i]].isNumber() && v[names[i]].asDouble() > 0 && v[names[i]].asDouble() <= 1e6;
                    if (ok) { values[i] = float(v[names[i]].asDouble()); }
                }
                if (ok) {
                    snap.move = values[0];
                    snap.rotate = values[1];
                    snap.scale = values[2];
                }
                else { issues->pushBack("snap"); }
            }
            else if (key == "gizmo") {
                const bool ok = v.isObject() && v.size() == 2 && v.contains("space") && (v["space"] == "world" || v["space"] == "local")
                    && v.contains("pivot") && (v["pivot"] == "last" || v["pivot"] == "center");
                if (ok) {
                    gizmoSpace = v["space"] == "local" ? GizmoSpace::LOCAL : GizmoSpace::WORLD;
                    gizmoPivot = v["pivot"] == "center" ? GizmoPivot::CENTER : GizmoPivot::LAST;
                }
                else { issues->pushBack("gizmo"); }
            }
            else if (key == "overlay") {
                const bool ok = v.isObject() && v.size() == 2 && v.contains("grid") && v["grid"].isBool() && v.contains("icons") && v["icons"].isBool();
                if (ok) {
                    showGrid = v["grid"].asBool();
                    showIcons = v["icons"].asBool();
                }
                else { issues->pushBack("overlay"); }
            }
            else if (key == "hotReload") {
                if (v.isBool()) { hotReload = v.asBool(); }
                else { issues->pushBack("hotReload"); }
            }
            else if (key == "journal") {
                const bool ok = v.isObject() && v.size() == 1 && v.contains("suggestLines") && v["suggestLines"].isUnsigned()
                    && v["suggestLines"].asUint64() <= 1000000u;
                if (ok) { journalSuggestLines = uint32_t(v["suggestLines"].asUint64()); }
                else { issues->pushBack("journal"); }
            }
            else if (key == "visualStudio") {
                if (v.isString()) { visualStudio = v.asString(); }
                else { issues->pushBack("visualStudio"); }
            }
            else if (key == "scriptKey") {
                if (v.isString()) { scriptKey = v.asString(); }
                else { issues->pushBack("scriptKey"); }
            }
            else if (key == "download") {
                // android·web(빈 글 아닌 글) 둘만, 빠진 것은 기본
                bool ok = v.isObject();
                for (size_t k = 0; ok && k < v.size(); ++k) {
                    ok = (v.keyAt(k) == "android" || v.keyAt(k) == "web") && v.at(k).isString() && v.at(k).asString()[0] != '\0';
                }
                if (ok) {
                    if (v.contains("android")) { downloadAndroid = v["android"].asString(); }
                    if (v.contains("web")) { downloadWeb = v["web"].asString(); }
                }
                else { issues->pushBack("download"); }
            }
            else if (key == "external") {
                const bool ok = v.isObject() && v.size() == 2 && v.contains("accept") && v["accept"].isBool() && v.contains("humanWaitSeconds")
                    && v["humanWaitSeconds"].isNumber() && v["humanWaitSeconds"].asDouble() >= 0.0 && v["humanWaitSeconds"].asDouble() <= 600.0;
                if (ok) {
                    externalAccept = v["accept"].asBool();
                    humanWaitSeconds = v["humanWaitSeconds"].asFloat();
                }
                else { issues->pushBack("external"); }
            }
            else if (key == "layout") {
                // 갈래를 차례로(깊이 우선) 풂. 모르는 패널·겹친 패널·빈 tabs·틀린 칸이면 통째로 기본 배치.
                auto top = makeUnique<DockNode>();
                Array<Pair<const Json*, DockNode*>> stack{ { &v, top.get() } };
                Array<String> seen;
                bool ok = true;
                size_t nodes = 0;
                while (ok && !stack.empty()) {
                    const Json& src = *stack.back().first;
                    DockNode* dst = stack.back().second;
                    stack.popBack();
                    ok = src.isObject() && ++nodes <= 64;
                    if (!ok) { break; }
                    if (src.contains("split")) {
                        const Json* sp = src.find("split");
                        const Json* ra = src.find("ratio");
                        const Json* fi = src.find("first");
                        const Json* se = src.find("second");
                        ok = src.size() == 4 && sp->isString() && (*sp == "row" || *sp == "column") && ra && ra->isNumber()
                            && ra->asDouble() >= 0 && ra->asDouble() <= 1 && fi && se;
                        if (!ok) { break; }
                        dst->kind = DockNode::Kind::SPLIT;
                        dst->column = *sp == "column";
                        dst->ratio = float(ra->asDouble());
                        dst->first = makeUnique<DockNode>();
                        dst->second = makeUnique<DockNode>();
                        stack.pushBack({ se, dst->second.get() });
                        stack.pushBack({ fi, dst->first.get() });
                    }
                    else if (src.contains("tabs")) {
                        const Json* ta = src.find("tabs");
                        const Json* sel = src.find("selected");
                        ok = (src.size() == 1 || (src.size() == 2 && sel && sel->isInteger())) && ta->isArray() && !ta->empty();
                        for (size_t i = 0; ok && i < ta->size(); ++i) {
                            const Json& p = ta->at(i);
                            const String name = p.isString() ? p.asString() : String();
                            ok = yr::find(PANELS, PANELS + sizeof(PANELS) / sizeof(PANELS[0]), name) != PANELS + sizeof(PANELS) / sizeof(PANELS[0])
                                && yr::find(seen.begin(), seen.end(), name) == seen.end();
                            if (ok) {
                                seen.pushBack(name.clone());
                                dst->panels.pushBack(name.clone());
                            }
                        }
                        if (!ok) { break; }
                        dst->kind = DockNode::Kind::TABS;
                        const int64_t s = sel ? sel->asInt64() : 0;
                        dst->selected = s >= 0 && size_t(s) < dst->panels.size() ? uint32_t(s) : 0;
                    }
                    else { ok = false; }
                }
                if (ok) {
                    // 빠진 패널은 첫 tabs(깊이 우선)의 끝에. game(T5)·export(T8)는 log 가 든 tabs 의 끝에
                    DockNode* firstTabs = nullptr;
                    DockNode* logTabs = nullptr;
                    Array<DockNode*> walk{ top.get() };
                    while (!walk.empty()) {
                        DockNode* n = walk.back();
                        walk.popBack();
                        if (n->kind == DockNode::Kind::TABS) {
                            if (!firstTabs) { firstTabs = n; }
                            if (yr::find(n->panels.begin(), n->panels.end(), "log") != n->panels.end()) { logTabs = n; }
                        }
                        else {
                            walk.pushBack(n->second.get());
                            walk.pushBack(n->first.get());
                        }
                    }
                    for (const char* p : PANELS) {
                        if (yr::find(seen.begin(), seen.end(), p) != seen.end()) { continue; }
                        DockNode* into = (String(p) == "game" || String(p) == "export") && logTabs ? logTabs : firstTabs;
                        into->panels.pushBack(p);
                    }
                    layout = std::move(top);
                }
                else {
                    layout = defaultLayout();
                    issues->pushBack("layout");
                }
            }
            else { issues->pushBack(String(key)); }
        }
        return issues->size() == before;
    }

    String Settings::write() const {
        Json j = Json::object();
        j["version"] = VERSION;
        j["window"] = Json{ { "width", width }, { "height", height }, { "maximized", maximized }, { "fullscreen", fullscreen } };
        if (positioned) {
            j["window"]["x"] = x;
            j["window"]["y"] = y;
        }
        // 배치: 갈래마다 자리(Json*)를 먼저 채우고 자식 자리를 쌓음
        Json lay;
        Array<Pair<const DockNode*, Json*>> stack{ { layout.get(), &lay } };
        while (!stack.empty()) {
            const DockNode* n = stack.back().first;
            Json* out = stack.back().second;
            stack.popBack();
            if (!n) { continue; }
            if (n->kind == DockNode::Kind::SPLIT) {
                *out = Json::object();
                (*out)["split"] = n->column ? "column" : "row";
                (*out)["ratio"] = double(n->ratio);
                (*out)["first"] = Json::object();
                (*out)["second"] = Json::object();
                stack.pushBack({ n->second.get(), &(*out)["second"] });
                stack.pushBack({ n->first.get(), &(*out)["first"] });
            }
            else {
                *out = Json::object();
                Json tabs = Json::array();
                for (const String& p : n->panels) { tabs.pushBack(p.cStr()); }
                (*out)["tabs"] = std::move(tabs);
                (*out)["selected"] = n->selected;
            }
        }
        j["layout"] = std::move(lay);
        Json rec = Json::array();
        for (const String& r : recent) { rec.pushBack(r.cStr()); }
        j["recent"] = std::move(rec);
        Json last = Json::array();
        for (const LastStage& e : lastStages) { last.pushBack(Json{ { "project", e.project.cStr() }, { "stage", e.stage.cStr() } }); }
        j["lastStages"] = std::move(last);
        Json show = Json::array();
        if (showInfo) { show.pushBack("info"); }
        if (showWarning) { show.pushBack("warning"); }
        if (showFailure) { show.pushBack("failure"); }
        j["log"] = Json{ { "show", std::move(show) } };
        j["theme"] = theme == Theme::DARK ? "dark" : "light";
        const Json pal = Json::parse(palette.data(), palette.size());
        j["palette"] = pal.isObject() ? pal : Json::object();
        Json cams = Json::array();
        for (const CameraEntry& e : cameras) {
            const ToolCamera::State& c = e.state;
            Json one = Json::object();
            one["stage"] = e.stage.cStr();
            one["position"] = { c.position.x, c.position.y, c.position.z };
            one["rotation"] = { c.rotation.x * 57.2957795f, c.rotation.y * 57.2957795f };
            one["pivot"] = { c.pivot.x, c.pivot.y, c.pivot.z };
            one["distance"] = c.distance;
            one["flySpeed"] = c.flySpeed;
            cams.pushBack(std::move(one));
        }
        j["cameras"] = std::move(cams);
        j["snap"] = Json{ { "move", snap.move }, { "rotate", snap.rotate }, { "scale", snap.scale } };
        j["gizmo"] = Json{ { "space", gizmoSpace == GizmoSpace::LOCAL ? "local" : "world" }, { "pivot", gizmoPivot == GizmoPivot::CENTER ? "center" : "last" } };
        j["overlay"] = Json{ { "grid", showGrid }, { "icons", showIcons } };
        j["external"] = Json{ { "accept", externalAccept }, { "humanWaitSeconds", humanWaitSeconds } };
        j["hotReload"] = hotReload;
        j["journal"] = Json{ { "suggestLines", journalSuggestLines } };
        j["visualStudio"] = visualStudio.cStr();
        j["scriptKey"] = scriptKey.cStr();
        j["download"] = Json{ { "android", downloadAndroid.cStr() }, { "web", downloadWeb.cStr() } };
        return j.dump(2) + "\n";
    }

    bool Settings::load(const String& path, Array<String>* issues) {
        std::error_code ec;
        const fs::path p = fs::u8path(path.cStr());
        if (!fs::exists(p, ec)) { return true; }
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            issues->pushBack("read");
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return parse(StringView(text.data(), text.size()), issues);
    }

    bool Settings::save(const String& path) const {
        std::error_code ec;
        const fs::path p = fs::u8path(path.cStr());
        if (p.has_parent_path()) { fs::create_directories(p.parent_path(), ec); }
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        const String text = write();
        if (!o || !o.write(text.data(), std::streamsize(text.size()))) { return false; }
        o.close();
        return bool(o);
    }

    void Settings::addRecent(const String& path) {
        recent.erase(yr::removeIf(recent.begin(), recent.end(), [&](const auto& e_) { return e_ == path; }), recent.end());
        recent.insert(recent.begin(), path.clone());
        if (recent.size() > MAX_RECENT) { recent.resize(MAX_RECENT); }
    }

    String Settings::lastStage(const String& project) const {
        for (const LastStage& e : lastStages) {
            if (e.project == project) { return e.stage.clone(); }
        }
        return String();
    }

    void Settings::setLastStage(const String& project, const String& stage) {
        if (project.empty() || stage.empty()) { return; }
        lastStages.erase(yr::removeIf(lastStages.begin(), lastStages.end(), [&](const LastStage& e) { return e.project == project; }), lastStages.end());
        lastStages.insert(lastStages.begin(), LastStage{ project.clone(), stage.clone() });
        if (lastStages.size() > MAX_LAST_STAGES) { lastStages.resize(MAX_LAST_STAGES); }
    }

    void Settings::rememberCamera(const String& stage, const ToolCamera::State& state) {
        if (stage.empty()) { return; }
        cameras.erase(yr::removeIf(cameras.begin(), cameras.end(), [&](const CameraEntry& e) { return e.stage == stage; }), cameras.end());
        cameras.insert(cameras.begin(), CameraEntry{ stage.clone(), state });
        if (cameras.size() > MAX_CAMERAS) { cameras.resize(MAX_CAMERAS); }
    }

    const ToolCamera::State* Settings::camera(const String& stage) const {
        for (const CameraEntry& e : cameras) {
            if (e.stage == stage) { return &e.state; }
        }
        return nullptr;
    }

    String Settings::defaultPath() {
#ifdef _WIN32
        // 툴은 Windows 만(축 11). 사용자 이름이 ASCII 밖이어도 맞게 넓은 문자로 읽습니다.
        const wchar_t* appdata = _wgetenv(L"APPDATA");
        if (!appdata || !*appdata) { return String(); }
        return String((fs::path(appdata) / "yerm" / "ouroboros.json").u8string().c_str());
#else
        const char* appdata = std::getenv("APPDATA");
        if (!appdata || !*appdata) { return String(); }
        return String((fs::u8path(appdata) / "yerm" / "ouroboros.json").u8string().c_str());
#endif
    }
}
