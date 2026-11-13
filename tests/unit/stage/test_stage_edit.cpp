// 장 편집 API(spec-17 T2) CPU 단위 시험. tests/unit/stage/build.bat 이 test_stage 와 같은 길로 빌드합니다.
//   노드 번호("id") 해석·왕복·겹침 판정 재료, 범위(품은 노드 사슬), 편집 API(넣기·빼기·되살리기·옮기기·부모 바꾸기·부품 더하기/빼기·
//   칸 놓기/읽기·애셋 칸 다시 놓기·열쇠 바꾸기) 뒤 write 왕복, 참조 다시 잇기, 편집 표식(update·onReady 안 돎, 빌트인 그대로),
//   UI 힌트 꼬리표·짝 판정.

#include "../../../src/core/yr_stage.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/platform/yr_file.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 시험 부품

enum class Mode : uint8_t { A, B, C };

struct Spin {
    float speed = 0;
    vec3 axis;
    int32_t count = 0;
    bool on = false;
    std::string label;
    Mode mode = Mode::A;
    vec4 tint;
};
struct Follow {
    Entity target{ nullptr };
};

/// 애셋 칸 시험용(BLOB 글자).
struct Note {
    std::string text;
};
namespace yr {
    template<> struct AssetLoader<Note> {
        static constexpr AssetType TYPE = AssetType::BLOB;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = std::string;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t*) { out->assign(bytes.begin(), bytes.end()); return true; }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Note* out, uint32_t*) {
            out->text = std::move(staged);
            return true;
        }
    };
}
struct Sign {
    AssetRef<Note> front;
    int32_t width = 0;
};

/// 편집 표식 시험: update·onReady 를 셈.
static int g_ticks = 0;
static int g_ready = 0;
struct Ticker {
    int32_t n = 0;
    void update(size_t, const Entity&) { ++g_ticks; }
    void onReady(const Entity&) { ++g_ready; }
};
/// 빌트인처럼 Part&& 로 등록하는 부품(편집 표식이 바꾸지 않음).
struct Builtin {
    int32_t n = 0;
};
static int g_builtinReady = 0;

using SpinM = Manager<Spin, NEVER>;
using FollowM = Manager<Follow, NEVER>;
using SignM = Manager<Sign, NEVER>;

static void registerAll(StageRegistry* r) {
    CHECK(r->registerPart<Spin, NEVER>("Spin", {
        StageRegistry::field<&Spin::speed, UiSlider>("speed", { 0, 10, 0.5f }),
        StageRegistry::field<&Spin::axis, UiInput>("axis", {}),
        StageRegistry::field<&Spin::count>("count"),
        StageRegistry::field<&Spin::on, UiCheck>("on", {}),
        StageRegistry::field<&Spin::label, UiText>("label", {}, { "name" }),
        StageRegistry::enumField<&Spin::mode, UiDropdown>("mode", { { "A", 0 }, { "B", 1 }, { "C", 2 } }, {}),
        StageRegistry::field<&Spin::tint, UiColor>("tint", {}),
    }));
    CHECK(r->registerPart<Follow, NEVER>("Follow", { StageRegistry::field<&Follow::target>("target") }));
    CHECK(r->registerPart<Sign, NEVER>("Sign", { StageRegistry::field<&Sign::front>("front"), StageRegistry::field<&Sign::width>("width") }));
}

static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(std::chrono::milliseconds(1)); }
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    if (res != StageRecord::Result::OK) { std::printf("  parse result %u line %u\n", uint32_t(res), line); }
    return r;
}

static StageRecord::Result parseResult(const char* text) {
    StageRecord r;
    return StageRecord::parse(text, std::strlen(text), &r, nullptr);
}

/// 칸 번호를 열쇠로 찾음.
static uint32_t slotOf(const Stage& s, const char* path) {
    for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
        if (s.nodeView(i).path == path && !detail::EntityInternal::isEmpty(s.nodeView(i).entity)) { return i; }
    }
    return Stage::NONE;
}

// ---------------------------------------------------------------- 메모리 팩(test_stage.cpp 와 같은 꼴)

