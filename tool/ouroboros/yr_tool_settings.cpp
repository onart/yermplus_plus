#include "yr_tool_settings.h"
#include "../../externals/nlohmann_json/json.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace yr::tool {

    namespace fs = std::filesystem;
    using Json = nlohmann::ordered_json;

    Settings::Settings() : layout(defaultLayout()) {}

    std::unique_ptr<DockNode> Settings::defaultLayout() {
        // tree | ((viewport / log) | inspector)
        auto top = std::make_unique<DockNode>();
        top->kind = DockNode::Kind::SPLIT;
        top->ratio = 0.2f;
        top->first = std::make_unique<DockNode>();
        top->first->panels.push_back("tree");
        top->second = std::make_unique<DockNode>();
        DockNode* right = top->second.get();
        right->kind = DockNode::Kind::SPLIT;
        right->ratio = 0.75f;
        right->second = std::make_unique<DockNode>();
        right->second->panels.push_back("inspector");
        right->first = std::make_unique<DockNode>();
        DockNode* centre = right->first.get();
        centre->kind = DockNode::Kind::SPLIT;
        centre->column = true;
        centre->ratio = 0.7f;
        centre->first = std::make_unique<DockNode>();
        centre->first->panels.push_back("viewport");
        centre->second = std::make_unique<DockNode>();
        centre->second->panels.push_back("log");
        centre->second->panels.push_back("game");
        return top;
    }

    bool Settings::parse(const std::string& text, std::vector<std::string>* issues) {
        const Json j = Json::parse(text, nullptr, false);
        if (j.is_discarded() || !j.is_object()) {
            issues->push_back("json");
            *this = Settings();
            return false;
        }
        const size_t before = issues->size();
        for (auto it = j.begin(); it != j.end(); ++it) {
            const std::string& key = it.key();
            const Json& v = it.value();
            if (key == "version") {
                if (!v.is_number_integer() || v.get<int64_t>() < 1 || v.get<int64_t>() > VERSION) { issues->push_back("version"); }
            }
            else if (key == "window") {
                // width·height 는 꼭, x·y 는 둘 다 있거나 둘 다 없음, maximized·fullscreen 은 있으면 참거짓. 그 밖의 칸이 있으면 틀림.
                const auto w = v.is_object() ? v.find("width") : v.end();
                const auto h = v.is_object() ? v.find("height") : v.end();
                const auto px = v.is_object() ? v.find("x") : v.end();
                const auto py = v.is_object() ? v.find("y") : v.end();
                const auto mx = v.is_object() ? v.find("maximized") : v.end();
                const auto fs = v.is_object() ? v.find("fullscreen") : v.end();
                const bool hasPos = px != v.end() && py != v.end();
                const size_t expected = 2 + (hasPos ? 2 : 0) + (mx != v.end() ? 1 : 0) + (fs != v.end() ? 1 : 0);
                const bool ok = v.is_object() && v.size() == expected && w != v.end() && h != v.end() && w->is_number_integer() && h->is_number_integer()
                    && w->get<int64_t>() >= 200 && w->get<int64_t>() <= 16384 && h->get<int64_t>() >= 150 && h->get<int64_t>() <= 16384
                    && (!hasPos || (px->is_number_integer() && py->is_number_integer() && std::abs(px->get<int64_t>()) <= 100000
                                    && std::abs(py->get<int64_t>()) <= 100000))
                    && (mx == v.end() || mx->is_boolean()) && (fs == v.end() || fs->is_boolean());
                if (ok) {
                    width = int(w->get<int64_t>());
                    height = int(h->get<int64_t>());
                    positioned = hasPos;
                    x = hasPos ? int(px->get<int64_t>()) : 0;
                    y = hasPos ? int(py->get<int64_t>()) : 0;
                    maximized = mx != v.end() && mx->get<bool>();
                    fullscreen = fs != v.end() && fs->get<bool>();
                }
                else { issues->push_back("window"); }
            }
            else if (key == "recent") {
                std::vector<std::string> r;
                bool ok = v.is_array();
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    ok = v[i].is_string() && !v[i].get_ref<const std::string&>().empty();
                    if (ok && std::find(r.begin(), r.end(), v[i].get_ref<const std::string&>()) == r.end() && r.size() < MAX_RECENT) {
                        r.push_back(v[i].get<std::string>());
                    }
                }
                if (ok) { recent = std::move(r); }
                else { issues->push_back("recent"); }
            }
            else if (key == "log") {
                const auto show = v.is_object() ? v.find("show") : v.end();
                bool ok = v.is_object() && v.size() == 1 && show != v.end() && show->is_array();
                bool info = false, warning = false, failure = false;
                for (size_t i = 0; ok && i < show->size(); ++i) {
                    const Json& s = (*show)[i];
                    const std::string name = s.is_string() ? s.get<std::string>() : std::string();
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
                else { issues->push_back("log"); }
            }
            else if (key == "theme") {
                if (v == "light") { theme = Theme::LIGHT; }
                else if (v == "dark") { theme = Theme::DARK; }
                else { issues->push_back("theme"); }
            }
            else if (key == "lastStages") {
                // 항목마다 project·stage(빈 글 아님) 둘만. 틀린 항목이 있으면 통째로 버림. 같은 프로젝트는 앞 것만.
                std::vector<LastStage> list;
                bool ok = v.is_array();
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    const Json& c = v[i];
                    ok = c.is_object() && c.size() == 2 && c.contains("project") && c["project"].is_string() && !c["project"].get_ref<const std::string&>().empty()
                        && c.contains("stage") && c["stage"].is_string() && !c["stage"].get_ref<const std::string&>().empty();
                    if (!ok) { break; }
                    LastStage e{ c["project"].get<std::string>(), c["stage"].get<std::string>() };
                    if (list.size() < MAX_LAST_STAGES
                        && std::find_if(list.begin(), list.end(), [&](const LastStage& x) { return x.project == e.project; }) == list.end()) {
                        list.push_back(std::move(e));
                    }
                }
                if (ok) { lastStages = std::move(list); }
                else { issues->push_back("lastStages"); }
            }
            else if (key == "palette") {
                if (v.is_object()) { palette = v.dump(); }
                else { issues->push_back("palette"); }
            }
            else if (key == "cameras") {
                // 항목마다 칸 여섯이 다 있어야 하고 값이 맞아야 함. 틀린 항목이 있으면 통째로 버림.
                std::vector<CameraEntry> list;
                bool ok = v.is_array();
                auto numbers = [](const Json& a, size_t n, float* out) {
                    if (!a.is_array() || a.size() != n) { return false; }
                    for (size_t i = 0; i < n; ++i) {
                        if (!a[i].is_number()) { return false; }
                        out[i] = float(a[i].get<double>());
                    }
                    return true;
                };
                for (size_t i = 0; ok && i < v.size(); ++i) {
                    const Json& c = v[i];
                    float p[3] = {}, r[2] = {}, q[3] = {};
                    ok = c.is_object() && c.size() == 6 && c.contains("stage") && c["stage"].is_string() && !c["stage"].get_ref<const std::string&>().empty()
                        && c.contains("position") && numbers(c["position"], 3, p) && c.contains("rotation") && numbers(c["rotation"], 2, r)
                        && c.contains("pivot") && numbers(c["pivot"], 3, q) && c.contains("distance") && c["distance"].is_number()
                        && c.contains("flySpeed") && c["flySpeed"].is_number();
                    if (!ok) { break; }
                    CameraEntry e;
                    e.stage = c["stage"].get<std::string>();
                    e.state.position = vec3(p[0], p[1], p[2]);
                    e.state.rotation = vec2(r[0] * 0.0174532925f, r[1] * 0.0174532925f);
                    e.state.pivot = vec3(q[0], q[1], q[2]);
                    e.state.distance = float(c["distance"].get<double>());
                    e.state.flySpeed = float(c["flySpeed"].get<double>());
                    ToolCamera check;
                    ok = check.setState(e.state);
                    if (ok && list.size() < MAX_CAMERAS
                        && std::find_if(list.begin(), list.end(), [&](const CameraEntry& x) { return x.stage == e.stage; }) == list.end()) {
                        list.push_back(std::move(e));
                    }
                }
                if (ok) { cameras = std::move(list); }
                else { issues->push_back("cameras"); }
            }
            else if (key == "snap") {
                const char* names[3] = { "move", "rotate", "scale" };
                float values[3] = {};
                bool ok = v.is_object() && v.size() == 3;
                for (int i = 0; ok && i < 3; ++i) {
                    ok = v.contains(names[i]) && v[names[i]].is_number() && v[names[i]].get<double>() > 0 && v[names[i]].get<double>() <= 1e6;
                    if (ok) { values[i] = float(v[names[i]].get<double>()); }
                }
                if (ok) {
                    snap.move = values[0];
                    snap.rotate = values[1];
                    snap.scale = values[2];
                }
                else { issues->push_back("snap"); }
            }
            else if (key == "gizmo") {
                const bool ok = v.is_object() && v.size() == 2 && v.contains("space") && (v["space"] == "world" || v["space"] == "local")
                    && v.contains("pivot") && (v["pivot"] == "last" || v["pivot"] == "center");
                if (ok) {
                    gizmoSpace = v["space"] == "local" ? GizmoSpace::LOCAL : GizmoSpace::WORLD;
                    gizmoPivot = v["pivot"] == "center" ? GizmoPivot::CENTER : GizmoPivot::LAST;
                }
                else { issues->push_back("gizmo"); }
            }
            else if (key == "overlay") {
                const bool ok = v.is_object() && v.size() == 2 && v.contains("grid") && v["grid"].is_boolean() && v.contains("icons") && v["icons"].is_boolean();
                if (ok) {
                    showGrid = v["grid"].get<bool>();
                    showIcons = v["icons"].get<bool>();
                }
                else { issues->push_back("overlay"); }
            }
            else if (key == "hotReload") {
                if (v.is_boolean()) { hotReload = v.get<bool>(); }
                else { issues->push_back("hotReload"); }
            }
            else if (key == "visualStudio") {
                if (v.is_string()) { visualStudio = v.get<std::string>(); }
                else { issues->push_back("visualStudio"); }
            }
            else if (key == "external") {
                const bool ok = v.is_object() && v.size() == 2 && v.contains("accept") && v["accept"].is_boolean() && v.contains("humanWaitSeconds")
                    && v["humanWaitSeconds"].is_number() && v["humanWaitSeconds"].get<double>() >= 0.0 && v["humanWaitSeconds"].get<double>() <= 600.0;
                if (ok) {
                    externalAccept = v["accept"].get<bool>();
                    humanWaitSeconds = v["humanWaitSeconds"].get<float>();
                }
                else { issues->push_back("external"); }
            }
            else if (key == "layout") {
                // 갈래를 차례로(깊이 우선) 풂. 모르는 패널·겹친 패널·빈 tabs·틀린 칸이면 통째로 기본 배치.
                auto top = std::make_unique<DockNode>();
                std::vector<std::pair<const Json*, DockNode*>> stack{ { &v, top.get() } };
                std::vector<std::string> seen;
                bool ok = true;
                size_t nodes = 0;
                while (ok && !stack.empty()) {
                    const Json& src = *stack.back().first;
                    DockNode* dst = stack.back().second;
                    stack.pop_back();
                    ok = src.is_object() && ++nodes <= 64;
                    if (!ok) { break; }
                    if (src.contains("split")) {
                        const auto sp = src.find("split"), ra = src.find("ratio"), fi = src.find("first"), se = src.find("second");
                        ok = src.size() == 4 && sp->is_string() && (*sp == "row" || *sp == "column") && ra != src.end() && ra->is_number()
                            && ra->get<double>() >= 0 && ra->get<double>() <= 1 && fi != src.end() && se != src.end();
                        if (!ok) { break; }
                        dst->kind = DockNode::Kind::SPLIT;
                        dst->column = *sp == "column";
                        dst->ratio = float(ra->get<double>());
                        dst->first = std::make_unique<DockNode>();
                        dst->second = std::make_unique<DockNode>();
                        stack.push_back({ &*se, dst->second.get() });
                        stack.push_back({ &*fi, dst->first.get() });
                    }
                    else if (src.contains("tabs")) {
                        const auto ta = src.find("tabs"), sel = src.find("selected");
                        ok = (src.size() == 1 || (src.size() == 2 && sel != src.end() && sel->is_number_integer())) && ta->is_array() && !ta->empty();
                        for (size_t i = 0; ok && i < ta->size(); ++i) {
                            const Json& p = (*ta)[i];
                            const std::string name = p.is_string() ? p.get<std::string>() : std::string();
                            ok = std::find(std::begin(PANELS), std::end(PANELS), name) != std::end(PANELS)
                                && std::find(seen.begin(), seen.end(), name) == seen.end();
                            if (ok) {
                                seen.push_back(name);
                                dst->panels.push_back(name);
                            }
                        }
                        if (!ok) { break; }
                        dst->kind = DockNode::Kind::TABS;
                        const int64_t s = sel != src.end() ? sel->get<int64_t>() : 0;
                        dst->selected = s >= 0 && size_t(s) < dst->panels.size() ? uint32_t(s) : 0;
                    }
                    else { ok = false; }
                }
                if (ok) {
                    // 빠진 패널은 첫 tabs(깊이 우선)의 끝에. game(T5 에서 생김)은 log 가 든 tabs 의 끝에
                    DockNode* firstTabs = nullptr;
                    DockNode* logTabs = nullptr;
                    std::vector<DockNode*> walk{ top.get() };
                    while (!walk.empty()) {
                        DockNode* n = walk.back();
                        walk.pop_back();
                        if (n->kind == DockNode::Kind::TABS) {
                            if (!firstTabs) { firstTabs = n; }
                            if (std::find(n->panels.begin(), n->panels.end(), "log") != n->panels.end()) { logTabs = n; }
                        }
                        else {
                            walk.push_back(n->second.get());
                            walk.push_back(n->first.get());
                        }
                    }
                    for (const char* p : PANELS) {
                        if (std::find(seen.begin(), seen.end(), p) != seen.end()) { continue; }
                        DockNode* into = std::string(p) == "game" && logTabs ? logTabs : firstTabs;
                        into->panels.push_back(p);
                    }
                    layout = std::move(top);
                }
                else {
                    layout = defaultLayout();
                    issues->push_back("layout");
                }
            }
            else { issues->push_back(key); }
        }
        return issues->size() == before;
    }

    std::string Settings::write() const {
        Json j = Json::object();
        j["version"] = VERSION;
        j["window"] = Json{ { "width", width }, { "height", height }, { "maximized", maximized }, { "fullscreen", fullscreen } };
        if (positioned) {
            j["window"]["x"] = x;
            j["window"]["y"] = y;
        }
        // 배치: 갈래마다 자리(Json*)를 먼저 채우고 자식 자리를 쌓음
        Json lay;
        std::vector<std::pair<const DockNode*, Json*>> stack{ { layout.get(), &lay } };
        while (!stack.empty()) {
            const DockNode* n = stack.back().first;
            Json* out = stack.back().second;
            stack.pop_back();
            if (!n) { continue; }
            if (n->kind == DockNode::Kind::SPLIT) {
                *out = Json::object();
                (*out)["split"] = n->column ? "column" : "row";
                (*out)["ratio"] = double(n->ratio);
                (*out)["first"] = Json::object();
                (*out)["second"] = Json::object();
                stack.push_back({ n->second.get(), &(*out)["second"] });
                stack.push_back({ n->first.get(), &(*out)["first"] });
            }
            else {
                *out = Json::object();
                (*out)["tabs"] = n->panels;
                (*out)["selected"] = n->selected;
            }
        }
        j["layout"] = std::move(lay);
        j["recent"] = recent;
        Json last = Json::array();
        for (const LastStage& e : lastStages) { last.push_back(Json{ { "project", e.project }, { "stage", e.stage } }); }
        j["lastStages"] = std::move(last);
        Json show = Json::array();
        if (showInfo) { show.push_back("info"); }
        if (showWarning) { show.push_back("warning"); }
        if (showFailure) { show.push_back("failure"); }
        j["log"] = Json{ { "show", std::move(show) } };
        j["theme"] = theme == Theme::DARK ? "dark" : "light";
        const Json pal = Json::parse(palette, nullptr, false);
        j["palette"] = pal.is_object() ? pal : Json::object();
        Json cams = Json::array();
        for (const CameraEntry& e : cameras) {
            const ToolCamera::State& c = e.state;
            Json one = Json::object();
            one["stage"] = e.stage;
            one["position"] = { c.position.x, c.position.y, c.position.z };
            one["rotation"] = { c.rotation.x * 57.2957795f, c.rotation.y * 57.2957795f };
            one["pivot"] = { c.pivot.x, c.pivot.y, c.pivot.z };
            one["distance"] = c.distance;
            one["flySpeed"] = c.flySpeed;
            cams.push_back(std::move(one));
        }
        j["cameras"] = std::move(cams);
        j["snap"] = Json{ { "move", snap.move }, { "rotate", snap.rotate }, { "scale", snap.scale } };
        j["gizmo"] = Json{ { "space", gizmoSpace == GizmoSpace::LOCAL ? "local" : "world" }, { "pivot", gizmoPivot == GizmoPivot::CENTER ? "center" : "last" } };
        j["overlay"] = Json{ { "grid", showGrid }, { "icons", showIcons } };
        j["external"] = Json{ { "accept", externalAccept }, { "humanWaitSeconds", humanWaitSeconds } };
        j["hotReload"] = hotReload;
        j["visualStudio"] = visualStudio;
        return j.dump(2) + "\n";
    }

    bool Settings::load(const std::string& path, std::vector<std::string>* issues) {
        std::error_code ec;
        const fs::path p = fs::u8path(path);
        if (!fs::exists(p, ec)) { return true; }
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            issues->push_back("read");
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return parse(text, issues);
    }

    bool Settings::save(const std::string& path) const {
        std::error_code ec;
        const fs::path p = fs::u8path(path);
        if (p.has_parent_path()) { fs::create_directories(p.parent_path(), ec); }
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        const std::string text = write();
        if (!o || !o.write(text.data(), std::streamsize(text.size()))) { return false; }
        o.close();
        return bool(o);
    }

    void Settings::addRecent(const std::string& path) {
        recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
        recent.insert(recent.begin(), path);
        if (recent.size() > MAX_RECENT) { recent.resize(MAX_RECENT); }
    }

    std::string Settings::lastStage(const std::string& project) const {
        for (const LastStage& e : lastStages) {
            if (e.project == project) { return e.stage; }
        }
        return std::string();
    }

    void Settings::setLastStage(const std::string& project, const std::string& stage) {
        if (project.empty() || stage.empty()) { return; }
        lastStages.erase(std::remove_if(lastStages.begin(), lastStages.end(), [&](const LastStage& e) { return e.project == project; }), lastStages.end());
        lastStages.insert(lastStages.begin(), LastStage{ project, stage });
        if (lastStages.size() > MAX_LAST_STAGES) { lastStages.resize(MAX_LAST_STAGES); }
    }

    void Settings::rememberCamera(const std::string& stage, const ToolCamera::State& state) {
        if (stage.empty()) { return; }
        cameras.erase(std::remove_if(cameras.begin(), cameras.end(), [&](const CameraEntry& e) { return e.stage == stage; }), cameras.end());
        cameras.insert(cameras.begin(), CameraEntry{ stage, state });
        if (cameras.size() > MAX_CAMERAS) { cameras.resize(MAX_CAMERAS); }
    }

    const ToolCamera::State* Settings::camera(const std::string& stage) const {
        for (const CameraEntry& e : cameras) {
            if (e.stage == stage) { return &e.state; }
        }
        return nullptr;
    }

    std::string Settings::defaultPath() {
#ifdef _WIN32
        // 툴은 Windows 만(축 11). 사용자 이름이 ASCII 밖이어도 맞게 넓은 문자로 읽습니다.
        const wchar_t* appdata = _wgetenv(L"APPDATA");
        if (!appdata || !*appdata) { return std::string(); }
        return (fs::path(appdata) / "yerm" / "ouroboros.json").u8string();
#else
        const char* appdata = std::getenv("APPDATA");
        if (!appdata || !*appdata) { return std::string(); }
        return (fs::u8path(appdata) / "yerm" / "ouroboros.json").u8string();
#endif
    }
}
