#include "yr_stage.h"

#include <cmath>
#include <cstring>

#include "yr_log.h"
#include "../../externals/nlohmann_json/json.hpp"

namespace yr {

    // ---------------------------------------------------------------- StageRegistry

    bool StageRegistry::insert(Part&& part) {
        if (part.name.empty() || byName.count(part.name) != 0) {
            YR_DEBUG_ALERT("stage registry: empty or duplicate part name", part.name);
            return false;
        }
        if (findType(part.typeId)) {
            YR_DEBUG_ALERT("stage registry: part type already registered as", findType(part.typeId)->name);
            return false;
        }
        // 칸 이름(옛 이름 포함)은 부품 안에서 유일하고, 파일 꼴이 쓰는 "type"·"node" 는 칸 이름이 될 수 없습니다.
        std::vector<const std::string*> names;
        for (const StageFieldDesc& f : part.fields) {
            names.push_back(&f.name);
            for (const std::string& o : f.oldNames) { names.push_back(&o); }
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i]->empty() || *names[i] == "type" || *names[i] == "node") {
                YR_DEBUG_ALERT("stage registry: reserved or empty field name in", part.name);
                return false;
            }
            for (size_t j = i + 1; j < names.size(); ++j) {
                if (*names[i] == *names[j]) {
                    YR_DEBUG_ALERT("stage registry: duplicate field name", *names[i]);
                    return false;
                }
            }
        }
        byName.emplace(part.name, parts.size());
        parts.push_back(std::make_unique<Part>(std::move(part)));
        return true;
    }

    const StageRegistry::Part* StageRegistry::find(std::string_view name) const {
        const auto it = byName.find(std::string(name));
        return it == byName.end() ? nullptr : parts[it->second].get();
    }

    const StageRegistry::Part* StageRegistry::findType(size_t id) const {
        for (const auto& p : parts) { if (p->typeId == id) { return p.get(); } }
        return nullptr;
    }

    // ---------------------------------------------------------------- Stage

    Stage::~Stage() {
        unload();
    }

    bool Stage::loadSync(AssetManager& assets, const char* path, const StageRegistry& registry) {
        const AssetOrder o = load(assets, path, registry);
        if (o != 0 && state_ == State::LOADING) { assets.wait(o); }
        return state_ == State::READY;
    }

    AssetOrder Stage::load(AssetManager& assets, const char* path, const StageRegistry& registry) {
        if (state_ == State::LOADING || state_ == State::READY) {
            YR_DEBUG_ALERT("stage: load while loading or placed", path);
            reason_ = Reason::BUSY;
            return 0;
        }
        state_ = State::LOADING;
        manager = &assets;
        const StageRegistry* reg = &registry;
        const AssetOrder o = assets.load<StageRecord>(path, [this, reg](AssetRef<StageRecord> r, AssetLoadResult result, uint32_t detail) {
            order = 0;
            loadResult_ = result;
            loadDetail_ = detail;
            if (result != AssetLoadResult::OK || !r.get()) {
                YR_DEBUG_ALERT("stage: stage file load failed", uint32_t(result), detail);
                reason_ = Reason::LOAD;
                state_ = State::FAILED;
                return;
            }
            state_ = State::EMPTY;
            if (place(*r, *reg)) { held = std::move(r); }
        });
        // 이미 캐시에 있어 그 자리에서 넣었으면 주문은 끝났습니다.
        order = state_ == State::LOADING ? o : 0;
        return o;
    }

    void Stage::unload() {
        if (state_ == State::LOADING && manager && order != 0) { manager->cancel(order); }
        order = 0;
        // ScopedEntity 를 놓으면 엔티티가 죽고, 다음 수거 패스에서 컴포넌트가 떨어집니다.
        nodes.clear();
        parts.clear();
        byKey.clear();
        held = AssetRef<StageRecord>();
        if (state_ != State::EMPTY) { state_ = State::UNLOADED; }
    }

    bool Stage::place(const StageRecord& record, const StageRegistry& registry) {
        if (state_ == State::LOADING || state_ == State::READY) {
            YR_DEBUG_ALERT("stage: place while loading or placed");
            reason_ = Reason::BUSY;
            return false;
        }
        nodes.clear();
        parts.clear();
        byKey.clear();
        stats_ = Stats{};
        failures_ = 0;
        reason_ = Reason::NONE;

        // 덮어쓰기: 품은 노드를 만날 때 쌓고, 그 품기가 끝나면 쓰이지 않은 것을 알리고 걷습니다.
        // target 은 장 안 전체 경로, scope 는 덮어쓰기를 적은 장의 경로 앞머리(참조 열쇠를 거기서 풂)입니다.
        struct ActiveOverride {
            const StageOverrideRecord* record;
            std::string target;
            std::string scope;
            bool used;
        };
        std::vector<ActiveOverride> overrides;

        // 기록 하나를 펼치는 자리. 품기를 만나면 쌓아 그 안을 먼저 다 펼칩니다(되부름 없이).
        struct Frame {
            const StageRecord* record;
            uint32_t next;
            /// 이 기록 노드들의 경로 앞머리("" 또는 "품은/").
            std::string prefix;
            /// 품은 노드의 장 번호(맨 위 기록이면 -1).
            int32_t embedNode;
            /// 품은 맨 위 노드 번호(맨 위 기록이면 -1).
            int32_t root;
            /// 기록 노드 번호 → 장 노드 번호.
            std::vector<uint32_t> map;
            /// 이 품기가 쌓은 덮어쓰기의 시작.
            size_t overrideBegin;
        };
        std::vector<Frame> stack;
        stack.push_back({ &record, 0, std::string(), -1, -1, std::vector<uint32_t>(record.nodes.size()), 0 });

        // 노드 참조: ① 에서 모으고 다 놓은 뒤 풉니다.
        struct PendingRef {
            uint32_t node;
            const StageRegistry::Part* part;
            const StageFieldDesc* field;
            std::string path;
        };
        std::vector<PendingRef> pending;
        std::unordered_map<std::string, uint32_t> byPath;

        Reason loadError = Reason::NONE;

        while (!stack.empty() && loadError == Reason::NONE) {
            Frame& frame = stack.back();
            if (frame.next >= frame.record->nodes.size()) {
                for (size_t i = frame.overrideBegin; i < overrides.size(); ++i) {
                    if (!overrides[i].used) {
                        YR_DEBUG_ALERT("stage: override target not found", overrides[i].target, overrides[i].record->type);
                        ++failures_;
                        reason_ = Reason::OVERRIDE_TARGET;
                    }
                }
                overrides.resize(frame.overrideBegin);
                stack.pop_back();
                continue;
            }
            const uint32_t recordIndex = frame.next++;
            const StageNodeRecord& rn = frame.record->nodes[recordIndex];
            const uint32_t nodeIndex = uint32_t(nodes.size());
            frame.map[recordIndex] = nodeIndex;

            Node node;
            node.owner = ScopedEntity();
            node.key = rn.key;
            node.embed = rn.embed;
            node.parent = (rn.parent >= 0 && uint32_t(rn.parent) < recordIndex) ? int32_t(frame.map[size_t(rn.parent)]) : frame.embedNode;
            node.embedRoot = frame.root;
            node.firstPart = uint32_t(parts.size());
            if (!rn.key.empty()) {
                node.path = frame.prefix + rn.key;
                if (!byPath.emplace(node.path, nodeIndex).second) {
                    YR_DEBUG_ALERT("stage: duplicate key", node.path);
                    loadError = Reason::DUPLICATE_KEY;
                    break;
                }
                if (node.path[0] != '#') {
                    if (!byKey.emplace(StageKey(node.path).hash, nodeIndex).second) {
                        YR_DEBUG_ALERT("stage: key hash collision", node.path);
                        loadError = Reason::KEY_COLLISION;
                        break;
                    }
                }
            }
            const Entity entity = *node.owner.get();
            const std::string scope = frame.prefix;
            nodes.push_back(std::move(node));

            // ---- 부품: 같은 이름은 처음 나온 자리에서 컴포넌트 하나로 모읍니다.
            for (size_t k = 0; k < rn.parts.size(); ++k) {
                bool seen = false;
                for (size_t j = 0; j < k; ++j) { if (rn.parts[j].type == rn.parts[k].type) { seen = true; break; } }
                if (seen) { continue; }
                const StageRegistry::Part* desc = registry.find(rn.parts[k].type);
                if (!desc) {
                    YR_DEBUG_ALERT("stage: unknown part", rn.parts[k].type);
                    ++failures_;
                    reason_ = Reason::UNKNOWN_PART;
                    continue;
                }

                // 칸마다 마지막 값(같은 칸이 여러 번이면 뒤가 이김). 런타임 엔티티와 시트 열쇠가 겹치면 런타임 값이 남습니다.
                struct Assign {
                    const StageFieldDesc* field;
                    const StageValue* value;
                    const std::string* scope;
                };
                std::vector<Assign> assigns;
                // 기록의 칸들(같은 부품이 여러 번이면 차례로), 그다음 덮어쓰기를 안쪽 것부터 바깥 것까지(바깥이 이김).
                const size_t ownCount = rn.parts.size();
                for (size_t s = k; s < ownCount + overrides.size(); ++s) {
                    const std::vector<StageFieldRecord>* fields = nullptr;
                    const std::string* fieldScope = nullptr;
                    if (s < ownCount) {
                        if (rn.parts[s].type != rn.parts[k].type) { continue; }
                        fields = &rn.parts[s].fields;
                        fieldScope = &scope;
                    }
                    else {
                        ActiveOverride& o = overrides[overrides.size() - 1 - (s - ownCount)];
                        if (o.target != nodes[nodeIndex].path || o.record->type != rn.parts[k].type) { continue; }
                        o.used = true;
                        fields = &o.record->fields;
                        fieldScope = &o.scope;
                    }
                    for (const StageFieldRecord& f : *fields) {
                        const StageFieldDesc* fd = nullptr;
                        for (const StageFieldDesc& c : desc->fields) {
                            if (c.name == f.name) { fd = &c; break; }
                            for (const std::string& old : c.oldNames) { if (old == f.name) { fd = &c; break; } }
                            if (fd) { break; }
                        }
                        if (!fd) {
                            YR_DEBUG_ALERT("stage: unknown field", desc->name, f.name);
                            ++failures_;
                            reason_ = Reason::UNKNOWN_FIELD;
                            continue;
                        }
                        Assign* existing = nullptr;
                        for (Assign& a : assigns) { if (a.field == fd) { existing = &a; break; } }
                        if (!existing) {
                            assigns.push_back({ fd, &f.value, fieldScope });
                            continue;
                        }
                        const bool runtimeThenSheet = existing->value->kind == StageValue::Kind::ENTITY &&
                                                      f.value.kind == StageValue::Kind::REF && !f.value.text.empty();
                        const bool sheetThenRuntime = f.value.kind == StageValue::Kind::ENTITY &&
                                                      existing->value->kind == StageValue::Kind::REF && !existing->value->text.empty();
#if YR_STAGE_REF_CHECK
                        if (runtimeThenSheet || sheetThenRuntime) {
                            YR_DEBUG_ALERT("stage: node ref has both runtime value and sheet key", desc->name, fd->name);
                            ++failures_;
                            reason_ = Reason::REF_CONFLICT;
                            if (sheetThenRuntime) { *existing = { fd, &f.value, fieldScope }; }
                            continue;
                        }
#else
                        if (runtimeThenSheet || sheetThenRuntime) {
                            // 판정을 끈 빌드: 시트 열쇠가 이깁니다.
                            if (runtimeThenSheet) { *existing = { fd, &f.value, fieldScope }; }
                            continue;
                        }
#endif
                        *existing = { fd, &f.value, fieldScope };
                    }
                }

                void* object = desc->add(entity);
                if (!object) {
                    YR_DEBUG_ALERT("stage: addComponent failed", desc->name);
                    ++failures_;
                    reason_ = Reason::UNKNOWN_PART;
                    continue;
                }
                parts.push_back(desc);
                ++nodes[nodeIndex].partCount;
                ++stats_.parts;

                // object 는 다음 dense 변경 전까지 유효합니다. 아래는 컴포넌트를 붙이지 않으므로 이 부품을 다 채울 때까지 씁니다.
                for (const Assign& a : assigns) {
                    const StageFieldDesc& fd = *a.field;
                    const StageValue& v = *a.value;
                    void* m = fd.address(object);
                    bool ok = false;
                    if (fd.type == StageFieldType::BOOL) {
                        if (v.kind == StageValue::Kind::BOOL) { *static_cast<bool*>(m) = v.flag; ok = true; }
                    }
                    else if (fd.type == StageFieldType::INT32) {
                        if (v.kind == StageValue::Kind::NUMBERS && v.count == 1 && std::floor(v.numbers[0]) == v.numbers[0] &&
                            v.numbers[0] >= -2147483648.0 && v.numbers[0] <= 2147483647.0) {
                            *static_cast<int32_t*>(m) = int32_t(v.numbers[0]);
                            ok = true;
                        }
                    }
                    else if (fd.type == StageFieldType::UINT32) {
                        if (v.kind == StageValue::Kind::NUMBERS && v.count == 1 && std::floor(v.numbers[0]) == v.numbers[0] &&
                            v.numbers[0] >= 0.0 && v.numbers[0] <= 4294967295.0) {
                            *static_cast<uint32_t*>(m) = uint32_t(v.numbers[0]);
                            ok = true;
                        }
                    }
                    else if (fd.type == StageFieldType::FLOAT) {
                        if (v.kind == StageValue::Kind::NUMBERS && v.count == 1) { *static_cast<float*>(m) = float(v.numbers[0]); ok = true; }
                    }
                    else if (fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 ||
                             fd.type == StageFieldType::VEC4 || fd.type == StageFieldType::QUAT) {
                        const uint8_t want = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : 4;
                        if (v.kind == StageValue::Kind::NUMBERS && v.count == want) {
                            // vec2·vec3·vec4·quat 은 모두 앞에 float entry[n] 을 둡니다.
                            float* e = static_cast<float*>(m);
                            for (uint8_t c = 0; c < want; ++c) { e[c] = float(v.numbers[c]); }
                            ok = true;
                        }
                    }
                    else if (fd.type == StageFieldType::STRING) {
                        if (v.kind == StageValue::Kind::STRING) { *static_cast<std::string*>(m) = v.text; ok = true; }
                    }
                    else if (fd.type == StageFieldType::ENUM) {
                        if (v.kind == StageValue::Kind::STRING) {
                            for (const StageEnumName& n : fd.enumNames) {
                                if (v.text != n.name) { continue; }
                                if (fd.enumBytes == 1) { const uint8_t x = uint8_t(n.value); std::memcpy(m, &x, 1); ok = true; }
                                else if (fd.enumBytes == 2) { const uint16_t x = uint16_t(n.value); std::memcpy(m, &x, 2); ok = true; }
                                else if (fd.enumBytes == 4) { const uint32_t x = uint32_t(n.value); std::memcpy(m, &x, 4); ok = true; }
                                else if (fd.enumBytes == 8) { const uint64_t x = uint64_t(n.value); std::memcpy(m, &x, 8); ok = true; }
                                else { ok = false; }
                                break;
                            }
                        }
                    }
                    else if (fd.type == StageFieldType::NODE_REF) {
                        Entity* em = static_cast<Entity*>(m);
                        if (v.kind == StageValue::Kind::ENTITY) {
                            *em = v.entity;
                            ok = true;
                        }
                        else if (v.kind == StageValue::Kind::REF) {
                            ok = true;
                            if (v.text.empty()) { continue; }   // 빈 열쇠: 넘어감(칸 그대로)
#if YR_STAGE_REF_CHECK
                            if (!detail::EntityInternal::isEmpty(*em)) {
                                YR_DEBUG_ALERT("stage: node ref already set at runtime, sheet key ignored", desc->name, fd.name);
                                ++failures_;
                                reason_ = Reason::REF_CONFLICT;
                                continue;
                            }
#endif
                            pending.push_back({ nodeIndex, desc, &fd, *a.scope + v.text });
                        }
                    }
                    else {
                        // 열거형 밖의 칸 형식
                        YR_DEBUG_ALERT("stage: unknown field type", uint32_t(fd.type));
                        ok = false;
                    }
                    if (!ok) {
                        YR_DEBUG_ALERT("stage: value does not fit field", desc->name, fd.name);
                        ++failures_;
                        reason_ = Reason::BAD_VALUE;
                    }
                }
            }

            // 덮어쓰기 중 부품 이름이 이 노드의 어느 부품과도 맞지 않는 것은 위에서 쓰이지 않아 품기가 끝날 때 알립니다.

            // ---- 품기: 안쪽 기록을 쌓아 다음 바퀴부터 그것을 펼칩니다.
            if (!rn.embed.empty()) {
                const StageRecord* inner = frame.record->embedded(recordIndex);
                if (!inner) {
                    YR_DEBUG_ALERT("stage: embedded record not bound", rn.embed);
                    loadError = Reason::EMBED_MISSING;
                    break;
                }
                bool cycle = false;
                for (const Frame& f : stack) { if (f.record == inner) { cycle = true; break; } }
                if (cycle) {
                    YR_DEBUG_ALERT("stage: embed cycle", rn.embed);
                    loadError = Reason::CYCLE;
                    break;
                }
                // 열쇠 없는 노드가 품은 것은 찾지 못하게 '#번호/' 를 앞머리로 둡니다(참조·덮어쓰기는 그 안에서 됨).
                const std::string innerPrefix = nodes[nodeIndex].path.empty() ? "#" + std::to_string(nodeIndex) + "/"
                                                                              : nodes[nodeIndex].path + "/";
                const size_t begin = overrides.size();
                for (const StageOverrideRecord& o : rn.overrides) { overrides.push_back({ &o, innerPrefix + o.node, scope, false }); }
                const int32_t root = frame.root >= 0 ? frame.root : int32_t(nodeIndex);
                // 이 push_back 뒤로 frame 은 무효입니다.
                stack.push_back({ inner, 0, innerPrefix, int32_t(nodeIndex), root, std::vector<uint32_t>(inner->nodes.size()), begin });
            }
        }

        if (loadError != Reason::NONE) {
            nodes.clear();
            parts.clear();
            byKey.clear();
            stats_ = Stats{};
            reason_ = loadError;
            state_ = State::FAILED;
            return false;
        }
        stats_.nodes = uint32_t(nodes.size());

        // ---- 노드 참조 풀기. 풀 열쇠가 없으면 통째로 건너뜁니다.
        if (!pending.empty()) {
            ++stats_.resolvePasses;
            for (const PendingRef& p : pending) {
                const auto it = byPath.find(p.path);
                if (it == byPath.end()) {
                    YR_DEBUG_ALERT("stage: node ref key not found", p.path);
                    ++failures_;
                    reason_ = Reason::REF_NOT_FOUND;
                    continue;
                }
                const Entity owner = *nodes[p.node].owner.get();
                void* object = p.part->get(owner);
                if (!object) { continue; }
                *static_cast<Entity*>(p.field->address(object)) = *nodes[it->second].owner.get();
                ++stats_.refsResolved;
            }
        }

        // ---- ② 준비 훅: 노드 순 → 부품 순. 훅이 컴포넌트를 붙여 dense 가 움직일 수 있어 부를 때마다 다시 찾습니다.
        for (const Node& n : nodes) {
            const Entity e = *n.owner.get();
            for (uint32_t i = 0; i < n.partCount; ++i) {
                const StageRegistry::Part* desc = parts[n.firstPart + i];
                if (!desc->ready) { continue; }
                void* object = desc->get(e);
                if (!object) { continue; }
                desc->ready(object, e);
                ++stats_.readyCalls;
            }
        }

        state_ = State::READY;
        return true;
    }

    Entity Stage::find(StageKey key) const {
        const auto it = byKey.find(key.hash);
        if (it == byKey.end() || !nodes[it->second].owner) { return Entity(nullptr); }
        return *nodes[it->second].owner.get();
    }

    Entity Stage::parent(StageKey key) const {
        const auto it = byKey.find(key.hash);
        if (it == byKey.end() || !nodes[it->second].owner) { return Entity(nullptr); }
        const int32_t p = nodes[it->second].parent;
        if (p < 0 || !nodes[size_t(p)].owner) { return Entity(nullptr); }
        return *nodes[size_t(p)].owner.get();
    }

    ScopedEntity Stage::detach(StageKey key) {
        const auto it = byKey.find(key.hash);
        if (it == byKey.end()) { return ScopedEntity(nullptr); }
        ScopedEntity out = std::move(nodes[it->second].owner);
        nodes[it->second].owner = ScopedEntity(nullptr);
        byKey.erase(it);
        return out;
    }

    size_t Stage::nodeCount() const {
        size_t n = 0;
        for (const Node& node : nodes) { if (node.owner) { ++n; } }
        return n;
    }

    std::string Stage::write(const StageRegistry& registry) const {
        using Json = nlohmann::ordered_json;
        const size_t count = nodes.size();

        // 맨 위 기록의 노드만 나무로 씁니다. 떼어 간 노드는 빠지고, 그 자식은 뿌리로 올라갑니다.
        std::vector<std::vector<uint32_t>> children(count);
        std::vector<uint32_t> roots;
        for (uint32_t i = 0; i < count; ++i) {
            if (nodes[i].embedRoot >= 0 || !nodes[i].owner) { continue; }
            const int32_t p = nodes[i].parent;
            if (p >= 0 && nodes[size_t(p)].owner) { children[size_t(p)].push_back(i); }
            else { roots.push_back(i); }
        }

        std::vector<Json> built(count);
        for (size_t i = count; i-- > 0;) {
            const Node& n = nodes[i];
            if (n.embedRoot >= 0 || !n.owner) { continue; }
            Json j = Json::object();
            if (!n.key.empty()) { j["key"] = n.key; }
            if (!n.embed.empty()) { j["embed"] = n.embed; }

            // 이 노드의 부품(override 아님)과, 품었으면 그 안 열쇠 있는 노드들의 부품(override)을 한 고리에서 씁니다.
            std::vector<uint32_t> sources;
            sources.push_back(uint32_t(i));
            if (!n.embed.empty() && !n.path.empty()) {
                for (uint32_t k = 0; k < count; ++k) {
                    if (nodes[k].embedRoot == int32_t(i) && nodes[k].owner && !nodes[k].path.empty() && nodes[k].path[0] != '#') {
                        sources.push_back(k);
                    }
                }
            }
            Json partsJson = Json::array();
            Json overridesJson = Json::array();
            for (uint32_t s : sources) {
                const Node& src = nodes[s];
                const bool isOverride = s != uint32_t(i);
                const Entity e = *src.owner.get();
                // 장이 붙인 부품(놓은 순) 다음에 런타임에 붙은 등록 부품(등록 순).
                for (uint32_t pi = 0; pi < src.partCount + registry.partCount(); ++pi) {
                    const StageRegistry::Part* desc = nullptr;
                    if (pi < src.partCount) {
                        desc = parts[src.firstPart + pi];
                    }
                    else {
                        desc = registry.partAt(pi - src.partCount);
                        bool placed = false;
                        for (uint32_t q = 0; q < src.partCount; ++q) { if (parts[src.firstPart + q] == desc) { placed = true; break; } }
                        if (placed) { continue; }
                    }
                    void* object = desc->get(e);
                    if (!object) { continue; }   // 런타임에 떼어졌거나 붙지 않은 부품
                    Json o = Json::object();
                    if (isOverride) { o["node"] = src.path.substr(n.path.size() + 1); }
                    o["type"] = desc->name;
                    for (const StageFieldDesc& fd : desc->fields) {
                        const void* m = fd.address(object);
                        if (fd.type == StageFieldType::BOOL) { o[fd.name] = *static_cast<const bool*>(m); }
                        else if (fd.type == StageFieldType::INT32) { o[fd.name] = *static_cast<const int32_t*>(m); }
                        else if (fd.type == StageFieldType::UINT32) { o[fd.name] = *static_cast<const uint32_t*>(m); }
                        else if (fd.type == StageFieldType::FLOAT) { o[fd.name] = double(*static_cast<const float*>(m)); }
                        else if (fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 ||
                                 fd.type == StageFieldType::VEC4 || fd.type == StageFieldType::QUAT) {
                            const uint8_t want = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : 4;
                            const float* f = static_cast<const float*>(m);
                            Json a = Json::array();
                            for (uint8_t c = 0; c < want; ++c) { a.push_back(double(f[c])); }
                            o[fd.name] = std::move(a);
                        }
                        else if (fd.type == StageFieldType::STRING) {
                            const std::string& t = *static_cast<const std::string*>(m);
                            o[fd.name] = (!t.empty() && t[0] == '@') ? "@" + t : t;
                        }
                        else if (fd.type == StageFieldType::ENUM) {
                            int64_t value = 0;
                            if (fd.enumBytes == 1) { uint8_t x; std::memcpy(&x, m, 1); value = fd.enumSigned ? int64_t(int8_t(x)) : int64_t(x); }
                            else if (fd.enumBytes == 2) { uint16_t x; std::memcpy(&x, m, 2); value = fd.enumSigned ? int64_t(int16_t(x)) : int64_t(x); }
                            else if (fd.enumBytes == 4) { uint32_t x; std::memcpy(&x, m, 4); value = fd.enumSigned ? int64_t(int32_t(x)) : int64_t(x); }
                            else if (fd.enumBytes == 8) { uint64_t x; std::memcpy(&x, m, 8); value = int64_t(x); }
                            else { continue; }
                            const char* name = nullptr;
                            for (const StageEnumName& en : fd.enumNames) { if (en.value == value) { name = en.name; break; } }
                            if (!name) {
                                YR_DEBUG_ALERT("stage write: enum value has no name", desc->name, fd.name, value);
                                continue;
                            }
                            o[fd.name] = name;
                        }
                        else if (fd.type == StageFieldType::NODE_REF) {
                            const Entity& target = *static_cast<const Entity*>(m);
                            std::string ref = "@";
                            if (!detail::EntityInternal::isEmpty(target)) {
                                for (const Node& t : nodes) {
                                    if (t.owner && *t.owner.get() == target && !t.path.empty() && t.path[0] != '#') { ref += t.path; break; }
                                }
                            }
                            o[fd.name] = ref;
                        }
                        else {
                            // 열거형 밖의 칸 형식: 쓰지 않음
                        }
                    }
                    (isOverride ? overridesJson : partsJson).push_back(std::move(o));
                }
            }
            if (!overridesJson.empty()) { j["override"] = std::move(overridesJson); }
            if (!partsJson.empty()) { j["parts"] = std::move(partsJson); }
            if (!children[i].empty()) {
                Json c = Json::array();
                for (uint32_t ci : children[i]) { c.push_back(std::move(built[ci])); }
                j["children"] = std::move(c);
            }
            built[i] = std::move(j);
        }

        Json doc = Json::object();
        doc["stage"] = STAGE_FILE_VERSION;
        Json top = Json::array();
        for (uint32_t ri : roots) { top.push_back(std::move(built[ri])); }
        doc["nodes"] = std::move(top);
        return doc.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
    }
}