class MemoryPack {
public:
    void add(const char* path, const char* text, AssetType type = AssetType::STAGE) { files.push_back({ path, text, type }); }
    bool attach() {
        std::vector<size_t> order(files.size());
        for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        auto less = [&](size_t a, size_t b) {
            return files[a].type != files[b].type ? uint32_t(files[a].type) < uint32_t(files[b].type) : files[a].path < files[b].path;
        };
        for (size_t i = 0; i < order.size(); ++i) {
            for (size_t j = i + 1; j < order.size(); ++j) {
                if (less(order[j], order[i])) { std::swap(order[i], order[j]); }
            }
        }
        std::string paths = "t";
        paths.push_back('\0');
        std::vector<PackEntry> entries;
        std::string region;
        for (size_t i : order) {
            PackEntry e{};
            e.type = files[i].type;
            e.pathOffset = uint32_t(paths.size());
            e.pathLength = uint32_t(files[i].path.size());
            paths += files[i].path;
            paths.push_back('\0');
            e.region = 0;
            e.offset = region.size();
            e.size = files[i].text.size();
            region += files[i].text;
            entries.push_back(e);
        }
        PackFileHeader h{};
        h.magic = PACK_FILE_MAGIC;
        h.version = PACK_FILE_VERSION;
        h.bundleCount = 1;
        h.regionCount = 1;
        h.entryCount = uint32_t(entries.size());
        h.pathBytes = uint32_t(paths.size());
        size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + entries.size() * sizeof(PackEntry) + paths.size();
        const size_t regionOffset = (tableEnd + 7) & ~size_t(7);
        h.fileSize = regionOffset + region.size();
        PackBundle b{ 0, 1, 0, 1 };
        PackRegion g{};
        g.codec = PackCodec::NONE;
        g.bundle = 0;
        g.offset = regionOffset;
        g.storedSize = region.size();
        g.rawSize = region.size();
        bytes.assign(size_t(h.fileSize), 0);
        uint8_t* p = bytes.data();
        std::memcpy(p, &h, sizeof(h)); p += sizeof(h);
        std::memcpy(p, &b, sizeof(b)); p += sizeof(b);
        std::memcpy(p, &g, sizeof(g)); p += sizeof(g);
        if (!entries.empty()) { std::memcpy(p, entries.data(), entries.size() * sizeof(PackEntry)); }
        p += entries.size() * sizeof(PackEntry);
        std::memcpy(p, paths.data(), paths.size());
        std::memcpy(bytes.data() + regionOffset, region.data(), region.size());
        return attachAssetPack(bytes.data(), bytes.size());
    }
private:
    struct File { std::string path; std::string text; AssetType type; };
    std::vector<File> files;
    std::vector<uint8_t> bytes;
};

// ---------------------------------------------------------------- 시험 장

/// 번호 있는 노드 다섯: a(아이 b·c), d(b 를 가리킴), e(열쇠 없음, 아이 f). Follow 는 바깥(d → b)·안(c → b)·열쇠 없는 대상(f → e).
static const char* const LEVEL = R"({
  "stage": 1,
  "nodes": [
    {
      "key": "a",
      "id": "00000000000000a1",
      "parts": [ { "type": "Spin", "speed": 1.5, "axis": [ 0, 1, 0 ], "label": "top" } ],
      "children": [
        { "key": "b", "id": "00000000000000b2", "parts": [ { "type": "Spin", "count": 3 } ] },
        { "key": "c", "id": "00000000000000c3", "parts": [ { "type": "Follow", "target": "@b" } ] }
      ]
    },
    { "key": "d", "id": "00000000000000d4", "parts": [ { "type": "Follow", "target": "@b" } ] },
    {
      "id": "00000000000000e5",
      "children": [ { "key": "f", "id": "00000000000000f6", "parts": [ { "type": "Follow" } ] } ]
    }
  ]
}
)";

static void testIdField() {
    // 해석: 소문자 16진 1~16 자, 0 아님, 글자만
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "1f" } ] })") == StageRecord::Result::OK);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "ffffffffffffffff" } ] })") == StageRecord::Result::OK);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "1F" } ] })") == StageRecord::Result::BAD_ID);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "10000000000000000" } ] })") == StageRecord::Result::BAD_ID);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "1000000000000000a" } ] })") == StageRecord::Result::BAD_ID);   // 17 자(넘침이 0 이 아님)
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "0" } ] })") == StageRecord::Result::BAD_ID);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "" } ] })") == StageRecord::Result::BAD_ID);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": 17 } ] })") == StageRecord::Result::BAD_ID);
    CHECK(parseResult(R"({ "stage": 1, "nodes": [ { "id": "12g" } ] })") == StageRecord::Result::BAD_ID);
    const StageRecord r = parseOk(R"({ "stage": 1, "nodes": [ { "key": "k", "id": "00ab" }, { "id": "ffffffffffffffff" } ] })");
    CHECK(r.nodes.size() == 2 && r.nodes[0].id == 0xab && r.nodes[1].id == 0xffffffffffffffffull);
    // 기록 쓰기는 16 자로 채워 씀, 다시 읽으면 같음
    const std::string w = r.write();
    CHECK(w.find("\"id\": \"00000000000000ab\"") != std::string::npos);
    StageRecord back;
    CHECK(StageRecord::parse(w.data(), w.size(), &back) == StageRecord::Result::OK && back.nodes[0].id == 0xab && back.write() == w);
}

