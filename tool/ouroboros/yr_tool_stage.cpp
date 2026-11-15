#include "yr_tool_stage.h"

#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_lit_asset.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    namespace fs = std::filesystem;

    StageDoc::StageDoc() : random_(uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) ^ 0x9e3779b97f4a7c15ull) {}

    StageDoc::~StageDoc() {
        // 장(엔티티)을 먼저 내리고 맥락을 놓음(풀은 컴포넌트와 함께 쥠 — 순서는 헤더의 선언 역순이지만 분명히 둠)
        stage_.unload();
    }

    bool StageDoc::create(Scene3D<>* scene, AssetManager* assets, GameParts parts, bool editing) {
        manager_ = assets;
        scene_ = scene;
        editing_ = editing;
        return resetParts(parts);
    }

    bool StageDoc::resetParts(GameParts parts) {
        stage_.unload();
        history_.clear();
        embedded_.clear();
        open_ = false;
        // 등록표·빌트인 맥락을 새로(장의 엔티티는 다음 수거 패스에서 떨어짐 — 맥락을 먼저 놓아도 됨, 소멸자와 같은 차례)
        registry_ = StageRegistry();
        context_ = makeUnique<StageSceneContext>(scene_);
        // 편집 표식을 먼저: 빌트인 등록(Part&& 길)은 표식과 상관없이 그대로이고 맥락이 표식을 기억함(편집 중 빈 메시 RenderItem),
        // 게임 부품은 표식이 켜진 채 등록(update·onReady 안 돎)
        registry_.setEditing(editing_);
        if (!context_->registerParts<LitMaterial>(registry_)) {
            LOGERROR("[tool] stage: built-in parts");
            return false;
        }
        const size_t builtin = registry_.partCount();
        if (parts) { parts(registry_); }
        LOGWITH("[tool] stage parts: built-in", builtin, "game", registry_.partCount() - builtin);
        return true;
    }

    void StageDoc::setAssetsDir(const String& assetsDir) {
        assets_ = assetsDir.clone();
        std::error_code ec;
        const fs::path root = fs::u8path(assetsDir.cStr());
        if (!fs::is_directory(root, ec)) { return; }
        Array<String> packs;
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".yrpack") { packs.pushBack(String(it->path().u8string().c_str())); }
        }
        std::sort(packs.begin(), packs.end());
        for (const String& p : packs) {
            if (std::find(attached_.begin(), attached_.end(), p) != attached_.end()) { continue; }
            if (attachAssetPack(p.cStr())) {
                attached_.pushBack(p.clone());
                LOGWITH("[tool] pack attached", p);
            }
            else { LOGERROR("[tool] pack attach failed", p, "reason", unsigned(lastAssetReason())); }
        }
    }

    Array<String> StageDoc::listFiles(const char* extension) const {
        Array<String> out;
        std::error_code ec;
        const fs::path root = fs::u8path(assets_.cStr());
        if (assets_.empty() || !fs::is_directory(root, ec)) { return out; }
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) { continue; }
            const fs::path& p = it->path();
            if (p.extension() == ".yrpack" || (extension && p.extension().u8string() != extension)) { continue; }
            out.pushBack(String(p.lexically_relative(root).generic_u8string().c_str()));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    bool StageDoc::parseBound(StringView text, StageRecord* out, String* error) {
        uint32_t line = 0;
        const StageRecord::Result r = StageRecord::parse(text.data(), text.size(), out, &line);
        if (r != StageRecord::Result::OK) {
            *error = "parse result " + String::number(unsigned(r)) + " line " + String::number(line);
            return false;
        }
        // 품기: assets 의 낱개 파일(경로마다 한 번 읽고 기록을 나눠 씀). 돌고 도는 품기는 놓을 때 장이 막습니다(CYCLE).
        Array<StageRecord*> todo{ out };
        while (!todo.empty()) {
            StageRecord* rec = todo.back();
            todo.popBack();
            for (size_t i = 0; i < rec->nodes.size(); ++i) {
                const String& path = rec->nodes[i].embed;
                if (path.empty()) { continue; }
                AssetRef<StageRecord>* it = embedded_.find(path);
                if (!it) {
                    std::ifstream f(fs::u8path(assets_.cStr()) / fs::u8path(path.cStr()), std::ios::binary);
                    if (!f) {
                        *error = "embedded stage not found: " + path;
                        return false;
                    }
                    std::stringstream ss;
                    ss << f.rdbuf();
                    const std::string inner = ss.str();
                    StageRecord parsed;
                    const StageRecord::Result ir = StageRecord::parse(inner.data(), inner.size(), &parsed, &line);
                    if (ir != StageRecord::Result::OK) {
                        *error = "embedded stage " + path + ": parse result " + String::number(unsigned(ir)) + " line " + String::number(line);
                        return false;
                    }
                    it = embedded_.tryEmplace(path.clone(), makeShared<StageRecord, true>(std::move(parsed))).first;
                    todo.pushBack(it->get());
                }
                rec->bindEmbed(i, *it);
            }
        }
        return true;
    }

    bool StageDoc::open(const String& path, String* error) {
        std::ifstream f(fs::u8path(assets_.cStr()) / fs::u8path(path.cStr()), std::ios::binary);
        if (!f) {
            *error = "cannot read " + path;
            return false;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        embedded_.clear();
        StageRecord record;
        const std::string text = ss.str();
        if (!parseBound(StringView(text.data(), text.size()), &record, error)) { return false; }
        stage_.unload();
        history_.clear();
        open_ = false;
        // 빈 장에 넣기로 놓음(애셋 칸은 관리자에서 그 자리에서 받음)
        if (stage_.insert(Stage::NONE, 0, record, registry_, manager_) == Stage::NONE && !record.nodes.empty()) {
            *error = "place failed, reason " + String::number(unsigned(stage_.lastReason()));
            stage_.unload();
            return false;
        }
        if (stage_.failures()) { LOGWARN("[tool] stage", path, "field errors", stage_.failures(), "last reason", unsigned(stage_.lastReason())); }
        const uint32_t fixed = assignIds();
        path_ = path.clone();
        open_ = true;
        history_.markSaved();
        LOGWITH("[tool] stage opened", path, "nodes", stage_.nodeCount(), "new ids", fixed);
        return true;
    }

    bool StageDoc::openNew(const String& path, String* error) {
        std::error_code ec;
        if (fs::exists(fs::u8path(assets_.cStr()) / fs::u8path(path.cStr()), ec)) { return open(path, error); }
        if (path.empty() || assets_.empty()) {
            *error = "no path";
            return false;
        }
        embedded_.clear();
        stage_.unload();
        history_.clear();
        StageRecord empty;
        stage_.insert(Stage::NONE, 0, empty, registry_, manager_);
        path_ = path.clone();
        open_ = true;
        history_.markSaved();
        LOGWITH("[tool] new stage", path);
        return true;
    }

    bool StageDoc::save(String* error) {
        if (!open_) {
            *error = "no stage";
            return false;
        }
        const String text = stage_.write(registry_);
        const fs::path file = fs::u8path(assets_.cStr()) / fs::u8path(path_.cStr());
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        fs::path tmp = file;
        tmp += ".tmp";
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            if (!o || !o.write(text.data(), std::streamsize(text.size()))) {
                *error = "cannot write " + String(tmp.u8string().c_str());
                return false;
            }
        }
        fs::rename(tmp, file, ec);
        if (ec) {
            *error = "cannot replace " + String(file.u8string().c_str()) + ": " + ec.message().c_str();
            return false;
        }
        history_.markSaved();
        LOGWITH("[tool] stage saved", path_, "bytes", text.size());
        return true;
    }

    uint64_t StageDoc::freshId() {
        for (;;) {
            const uint64_t id = random_();
            if (id == 0) { continue; }
            bool used = false;
            for (uint32_t i = 0; i < stage_.nodeSlots() && !used; ++i) { used = stage_.nodeView(i).id == id; }
            if (!used) { return id; }
        }
    }

    uint32_t StageDoc::assignIds() {
        uint32_t fixed = 0;
        Set<Pair<uint64_t, uint64_t>> seen;
        // 칸 번호 순(품은 노드가 안쪽보다 앞)이라 품은 노드의 번호를 먼저 고친 뒤 안쪽의 범위를 셉니다.
        for (uint32_t i = 0; i < stage_.nodeSlots(); ++i) {
            const Stage::NodeView v = stage_.nodeView(i);
            if (detail::EntityInternal::isEmpty(v.entity) || v.expanded) { continue; }   // 떼어 간 것·모델 펼치기 노드는 번호 없음
            if (v.id != 0 && seen.insert(Pair<uint64_t, uint64_t>{ v.scope, v.id })) { continue; }
            if (v.id != 0 && v.embedRoot == Stage::NONE) { LOGWARN("[tool] duplicate node id renumbered:", String(v.path), v.id); }
            uint64_t id = 0;
            if (v.embedRoot != Stage::NONE && v.id == 0) {
                // 품은 장의 안쪽 노드(파일에 번호 없음): 품은 노드 안 경로(열쇠 없으면 품은 맨 위 노드에서의 칸 거리)로 정해진 번호 —
                // 품은 노드를 다시 놓아도(편집 API) 같은 번호가 되어 명령이 다시 찾음. 범위가 품은 노드마다 다름.
                const size_t slash = v.path.find('/');
                const String local = (slash != StringView::NPOS && v.path[0] != '#') ? String(v.path.substr(slash + 1))
                                                                                             : "#" + String::number(i - v.embedRoot);
                id = StageKey(local).hash;
                if (id == 0 || !seen.insert(Pair<uint64_t, uint64_t>{ v.scope, id })) { id = freshId(); }
            }
            else { id = freshId(); }
            stage_.setNodeId(i, id);
            seen.insert(Pair<uint64_t, uint64_t>{ v.scope, id });
            if (v.embedRoot == Stage::NONE) { ++fixed; }
        }
        return fixed;
    }
}
