#include "yr_stage.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "yr_log.h"
#include "yr_json.h"
#include "yr_unique_ptr.h"

// 장 데이터 오류(불러오기·놓기의 값·키·애셋·마무리·펼치기 실패) 알림. 편집 표식(툴, spec-17 축 6-3)이면 편집 중의 틀린 값으로
// 툴을 멈추지 않게 LOGWARN, 아니면(게임) YR_DEBUG_ALERT. 실패 셈·reason 은 부르는 쪽이 그대로 둡니다. 등록 오류·API 오용은 늘 YR_DEBUG_ALERT.
#define YR_STAGE_DATA_ALERT(...) do { if (editing_) { LOGWARN(__VA_ARGS__); } else { YR_DEBUG_ALERT(__VA_ARGS__); } } while (0)

namespace yr {

    // ---------------------------------------------------------------- StageRegistry

    bool StageRegistry::registerPart(Part&& part) {
        if (!part.add || !part.get || !part.expand != !part.expandBuild) {
            YR_DEBUG_ALERT("stage registry: part without add/get or with half an expand pair", part.name);
            return false;
        }
        if (part.name.empty() || byName.contains(part.name)) {
            YR_DEBUG_ALERT("stage registry: empty or duplicate part name", part.name);
            return false;
        }
        if (findType(part.typeId)) {
            YR_DEBUG_ALERT("stage registry: part type already registered as", findType(part.typeId)->name);
            return false;
        }
        // 칸 이름(옛 이름 포함)은 부품 안에서 유일하고, 파일 꼴이 쓰는 "type"·"node" 는 칸 이름이 될 수 없습니다.
        Array<const String*> names;
        for (const StageFieldDesc& f : part.fields) {
            // 주소 칸이거나 접근자 짝이 있어야 하고, 애셋 칸은 주문 함수와 (주소 칸이면) 넣는 함수가 있어야 합니다.
            const bool access = f.direct() ? (f.type != StageFieldType::ASSET || f.assetAssign) : (f.set && (f.get || f.type == StageFieldType::ASSET));
            if (!access || (f.type == StageFieldType::ASSET && !f.assetLoad) || !f.assetMore != !f.assetJoin) {
                YR_DEBUG_ALERT("stage registry: field without accessors", part.name, f.name);
                return false;
            }
            names.pushBack(&f.name);
            for (const String& o : f.oldNames) { names.pushBack(&o); }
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
        byName.tryEmplace(part.name.clone(), parts.size());
#if YR_UPDATE_PROFILE
        detail::nameUpdateProfile(part.typeId, part.name.cStr());   // update 프로파일의 줄 이름(spec-45 V)
#endif
        parts.pushBack(makeUnique<Part>(std::move(part)));
        return true;
    }

    bool StageRegistry::replacePart(Part&& part) {
        const auto it = byName.locate(part.name.view());
        if (it == byName.end()) {
            YR_DEBUG_ALERT("stage registry: replacing an unknown part", part.name);
            return false;
        }
        Part& at = *parts[it->second];
        if (!part.add || !part.get || !part.expand != !part.expandBuild) {
            YR_DEBUG_ALERT("stage registry: part without add/get or with half an expand pair", part.name);
            return false;
        }
        const Part* same = findType(part.typeId);
        if (same && same != &at) {
            YR_DEBUG_ALERT("stage registry: part type already registered as", same->name);
            return false;
        }
        // 칸 검사 — registerPart 와 같음
        Array<const String*> names;
        for (const StageFieldDesc& f : part.fields) {
            const bool access = f.direct() ? (f.type != StageFieldType::ASSET || f.assetAssign) : (f.set && (f.get || f.type == StageFieldType::ASSET));
            if (!access || (f.type == StageFieldType::ASSET && !f.assetLoad) || !f.assetMore != !f.assetJoin) {
                YR_DEBUG_ALERT("stage registry: field without accessors", part.name, f.name);
                return false;
            }
            names.pushBack(&f.name);
            for (const String& o : f.oldNames) { names.pushBack(&o); }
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
#if YR_UPDATE_PROFILE
        detail::nameUpdateProfile(part.typeId, part.name.cStr());
#endif
        at = std::move(part);
        return true;
    }

    const StageRegistry::Part* StageRegistry::find(StringView name) const {
        const auto it = byName.locate(name);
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
        // 장 파일이 끝나면 애셋 칸을 주문했습니다. 남은 것을 그 자리에서 끝냅니다(마지막 것이 놓기를 부름).
        for (size_t i = 0; i < assetSlots.size() && state_ == State::LOADING; ++i) {
            if (!assetSlots[i]->done && assetSlots[i]->order != 0) { assets.wait(assetSlots[i]->order); }
        }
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
        pendingRegistry = &registry;
        editing_ = registry.editing();
        const AssetOrder o = assets.load<StageRecord>(path, [this](AssetRef<StageRecord> r, AssetLoadResult result, uint32_t detail) {
            order = 0;
            loadResult_ = result;
            loadDetail_ = detail;
            if (result != AssetLoadResult::OK || !r.get()) {
                YR_STAGE_DATA_ALERT("stage: stage file load failed", uint32_t(result), detail);
                reason_ = Reason::LOAD;
                state_ = State::FAILED;
                return;
            }
            // 애셋 칸을 다 받을 때까지 LOADING 으로 기록을 쥡니다. 마지막 애셋(없으면 이 자리)이 놓습니다.
            held = std::move(r);
            gatherAssets(*held, *pendingRegistry, manager);
        });
        // 이미 캐시에 있어 그 자리에서 넣었으면 주문은 끝났습니다(애셋을 기다리는 중이어도 기록은 받음).
        order = state_ == State::LOADING && !held.get() ? o : 0;
        return o;
    }

    void Stage::unload() {
        if (state_ == State::LOADING && manager) {
            if (order != 0) { manager->cancel(order); }
            for (const auto& s : assetSlots) { if (!s->done && s->order != 0) { manager->cancel(s->order); } }
        }
        order = 0;
        // ScopedEntity 를 놓으면 엔티티가 죽고, 다음 수거 패스에서 컴포넌트가 떨어집니다(빌트인은 그때 풀 칸·씬 등록을 놓음).
        nodes.clear();
        parts.clear();
        byKey.clear();
        assetSlots.clear();
        assetsLeft = 0;
        assetPaths.clear();
        held = AssetRef<StageRecord>();
        if (state_ != State::EMPTY) { state_ = State::UNLOADED; }
    }

    bool Stage::place(const StageRecord& record, const StageRegistry& registry) {
        if (state_ == State::LOADING || state_ == State::READY) {
            YR_DEBUG_ALERT("stage: place while loading or placed");
            reason_ = Reason::BUSY;
            return false;
        }
        // 관리자가 없으므로 모으기가 그 자리에서 다 끝납니다(맥락이 만드는 것 아니면 실패).
        state_ = State::LOADING;
        pendingRegistry = &registry;
        editing_ = registry.editing();
        manager = nullptr;
        gatherAssets(record, registry, nullptr);
        if (state_ == State::LOADING) { return placeRecord(record, registry); }   // 모으기가 이미 놓았을 수는 없음(record 가 held 가 아님)
        return state_ == State::READY;
    }

    void Stage::gatherAssets(const StageRecord& record, const StageRegistry& registry, AssetManager* assets) {
        editing_ = registry.editing();
        // insert(덧붙이기)는 놓인 부품의 슬롯·경로를 두고 같은 (형식, 경로)를 다시 씁니다.
        if (!appending) {
            assetSlots.clear();
            assetPaths.clear();
            failures_ = 0;
            reason_ = Reason::NONE;
            stats_ = Stats{};
        }
        // 주문 콜백이 그 자리에서(캐시) 불려도 모으기가 끝나기 전에 놓지 않도록 하나를 더 쥡니다.
        assetsLeft = 1;
        Array<const StageRecord*> todo{ &record };
        Array<const StageRecord*> seen{ &record };
        while (!todo.empty()) {
            const StageRecord* r = todo.back();
            todo.popBack();
            for (size_t i = 0; i < r->nodes.size(); ++i) {
                const StageNodeRecord& n = r->nodes[i];
                // 노드의 부품과 덮어쓰기(경로를 미리 주문해도 덮어써 쓰이지 않을 수 있음 — 놓을 때 쓰인 것만 칸에 들어감)
                for (size_t k = 0; k < n.parts.size() + n.overrides.size(); ++k) {
                    const String& type = k < n.parts.size() ? n.parts[k].type : n.overrides[k - n.parts.size()].type;
                    const Array<StageFieldRecord>& fields = k < n.parts.size() ? n.parts[k].fields : n.overrides[k - n.parts.size()].fields;
                    const StageRegistry::Part* desc = registry.find(type);
                    if (!desc) { continue; }
                    for (const StageFieldRecord& f : fields) {
                        if (f.value.kind != StageValue::Kind::STRING || f.value.text.empty()) { continue; }
                        const StageFieldDesc* fd = nullptr;
                        for (const StageFieldDesc& c : desc->fields) {
                            if (c.name == f.name) { fd = &c; break; }
                            for (const String& old : c.oldNames) { if (old == f.name) { fd = &c; break; } }
                            if (fd) { break; }
                        }
                        if (!fd || fd->type != StageFieldType::ASSET) { continue; }
                        bool known = false;
                        for (const auto& s : assetSlots) {
                            if (s->parent < 0 && s->type == fd->assetType && s->path == f.value.text) { known = true; break; }
                        }
                        if (known) { continue; }
                        const size_t index = assetSlots.size();
                        auto slot = makeUnique<AssetSlot>();
                        slot->type = fd->assetType;
                        slot->path = f.value.text.clone();
                        slot->field = fd;
                        assetSlots.pushBack(std::move(slot));
                        ++stats_.assets;
                        ++assetsLeft;
                        UniquePtr<StageAssetHold> hold;
                        AssetLoadResult result = AssetLoadResult::OK;
                        uint32_t detail = 0;
                        if (fd->assetLocal && fd->assetLocal(desc->context, f.value.text, &hold, &result, &detail)) {
                            assetDone(index, std::move(hold), result, detail);
                        }
                        else if (!assets) {
                            assetDone(index, nullptr, AssetLoadResult::NO_LOADER, 0);
                        }
                        else {
                            ++stats_.assetOrders;
                            const AssetOrder o = fd->assetLoad(*assets, f.value.text.cStr(),
                                [this, index](UniquePtr<StageAssetHold> h, AssetLoadResult res, uint32_t det) {
                                    assetDone(index, std::move(h), res, det);
                                });
                            // 그 자리에서 끝났으면 주문 번호는 이미 쓸모없음
                            if (!assetSlots[index]->done) { assetSlots[index]->order = o; }
                        }
                    }
                }
                const StageRecord* inner = r->embedded(i);
                if (inner) {
                    bool dup = false;
                    for (const StageRecord* s : seen) { if (s == inner) { dup = true; break; } }
                    if (!dup) {
                        seen.pushBack(inner);
                        todo.pushBack(inner);
                    }
                }
            }
        }
        // 더 쥔 하나를 놓습니다. 관리자 길에서 남은 것이 없으면 여기서 놓습니다.
        --assetsLeft;
        if (assetsLeft == 0 && assets && held.get() == &record) {
            AssetRef<StageRecord> keep = held;
            if (!placeRecord(record, registry)) { held = AssetRef<StageRecord>(); }
        }
    }

    void Stage::assetDone(size_t slot, UniquePtr<StageAssetHold> hold, AssetLoadResult result, uint32_t detail) {
        // 슬롯은 unique_ptr 이라 아래에서 슬롯을 더해도 s 는 그대로입니다.
        AssetSlot& s = *assetSlots[slot];
        s.done = true;
        s.order = 0;
        s.hold = std::move(hold);
        s.result = s.hold ? AssetLoadResult::OK : (result == AssetLoadResult::OK ? AssetLoadResult::DECODE : result);
        s.detail = detail;
        if (!s.hold) {
            YR_STAGE_DATA_ALERT("stage: asset failed", s.path, uint32_t(s.result), detail);
            loadResult_ = s.result;
            loadDetail_ = detail;
        }
        if (s.parent >= 0) {
            // 더 받은 것: 바란 슬롯에 넣거나, 못 받았으면 바란 슬롯을 실패로(이미 실패면 그대로).
            AssetSlot& p = *assetSlots[size_t(s.parent)];
            if (p.hold && s.hold) { s.field->assetJoin(p.hold.get(), s.joinIndex, s.hold.get()); }
            else if (p.hold) {
                p.hold.reset();
                p.result = s.result;
                p.detail = detail;
            }
        }
        else if (s.hold && s.field && s.field->assetMore) {
            Array<StageAssetNeed> needs;
            s.field->assetMore(s.hold.get(), &needs);
            for (size_t i = 0; i < needs.size(); ++i) {
                const size_t index = assetSlots.size();
                auto more = makeUnique<AssetSlot>();
                more->type = needs[i].type;
                more->path = needs[i].path.clone();
                more->field = s.field;
                more->parent = int32_t(slot);
                more->joinIndex = i;
                assetSlots.pushBack(std::move(more));
                ++stats_.assets;
                ++assetsLeft;
                if (!manager || !needs[i].load) {
                    assetDone(index, nullptr, AssetLoadResult::NO_LOADER, 0);
                    continue;
                }
                ++stats_.assetOrders;
                const AssetOrder o = needs[i].load(*manager, needs[i].path.cStr(),
                    [this, index](UniquePtr<StageAssetHold> h, AssetLoadResult res, uint32_t det) {
                        assetDone(index, std::move(h), res, det);
                    });
                if (!assetSlots[index]->done) { assetSlots[index]->order = o; }
            }
        }
        --assetsLeft;
        if (assetsLeft == 0 && state_ == State::LOADING && manager && held.get()) {
            if (!placeRecord(*held, *pendingRegistry)) { held = AssetRef<StageRecord>(); }
        }
    }

    bool Stage::placeRecord(const StageRecord& record, const StageRegistry& registry, bool append, int32_t attach) {
        editing_ = registry.editing();
        // 덧붙이기(insert): 있는 노드를 두고 뒤에 놓습니다. 로드 오류면 덧붙인 것만 걷습니다.
        const uint32_t first = append ? uint32_t(nodes.size()) : 0;
        const size_t firstPartSlot = append ? parts.size() : 0;
        if (!append) {
            nodes.clear();
            parts.clear();
            byKey.clear();
            assetPaths.clear();
            // 모으기의 수치는 남깁니다.
            {
                const Stats gathered = stats_;
                stats_ = Stats{};
                stats_.assets = gathered.assets;
                stats_.assetOrders = gathered.assetOrders;
            }
            failures_ = 0;
            reason_ = Reason::NONE;
        }

        // 덮어쓰기: 품은 노드를 만날 때 쌓고, 그 품기가 끝나면 쓰이지 않은 것을 알리고 걷습니다.
        // target 은 장 안 전체 경로, scope 는 덮어쓰기를 적은 장의 경로 앞머리(참조 열쇠를 거기서 풂)입니다.
        struct ActiveOverride {
            const StageOverrideRecord* record;
            String target;
            String scope;
            bool used;
        };
        Array<ActiveOverride> overrides;

        // 기록 하나를 펼치는 자리. 품기를 만나면 쌓아 그 안을 먼저 다 펼칩니다(되부름 없이).
        struct Frame {
            const StageRecord* record;
            uint32_t next;
            /// 이 기록 노드들의 경로 앞머리("" 또는 "품은/").
            String prefix;
            /// 품은 노드의 장 번호(맨 위 기록이면 -1).
            int32_t embedNode;
            /// 품은 맨 위 노드 번호(맨 위 기록이면 -1).
            int32_t root;
            /// 이 기록 노드들을 바로 품은 노드 번호(맨 위 기록이면 -1 — 덧붙이기의 뿌리 부모 attach 와 다름).
            int32_t embedder;
            /// 기록 노드 번호 → 장 노드 번호.
            Array<uint32_t> map;
            /// 이 품기가 쌓은 덮어쓰기의 시작.
            size_t overrideBegin;
        };
        Array<Frame> stack;
        stack.pushBack({ &record, 0, String(), attach, -1, -1, Array<uint32_t>(record.nodes.size()), 0 });

        // 노드 참조: ① 에서 모으고 다 놓은 뒤 풉니다.
        struct PendingRef {
            uint32_t node;
            const StageRegistry::Part* part;
            const StageFieldDesc* field;
            String path;
        };
        Array<PendingRef> pending;
        HashMap<String, uint32_t> byPath;
        // 덧붙이기: 있는 노드의 경로로 열쇠 겹침을 보고 참조를 풉니다('#' 경로는 그 놓기 안에서만 뜻이 있어 넣지 않음).
        for (uint32_t i = 0; i < first; ++i) {
            if (!nodes[i].path.empty() && nodes[i].path[0] != '#' && nodes[i].owner) { byPath.tryEmplace(nodes[i].path.clone(), i); }
        }

        Reason loadError = Reason::NONE;

        while (!stack.empty() && loadError == Reason::NONE) {
            Frame& frame = stack.back();
            if (frame.next >= frame.record->nodes.size()) {
                for (size_t i = frame.overrideBegin; i < overrides.size(); ++i) {
                    if (!overrides[i].used) {
                        YR_STAGE_DATA_ALERT("stage: override target not found", overrides[i].target, overrides[i].record->type);
                        ++failures_;
                        reason_ = Reason::OVERRIDE_TARGET;
                    }
                }
                overrides.resize(frame.overrideBegin);
                stack.popBack();
                continue;
            }
            const uint32_t recordIndex = frame.next++;
            const StageNodeRecord& rn = frame.record->nodes[recordIndex];
            const uint32_t nodeIndex = uint32_t(nodes.size());
            frame.map[recordIndex] = nodeIndex;

            Node node;
            node.owner = ScopedEntity();
            node.key = rn.key.clone();
            node.embed = rn.embed.clone();
            node.id = rn.id;
            node.embedder = frame.embedder;
            node.parent = (rn.parent >= 0 && uint32_t(rn.parent) < recordIndex) ? int32_t(frame.map[size_t(rn.parent)]) : frame.embedNode;
            node.embedRoot = frame.root;
            node.firstPart = uint32_t(parts.size());
            if (!rn.key.empty()) {
                node.path = frame.prefix + rn.key;
                if (!byPath.tryEmplace(node.path.clone(), nodeIndex).second) {
                    YR_STAGE_DATA_ALERT("stage: duplicate key", node.path);
                    loadError = Reason::DUPLICATE_KEY;
                    break;
                }
                if (node.path[0] != '#') {
                    if (!byKey.tryEmplace(StageKey(node.path).hash, nodeIndex).second) {
                        YR_STAGE_DATA_ALERT("stage: key hash collision", node.path);
                        loadError = Reason::KEY_COLLISION;
                        break;
                    }
                }
            }
            const Entity entity = *node.owner.get();
            const String scope = frame.prefix.clone();
            nodes.pushBack(std::move(node));

            // ---- 부품: 같은 이름은 처음 나온 자리에서 컴포넌트 하나로 모읍니다.
            for (size_t k = 0; k < rn.parts.size(); ++k) {
                bool seen = false;
                for (size_t j = 0; j < k; ++j) { if (rn.parts[j].type == rn.parts[k].type) { seen = true; break; } }
                if (seen) { continue; }
                const StageRegistry::Part* desc = registry.find(rn.parts[k].type);
                if (!desc) {
                    YR_STAGE_DATA_ALERT("stage: unknown part", rn.parts[k].type);
                    ++failures_;
                    reason_ = Reason::UNKNOWN_PART;
                    continue;
                }

                // 칸마다 마지막 값(같은 칸이 여러 번이면 뒤가 이김). 런타임 엔티티와 시트 열쇠가 겹치면 런타임 값이 남습니다.
                struct Assign {
                    const StageFieldDesc* field;
                    const StageValue* value;
                    const String* scope;
                };
                Array<Assign> assigns;
                // 기록의 칸들(같은 부품이 여러 번이면 차례로), 그다음 덮어쓰기를 안쪽 것부터 바깥 것까지(바깥이 이김).
                const size_t ownCount = rn.parts.size();
                for (size_t s = k; s < ownCount + overrides.size(); ++s) {
                    const Array<StageFieldRecord>* fields = nullptr;
                    const String* fieldScope = nullptr;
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
                            for (const String& old : c.oldNames) { if (old == f.name) { fd = &c; break; } }
                            if (fd) { break; }
                        }
                        if (!fd) {
                            YR_STAGE_DATA_ALERT("stage: unknown field", desc->name, f.name);
                            ++failures_;
                            reason_ = Reason::UNKNOWN_FIELD;
                            continue;
                        }
                        Assign* existing = nullptr;
                        for (Assign& a : assigns) { if (a.field == fd) { existing = &a; break; } }
                        if (!existing) {
                            assigns.pushBack({ fd, &f.value, fieldScope });
                            continue;
                        }
                        const bool runtimeThenSheet = existing->value->kind == StageValue::Kind::ENTITY &&
                                                      f.value.kind == StageValue::Kind::REF && !f.value.text.empty();
                        const bool sheetThenRuntime = f.value.kind == StageValue::Kind::ENTITY &&
                                                      existing->value->kind == StageValue::Kind::REF && !existing->value->text.empty();
#if YR_STAGE_REF_CHECK
                        if (runtimeThenSheet || sheetThenRuntime) {
                            YR_STAGE_DATA_ALERT("stage: node ref has both runtime value and sheet key", desc->name, fd->name);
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

                // 애셋 칸의 애셋을 못 얻었으면 이 부품을 붙이지 않습니다(알림은 애셋마다 끝날 때 한 번 냈음).
                bool assetMissing = false;
                for (const Assign& a : assigns) {
                    if (a.field->type != StageFieldType::ASSET || a.value->kind != StageValue::Kind::STRING || a.value->text.empty()) { continue; }
                    const AssetSlot* slot = nullptr;
                    for (const auto& s : assetSlots) {
                        if (s->parent < 0 && s->type == a.field->assetType && s->path == a.value->text) { slot = s.get(); break; }
                    }
                    if (!slot || !slot->hold) { assetMissing = true; break; }
                }
                if (assetMissing) {
                    ++failures_;
                    ++stats_.partsDropped;
                    reason_ = Reason::ASSET_FAILED;
                    continue;
                }

                void* object = desc->add(desc->context, entity);
                if (!object) {
                    YR_DEBUG_ALERT("stage: addComponent failed", desc->name);
                    ++failures_;
                    reason_ = Reason::UNKNOWN_PART;
                    continue;
                }
                parts.pushBack(desc);
                ++nodes[nodeIndex].partCount;
                ++stats_.parts;

                // object 는 다음 dense 변경 전까지 유효합니다. 아래는 컴포넌트를 붙이지 않으므로 이 부품을 다 채울 때까지 씁니다.
                for (const Assign& a : assigns) {
                    const StageFieldDesc& fd = *a.field;
                    const StageValue& v = *a.value;
                    // 주소 칸은 멤버에 바로, 접근자 칸은 값 하나를 만들어 set 에 넘깁니다(아래 끝에서).
                    alignas(16) float floats[4] = {};
                    struct Scratch {
                        bool b = false;
                        int32_t i = 0;
                        uint32_t u = 0;
                        String s;
                        int64_t e = 0;
                        Entity entity{ nullptr };
                        const StageAssetHold* hold = nullptr;
                        Array<float> fa;
                        Array<vec2> v2a;
                        Array<vec3> v3a;
                        Array<vec4> v4a;
                    } scratch;
                    void* m = nullptr;
                    if (fd.direct()) { m = fd.memberOf(object); }
                    else if (fd.type == StageFieldType::BOOL) { m = &scratch.b; }
                    else if (fd.type == StageFieldType::INT32) { m = &scratch.i; }
                    else if (fd.type == StageFieldType::UINT32) { m = &scratch.u; }
                    else if (fd.type == StageFieldType::STRING) { m = &scratch.s; }
                    else if (fd.type == StageFieldType::NODE_REF) { m = &scratch.entity; }
                    else if (fd.type == StageFieldType::ASSET) { m = &scratch.hold; }
                    else if (fd.type == StageFieldType::FLOAT_ARRAY) { m = &scratch.fa; }
                    else if (fd.type == StageFieldType::VEC2_ARRAY) { m = &scratch.v2a; }
                    else if (fd.type == StageFieldType::VEC3_ARRAY) { m = &scratch.v3a; }
                    else if (fd.type == StageFieldType::VEC4_ARRAY) { m = &scratch.v4a; }
                    else { m = floats; }   // FLOAT·VEC·QUAT(ENUM 은 아래에서 scratch.e)
                    bool ok = false;
                    bool apply = !fd.direct();   // 접근자 칸이면 끝에서 set
                    if (fd.type == StageFieldType::ASSET) {
                        ok = true;
                        apply = false;
                        if (v.kind != StageValue::Kind::STRING) { ok = false; }
                        else if (!v.text.empty()) {
                            const AssetSlot* slot = nullptr;
                            for (const auto& s : assetSlots) {
                                if (s->parent < 0 && s->type == fd.assetType && s->path == v.text) { slot = s.get(); break; }
                            }
                            // 위에서 없는 것을 걸렀으므로 slot·hold 가 있음
                            if (fd.direct()) { fd.assetAssign(m, slot->hold.get()); }
                            else {
                                scratch.hold = slot->hold.get();
                                ok = fd.set(object, &scratch.hold);
                            }
                            assetPaths.pushBack({ nodeIndex, desc, &fd, v.text.clone() });
                        }
                    }
                    else if (fd.type == StageFieldType::BOOL) {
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
                        if (v.kind == StageValue::Kind::STRING) { *static_cast<String*>(m) = v.text.clone(); ok = true; }
                    }
                    else if (fd.type == StageFieldType::ENUM) {
                        if (v.kind == StageValue::Kind::STRING) {
                            for (const StageEnumName& n : fd.enumNames) {
                                if (v.text != n.name) { continue; }
                                if (!fd.direct()) { scratch.e = n.value; m = &scratch.e; ok = true; }
                                else if (fd.enumBytes == 1) { const uint8_t x = uint8_t(n.value); std::memcpy(m, &x, 1); ok = true; }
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
                        if (!fd.direct() && fd.get) { fd.get(object, em); }   // 겹침 판정은 지금 값으로
                        if (v.kind == StageValue::Kind::ENTITY) {
                            *em = v.entity;
                            ok = true;
                        }
                        else if (v.kind == StageValue::Kind::REF) {
                            ok = true;
                            if (v.text.empty()) { continue; }   // 빈 열쇠: 넘어감(칸 그대로)
#if YR_STAGE_REF_CHECK
                            if (!detail::EntityInternal::isEmpty(*em)) {
                                YR_STAGE_DATA_ALERT("stage: node ref already set at runtime, sheet key ignored", desc->name, fd.name);
                                ++failures_;
                                reason_ = Reason::REF_CONFLICT;
                                continue;
                            }
#endif
                            pending.pushBack({ nodeIndex, desc, &fd, *a.scope + v.text });
                            apply = false;   // 풀기 단계에서 넣음
                        }
                    }
                    else if (fd.type == StageFieldType::FLOAT_ARRAY || fd.type == StageFieldType::VEC2_ARRAY || fd.type == StageFieldType::VEC3_ARRAY ||
                     fd.type == StageFieldType::VEC4_ARRAY) {
                        // 배열 칸: 원소 너비가 맞거나 빈 LIST, FLOAT_ARRAY 는 수 1~4 개(NUMBERS)도
                        const uint8_t want = fd.type == StageFieldType::FLOAT_ARRAY ? 1 : fd.type == StageFieldType::VEC2_ARRAY ? 2 : fd.type == StageFieldType::VEC3_ARRAY ? 3 : 4;
                        const double* src = nullptr;
                        size_t n = 0;
                        if (v.kind == StageValue::Kind::LIST && (v.count == want || v.list.empty())) { src = v.list.data(); n = v.list.size() / want; ok = true; }
                        else if (want == 1 && v.kind == StageValue::Kind::NUMBERS) { src = v.numbers; n = v.count; ok = true; }
                        if (ok && fd.type == StageFieldType::FLOAT_ARRAY) {
                            Array<float>& arr = *static_cast<Array<float>*>(m);
                            arr.clear();
                            arr.reserve(n);
                            for (size_t j = 0; j < n; ++j) { arr.pushBack(float(src[j])); }
                        }
                        else if (ok && fd.type == StageFieldType::VEC2_ARRAY) {
                            Array<vec2>& arr = *static_cast<Array<vec2>*>(m);
                            arr.clear();
                            arr.reserve(n);
                            for (size_t j = 0; j < n; ++j) { arr.pushBack(vec2(float(src[j * 2]), float(src[j * 2 + 1]))); }
                        }
                        else if (ok && fd.type == StageFieldType::VEC3_ARRAY) {
                            Array<vec3>& arr = *static_cast<Array<vec3>*>(m);
                            arr.clear();
                            arr.reserve(n);
                            for (size_t j = 0; j < n; ++j) { arr.pushBack(vec3(float(src[j * 3]), float(src[j * 3 + 1]), float(src[j * 3 + 2]))); }
                        }
                        else if (ok) {
                            Array<vec4>& arr = *static_cast<Array<vec4>*>(m);
                            arr.clear();
                            arr.reserve(n);
                            for (size_t j = 0; j < n; ++j) {
                                arr.pushBack(vec4(float(src[j * 4]), float(src[j * 4 + 1]), float(src[j * 4 + 2]), float(src[j * 4 + 3])));
                            }
                        }
                    }
                    else {
                        // 열거형 밖의 칸 형식
                        YR_DEBUG_ALERT("stage: unknown field type", uint32_t(fd.type));
                        ok = false;
                    }
                    if (ok && apply) { ok = fd.set(object, m); }
                    if (!ok) {
                        YR_STAGE_DATA_ALERT("stage: value does not fit field", desc->name, fd.name);
                        ++failures_;
                        reason_ = Reason::BAD_VALUE;
                    }
                }
            }

            // 덮어쓰기 중 부품 이름이 이 노드의 어느 부품과도 맞지 않는 것은 위에서 쓰이지 않아 품기가 끝날 때 알립니다.

            // ---- 마무리 훅(빌트인의 Transform 잇기·씬 등록): 노드의 부품을 다 붙인 뒤 부품 순으로. 부모는 앞에서 이미 놓였습니다.
            {
                const Node& placed = nodes[nodeIndex];
                const Entity parentEntity = placed.parent >= 0 ? *nodes[size_t(placed.parent)].owner.get() : Entity(nullptr);
                for (uint32_t i = 0; i < placed.partCount; ++i) {
                    const StageRegistry::Part* desc = parts[placed.firstPart + i];
                    if (!desc->finish) { continue; }
                    void* object = desc->get(desc->context, entity);
                    if (!object) { continue; }
                    if (!desc->finish(desc->context, object, entity, parentEntity)) {
                        YR_STAGE_DATA_ALERT("stage: part finish failed", desc->name, placed.path);
                        ++failures_;
                        reason_ = Reason::BAD_VALUE;
                    }
                }
            }

            // ---- 품기: 안쪽 기록을 쌓아 다음 바퀴부터 그것을 펼칩니다.
            if (!rn.embed.empty()) {
                const StageRecord* inner = frame.record->embedded(recordIndex);
                if (!inner) {
                    YR_STAGE_DATA_ALERT("stage: embedded record not bound", rn.embed);
                    loadError = Reason::EMBED_MISSING;
                    break;
                }
                bool cycle = false;
                for (const Frame& f : stack) { if (f.record == inner) { cycle = true; break; } }
                if (cycle) {
                    YR_STAGE_DATA_ALERT("stage: embed cycle", rn.embed);
                    loadError = Reason::CYCLE;
                    break;
                }
                // 다시 놓기(편집 API)에 쓰려고 품은 기록과 그 핸들을 붙잡습니다.
                nodes[nodeIndex].embedRecord = inner;
                nodes[nodeIndex].embedHold = frame.record->embeddedHold(recordIndex);
                // 열쇠 없는 노드가 품은 것은 찾지 못하게 '#번호/' 를 앞머리로 둡니다(참조·덮어쓰기는 그 안에서 됨).
                String innerPrefix = nodes[nodeIndex].path.empty() ? "#" + String::number(nodeIndex) + "/"
                                                                         : nodes[nodeIndex].path + "/";
                const size_t begin = overrides.size();
                for (const StageOverrideRecord& o : rn.overrides) { overrides.pushBack({ &o, innerPrefix + o.node, scope.clone(), false }); }
                const int32_t root = frame.root >= 0 ? frame.root : int32_t(nodeIndex);
                // 이 push_back 뒤로 frame 은 무효입니다.
                stack.pushBack({ inner, 0, std::move(innerPrefix), int32_t(nodeIndex), root, int32_t(nodeIndex), Array<uint32_t>(inner->nodes.size()), begin });
            }
        }

        if (loadError != Reason::NONE) {
            if (append) {
                // 덧붙인 것만 걷습니다(엔티티가 죽음). 장은 그대로입니다.
                nodes.erase(nodes.begin() + first, nodes.end());
                parts.resize(firstPartSlot);
                for (auto it = byKey.begin(); it != byKey.end();) {
                    if (it->second >= first) { it = byKey.erase(it); }
                    else { ++it; }
                }
                for (size_t i = assetPaths.size(); i-- > 0;) {
                    if (assetPaths[i].node >= first) { assetPaths.erase(assetPaths.begin() + ptrdiff_t(i)); }
                }
                reason_ = loadError;
                return false;
            }
            nodes.clear();
            parts.clear();
            byKey.clear();
            assetPaths.clear();
            stats_ = Stats{};
            reason_ = loadError;
            state_ = State::FAILED;
            return false;
        }
        // ---- 펼치기: 놓은 노드(펼친 것 제외)마다 부품 순으로. 만든 노드는 끝에 붙고 다시 펼치지 않습니다. 참조 풀기 전이라
        //      시트의 "@펼친/이름" 도 풉니다.
        {
            const size_t placedCount = nodes.size();
            Array<StageExpandNode> kids;
            Array<uint32_t> kidNodes;
            for (size_t ni = first; ni < placedCount; ++ni) {
                for (uint32_t pi = 0; pi < nodes[ni].partCount; ++pi) {
                    const StageRegistry::Part* desc = parts[nodes[ni].firstPart + pi];
                    if (!desc->expand) { continue; }
                    const Entity host = *nodes[ni].owner.get();
                    void* object = desc->get(desc->context, host);
                    if (!object) { continue; }
                    kids.clear();
                    if (!desc->expand(desc->context, object, host, &kids)) {
                        YR_STAGE_DATA_ALERT("stage: part expand failed", desc->name, nodes[ni].path);
                        ++failures_;
                        reason_ = Reason::BAD_VALUE;
                        continue;
                    }
                    // 열쇠 없는 노드가 펼친 것은 품기처럼 '#번호/' 앞머리(찾지 못함, 참조는 byPath 로만)
                    const String prefix = nodes[ni].path.empty() ? "#" + String::number(ni) + "/" : nodes[ni].path + "/";
                    kidNodes.clear();
                    for (size_t k = 0; k < kids.size(); ++k) {
                        const StageExpandNode& c = kids[k];
                        const uint32_t index = uint32_t(nodes.size());
                        Node node;
                        node.owner = ScopedEntity();
                        node.parent = (c.parent >= 0 && size_t(c.parent) < k) ? int32_t(kidNodes[size_t(c.parent)]) : int32_t(ni);
                        node.embedRoot = nodes[ni].embedRoot;
                        node.firstPart = uint32_t(parts.size());
                        node.expanded = true;
                        bool keyed = !c.name.empty();
                        for (size_t j = 0; j < kids.size() && keyed; ++j) { if (j != k && kids[j].name == c.name) { keyed = false; } }
                        if (keyed) {
                            node.path = prefix + c.name;
                            if (!byPath.tryEmplace(node.path.clone(), index).second) { keyed = false; }
                            else if (node.path[0] != '#' && !byKey.tryEmplace(StageKey(node.path).hash, index).second) {
                                byPath.erase(node.path);
                                keyed = false;
                            }
                        }
                        if (keyed) { node.key = c.name.clone(); }
                        else {
                            YR_STAGE_DATA_ALERT("stage: expanded node name empty or taken, placed without key", prefix, c.name);
                            node.path.clear();
                            ++failures_;
                            reason_ = Reason::EXPAND_KEY;
                        }
                        const Entity child = *node.owner.get();
                        const Entity parentEntity = *nodes[size_t(node.parent)].owner.get();
                        nodes.pushBack(std::move(node));
                        kidNodes.pushBack(index);
                        ++stats_.expanded;
                        // 앞 부름이 같은 컴포넌트를 아이에 붙였을 수 있어 다시 찾습니다.
                        void* hostObject = desc->get(desc->context, host);
                        if (!hostObject || !desc->expandBuild(desc->context, hostObject, k, child, parentEntity)) {
                            YR_STAGE_DATA_ALERT("stage: expanded node build failed", desc->name, prefix, c.name);
                            ++failures_;
                            reason_ = Reason::BAD_VALUE;
                        }
                    }
                }
            }
        }
        stats_.nodes = uint32_t(nodes.size());

        // ---- 노드 참조 풀기. 풀 열쇠가 없으면 통째로 건너뜁니다.
        if (!pending.empty()) {
            ++stats_.resolvePasses;
            for (const PendingRef& p : pending) {
                const auto it = byPath.locate(p.path);
                if (it == byPath.end()) {
                    YR_STAGE_DATA_ALERT("stage: node ref key not found", p.path);
                    ++failures_;
                    reason_ = Reason::REF_NOT_FOUND;
                    continue;
                }
                const Entity owner = *nodes[p.node].owner.get();
                void* object = p.part->get(p.part->context, owner);
                if (!object) { continue; }
                const Entity target = *nodes[it->second].owner.get();
                if (p.field->direct()) { *static_cast<Entity*>(p.field->memberOf(object)) = target; }
                else if (!p.field->set(object, &target)) {
                    YR_STAGE_DATA_ALERT("stage: node ref rejected", p.part->name, p.field->name);
                    ++failures_;
                    reason_ = Reason::BAD_VALUE;
                    continue;
                }
                ++stats_.refsResolved;
            }
        }

        // ---- ② 준비 훅: 노드 순 → 부품 순. 훅이 컴포넌트를 붙여 dense 가 움직일 수 있어 부를 때마다 다시 찾습니다.
        for (size_t ni = first; ni < nodes.size(); ++ni) {
            const Node& n = nodes[ni];
            const Entity e = *n.owner.get();
            for (uint32_t i = 0; i < n.partCount; ++i) {
                const StageRegistry::Part* desc = parts[n.firstPart + i];
                if (!desc->ready) { continue; }
                void* object = desc->get(desc->context, e);
                if (!object) { continue; }
                desc->ready(desc->context, object, e);
                ++stats_.readyCalls;
            }
        }

        state_ = State::READY;
        return true;
    }

    Entity Stage::find(StageKey key) const {
        const auto it = byKey.locate(key.hash);
        if (it == byKey.end() || !nodes[it->second].owner) { return Entity(nullptr); }
        return *nodes[it->second].owner.get();
    }

    Entity Stage::parent(StageKey key) const {
        const auto it = byKey.locate(key.hash);
        if (it == byKey.end() || !nodes[it->second].owner) { return Entity(nullptr); }
        const int32_t p = nodes[it->second].parent;
        if (p < 0 || !nodes[size_t(p)].owner) { return Entity(nullptr); }
        return *nodes[size_t(p)].owner.get();
    }

    ScopedEntity Stage::detach(StageKey key) {
        const auto it = byKey.locate(key.hash);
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

    String Stage::write(const StageRegistry& registry, uint32_t node) const {
        const size_t count = nodes.size();
        if (node != NONE && (node >= count || nodes[node].embedRoot >= 0 || nodes[node].expanded || !nodes[node].owner)) { return String(); }
        // 조각: 그 갈래만(부모가 자식보다 앞이라 한 번 훑기로 셈). 떼어 간 노드의 아이는 조각에서 빠집니다.
        Array<char> inSub(node != NONE ? count : 0, 0);
        if (node != NONE) {
            inSub[node] = 1;
            for (size_t i = size_t(node) + 1; i < count; ++i) {
                if (nodes[i].parent >= 0 && inSub[size_t(nodes[i].parent)]) { inSub[i] = 1; }
            }
        }

        // 맨 위 기록의 노드만 나무로 씁니다. 떼어 간 노드는 빠지고, 그 자식은 뿌리로 올라갑니다.
        Array<Array<uint32_t>> children(count);
        Array<uint32_t> roots;
        for (uint32_t i = 0; i < count; ++i) {
            if (nodes[i].embedRoot >= 0 || !nodes[i].owner || nodes[i].expanded) { continue; }
            if (node != NONE && !inSub[i]) { continue; }
            const int32_t p = nodes[i].parent;
            if (p >= 0 && nodes[size_t(p)].owner) { children[size_t(p)].pushBack(i); }
            else if (node == NONE) { roots.pushBack(i); }
        }
        if (node != NONE) { roots.assign(1, node); }

        Array<Json> built(count);
        for (size_t i = count; i-- > 0;) {
            const Node& n = nodes[i];
            if (n.embedRoot >= 0 || !n.owner || n.expanded) { continue; }
            if (node != NONE && !inSub[i]) { continue; }
            Json j = Json::object();
            if (!n.key.empty()) { j["key"] = n.key.cStr(); }
            if (n.id != 0) {
                char hex[17];
                std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(n.id));
                j["id"] = hex;
            }
            if (!n.embed.empty()) { j["embed"] = n.embed.cStr(); }

            // 이 노드의 부품(override 아님)과, 품었으면 그 안 열쇠 있는 노드들의 부품(override)을 한 고리에서 씁니다.
            Array<uint32_t> sources;
            sources.pushBack(uint32_t(i));
            if (!n.embed.empty() && !n.path.empty()) {
                for (uint32_t k = 0; k < count; ++k) {
                    if (nodes[k].embedRoot == int32_t(i) && nodes[k].owner && !nodes[k].expanded && !nodes[k].path.empty() &&
                        nodes[k].path[0] != '#') {
                        sources.pushBack(k);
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
                    void* object = desc->get(desc->context, e);
                    if (!object) { continue; }   // 런타임에 떼어졌거나 붙지 않은 부품
                    Json o = Json::object();
                    if (isOverride) { o["node"] = src.path.substr(n.path.size() + 1).cStr(); }
                    o["type"] = desc->name.cStr();
                    for (const StageFieldDesc& fd : desc->fields) {
                        if (fd.type == StageFieldType::ASSET) {
                            // 놓을 때의 경로(장이 붙인 부품만 앎)
                            String path;
                            for (const AssetPath& ap : assetPaths) {
                                if (ap.node == s && ap.part == desc && ap.field == &fd) { path = ap.path.clone(); break; }
                            }
                            o[fd.name.cStr()] = ((!path.empty() && path[0] == '@') ? "@" + path : std::move(path)).cStr();
                            continue;
                        }
                        // 접근자 칸은 값 하나로 읽습니다(ENUM 은 int64 값).
                        alignas(16) float floats[4] = {};
                        struct Scratch {
                            bool b = false;
                            int32_t i = 0;
                            uint32_t u = 0;
                            String s;
                            int64_t e = 0;
                            Entity entity{ nullptr };
                            Array<float> fa;
                            Array<vec2> v2a;
                            Array<vec3> v3a;
                            Array<vec4> v4a;
                        } scratch;
                        const void* m = nullptr;
                        if (fd.direct()) { m = fd.memberOf(object); }
                        else if (fd.type == StageFieldType::FLOAT_ARRAY) { fd.get(object, &scratch.fa); m = &scratch.fa; }
                        else if (fd.type == StageFieldType::VEC2_ARRAY) { fd.get(object, &scratch.v2a); m = &scratch.v2a; }
                        else if (fd.type == StageFieldType::VEC3_ARRAY) { fd.get(object, &scratch.v3a); m = &scratch.v3a; }
                        else if (fd.type == StageFieldType::VEC4_ARRAY) { fd.get(object, &scratch.v4a); m = &scratch.v4a; }
                        else if (fd.type == StageFieldType::BOOL) { fd.get(object, &scratch.b); m = &scratch.b; }
                        else if (fd.type == StageFieldType::INT32) { fd.get(object, &scratch.i); m = &scratch.i; }
                        else if (fd.type == StageFieldType::UINT32) { fd.get(object, &scratch.u); m = &scratch.u; }
                        else if (fd.type == StageFieldType::STRING) { fd.get(object, &scratch.s); m = &scratch.s; }
                        else if (fd.type == StageFieldType::NODE_REF) { fd.get(object, &scratch.entity); m = &scratch.entity; }
                        else if (fd.type == StageFieldType::ENUM) {
                            fd.get(object, &scratch.e);
                            const char* name = nullptr;
                            for (const StageEnumName& en : fd.enumNames) { if (en.value == scratch.e) { name = en.name; break; } }
                            if (!name) {
                                YR_DEBUG_ALERT("stage write: enum value has no name", desc->name, fd.name, scratch.e);
                                continue;
                            }
                            o[fd.name.cStr()] = name;
                            continue;
                        }
                        else { fd.get(object, floats); m = floats; }
                        if (fd.type == StageFieldType::BOOL) { o[fd.name.cStr()] = *static_cast<const bool*>(m); }
                        else if (fd.type == StageFieldType::INT32) { o[fd.name.cStr()] = *static_cast<const int32_t*>(m); }
                        else if (fd.type == StageFieldType::UINT32) { o[fd.name.cStr()] = *static_cast<const uint32_t*>(m); }
                        else if (fd.type == StageFieldType::FLOAT) { o[fd.name.cStr()] = double(*static_cast<const float*>(m)); }
                        else if (fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 ||
                                 fd.type == StageFieldType::VEC4 || fd.type == StageFieldType::QUAT) {
                            const uint8_t want = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : 4;
                            const float* f = static_cast<const float*>(m);
                            Json a = Json::array();
                            for (uint8_t c = 0; c < want; ++c) { a.pushBack(double(f[c])); }
                            o[fd.name.cStr()] = std::move(a);
                        }
                        else if (fd.type == StageFieldType::STRING) {
                            const String& t = *static_cast<const String*>(m);
                            const String written = (!t.empty() && t[0] == '@') ? "@" + t : t.clone();
                            o[fd.name.cStr()] = Json(written.data(), written.size());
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
                            o[fd.name.cStr()] = name;
                        }
                        else if (fd.type == StageFieldType::NODE_REF) {
                            const Entity& target = *static_cast<const Entity*>(m);
                            String ref = "@";
                            if (!detail::EntityInternal::isEmpty(target)) {
                                for (const Node& t : nodes) {
                                    if (t.owner && *t.owner.get() == target && !t.path.empty() && t.path[0] != '#') { ref += t.path; break; }
                                }
                            }
                            o[fd.name.cStr()] = ref.cStr();
                        }
                        else if (fd.type == StageFieldType::FLOAT_ARRAY) {
                            Json a = Json::array();
                            for (const float x : *static_cast<const Array<float>*>(m)) { a.pushBack(double(x)); }
                            o[fd.name.cStr()] = std::move(a);
                        }
                        else if (fd.type == StageFieldType::VEC2_ARRAY || fd.type == StageFieldType::VEC3_ARRAY || fd.type == StageFieldType::VEC4_ARRAY) {
                            // 원소마다 수 배열(vec2·vec3·vec4 는 앞에 float entry[n])
                            const int width = fd.type == StageFieldType::VEC2_ARRAY ? 2 : fd.type == StageFieldType::VEC3_ARRAY ? 3 : 4;
                            const size_t elements = width == 2 ? static_cast<const Array<vec2>*>(m)->size()
                                                  : width == 3 ? static_cast<const Array<vec3>*>(m)->size() : static_cast<const Array<vec4>*>(m)->size();
                            Json a = Json::array();
                            for (size_t k = 0; k < elements; ++k) {
                                const float* f = width == 2 ? (*static_cast<const Array<vec2>*>(m))[k].entry
                                               : width == 3 ? (*static_cast<const Array<vec3>*>(m))[k].entry : (*static_cast<const Array<vec4>*>(m))[k].entry;
                                Json element = Json::array();
                                for (int c = 0; c < width; ++c) { element.pushBack(double(f[c])); }
                                a.pushBack(std::move(element));
                            }
                            o[fd.name.cStr()] = std::move(a);
                        }
                        else {
                            // 열거형 밖의 칸 형식: 쓰지 않음
                        }
                    }
                    (isOverride ? overridesJson : partsJson).pushBack(std::move(o));
                }
            }
            if (!overridesJson.empty()) { j["override"] = std::move(overridesJson); }
            if (!partsJson.empty()) { j["parts"] = std::move(partsJson); }
            if (!children[i].empty()) {
                Json c = Json::array();
                for (uint32_t ci : children[i]) { c.pushBack(std::move(built[ci])); }
                j["children"] = std::move(c);
            }
            built[i] = std::move(j);
        }

        Json doc = Json::object();
        doc["stage"] = STAGE_FILE_VERSION;
        Json top = Json::array();
        for (uint32_t ri : roots) { top.pushBack(std::move(built[ri])); }
        doc["nodes"] = std::move(top);
        return doc.dump(2) + "\n";
    }

    // ---------------------------------------------------------------- 편집 API(spec-17 T2)

    Stage::NodeView Stage::nodeView(uint32_t node) const {
        NodeView v;
        if (node >= nodes.size()) { return v; }
        const Node& n = nodes[node];
        if (n.owner) { v.entity = *n.owner.get(); }
        v.key = n.key;
        v.path = n.path;
        v.embed = n.embed;
        v.id = n.id;
        // 범위: 바로 품은 노드부터 거슬러 올라간 사슬의 번호를 바깥 것부터 섞음(맨 위에서 품은 노드 하나면 그 번호 그대로)
        Array<int32_t> chain;
        for (int32_t e = n.embedder; e >= 0; e = nodes[size_t(e)].embedder) { chain.pushBack(e); }
        uint64_t scope = 0;
        for (size_t k = chain.size(); k-- > 0;) {
            const uint64_t id = nodes[size_t(chain[k])].id;
            scope = k + 1 == chain.size() ? id : (scope ^ id) * 1099511628211ull;
        }
        v.scope = scope;
        v.parent = n.parent >= 0 ? uint32_t(n.parent) : NONE;
        v.embedRoot = n.embedRoot >= 0 ? uint32_t(n.embedRoot) : NONE;
        v.expanded = n.expanded;
        v.partCount = n.partCount;
        v.parts = n.partCount ? &parts[n.firstPart] : nullptr;
        return v;
    }

    const char* Stage::reasonName(Reason r) {
        switch (r) {
            case Reason::NONE: return "NONE";
            case Reason::LOAD: return "LOAD";
            case Reason::CYCLE: return "CYCLE";
            case Reason::EMBED_MISSING: return "EMBED_MISSING";
            case Reason::DUPLICATE_KEY: return "DUPLICATE_KEY";
            case Reason::KEY_COLLISION: return "KEY_COLLISION";
            case Reason::UNKNOWN_PART: return "UNKNOWN_PART";
            case Reason::UNKNOWN_FIELD: return "UNKNOWN_FIELD";
            case Reason::BAD_VALUE: return "BAD_VALUE";
            case Reason::REF_NOT_FOUND: return "REF_NOT_FOUND";
            case Reason::REF_CONFLICT: return "REF_CONFLICT";
            case Reason::OVERRIDE_TARGET: return "OVERRIDE_TARGET";
            case Reason::BUSY: return "BUSY";
            case Reason::ASSET_FAILED: return "ASSET_FAILED";
            case Reason::EXPAND_KEY: return "EXPAND_KEY";
            case Reason::EDIT: return "EDIT";
        }
        return "?";
    }

    uint32_t Stage::findId(uint64_t scope, uint64_t id) const {
        if (id == 0) { return NONE; }
        for (uint32_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].id != id || !nodes[i].owner) { continue; }
            if (nodeView(i).scope == scope) { return i; }
        }
        return NONE;
    }

    bool Stage::setNodeId(uint32_t node, uint64_t id) {
        if (node >= nodes.size()) { return false; }
        nodes[node].id = id;
        return true;
    }

    void Stage::shiftNodes(const Array<uint32_t>& remap) {
        size_t count = 0;
        for (uint32_t r : remap) { if (r != NONE) { ++count; } }
        Array<Node> next(count);
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (remap[i] != NONE) { next[remap[i]] = std::move(nodes[i]); }
        }
        auto fix = [&remap](int32_t& x) { x = (x >= 0 && remap[size_t(x)] != NONE) ? int32_t(remap[size_t(x)]) : -1; };
        for (Node& n : next) {
            fix(n.parent);
            fix(n.embedRoot);
            fix(n.embedder);
        }
        // 버린 노드의 ScopedEntity 가 여기서 놓입니다(엔티티가 죽음).
        nodes = std::move(next);
        byKey.clear();
        for (uint32_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].owner && !nodes[i].path.empty() && nodes[i].path[0] != '#') { byKey.tryEmplace(StageKey(nodes[i].path).hash, i); }
        }
        for (size_t i = assetPaths.size(); i-- > 0;) {
            const uint32_t r = remap[assetPaths[i].node];
            if (r == NONE) { assetPaths.erase(assetPaths.begin() + ptrdiff_t(i)); }
            else { assetPaths[i].node = r; }
        }
    }

    uint32_t Stage::insert(uint32_t parent, uint32_t position, const StageRecord& fragment, const StageRegistry& registry, AssetManager* assets,
                           const Array<StageLink>* links) {
        failures_ = 0;
        reason_ = Reason::NONE;
        if (state_ == State::LOADING ||
            (parent != NONE && (parent >= nodes.size() || nodes[parent].embedRoot >= 0 || nodes[parent].expanded || !nodes[parent].owner))) {
            YR_DEBUG_ALERT("stage edit: insert while loading or under a node that cannot be edited", parent);
            reason_ = Reason::EDIT;
            return NONE;
        }
        const uint32_t oldCount = uint32_t(nodes.size());
        // 애셋 칸: 모으고 그 자리에서 기다립니다(모으기가 끝나도 놓지 않음 — 아래에서 놓음).
        const size_t firstSlot = assetSlots.size();
        AssetManager* const keepManager = manager;
        manager = assets;
        appending = true;
        gatherAssets(fragment, registry, assets);
        for (size_t i = firstSlot; i < assetSlots.size(); ++i) {
            if (!assetSlots[i]->done && assetSlots[i]->order != 0 && assets) { assets->wait(assetSlots[i]->order); }
        }
        appending = false;
        manager = keepManager;
        const State before = state_;
        if (!placeRecord(fragment, registry, true, parent == NONE ? -1 : int32_t(parent))) {
            state_ = before;
            return NONE;
        }
        const uint32_t added = uint32_t(nodes.size()) - oldCount;
        if (added == 0) { return NONE; }
        // 자리: 옛 노드 중 parent 의 맨 위 기록 아이 차례에서 position 번째 앞, 넘으면 parent 갈래의 끝
        const int32_t p = parent == NONE ? -1 : int32_t(parent);
        uint32_t at = oldCount;
        uint32_t seen = 0;
        for (uint32_t i = 0; i < oldCount; ++i) {
            if (nodes[i].parent != p || nodes[i].embedRoot >= 0 || nodes[i].expanded || !nodes[i].owner) { continue; }
            if (seen == position) { at = i; break; }
            ++seen;
        }
        if (at == oldCount && p >= 0) {
            Array<char> inParent(oldCount, 0);
            inParent[size_t(p)] = 1;
            uint32_t last = uint32_t(p);
            for (uint32_t i = uint32_t(p) + 1; i < oldCount; ++i) {
                if (nodes[i].parent >= 0 && inParent[size_t(nodes[i].parent)]) {
                    inParent[i] = 1;
                    last = i;
                }
            }
            at = last + 1;
        }
        if (at != oldCount) {
            Array<uint32_t> remap(nodes.size());
            for (uint32_t i = 0; i < nodes.size(); ++i) {
                remap[i] = i < at ? i : i < oldCount ? i + added : at + (i - oldCount);
            }
            shiftNodes(remap);
        }
        // 참조 다시 잇기
        if (links) {
            for (const StageLink& l : *links) {
                const uint32_t source = findId(l.sourceScope, l.sourceId);
                const StageRegistry::Part* desc = registry.find(l.part);
                if (source == NONE || !desc) { continue; }
                void* object = desc->get(desc->context, *nodes[source].owner.get());
                const StageFieldDesc* fd = nullptr;
                for (const StageFieldDesc& c : desc->fields) { if (c.name == l.field) { fd = &c; break; } }
                if (!object || !fd || fd->type != StageFieldType::NODE_REF) { continue; }
                Entity target = l.entity;
                if (l.targetId != 0) {
                    const uint32_t t = findId(l.targetScope, l.targetId);
                    if (t == NONE) { continue; }
                    target = *nodes[t].owner.get();
                }
                if (fd->direct()) { *static_cast<Entity*>(fd->memberOf(object)) = target; }
                else if (!fd->set(object, &target)) {
                    ++failures_;
                    reason_ = Reason::BAD_VALUE;
                }
            }
        }
        return at;
    }

    bool Stage::remove(uint32_t node, const StageRegistry& registry, StageCut* out, StageRecord* bound) {
        failures_ = 0;
        reason_ = Reason::NONE;
        if (state_ != State::READY || node >= nodes.size() || nodes[node].embedRoot >= 0 || nodes[node].expanded || !nodes[node].owner) {
            YR_DEBUG_ALERT("stage edit: remove a node that cannot be edited", node);
            reason_ = Reason::EDIT;
            return false;
        }
        const size_t count = nodes.size();
        Array<char> inSub(count, 0);
        inSub[node] = 1;
        for (size_t i = size_t(node) + 1; i < count; ++i) {
            if (nodes[i].parent >= 0 && inSub[size_t(nodes[i].parent)]) { inSub[i] = 1; }
        }
        StageCut cut;
        // 참조: 갈래 안의 참조 칸 전부와, 바깥에서 갈래 안을 가리키는 참조 칸
        for (uint32_t i = 0; i < count; ++i) {
            const Node& n = nodes[i];
            if (!n.owner) { continue; }
            const Entity e = *n.owner.get();
            for (uint32_t k = 0; k < n.partCount; ++k) {
                const StageRegistry::Part* desc = parts[n.firstPart + k];
                void* object = desc->get(desc->context, e);
                if (!object) { continue; }
                for (const StageFieldDesc& fd : desc->fields) {
                    if (fd.type != StageFieldType::NODE_REF) { continue; }
                    Entity target{ nullptr };
                    if (fd.direct()) { target = *static_cast<const Entity*>(fd.memberOf(object)); }
                    else if (fd.get) { fd.get(object, &target); }
                    if (detail::EntityInternal::isEmpty(target)) { continue; }
                    uint32_t t = NONE;
                    for (uint32_t j = 0; j < count; ++j) {
                        if (nodes[j].owner && *nodes[j].owner.get() == target) { t = j; break; }
                    }
                    if (!inSub[i] && (t == NONE || !inSub[t])) { continue; }
                    const NodeView sv = nodeView(i);
                    if (sv.id == 0) { continue; }   // 번호 없는 출처는 다시 찾을 수 없음
                    StageLink l;
                    l.sourceScope = sv.scope;
                    l.sourceId = sv.id;
                    l.part = desc->name.clone();
                    l.field = fd.name.clone();
                    if (t != NONE && nodes[t].id != 0) {
                        const NodeView tv = nodeView(t);
                        l.targetScope = tv.scope;
                        l.targetId = tv.id;
                    }
                    else if (t != NONE && inSub[t]) { continue; }   // 갈래 안 번호 없는 대상은 되살린 뒤 찾을 수 없음
                    else { l.entity = target; }
                    cut.links.pushBack(std::move(l));
                }
            }
        }
        cut.fragment = write(registry, node);
        if (bound) {
            uint32_t line = 0;
            const StageRecord::Result r = StageRecord::parse(cut.fragment.data(), cut.fragment.size(), bound, &line);
            if (r != StageRecord::Result::OK) {
                YR_DEBUG_ALERT("stage edit: written fragment does not parse", uint32_t(r), line);
                reason_ = Reason::EDIT;
                return false;
            }
            // 조각의 전위 순 = write 의 차례(맨 위 기록의 산 아이, 칸 번호 순). 품은 노드를 같은 기록에 다시 잇습니다.
            Array<uint32_t> preorder;
            Array<uint32_t> stack{ node };
            while (!stack.empty()) {
                const uint32_t at = stack.back();
                stack.popBack();
                preorder.pushBack(at);
                for (size_t j = count; j-- > size_t(at) + 1;) {
                    if (nodes[j].parent == int32_t(at) && nodes[j].embedRoot < 0 && !nodes[j].expanded && nodes[j].owner) { stack.pushBack(uint32_t(j)); }
                }
            }
            if (preorder.size() != bound->nodes.size()) {
                YR_DEBUG_ALERT("stage edit: fragment node count differs", preorder.size(), bound->nodes.size());
                reason_ = Reason::EDIT;
                return false;
            }
            for (size_t k = 0; k < preorder.size(); ++k) {
                const Node& n = nodes[preorder[k]];
                if (n.embedRecord && n.embedHold) { bound->bindEmbed(k, n.embedRecord, *n.embedHold); }
            }
        }
        Array<uint32_t> remap(count);
        uint32_t next = 0;
        for (size_t i = 0; i < count; ++i) { remap[i] = inSub[i] ? NONE : next++; }
        shiftNodes(remap);
        if (out) { *out = std::move(cut); }
        return true;
    }

    uint32_t Stage::move(uint32_t node, uint32_t parent, uint32_t position, const StageRegistry& registry, AssetManager* assets) {
        failures_ = 0;
        reason_ = Reason::NONE;
        const size_t count = nodes.size();
        if (state_ != State::READY || node >= count || nodes[node].embedRoot >= 0 || nodes[node].expanded || !nodes[node].owner ||
            (parent != NONE && (parent >= count || nodes[parent].embedRoot >= 0 || nodes[parent].expanded || !nodes[parent].owner))) {
            YR_DEBUG_ALERT("stage edit: move a node that cannot be edited", node, parent);
            reason_ = Reason::EDIT;
            return NONE;
        }
        Array<char> inSub(count, 0);
        inSub[node] = 1;
        for (size_t i = size_t(node) + 1; i < count; ++i) {
            if (nodes[i].parent >= 0 && inSub[size_t(nodes[i].parent)]) { inSub[i] = 1; }
        }
        if (parent != NONE && inSub[parent]) {
            YR_DEBUG_ALERT("stage edit: move under itself", node, parent);
            reason_ = Reason::EDIT;
            return NONE;
        }
        const int32_t p = parent == NONE ? -1 : int32_t(parent);
        if (nodes[node].parent == p) {
            // 차례만: 갈래를 뺀 차례에서 자리를 찾아 갈래를 통째로 끼웁니다(엔티티 그대로).
            Array<uint32_t> rest, sub;
            for (uint32_t i = 0; i < count; ++i) { (inSub[i] ? sub : rest).pushBack(i); }
            size_t at = rest.size();
            uint32_t seen = 0;
            for (size_t k = 0; k < rest.size(); ++k) {
                const Node& n = nodes[rest[k]];
                if (n.parent != p || n.embedRoot >= 0 || n.expanded || !n.owner) { continue; }
                if (seen == position) { at = k; break; }
                ++seen;
            }
            if (at == rest.size() && p >= 0) {
                Array<char> inParent(count, 0);
                size_t last = 0;
                for (size_t k = 0; k < rest.size(); ++k) {
                    const uint32_t i = rest[k];
                    if (i == uint32_t(p) || (nodes[i].parent >= 0 && inParent[size_t(nodes[i].parent)])) {
                        inParent[i] = 1;
                        last = k;
                    }
                }
                at = last + 1;
            }
            Array<uint32_t> remap(count);
            uint32_t next = 0;
            for (size_t k = 0; k < at; ++k) { remap[rest[k]] = next++; }
            for (uint32_t i : sub) { remap[i] = next++; }
            for (size_t k = at; k < rest.size(); ++k) { remap[rest[k]] = next++; }
            shiftNodes(remap);
            return remap[node];
        }
        // 부모가 다름: 빼고 새 부모 밑에 다시 놓습니다. 새 부모 칸 번호는 뺀 만큼 당겨집니다(옛 부모는 노드보다 앞이라 그대로).
        const int32_t oldParent = nodes[node].parent;
        uint32_t oldPosition = 0;
        for (uint32_t i = 0; i < node; ++i) {
            if (nodes[i].parent == oldParent && nodes[i].embedRoot < 0 && !nodes[i].expanded && nodes[i].owner) { ++oldPosition; }
        }
        uint32_t removedBefore = 0;
        for (size_t i = 0; parent != NONE && i < parent; ++i) { if (inSub[i]) { ++removedBefore; } }
        StageCut cut;
        StageRecord record;
        if (!remove(node, registry, &cut, &record)) { return NONE; }
        const uint32_t placed = insert(parent == NONE ? NONE : parent - removedBefore, position, record, registry, assets, &cut.links);
        if (placed == NONE) {
            // 옛 자리로 되돌립니다(원인은 남김).
            const Reason why = reason_;
            insert(oldParent < 0 ? NONE : uint32_t(oldParent), oldPosition, record, registry, assets, &cut.links);
            reason_ = why;
        }
        return placed;
    }

    bool Stage::setField(uint32_t node, StringView part, StringView field, const StageValue& value, const StageRegistry& registry,
                         AssetManager* assets) {
        failures_ = 0;
        reason_ = Reason::NONE;
        const StageRegistry::Part* desc = registry.find(part);
        const StageFieldDesc* fdp = nullptr;
        if (desc) {
            for (const StageFieldDesc& c : desc->fields) { if (c.name == field) { fdp = &c; break; } }
        }
        void* object = (state_ == State::READY && node < nodes.size() && nodes[node].owner && desc) ? desc->get(desc->context, *nodes[node].owner.get()) : nullptr;
        if (!object || !fdp) {
            YR_DEBUG_ALERT("stage edit: setField on a missing node, part or field", node, String(part), String(field));
            reason_ = Reason::EDIT;
            return false;
        }
        const StageFieldDesc& fd = *fdp;
        if (fd.type == StageFieldType::ASSET || fd.reinsertOnEdit) {
            // 애셋 칸·다시 놓는 칸(reinsertOnEdit): 그 노드를 새 값으로 다시 놓습니다.
            if ((fd.type == StageFieldType::ASSET && value.kind != StageValue::Kind::STRING) || nodes[node].embedRoot >= 0 || nodes[node].expanded) {
                reason_ = Reason::EDIT;
                return false;
            }
            const int32_t oldParent = nodes[node].parent;
            uint32_t position = 0;
            for (uint32_t i = 0; i < node; ++i) {
                if (nodes[i].parent == oldParent && nodes[i].embedRoot < 0 && !nodes[i].expanded && nodes[i].owner) { ++position; }
            }
            StageCut cut;
            StageRecord record;
            if (!remove(node, registry, &cut, &record)) { return false; }
            StageValue before;
            bool had = false;
            for (StagePartRecord& pr : record.nodes[0].parts) {
                if (pr.type != desc->name) { continue; }
                for (StageFieldRecord& f : pr.fields) {
                    if (f.name == fd.name) {
                        before = f.value;
                        f.value = value;
                        had = true;
                    }
                }
                if (!had) {
                    pr.fields.pushBack({ fd.name, value });
                    had = true;
                }
            }
            const uint32_t placed = insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
            if (placed == NONE) {
                const Reason why = reason_;
                for (StagePartRecord& pr : record.nodes[0].parts) {
                    for (StageFieldRecord& f : pr.fields) { if (pr.type == desc->name && f.name == fd.name) { f.value = before; } }
                }
                insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
                reason_ = why;
                return false;
            }
            return failures_ == 0;
        }
        // 주소 칸은 멤버에 바로, 접근자 칸은 값 하나를 만들어 set 에 넘깁니다(placeRecord 의 형식 맞추기와 같음).
        const StageValue& v = value;
        alignas(16) float floats[4] = {};
        struct Scratch {
            bool b = false;
            int32_t i = 0;
            uint32_t u = 0;
            String s;
            int64_t e = 0;
            Entity entity{ nullptr };
            Array<float> fa;
            Array<vec2> v2a;
            Array<vec3> v3a;
            Array<vec4> v4a;
        } scratch;
        void* m = nullptr;
        if (fd.direct()) { m = fd.memberOf(object); }
        else if (fd.type == StageFieldType::BOOL) { m = &scratch.b; }
        else if (fd.type == StageFieldType::INT32) { m = &scratch.i; }
        else if (fd.type == StageFieldType::UINT32) { m = &scratch.u; }
        else if (fd.type == StageFieldType::STRING) { m = &scratch.s; }
        else if (fd.type == StageFieldType::NODE_REF) { m = &scratch.entity; }
        else if (fd.type == StageFieldType::FLOAT_ARRAY) { m = &scratch.fa; }
        else if (fd.type == StageFieldType::VEC2_ARRAY) { m = &scratch.v2a; }
        else if (fd.type == StageFieldType::VEC3_ARRAY) { m = &scratch.v3a; }
        else if (fd.type == StageFieldType::VEC4_ARRAY) { m = &scratch.v4a; }
        else { m = floats; }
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
        else if (fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 || fd.type == StageFieldType::VEC4 ||
                 fd.type == StageFieldType::QUAT) {
            const uint8_t want = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : 4;
            if (v.kind == StageValue::Kind::NUMBERS && v.count == want) {
                float* e = static_cast<float*>(m);
                for (uint8_t c = 0; c < want; ++c) { e[c] = float(v.numbers[c]); }
                ok = true;
            }
        }
        else if (fd.type == StageFieldType::STRING) {
            if (v.kind == StageValue::Kind::STRING) { *static_cast<String*>(m) = v.text.clone(); ok = true; }
        }
        else if (fd.type == StageFieldType::ENUM) {
            if (v.kind == StageValue::Kind::STRING) {
                for (const StageEnumName& n : fd.enumNames) {
                    if (v.text != n.name) { continue; }
                    if (!fd.direct()) { scratch.e = n.value; m = &scratch.e; ok = true; }
                    else if (fd.enumBytes == 1) { const uint8_t x = uint8_t(n.value); std::memcpy(m, &x, 1); ok = true; }
                    else if (fd.enumBytes == 2) { const uint16_t x = uint16_t(n.value); std::memcpy(m, &x, 2); ok = true; }
                    else if (fd.enumBytes == 4) { const uint32_t x = uint32_t(n.value); std::memcpy(m, &x, 4); ok = true; }
                    else if (fd.enumBytes == 8) { const uint64_t x = uint64_t(n.value); std::memcpy(m, &x, 8); ok = true; }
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
                // 장 안 전체 경로로 찾음(빈 것 = 빈 참조)
                *em = Entity(nullptr);
                ok = v.text.empty();
                for (size_t i = 0; !ok && i < nodes.size(); ++i) {
                    if (nodes[i].owner && nodes[i].path == v.text && nodes[i].path[0] != '#') {
                        *em = *nodes[i].owner.get();
                        ok = true;
                    }
                }
                if (!ok) {
                    reason_ = Reason::REF_NOT_FOUND;
                    ++failures_;
                    return false;
                }
            }
        }
        else if (fd.type == StageFieldType::FLOAT_ARRAY || fd.type == StageFieldType::VEC2_ARRAY || fd.type == StageFieldType::VEC3_ARRAY ||
                     fd.type == StageFieldType::VEC4_ARRAY) {
            // 배열 칸: 원소 너비가 맞거나 빈 LIST, FLOAT_ARRAY 는 수 1~4 개(NUMBERS)도
            const uint8_t want = fd.type == StageFieldType::FLOAT_ARRAY ? 1 : fd.type == StageFieldType::VEC2_ARRAY ? 2 : fd.type == StageFieldType::VEC3_ARRAY ? 3 : 4;
            const double* src = nullptr;
            size_t n = 0;
            if (v.kind == StageValue::Kind::LIST && (v.count == want || v.list.empty())) { src = v.list.data(); n = v.list.size() / want; ok = true; }
            else if (want == 1 && v.kind == StageValue::Kind::NUMBERS) { src = v.numbers; n = v.count; ok = true; }
            if (ok && fd.type == StageFieldType::FLOAT_ARRAY) {
                Array<float>& arr = *static_cast<Array<float>*>(m);
                arr.clear();
                arr.reserve(n);
                for (size_t j = 0; j < n; ++j) { arr.pushBack(float(src[j])); }
            }
            else if (ok && fd.type == StageFieldType::VEC2_ARRAY) {
                Array<vec2>& arr = *static_cast<Array<vec2>*>(m);
                arr.clear();
                arr.reserve(n);
                for (size_t j = 0; j < n; ++j) { arr.pushBack(vec2(float(src[j * 2]), float(src[j * 2 + 1]))); }
            }
            else if (ok && fd.type == StageFieldType::VEC3_ARRAY) {
                Array<vec3>& arr = *static_cast<Array<vec3>*>(m);
                arr.clear();
                arr.reserve(n);
                for (size_t j = 0; j < n; ++j) { arr.pushBack(vec3(float(src[j * 3]), float(src[j * 3 + 1]), float(src[j * 3 + 2]))); }
            }
            else if (ok) {
                Array<vec4>& arr = *static_cast<Array<vec4>*>(m);
                arr.clear();
                arr.reserve(n);
                for (size_t j = 0; j < n; ++j) {
                    arr.pushBack(vec4(float(src[j * 4]), float(src[j * 4 + 1]), float(src[j * 4 + 2]), float(src[j * 4 + 3])));
                }
            }
        }
        if (ok && !fd.direct()) { ok = fd.set(object, m); }
        if (!ok) {
            reason_ = Reason::BAD_VALUE;
            ++failures_;
        }
        return ok;
    }

    bool Stage::getField(uint32_t node, StringView part, StringView field, StageValue* out) const {
        if (node >= nodes.size() || !nodes[node].owner) { return false; }
        const Node& n = nodes[node];
        const StageRegistry::Part* desc = nullptr;
        for (uint32_t k = 0; k < n.partCount; ++k) { if (parts[n.firstPart + k]->name == part) { desc = parts[n.firstPart + k]; break; } }
        if (!desc) { return false; }
        const StageFieldDesc* fdp = nullptr;
        for (const StageFieldDesc& c : desc->fields) { if (c.name == field) { fdp = &c; break; } }
        const void* object = desc->get(desc->context, *n.owner.get());
        if (!fdp || !object) { return false; }
        const StageFieldDesc& fd = *fdp;
        StageValue v;
        if (fd.type == StageFieldType::ASSET) {
            v.kind = StageValue::Kind::STRING;
            for (const AssetPath& ap : assetPaths) {
                if (ap.node == node && ap.part == desc && ap.field == &fd) { v.text = ap.path; break; }
            }
            *out = std::move(v);
            return true;
        }
        // 접근자 칸은 값 하나로 읽습니다(write 와 같음, ENUM 은 int64 값).
        alignas(16) float floats[4] = {};
        struct Scratch {
            bool b = false;
            int32_t i = 0;
            uint32_t u = 0;
            String s;
            int64_t e = 0;
            Entity entity{ nullptr };
            Array<float> fa;
            Array<vec2> v2a;
            Array<vec3> v3a;
            Array<vec4> v4a;
        } scratch;
        const void* m = nullptr;
        void* object_ = const_cast<void*>(object);
        if (fd.direct()) { m = fd.memberOf(object_); }
        else if (fd.type == StageFieldType::FLOAT_ARRAY) { fd.get(object, &scratch.fa); m = &scratch.fa; }
        else if (fd.type == StageFieldType::VEC2_ARRAY) { fd.get(object, &scratch.v2a); m = &scratch.v2a; }
        else if (fd.type == StageFieldType::VEC3_ARRAY) { fd.get(object, &scratch.v3a); m = &scratch.v3a; }
        else if (fd.type == StageFieldType::VEC4_ARRAY) { fd.get(object, &scratch.v4a); m = &scratch.v4a; }
        else if (fd.type == StageFieldType::BOOL) { fd.get(object, &scratch.b); m = &scratch.b; }
        else if (fd.type == StageFieldType::INT32) { fd.get(object, &scratch.i); m = &scratch.i; }
        else if (fd.type == StageFieldType::UINT32) { fd.get(object, &scratch.u); m = &scratch.u; }
        else if (fd.type == StageFieldType::STRING) { fd.get(object, &scratch.s); m = &scratch.s; }
        else if (fd.type == StageFieldType::NODE_REF) { fd.get(object, &scratch.entity); m = &scratch.entity; }
        else if (fd.type == StageFieldType::ENUM) { fd.get(object, &scratch.e); m = &scratch.e; }
        else { fd.get(object, floats); m = floats; }
        if (fd.type == StageFieldType::BOOL) {
            v.kind = StageValue::Kind::BOOL;
            v.flag = *static_cast<const bool*>(m);
        }
        else if (fd.type == StageFieldType::INT32 || fd.type == StageFieldType::UINT32 || fd.type == StageFieldType::FLOAT) {
            v.kind = StageValue::Kind::NUMBERS;
            v.count = 1;
            v.numbers[0] = fd.type == StageFieldType::INT32 ? double(*static_cast<const int32_t*>(m))
                         : fd.type == StageFieldType::UINT32 ? double(*static_cast<const uint32_t*>(m)) : double(*static_cast<const float*>(m));
        }
        else if (fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 || fd.type == StageFieldType::VEC4 ||
                 fd.type == StageFieldType::QUAT) {
            const uint8_t want = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : 4;
            v.kind = StageValue::Kind::NUMBERS;
            v.count = want;
            for (uint8_t c = 0; c < want; ++c) { v.numbers[c] = double(static_cast<const float*>(m)[c]); }
        }
        else if (fd.type == StageFieldType::STRING) {
            v.kind = StageValue::Kind::STRING;
            v.text = *static_cast<const String*>(m);
        }
        else if (fd.type == StageFieldType::ENUM) {
            int64_t value = 0;
            if (!fd.direct()) { value = scratch.e; }
            else if (fd.enumBytes == 1) { uint8_t x; std::memcpy(&x, m, 1); value = fd.enumSigned ? int64_t(int8_t(x)) : int64_t(x); }
            else if (fd.enumBytes == 2) { uint16_t x; std::memcpy(&x, m, 2); value = fd.enumSigned ? int64_t(int16_t(x)) : int64_t(x); }
            else if (fd.enumBytes == 4) { uint32_t x; std::memcpy(&x, m, 4); value = fd.enumSigned ? int64_t(int32_t(x)) : int64_t(x); }
            else if (fd.enumBytes == 8) { uint64_t x; std::memcpy(&x, m, 8); value = int64_t(x); }
            const char* name = nullptr;
            for (const StageEnumName& en : fd.enumNames) { if (en.value == value) { name = en.name; break; } }
            if (!name) { return false; }
            v.kind = StageValue::Kind::STRING;
            v.text = name;
        }
        else if (fd.type == StageFieldType::NODE_REF) {
            v.kind = StageValue::Kind::REF;
            v.entity = *static_cast<const Entity*>(m);
            if (!detail::EntityInternal::isEmpty(v.entity)) {
                for (const Node& t : nodes) {
                    if (t.owner && *t.owner.get() == v.entity && !t.path.empty() && t.path[0] != '#') { v.text = t.path; break; }
                }
            }
        }
        else if (fd.type == StageFieldType::FLOAT_ARRAY || fd.type == StageFieldType::VEC2_ARRAY || fd.type == StageFieldType::VEC3_ARRAY ||
                     fd.type == StageFieldType::VEC4_ARRAY) {
            // 원소 차례로 펼친 수(vec2·vec3·vec4 는 앞에 float entry[n])
            const uint8_t width = fd.type == StageFieldType::FLOAT_ARRAY ? 1 : fd.type == StageFieldType::VEC2_ARRAY ? 2 : fd.type == StageFieldType::VEC3_ARRAY ? 3 : 4;
            const size_t count = width == 1 ? static_cast<const Array<float>*>(m)->size()
                               : width == 2 ? static_cast<const Array<vec2>*>(m)->size()
                               : width == 3 ? static_cast<const Array<vec3>*>(m)->size() : static_cast<const Array<vec4>*>(m)->size();
            v.kind = StageValue::Kind::LIST;
            v.count = count ? width : 0;
            v.list.reserve(count * width);
            for (size_t k = 0; k < count; ++k) {
                const float* f = width == 1 ? &(*static_cast<const Array<float>*>(m))[k]
                               : width == 2 ? (*static_cast<const Array<vec2>*>(m))[k].entry
                               : width == 3 ? (*static_cast<const Array<vec3>*>(m))[k].entry : (*static_cast<const Array<vec4>*>(m))[k].entry;
                for (uint8_t c = 0; c < width; ++c) { v.list.pushBack(double(f[c])); }
            }
        }
        else {
            return false;
        }
        *out = std::move(v);
        return true;
    }

    uint32_t Stage::addPart(uint32_t node, StringView part, const StageRegistry& registry, AssetManager* assets) {
        failures_ = 0;
        reason_ = Reason::NONE;
        const StageRegistry::Part* desc = registry.find(part);
        if (state_ != State::READY || !desc || node >= nodes.size() || nodes[node].embedRoot >= 0 || nodes[node].expanded || !nodes[node].owner ||
            desc->get(desc->context, *nodes[node].owner.get())) {
            YR_DEBUG_ALERT("stage edit: addPart on a node that cannot be edited, unknown part or part already there", node, String(part));
            reason_ = Reason::EDIT;
            return NONE;
        }
        // 옛 부모는 노드보다 앞이라 빼도 칸 번호가 그대로입니다.
        const int32_t oldParent = nodes[node].parent;
        uint32_t position = 0;
        for (uint32_t i = 0; i < node; ++i) {
            if (nodes[i].parent == oldParent && nodes[i].embedRoot < 0 && !nodes[i].expanded && nodes[i].owner) { ++position; }
        }
        StageCut cut;
        StageRecord record;
        if (!remove(node, registry, &cut, &record)) { return NONE; }
        record.nodes[0].parts.pushBack({ desc->name.clone(), {} });
        const uint32_t placed = insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
        if (placed == NONE) {
            const Reason why = reason_;
            record.nodes[0].parts.popBack();
            insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
            reason_ = why;
        }
        return placed;
    }

    uint32_t Stage::removePart(uint32_t node, StringView part, const StageRegistry& registry, AssetManager* assets) {
        failures_ = 0;
        reason_ = Reason::NONE;
        const StageRegistry::Part* desc = registry.find(part);
        if (state_ != State::READY || !desc || node >= nodes.size() || nodes[node].embedRoot >= 0 || nodes[node].expanded || !nodes[node].owner ||
            !desc->get(desc->context, *nodes[node].owner.get())) {
            YR_DEBUG_ALERT("stage edit: removePart on a node that cannot be edited or without that part", node, String(part));
            reason_ = Reason::EDIT;
            return NONE;
        }
        const int32_t oldParent = nodes[node].parent;
        uint32_t position = 0;
        for (uint32_t i = 0; i < node; ++i) {
            if (nodes[i].parent == oldParent && nodes[i].embedRoot < 0 && !nodes[i].expanded && nodes[i].owner) { ++position; }
        }
        StageCut cut;
        StageRecord record;
        if (!remove(node, registry, &cut, &record)) { return NONE; }
        Array<StagePartRecord> kept;
        Array<StagePartRecord> dropped;
        for (StagePartRecord& pr : record.nodes[0].parts) { (pr.type == desc->name ? dropped : kept).pushBack(std::move(pr)); }
        record.nodes[0].parts = std::move(kept);
        const uint32_t placed = insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
        if (placed == NONE) {
            const Reason why = reason_;
            for (StagePartRecord& pr : dropped) { record.nodes[0].parts.pushBack(std::move(pr)); }
            insert(oldParent < 0 ? NONE : uint32_t(oldParent), position, record, registry, assets, &cut.links);
            reason_ = why;
        }
        return placed;
    }

    bool Stage::setKey(uint32_t node, StringView key) {
        reason_ = Reason::NONE;
        const size_t count = nodes.size();
        bool ok = node < count && nodes[node].embedRoot < 0 && !nodes[node].expanded && nodes[node].owner &&
                  key.findFirstOf("/@") == StringView::NPOS;
        if (ok && !key.empty()) {
            const auto it = byKey.locate(StageKey(key).hash);
            if (it != byKey.end() && it->second != node) { ok = false; }
            for (size_t i = 0; ok && i < count; ++i) { if (i != node && nodes[i].path == key) { ok = false; } }
        }
        if (!ok) {
            reason_ = Reason::EDIT;
            return false;
        }
        Node& n = nodes[node];
        if (!n.path.empty()) { byKey.erase(StageKey(n.path).hash); }
        n.key = String(key);
        n.path = String(key);
        if (!n.path.empty()) { byKey.tryEmplace(StageKey(n.path).hash, node); }
        // 품은 안쪽·펼친 노드의 경로: 첫 마디가 이 노드의 경로(열쇠 없으면 '#번호')
        const String prefix = key.empty() ? "#" + String::number(node) : String(key);
        for (size_t i = size_t(node) + 1; i < count; ++i) {
            Node& c = nodes[i];
            if (c.path.empty()) { continue; }
            // 이 노드의 식구: 이 노드가 품은 것, 또는 그 식구(이 노드 포함)가 펼친 것
            int32_t host = int32_t(i);
            while (host >= 0 && nodes[size_t(host)].expanded) { host = nodes[size_t(host)].parent; }
            const bool family = c.embedRoot == int32_t(node) || (c.expanded && host >= 0 && (host == int32_t(node) || nodes[size_t(host)].embedRoot == int32_t(node)));
            const size_t slash = c.path.find('/');
            if (!family || slash == String::NPOS) { continue; }
            if (c.path[0] != '#') { byKey.erase(StageKey(c.path).hash); }
            c.path = prefix + c.path.substr(slash);
            if (prefix[0] != '#' && c.owner) { byKey.tryEmplace(StageKey(c.path).hash, uint32_t(i)); }
        }
        return true;
    }
}