static void testIdsOnStage(const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const uint32_t a = slotOf(s, "a"), b = slotOf(s, "b");
    CHECK(a != Stage::NONE && s.nodeView(a).id == 0xa1 && s.nodeView(a).scope == 0 && s.nodeView(a).editable());
    CHECK(s.findId(0, 0xb2) == b && s.findId(0, 0) == Stage::NONE && s.findId(1, 0xb2) == Stage::NONE);
    // 놓은 장을 쓰면 번호가 그대로(열쇠 없는 노드도)
    const std::string w = s.write(reg);
    CHECK(w.find("\"id\": \"00000000000000e5\"") != std::string::npos && w.find("\"id\": \"00000000000000f6\"") != std::string::npos);
    // 툴이 매긴 번호도 씀
    CHECK(s.setNodeId(a, 0x1234) && s.write(reg).find("\"id\": \"0000000000001234\"") != std::string::npos);
    CHECK(!s.setNodeId(s.nodeSlots(), 1));
    // 조각 쓰기: 갈래 하나, 고칠 수 없는 노드·범위 밖은 빈 글자
    const std::string frag = s.write(reg, a);
    StageRecord fr;
    CHECK(StageRecord::parse(frag.data(), frag.size(), &fr) == StageRecord::Result::OK && fr.nodes.size() == 3 && fr.nodes[0].key == "a" &&
          fr.nodes[1].key == "b" && fr.nodes[2].key == "c" && fr.nodes[1].parent == 0);
    CHECK(s.write(reg, s.nodeSlots()).empty());
}

static void testEmbedScope(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.loadSync(assets, "edit/outer.yrstage", reg));
    const uint32_t door = slotOf(s, "door"), hinge = slotOf(s, "door/hinge"), knob = slotOf(s, "door/knob");
    CHECK(door != Stage::NONE && hinge != Stage::NONE && knob != Stage::NONE);
    // 안쪽 노드: 범위 = 품은 노드 번호, 고칠 수 없음
    CHECK(s.nodeView(hinge).id == 0x11 && s.nodeView(hinge).scope == 0xd00 && !s.nodeView(hinge).editable() && s.nodeView(hinge).embedRoot == door);
    CHECK(s.findId(0xd00, 0x11) == hinge && s.findId(0, 0x11) == Stage::NONE);
    // 두 겹 품기: 범위는 섞인 값이고 바깥 범위와 다름
    const uint32_t deep = slotOf(s, "door/knob/bolt");
    CHECK(deep != Stage::NONE && s.nodeView(deep).scope != 0 && s.nodeView(deep).scope != 0xd00 && s.nodeView(deep).scope != s.nodeView(knob).id);
    CHECK(s.findId(s.nodeView(deep).scope, s.nodeView(deep).id) == deep);
    // 안쪽은 편집 API 가 거절
    StageCut cut;
    CHECK(!s.remove(hinge, reg, &cut) && s.lastReason() == Stage::Reason::EDIT);
    CHECK(s.move(hinge, Stage::NONE, 0, reg, &assets) == Stage::NONE);
    CHECK(s.addPart(hinge, "Follow", reg, &assets) == Stage::NONE);
    CHECK(!s.setKey(hinge, "x"));
    // 품은 노드 갈래 빼고 되살리기(품기를 다시 이음) → 같은 장
    const std::string before = s.write(reg);
    StageRecord bound;
    CHECK(s.remove(door, reg, &cut, &bound) && slotOf(s, "door/hinge") == Stage::NONE);
    CHECK(s.insert(Stage::NONE, 1, bound, reg, &assets, &cut.links) != Stage::NONE);
    CHECK(s.write(reg) == before);
    CHECK(s.findId(0xd00, 0x11) != Stage::NONE);
    // 열쇠 바꾸기: 안쪽 경로가 따라감
    CHECK(s.setKey(slotOf(s, "door"), "gate"));
    CHECK(slotOf(s, "gate/hinge") != Stage::NONE && s.find(StageKey("gate/knob/bolt")) && !s.find(StageKey("door/hinge")));
    CHECK(s.write(reg).find("\"key\": \"gate\"") != std::string::npos);
    // 열쇠 없애기: 안쪽은 찾지 못하게
    CHECK(s.setKey(slotOf(s, "gate"), ""));
    CHECK(!s.find(StageKey("gate/hinge")) && !s.find(StageKey("gate")));
}

static void testRemoveRestore(const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const std::string before = s.write(reg);
    const Entity d = s.find(StageKey("d"));
    // a 갈래(a·b·c)를 뺌: 바깥 d → b 참조, 안 c → b 참조가 links 로
    StageCut cut;
    StageRecord bound;
    CHECK(s.remove(slotOf(s, "a"), reg, &cut, &bound));
    CHECK(!s.find(StageKey("a")) && !s.find(StageKey("b")) && !s.find(StageKey("c")) && s.nodeCount() == 3);
    CHECK(cut.links.size() == 2 && bound.nodes.size() == 3);
    CHECK(cut.fragment.find("\"key\": \"a\"") != std::string::npos && cut.fragment.find("\"key\": \"d\"") == std::string::npos);
    reap();
    CHECK(SpinM::stats().live == 0);   // a·b 의 Spin 이 떨어짐(엔티티가 죽음)
    // 되살림: 같은 자리(맨 위 첫째) → 장이 같음, d 가 새 b 를 가리킴
    const uint32_t at = s.insert(Stage::NONE, 0, bound, reg, nullptr, &cut.links);
    CHECK(at == 0 && s.nodeView(at).key == "a");
    CHECK(s.write(reg) == before);
    CHECK(s.find(StageKey("d")) == d && d.getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
    CHECK(s.find(StageKey("c")).getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
    // 열쇠 없는 대상(e) 을 가리키는 f: 번호로 다시 이음
    {
        const uint32_t f = slotOf(s, "f");
        const uint32_t e = s.nodeView(f).parent;
        StageValue v;
        v.kind = StageValue::Kind::ENTITY;
        v.entity = s.nodeView(e).entity;
        CHECK(s.setField(f, "Follow", "target", v, reg, nullptr));
        StageCut c2;
        StageRecord b2;
        CHECK(s.remove(e, reg, &c2, &b2) && c2.links.size() == 1 && c2.links[0].targetId == 0xe5);
        const uint32_t back = s.insert(Stage::NONE, 5, b2, reg, nullptr, &c2.links);   // 넘으면 끝
        CHECK(back != Stage::NONE && s.nodeView(back).id == 0xe5 && back == s.nodeSlots() - 2);
        const uint32_t f2 = slotOf(s, "f");
        CHECK(s.nodeView(f2).entity.getComponent<Follow, NEVER>()->target == s.nodeView(back).entity);
    }
    // 고칠 수 없는 것: 범위 밖, 떼어 간 노드
    CHECK(!s.remove(s.nodeSlots(), reg, &cut) && s.lastReason() == Stage::Reason::EDIT);
    ScopedEntity kept = s.detach(StageKey("d"));
    uint32_t detached = Stage::NONE;
    for (uint32_t i = 0; i < s.nodeSlots(); ++i) { if (s.nodeView(i).path == "d") { detached = i; } }
    CHECK(detached != Stage::NONE && !s.nodeView(detached).editable() && !s.remove(detached, reg, &cut));
}

static void testInsertPositions(const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    // a 밑 0·1·끝(9) 자리, 맨 위 가운데(1)
    const uint32_t a = slotOf(s, "a");
    CHECK(s.insert(a, 0, parseOk(R"({ "stage": 1, "nodes": [ { "key": "n0", "id": "1" } ] })"), reg, nullptr) != Stage::NONE);
    CHECK(s.insert(slotOf(s, "a"), 2, parseOk(R"({ "stage": 1, "nodes": [ { "key": "n2", "id": "2" } ] })"), reg, nullptr) != Stage::NONE);
    CHECK(s.insert(slotOf(s, "a"), 9, parseOk(R"({ "stage": 1, "nodes": [ { "key": "n9", "id": "3" } ] })"), reg, nullptr) != Stage::NONE);
    CHECK(s.insert(Stage::NONE, 1, parseOk(R"({ "stage": 1, "nodes": [ { "key": "top1", "id": "4", "children": [ { "key": "kid" } ] } ] })"), reg, nullptr) != Stage::NONE);
    const std::string w = s.write(reg);
    const size_t pn0 = w.find("\"n0\""), pb = w.find("\"b\""), pn2 = w.find("\"n2\""), pc = w.find("\"c\""), pn9 = w.find("\"n9\"");
    const size_t pTop = w.find("\"top1\""), pKid = w.find("\"kid\""), pd = w.find("\"d\"");
    CHECK(pn0 < pb && pb < pn2 && pn2 < pc && pc < pn9 && pn9 < pTop && pTop < pKid && pKid < pd);
    CHECK(s.nodeView(slotOf(s, "kid")).parent == slotOf(s, "top1") && s.nodeView(slotOf(s, "n9")).parent == slotOf(s, "a"));
    // 다시 해석해 놓은 장과 같은지(놓기 순서 = 쓰기 순서)
    Stage t;
    CHECK(t.place(parseOk(w.c_str()), reg) && t.write(reg) == w);
    // 열쇠가 겹치면 아무것도 남기지 않음
    const uint32_t count = s.nodeSlots();
    CHECK(s.insert(Stage::NONE, 0, parseOk(R"({ "stage": 1, "nodes": [ { "key": "z" }, { "key": "b" } ] })"), reg, nullptr) == Stage::NONE);
    CHECK(s.lastReason() == Stage::Reason::DUPLICATE_KEY && s.nodeSlots() == count && !s.find(StageKey("z")) && s.write(reg) == w);
    // 고칠 수 없는 부모
    CHECK(s.insert(count + 3, 0, parseOk(R"({ "stage": 1, "nodes": [ { "key": "q" } ] })"), reg, nullptr) == Stage::NONE);
    // 빈 장에 넣기(새 장)
    Stage e;
    CHECK(e.insert(Stage::NONE, 0, parseOk(R"({ "stage": 1, "nodes": [ { "key": "first", "parts": [ { "type": "Spin" } ] } ] })"), reg, nullptr) == 0);
    CHECK(e.state() == Stage::State::READY && e.find(StageKey("first")).getComponent<Spin, NEVER>());
}

static void testMove(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const Entity c = s.find(StageKey("c"));
    // 같은 부모 안 차례: c 를 b 앞으로 → 엔티티 그대로
    const uint32_t mc = s.move(slotOf(s, "c"), slotOf(s, "a"), 0, reg, &assets);
    CHECK(mc != Stage::NONE && s.nodeView(mc).entity == c);
    std::string w = s.write(reg);
    CHECK(w.find("\"c\"") < w.find("\"b\""));
    // 맨 위 차례: d 를 첫째로
    const Entity d = s.find(StageKey("d"));
    CHECK(s.move(slotOf(s, "d"), Stage::NONE, 0, reg, &assets) == 0 && s.nodeView(0).entity == d);
    w = s.write(reg);
    CHECK(w.find("\"d\"") < w.find("\"a\""));
    // 끝으로
    CHECK(s.move(slotOf(s, "d"), Stage::NONE, 9, reg, &assets) != Stage::NONE);
    w = s.write(reg);
    CHECK(w.find("\"d\"") > w.find("\"f\""));
    // 부모 바꾸기: b 를 d 밑으로(다시 놓음 — 엔티티 새로, 참조 다시 이음)
    const Entity oldB = s.find(StageKey("b"));
    const uint32_t mb = s.move(slotOf(s, "b"), slotOf(s, "d"), 0, reg, &assets);
    CHECK(mb != Stage::NONE && s.nodeView(mb).key == "b" && s.nodeView(mb).parent == slotOf(s, "d"));
    CHECK(s.find(StageKey("b")) != oldB && s.nodeView(mb).id == 0xb2);
    CHECK(s.find(StageKey("d")).getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
    CHECK(s.find(StageKey("c")).getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
    CHECK(s.find(StageKey("b")).getComponent<Spin, NEVER>()->count == 3);
    // 쓴 것을 다시 놓으면 같음
    w = s.write(reg);
    Stage t;
    CHECK(t.place(parseOk(w.c_str()), reg) && t.write(reg) == w);
    // 자기 갈래 밑으로는 안 됨, 위로(뿌리로)는 됨
    const Entity dBefore = s.find(StageKey("d"));
    CHECK(s.move(slotOf(s, "d"), slotOf(s, "b"), 0, reg, &assets) == Stage::NONE && s.lastReason() == Stage::Reason::EDIT);
    CHECK(s.find(StageKey("d")) == dBefore);   // 거절은 다시 놓지 않음
    CHECK(s.move(slotOf(s, "b"), Stage::NONE, 1, reg, &assets) != Stage::NONE && s.nodeView(slotOf(s, "b")).parent == Stage::NONE);
    w = s.write(reg);
    Stage u;
    CHECK(u.place(parseOk(w.c_str()), reg) && u.write(reg) == w);
}

static void testParts(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const std::string before = s.write(reg);
    // d 에 Spin 더하기(기본값) → 빼기 → 처음과 같음
    uint32_t d = s.addPart(slotOf(s, "d"), "Spin", reg, &assets);
    CHECK(d != Stage::NONE && s.nodeView(d).partCount == 2 && s.nodeView(d).entity.getComponent<Spin, NEVER>());
    CHECK(s.find(StageKey("d")).getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
    CHECK(s.addPart(d, "Spin", reg, &assets) == Stage::NONE && s.lastReason() == Stage::Reason::EDIT);   // 이미 있음
    CHECK(s.addPart(d, "Nope", reg, &assets) == Stage::NONE);
    d = s.removePart(d, "Spin", reg, &assets);
    CHECK(d != Stage::NONE && s.nodeView(d).partCount == 1 && !s.nodeView(d).entity.getComponent<Spin, NEVER>());
    CHECK(s.write(reg) == before);
    CHECK(s.removePart(d, "Spin", reg, &assets) == Stage::NONE);   // 없음
    // 다른 노드가 가리키던 b 의 부품을 바꿔도 참조는 이어짐
    const uint32_t b = s.removePart(slotOf(s, "b"), "Spin", reg, &assets);
    CHECK(b != Stage::NONE && s.find(StageKey("d")).getComponent<Follow, NEVER>()->target == s.find(StageKey("b")));
}

static void testFields(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const uint32_t a = slotOf(s, "a");
    const Spin* sp = s.find(StageKey("a")).getComponent<Spin, NEVER>().operator->();
    StageValue v;
    v.kind = StageValue::Kind::NUMBERS;
    v.count = 1;
    v.numbers[0] = 4.25;
    CHECK(s.setField(a, "Spin", "speed", v, reg, &assets) && sp->speed == 4.25f);
    v.count = 3;
    v.numbers[0] = 1; v.numbers[1] = 2; v.numbers[2] = 3;
    CHECK(s.setField(a, "Spin", "axis", v, reg, &assets) && sp->axis.y == 2);
    CHECK(!s.setField(a, "Spin", "speed", v, reg, &assets) && s.lastReason() == Stage::Reason::BAD_VALUE);   // 수 셋은 float 에 안 맞음
    v.count = 1;
    v.numbers[0] = 2.5;
    CHECK(!s.setField(a, "Spin", "count", v, reg, &assets));   // 정수 칸에 소수
    v.numbers[0] = -7;
    CHECK(s.setField(a, "Spin", "count", v, reg, &assets) && sp->count == -7);
    StageValue t;
    t.kind = StageValue::Kind::STRING;
    t.text = "B";
    CHECK(s.setField(a, "Spin", "mode", t, reg, &assets) && sp->mode == Mode::B);
    t.text = "Z";
    CHECK(!s.setField(a, "Spin", "mode", t, reg, &assets) && sp->mode == Mode::B);
    t.text = "hello";
    CHECK(s.setField(a, "Spin", "label", t, reg, &assets) && sp->label == "hello");
    StageValue bo;
    bo.kind = StageValue::Kind::BOOL;
    bo.flag = true;
    CHECK(s.setField(a, "Spin", "on", bo, reg, &assets) && sp->on);
    CHECK(!s.setField(a, "Spin", "nope", bo, reg, &assets) && s.lastReason() == Stage::Reason::EDIT);
    CHECK(!s.setField(a, "Follow", "target", bo, reg, &assets));   // a 에 Follow 없음
    // 읽기
    StageValue r;
    CHECK(s.getField(a, "Spin", "speed", &r) && r.kind == StageValue::Kind::NUMBERS && r.count == 1 && r.numbers[0] == 4.25);
    CHECK(s.getField(a, "Spin", "axis", &r) && r.count == 3 && r.numbers[2] == 3);
    CHECK(s.getField(a, "Spin", "mode", &r) && r.kind == StageValue::Kind::STRING && r.text == "B");
    CHECK(s.getField(a, "Spin", "on", &r) && r.kind == StageValue::Kind::BOOL && r.flag);
    CHECK(s.getField(a, "Spin", "label", &r) && r.text == "hello");
    CHECK(!s.getField(a, "Follow", "target", &r) && !s.getField(a, "Spin", "nope", &r));
    // 노드 참조: 경로·빈 것·없는 것
    const uint32_t d = slotOf(s, "d");
    StageValue ref;
    ref.kind = StageValue::Kind::REF;
    ref.text = "a";
    CHECK(s.setField(d, "Follow", "target", ref, reg, &assets) && s.find(StageKey("d")).getComponent<Follow, NEVER>()->target == s.find(StageKey("a")));
    CHECK(s.getField(d, "Follow", "target", &r) && r.kind == StageValue::Kind::REF && r.text == "a" && r.entity == s.find(StageKey("a")));
    ref.text = "nobody";
    CHECK(!s.setField(d, "Follow", "target", ref, reg, &assets) && s.lastReason() == Stage::Reason::REF_NOT_FOUND);
    ref.text.clear();
    CHECK(s.setField(d, "Follow", "target", ref, reg, &assets) && s.getField(d, "Follow", "target", &r) && r.text.empty() &&
          detail::EntityInternal::isEmpty(r.entity));
    // 쓰기에 반영
    const std::string w = s.write(reg);
    CHECK(w.find("\"speed\": 4.25") != std::string::npos && w.find("\"mode\": \"B\"") != std::string::npos);
}

static void testAssetField(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.loadSync(assets, "edit/sign.yrstage", reg));
    uint32_t n = slotOf(s, "board");
    CHECK(s.find(StageKey("board")).getComponent<Sign, NEVER>()->front->text == "one");
    StageValue v;
    v.kind = StageValue::Kind::STRING;
    v.text = "notes/two";
    CHECK(s.setField(n, "Sign", "front", v, reg, &assets));
    n = slotOf(s, "board");
    const Sign* sg = s.find(StageKey("board")).getComponent<Sign, NEVER>().operator->();
    CHECK(sg && sg->front && sg->front->text == "two" && sg->width == 7);
    StageValue r;
    CHECK(s.getField(n, "Sign", "front", &r) && r.kind == StageValue::Kind::STRING && r.text == "notes/two");
    CHECK(s.write(reg).find("\"front\": \"notes/two\"") != std::string::npos);
    // 참조가 이어짐(watcher → board)
    CHECK(s.find(StageKey("watcher")).getComponent<Follow, NEVER>()->target == s.find(StageKey("board")));
    // 못 받는 경로: 부품을 붙이지 않음(칸 오류), 장은 READY
    v.text = "notes/missing";
    CHECK(!s.setField(n, "Sign", "front", v, reg, &assets) && s.state() == Stage::State::READY);
    CHECK(slotOf(s, "board") != Stage::NONE);
}

static void testKeys(const StageRegistry& reg) {
    Stage s;
    CHECK(s.place(parseOk(LEVEL), reg));
    const uint32_t b = slotOf(s, "b");
    CHECK(!s.setKey(b, "a") && !s.setKey(b, "x/y") && !s.setKey(b, "@x") && s.lastReason() == Stage::Reason::EDIT);
    CHECK(s.setKey(b, "bee") && s.find(StageKey("bee")) && !s.find(StageKey("b")));
    // 참조는 엔티티로 이어져 새 열쇠로 씀
    const std::string w = s.write(reg);
    CHECK(w.find("\"target\": \"@bee\"") != std::string::npos && w.find("\"@b\"") == std::string::npos);
    CHECK(s.setKey(b, "bee"));   // 같은 것
}

static void testEditingMarker() {
    StageRegistry plain, edit;
    CHECK(plain.registerPart<Ticker>("Ticker", { StageRegistry::field<&Ticker::n>("n") }));
    edit.setEditing(true);
    CHECK(edit.editing() && !plain.editing());
    CHECK(edit.registerPart<Ticker>("Ticker", { StageRegistry::field<&Ticker::n>("n") }));
    // 빌트인(Part&&): 표식이 바꾸지 않음(준비 훅 그대로)
    StageRegistry::Part p;
    p.name = "Builtin";
    p.typeId = typeId<Builtin>();
    p.fields = { StageRegistry::field<&Builtin::n>("n") };
    p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<Builtin, NEVER>().operator->(); };
    p.get = +[](const Entity& e) -> void* { return e.getComponent<Builtin, NEVER>().operator->(); };
    p.ready = +[](void*, const Entity&) { ++g_builtinReady; };
    CHECK(edit.registerPart(std::move(p)));
    const char* text = R"({ "stage": 1, "nodes": [ { "key": "t", "parts": [ { "type": "Ticker", "n": 5 }, { "type": "Builtin" } ] } ] })";
    {
        Stage s;
        CHECK(s.place(parseOk(text), edit));
        CHECK(g_ready == 0 && g_builtinReady == 1);
        for (int i = 0; i < 4; ++i) { Updator::update(std::chrono::milliseconds(16)); }
        CHECK(g_ticks == 0);
        // 칸은 그대로 놓이고 읽힘(NEVER 판 컴포넌트)
        CHECK(s.find(StageKey("t")).getComponent<Ticker, NEVER>() && s.find(StageKey("t")).getComponent<Ticker, NEVER>()->n == 5);
        CHECK(!s.find(StageKey("t")).getComponent<Ticker>());
    }
    {
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "t", "parts": [ { "type": "Ticker", "n": 5 } ] } ] })"), plain));
        CHECK(g_ready == 1);
        for (int i = 0; i < 4; ++i) { Updator::update(std::chrono::milliseconds(16)); }
        CHECK(g_ticks > 0);
    }
    reap();
}

static void testUiHints() {
    // 꼬리표 → 칸 기술
    const StageFieldDesc sl = StageRegistry::field<&Spin::speed, UiSlider>("speed", { 0, 10, 0.5f });
    CHECK(sl.hint.kind == UiHintKind::SLIDER && sl.hint.min == 0 && sl.hint.max == 10 && sl.hint.step == 0.5f && sl.type == StageFieldType::FLOAT);
    CHECK(StageRegistry::field<&Spin::speed>("speed").hint.kind == UiHintKind::DEFAULT);
    const StageFieldDesc tx = StageRegistry::field<&Spin::label, UiText>("label", {}, { "name" });
    CHECK(tx.hint.kind == UiHintKind::TEXT && tx.oldNames.size() == 1);
    CHECK((StageRegistry::enumField<&Spin::mode, UiDropdown>("mode", { { "A", 0 } }, {}).hint.kind == UiHintKind::DROPDOWN));
    CHECK(StageRegistry::field<&Spin::tint, UiColor>("tint", {}).hint.kind == UiHintKind::COLOR);
    CHECK(StageRegistry::field<&Spin::axis, UiInput>("axis", {}).hint.kind == UiHintKind::INPUT);
    // 짝 판정(맞지 않는 짝은 field 의 static_assert 가 컴파일 오류로 막음 — 여기서는 판정 값만)
    static_assert(UiHintFits<UiSlider, float>::value && UiHintFits<UiSlider, int32_t>::value && UiHintFits<UiSlider, uint32_t>::value, "");
    static_assert(!UiHintFits<UiSlider, vec3>::value && !UiHintFits<UiSlider, std::string>::value && !UiHintFits<UiSlider, bool>::value, "");
    static_assert(UiHintFits<UiInput, vec3>::value && UiHintFits<UiInput, float>::value && !UiHintFits<UiInput, std::string>::value, "");
    static_assert(UiHintFits<UiCheck, bool>::value && !UiHintFits<UiCheck, int32_t>::value, "");
    static_assert(UiHintFits<UiDropdown, Mode>::value && !UiHintFits<UiDropdown, int32_t>::value, "");
    static_assert(UiHintFits<UiText, std::string>::value && !UiHintFits<UiText, const char*>::value, "");
    static_assert(UiHintFits<UiColor, vec4>::value && !UiHintFits<UiColor, vec3>::value, "");
    static_assert(UiHintFits<UiTrigger, UiTriggerValue>::value && !UiHintFits<UiTrigger, bool>::value, "");
    static_assert(!UiHintFits<int, float>::value, "");
}

int main() {
    MemoryPack pack;
    pack.add("edit/inner.yrstage", R"({ "stage": 1, "nodes": [ { "key": "hinge", "id": "11", "parts": [ { "type": "Spin", "speed": 2 } ] },
        { "key": "knob", "id": "12", "embed": "edit/bolt.yrstage" } ] })");
    pack.add("edit/bolt.yrstage", R"({ "stage": 1, "nodes": [ { "key": "bolt", "id": "13", "parts": [ { "type": "Spin" } ] } ] })");
    pack.add("edit/outer.yrstage", R"({ "stage": 1, "nodes": [ { "key": "floor", "id": "f00" },
        { "key": "door", "id": "d00", "embed": "edit/inner.yrstage", "override": [ { "node": "hinge", "type": "Spin", "speed": 9 } ] },
        { "key": "last", "id": "e00", "parts": [ { "type": "Follow", "target": "@door/hinge" } ] } ] })");
    pack.add("edit/sign.yrstage", R"({ "stage": 1, "nodes": [ { "key": "board", "id": "51", "parts": [ { "type": "Sign", "front": "notes/one", "width": 7 } ] },
        { "key": "watcher", "id": "52", "parts": [ { "type": "Follow", "target": "@board" } ] } ] })");
    pack.add("notes/one", "one", AssetType::BLOB);
    pack.add("notes/two", "two", AssetType::BLOB);
    if (!pack.attach()) {
        std::printf("FAIL: attach pack\n");
        return 1;
    }
    StageRegistry reg;
    registerAll(&reg);
    {
        AssetManager assets(1);
        assets.addLoader<StageRecord>();
        assets.addLoader<Note>();
        testIdField();
        testIdsOnStage(reg);
        testEmbedScope(assets, reg);
        testRemoveRestore(reg);
        testInsertPositions(reg);
        testMove(assets, reg);
        testParts(assets, reg);
        testFields(assets, reg);
        testAssetField(assets, reg);
        testKeys(reg);
        testEditingMarker();
        testUiHints();
    }
    reap();
    CHECK(SpinM::stats().live + FollowM::stats().live + SignM::stats().live == 0);
    std::printf("%s: %d checks, %d failed (edit)\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
