// 초기화의 장(spec-12 J1) CPU 단위 시험. tests/unit/stage/build.bat 이 MSVC 로 직접 빌드합니다(엔진 타겟과 따로).
//   파서·왕복, 노드 참조 세 경우, 프리팹 품기·덮어쓰기·순환, 내리면 엔티티 수 0, 떼어 가기, 준비 훅 순서, 옛 이름 옮김·모르는 칸.
// 칸 오류는 YR_DEBUG_ALERT 를 내므로 NDEBUG 로 빌드하고(알림이 멈추지 않음), 겹침 판정은 YR_STAGE_REF_CHECK 로 켜고 끈 두 판을 돌립니다.
// 돌연변이 시험은 YR_MUT 갈래를 src 사본에 넣어 같은 시험으로 돌립니다(build.bat mut).

#include "../../../src/core/yr_stage.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/platform/yr_file.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_string.h"

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
/// YR_STOP_FIRST 가 있으면 첫 실패에서 끝냅니다(돌연변이 판정).
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 시험 부품

enum class Mode : uint8_t { A, B, C };

struct Spin {
    float speed = 0;
    vec3 axis;
    int32_t count = 0;
    uint32_t mask = 0;
    bool on = false;
    String label;
    Mode mode = Mode::A;
    vec2 v2;
    vec4 color;
    quat q;
};

struct Follow {
    Entity target{ nullptr };
    Entity other{ nullptr };
};

/// 기본 생성자가 노드 참조 칸에 런타임 값을 넣는 부품(겹침 판정 시험).
static Entity g_runtime{ nullptr };
struct Preset {
    Entity target;
    Preset() : target(g_runtime) {}
};

static Array<String> g_hookLog;
struct HookA {
    int id = 0;
    void onReady(const Entity&) { g_hookLog.pushBack("A" + String::number(id)); }
};
struct HookB {
    int id = 0;
    void onReady(const Entity& e) {
        // 훅 안에서 다른 부품을 잡을 수 있는지(Pointer 잡기)
        auto a = e.getComponent<HookA, NEVER>();
        g_hookLog.pushBack("B" + String::number(id) + (a ? "+a" : ""));
    }
};

/// 시험 애셋(BLOB 팩 항목의 글자). "bad" 면 decode 가 거절.
struct Note {
    String text;
};
namespace yr {
    template<> struct AssetLoader<Note> {
        static constexpr AssetType TYPE = AssetType::BLOB;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            out->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            *detail = 5;
            return *out != "bad";
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Note* out, uint32_t*) {
            out->text = std::move(staged);
            return true;
        }
    };
}

/// 같은 경로를 다른 형식으로 읽는 시험 애셋(TEXTURE 팩 항목).
struct Memo {
    String text;
};
namespace yr {
    template<> struct AssetLoader<Memo> {
        static constexpr AssetType TYPE = AssetType::TEXTURE;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t*) { out->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size()); return true; }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Memo* out, uint32_t*) {
            out->text = std::move(staged);
            return true;
        }
    };
}

/// 애셋 칸 둘(주소 칸)과 접근자 칸(값을 되돌려 셈).
struct Sign {
    AssetRef<Note> front;
    AssetRef<Note> back;
    AssetRef<Memo> memo;
    int32_t width = 0;
};
/// 손으로 채운 접근자 노드 참조 칸(set 이 거절할 수 있음).
struct Link {
    Entity to{ nullptr };
    bool locked = false;
};
/// 배열 칸 넷(J2D-2 FLOAT_ARRAY·VEC2_ARRAY·VEC4_ARRAY, PJ2 VEC3_ARRAY).
struct Trail {
    Array<float> f;
    Array<vec2> p;
    Array<vec4> c;
    Array<vec3> v;
};
struct Gauge {
    float level = 0;
    int sets = 0;
    Mode mode = Mode::A;
    vec3 tint;
};
static bool setLevel(Gauge& g, const float& v) { if (v < 0) { return false; } g.level = v; ++g.sets; return true; }
static float getLevel(const Gauge& g) { return g.level; }
static bool setGaugeMode(Gauge& g, const Mode& m) { if (m == Mode::C) { return false; } g.mode = m; return true; }
static Mode getGaugeMode(const Gauge& g) { return g.mode; }
static bool setTint(Gauge& g, const vec3& v) { g.tint = v; return true; }
static vec3 getTint(const Gauge& g) { return g.tint; }

using SpinM = Manager<Spin, NEVER>;
using SignM = Manager<Sign, NEVER>;
using GaugeM = Manager<Gauge, NEVER>;
using LinkM = Manager<Link, NEVER>;
using FollowM = Manager<Follow, NEVER>;
using PresetM = Manager<Preset, NEVER>;
using HookAM = Manager<HookA, NEVER>;
using HookBM = Manager<HookB, NEVER>;
using TrailM = Manager<Trail, NEVER>;

static void registerAll(StageRegistry* r) {
    CHECK(r->registerPart<Spin, NEVER>("Spin", {
        StageRegistry::field<&Spin::speed>("speed", { "spd", "velocity" }),
        StageRegistry::field<&Spin::axis>("axis"),
        StageRegistry::field<&Spin::count>("count"),
        StageRegistry::field<&Spin::mask>("mask"),
        StageRegistry::field<&Spin::on>("on"),
        StageRegistry::field<&Spin::label>("label"),
        StageRegistry::enumField<&Spin::mode>("mode", { { "A", 0 }, { "B", 1 }, { "C", 2 } }),
        StageRegistry::field<&Spin::v2>("v2"),
        StageRegistry::field<&Spin::color>("color"),
        StageRegistry::field<&Spin::q>("q"),
    }));
    CHECK(r->registerPart<Follow, NEVER>("Follow", {
        StageRegistry::field<&Follow::target>("target"),
        StageRegistry::field<&Follow::other>("other"),
    }));
    CHECK(r->registerPart<Preset, NEVER>("Preset", { StageRegistry::field<&Preset::target>("target") }));
    CHECK(r->registerPart<HookA, NEVER>("HookA", { StageRegistry::field<&HookA::id>("id") }));
    CHECK(r->registerPart<HookB, NEVER>("HookB", { StageRegistry::field<&HookB::id>("id") }));
    CHECK(r->registerPart<Sign, NEVER>("Sign", {
        StageRegistry::field<&Sign::front>("front", { "face" }),
        StageRegistry::field<&Sign::back>("back"),
        StageRegistry::field<&Sign::memo>("memo"),
        StageRegistry::field<&Sign::width>("width"),
    }));
    {
        StageRegistry::Part p;
        p.name = "Link";
        p.typeId = typeId<Link>();
        p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<Link, NEVER>().operator->(); };
        p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<Link, NEVER>().operator->(); };
        StageFieldDesc to;
        to.name = "to";
        to.type = StageFieldType::NODE_REF;
        to.set = +[](void* part, const void* v) -> bool {
            Link& l = *static_cast<Link*>(part);
            if (l.locked) { return false; }
            l.to = *static_cast<const Entity*>(v);
            return true;
        };
        to.get = +[](const void* part, void* v) { *static_cast<Entity*>(v) = static_cast<const Link*>(part)->to; };
        StageFieldDesc locked;
        locked.name = "locked";
        locked.type = StageFieldType::BOOL;
        locked.address = +[](void* part) -> void* { return &static_cast<Link*>(part)->locked; };
        p.fields = { locked, to };
        CHECK(r->registerPart(std::move(p)));
    }
    CHECK(r->registerPart<Trail, NEVER>("Trail", {
        StageRegistry::field<&Trail::f>("f"),
        StageRegistry::field<&Trail::p>("p"),
        StageRegistry::field<&Trail::c>("c"),
        StageRegistry::field<&Trail::v>("v"),
    }));
    CHECK(r->registerPart<Gauge, NEVER>("Gauge", {
        StageRegistry::property<&setLevel, &getLevel>("level"),
        StageRegistry::enumProperty<&setGaugeMode, &getGaugeMode>("mode", { { "A", 0 }, { "B", 1 }, { "C", 2 } }),
        StageRegistry::property<&setTint, &getTint>("tint"),
    }));
}

/// 수거 패스를 돌립니다(죽은 엔티티의 컴포넌트가 떨어짐).
static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

static size_t liveParts() {
    return SpinM::stats().live + FollowM::stats().live + PresetM::stats().live + HookAM::stats().live + HookBM::stats().live +
           SignM::stats().live + GaugeM::stats().live + LinkM::stats().live + TrailM::stats().live;
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    if (res != StageRecord::Result::OK) { std::printf("  parse result %u line %u\n", uint32_t(res), line); }
    return r;
}

static StageRecord::Result parseResult(const char* text, uint32_t* line = nullptr) {
    StageRecord r;
    return StageRecord::parse(text, std::strlen(text), &r, line);
}

// ---------------------------------------------------------------- 메모리 팩

/// NONE 영역 하나짜리 팩을 짓습니다.
class MemoryPack {
public:
    void add(const char* path, const char* text, AssetType type = AssetType::STAGE) { files.pushBack({ path, text, type }); }
    bool attach() {
        // 항목은 (타입, 경로) 순.
        Array<size_t> order(files.size());
        for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        auto less = [&](size_t a, size_t b) {
            return files[a].type != files[b].type ? uint32_t(files[a].type) < uint32_t(files[b].type) : files[a].path < files[b].path;
        };
        for (size_t i = 0; i < order.size(); ++i) {
            for (size_t j = i + 1; j < order.size(); ++j) {
                if (less(order[j], order[i])) { std::swap(order[i], order[j]); }
            }
        }
        String paths = "t";
        paths.pushBack('\0');
        Array<PackEntry> entries;
        String region;
        for (size_t i : order) {
            PackEntry e{};
            e.type = files[i].type;
            e.pathOffset = uint32_t(paths.size());
            e.pathLength = uint32_t(files[i].path.size());
            paths += files[i].path;
            paths.pushBack('\0');
            e.region = 0;
            e.offset = region.size();
            e.size = files[i].text.size();
            region += files[i].text;
            entries.pushBack(e);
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
    struct File { String path; String text; AssetType type; };
    Array<File> files;
    Array<uint8_t> bytes;   // 프로그램 끝까지 살아 있어야 함(attachAssetPack 은 복사하지 않음)
};

// ---------------------------------------------------------------- 시험 장 파일

static const char* const ROUNDTRIP = R"(// 주석이 됩니다
{
  "stage": 1,
  "nodes": [
    { "key": "lamp",
      "parts": [
        { "type": "Spin", "speed": 1.5, "axis": [0, 1, 0], "count": -3, "mask": 7, "on": true,
          "label": "@@at", "mode": "B", "v2": [1, 2], "color": [0.25, 0.5, 0.75, 1], "q": [0, 0, 0.5, 0.5] },
        { "type": "Follow", "target": "@player", "other": "@" }
      ],
      "children": [ { "key": "bulb", "children": [ { "key": "glass" } ] }, { } ] },
    { "key": "player" },
    { "key": "door1", "embed": "prefabs/door.yrstage",
      "override": [ { "node": "hinge", "type": "Spin", "speed": 3 } ] }
  ]
}
)";

static const char* const DOOR = R"({
  "stage": 1,
  "nodes": [
    { "key": "hinge", "parts": [ { "type": "Spin", "speed": 1, "label": "inner" } ] },
    { "key": "knob", "parts": [ { "type": "Follow", "target": "@hinge" } ] }
  ]
})";

// ---------------------------------------------------------------- 시험

static void testKey() {
    static_assert(StageKey("lamp").hash != 0, "constexpr");
    static_assert(StageKey(17) == StageKey("17"), "int key");
    static_assert(StageKey(-5) == StageKey("-5"), "negative int key");
    static_assert(StageKey(0) == StageKey("0"), "zero key");
    static_assert(!StageKey(""), "empty key");
    constexpr StageKey k("door1/hinge");
    CHECK(k == StageKey(String("door1/hinge")));
    CHECK(StageKey("a") != StageKey("b"));
    // FNV-1a 64 기준값("a")
    CHECK(StageKey("a").hash == 0xaf63dc4c8601ec8cull);
}

static void testParseRoundtrip() {
    StageRecord r = parseOk(ROUNDTRIP);
    CHECK(r.version == 1);
    CHECK(r.nodes.size() == 6);
    if (r.nodes.size() != 6) { return; }
    // 전위 순: lamp, bulb, glass, (빈), player, door1
    CHECK(r.nodes[0].key == "lamp" && r.nodes[0].parent == -1);
    CHECK(r.nodes[1].key == "bulb" && r.nodes[1].parent == 0);
    CHECK(r.nodes[2].key == "glass" && r.nodes[2].parent == 1);
    CHECK(r.nodes[3].key.empty() && r.nodes[3].parent == 0);
    CHECK(r.nodes[4].key == "player" && r.nodes[4].parent == -1);
    CHECK(r.nodes[5].embed == "prefabs/door.yrstage" && r.nodes[5].overrides.size() == 1);
    const StagePartRecord& spin = r.nodes[0].parts[0];
    CHECK(spin.type == "Spin" && spin.fields.size() == 10);
    CHECK(spin.fields[0].value.kind == StageValue::Kind::NUMBERS && spin.fields[0].value.numbers[0] == 1.5);
    CHECK(spin.fields[1].value.count == 3);
    CHECK(spin.fields[5].value.kind == StageValue::Kind::STRING && spin.fields[5].value.text == "@at");
    const StagePartRecord& follow = r.nodes[0].parts[1];
    CHECK(follow.fields[0].value.kind == StageValue::Kind::REF && follow.fields[0].value.text == "player");
    CHECK(follow.fields[1].value.kind == StageValue::Kind::REF && follow.fields[1].value.text.empty());

    Array<AssetId> deps;
    r.dependencies(&deps);
    CHECK(deps.size() == 1 && deps[0].type == AssetType::STAGE && deps[0].path == "prefabs/door.yrstage");
    Array<AssetId> deps2;
    parseOk(R"({ "stage": 1, "nodes": [ { "embed": "a" }, { "embed": "b" }, { "embed": "a" } ] })").dependencies(&deps2);
    CHECK(deps2.size() == 2 && deps2[0].path == "a" && deps2[1].path == "b");

    // 읽기 → 쓰기 → 읽기 → 쓰기: 두 번째 쓰기가 첫 쓰기와 같음
    const String w1 = r.write();
    StageRecord r2 = parseOk(w1.cStr());
    const String w2 = r2.write();
    CHECK(w1 == w2);
    CHECK(r2.nodes.size() == 6);
    if (r2.nodes.size() == 6) {
        CHECK(r2.nodes[2].parent == 1 && r2.nodes[3].parent == 0);
        CHECK(r2.nodes[0].parts[0].fields[5].value.text == "@at");
        CHECK(r2.nodes[0].parts[1].fields[0].value.kind == StageValue::Kind::REF && r2.nodes[0].parts[1].fields[0].value.text == "player");
        CHECK(r2.nodes[0].parts[1].fields[1].value.kind == StageValue::Kind::REF && r2.nodes[0].parts[1].fields[1].value.text.empty());
        CHECK(r2.nodes[0].parts[0].fields[9].value.numbers[3] == 0.5);
        CHECK(r2.nodes[5].overrides[0].node == "hinge" && r2.nodes[5].overrides[0].fields[0].value.numbers[0] == 3.0);
    }
    // 빌더로 덧붙이기도 같은 기록
    StageBuilder b(r2);
    const int32_t extra = b.addNode("extra", 0);
    b.addPart(extra, "Spin").set("speed", 2.0f).set("label", "x").set("on", true).setRef("target", "lamp");
    StageRecord r3 = b.build();
    CHECK(r3.nodes.size() == 7 && r3.nodes[6].parent == 0);
    StageRecord r4 = parseOk(r3.write().cStr());
    CHECK(r4.write() == r3.write());
}

static void testParseErrors() {
    uint32_t line = 0;
    CHECK(parseResult("{\n  \"stage\": 1,\n  \"nodes\": [ { \"key\": } ]\n}", &line) == StageRecord::Result::SYNTAX);
    CHECK(line == 3);
    CHECK(parseResult("[1]") == StageRecord::Result::NOT_OBJECT);
    CHECK(parseResult("{\"nodes\": []}") == StageRecord::Result::NO_VERSION);
    CHECK(parseResult("{\"stage\": 1.5}") == StageRecord::Result::NO_VERSION);
    CHECK(parseResult("{\"stage\": 0}") == StageRecord::Result::BAD_VERSION);
    CHECK(parseResult("{\"stage\": 2}") == StageRecord::Result::BAD_VERSION);
    CHECK(parseResult("{\"stage\": 1, \"extra\": 0}") == StageRecord::Result::UNKNOWN_MEMBER);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"kee\": \"a\"} ]}") == StageRecord::Result::UNKNOWN_MEMBER);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": {}}") == StageRecord::Result::NOT_OBJECT);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ 3 ]}") == StageRecord::Result::BAD_NODE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"key\": \"a/b\"} ]}") == StageRecord::Result::BAD_KEY);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"key\": \"@a\"} ]}") == StageRecord::Result::BAD_KEY);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"key\": 3} ]}") == StageRecord::Result::BAD_KEY);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"key\": \"a\"}, {\"children\": [ {\"key\": \"a\"} ]} ]}") == StageRecord::Result::DUPLICATE_KEY);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"speed\": 1} ]} ]}") == StageRecord::Result::BAD_PART);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"type\": \"\"} ]} ]}") == StageRecord::Result::BAD_PART);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"type\": \"S\", \"x\": null} ]} ]}") == StageRecord::Result::BAD_VALUE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"type\": \"S\", \"x\": [1,2,3,4,5,\"a\"]} ]} ]}") == StageRecord::Result::BAD_VALUE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"type\": \"S\", \"x\": [1,\"a\"]} ]} ]}") == StageRecord::Result::BAD_VALUE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": [ {\"type\": \"S\", \"x\": {}} ]} ]}") == StageRecord::Result::BAD_VALUE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"override\": [ {\"node\": \"a\", \"type\": \"S\"} ]} ]}") == StageRecord::Result::BAD_OVERRIDE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"embed\": \"x\", \"override\": [ {\"type\": \"S\"} ]} ]}") == StageRecord::Result::BAD_OVERRIDE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"embed\": \"\"} ]}") == StageRecord::Result::BAD_EMBED);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"parts\": 1} ]}") == StageRecord::Result::BAD_NODE);
    CHECK(parseResult("{\"stage\": 1, \"nodes\": [ {\"children\": 1} ]}") == StageRecord::Result::BAD_NODE);
    // 실패하면 out 은 빔
    StageRecord r = parseOk(DOOR);
    CHECK(StageRecord::parse("{", 1, &r) == StageRecord::Result::SYNTAX && r.nodes.empty());
    // 판 없는 빈 장
    CHECK(parseResult("{\"stage\": 1}") == StageRecord::Result::OK);
}

static void testValuesAndFieldErrors(const StageRegistry& reg) {
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [
            { "type": "Spin", "spd": 2.5, "axis": [1, 2, 3], "count": -7, "mask": 4000000000, "on": true, "label": "hi",
              "mode": "C", "v2": [5, 6], "color": [0.1, 0.2, 0.3, 0.4], "q": [0, 0, 1, 0] },
            { "type": "Nope", "x": 1 } ] },
        { "key": "b", "parts": [
            { "type": "Spin", "speed": "fast", "count": 1.5, "mask": -1, "axis": [1, 2], "mode": "D", "wat": 1, "velocity": 9 } ] }
    ] })";
    Stage s;
    CHECK(s.place(parseOk(text), reg));
    CHECK(s.state() == Stage::State::READY);
    auto a = s.find(StageKey("a")).getComponent<SpinM>();
    CHECK(a);
    if (a) {
        CHECK(a->speed == 2.5f);   // 옛 이름 spd → speed
        CHECK(a->axis.x == 1 && a->axis.y == 2 && a->axis.z == 3);
        CHECK(a->count == -7 && a->mask == 4000000000u && a->on && a->label == "hi" && a->mode == Mode::C);
        CHECK(a->v2.x == 5 && a->v2.y == 6);
        CHECK(a->color.x == 0.1f && a->color.w == 0.4f);
        CHECK(a->q.z == 1 && a->q.w == 0);
    }
    auto b = s.find(StageKey("b")).getComponent<SpinM>();
    CHECK(b);
    if (b) {
        CHECK(b->speed == 9.0f);   // 옛 이름 velocity, "fast" 는 버려짐
        CHECK(b->count == 0 && b->mask == 0 && b->axis.x == 0 && b->mode == Mode::A);
    }
    // Nope(부품 1) + b: count·mask·axis·mode(값 4) + wat(칸 1) = 6. "fast" 는 같은 칸의 뒤 값(velocity)에 가려 적용되지 않음
    CHECK(s.failures() == 6);
    CHECK(s.stats().parts == 2);
    CHECK(s.stats().resolvePasses == 0);   // 열쇠 없는 장은 풀기를 건너뜀
}

static void testNodeRefs(const StageRegistry& reg) {
    ScopedEntity runtimeOwner;
    g_runtime = *runtimeOwner.get();
    {
        // 1) 빈 열쇠는 넘어감: 기본 생성자가 넣은 런타임 값이 그대로, 알림·실패 없음
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Preset", "target": "@" } ] } ] })"), reg));
        auto p = s.find(StageKey("a")).getComponent<PresetM>();
        CHECK(p && p->target == g_runtime);
        CHECK(s.failures() == 0);
        CHECK(s.stats().resolvePasses == 0);   // 2) 풀 열쇠가 없으면 풀기 단계를 건너뜀
    }
    {
        // 정상 풀기 + 못 찾은 열쇠
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
            { "key": "a", "parts": [ { "type": "Follow", "target": "@b", "other": "@zzz" } ] }, { "key": "b" } ] })"), reg));
        auto f = s.find(StageKey("a")).getComponent<FollowM>();
        CHECK(f && f->target == s.find(StageKey("b")) && f->target.isAlive());
        CHECK(f && !f->other);
        CHECK(s.stats().resolvePasses == 1 && s.stats().refsResolved == 1);
        CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::REF_NOT_FOUND);
    }
    {
        // 3) 런타임 값이 있는 칸에 시트도 열쇠: 판정이 켜졌으면 알림·실패·런타임 값 유지, 꺼졌으면 시트가 이김
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
            { "key": "a", "parts": [ { "type": "Preset", "target": "@b" } ] }, { "key": "b" } ] })"), reg));
        auto p = s.find(StageKey("a")).getComponent<PresetM>();
#if YR_STAGE_REF_CHECK
        CHECK(p && p->target == g_runtime);
        CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::REF_CONFLICT);
#else
        CHECK(p && p->target == s.find(StageKey("b")));
        CHECK(s.failures() == 0);
#endif
    }
    {
        // 3') 코드 빌더가 넣은 런타임 엔티티 + 파일 열쇠(같은 부품을 덧붙임)
        StageBuilder b(parseOk(R"({ "stage": 1, "nodes": [
            { "key": "a", "parts": [ { "type": "Follow", "target": "@b" } ] }, { "key": "b" } ] })"));
        b.addPart(0, "Follow").set("target", g_runtime);
        Stage s;
        CHECK(s.place(b.build(), reg));
        auto f = s.find(StageKey("a")).getComponent<FollowM>();
        CHECK(s.stats().parts == 1);   // 같은 부품은 컴포넌트 하나로 모임
#if YR_STAGE_REF_CHECK
        CHECK(f && f->target == g_runtime);
        CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::REF_CONFLICT);
#else
        CHECK(f && f->target == s.find(StageKey("b")));
        CHECK(s.failures() == 0);
#endif
    }
    {
        // 3'') 순서가 반대(런타임 엔티티 → 시트 열쇠)여도 같은 판정
        StageBuilder b;
        const int32_t a = b.addNode("a");
        b.addNode("b");
        b.addPart(a, "Follow").set("target", g_runtime);
        b.addPart(a, "Follow").setRef("target", "b");
        Stage s;
        CHECK(s.place(b.build(), reg));
        auto f = s.find(StageKey("a")).getComponent<FollowM>();
#if YR_STAGE_REF_CHECK
        CHECK(f && f->target == g_runtime);
        CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::REF_CONFLICT);
#else
        CHECK(f && f->target == s.find(StageKey("b")));
        CHECK(s.failures() == 0);
#endif
    }
    g_runtime = Entity(nullptr);
}

static void testPrefab(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.loadSync(assets, "level/main.yrstage", reg));
    CHECK(s.state() == Stage::State::READY);
    CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::OVERRIDE_TARGET);   // door2 의 "ghost" 덮어쓰기
    const Entity door1 = s.find(StageKey("door1"));
    const Entity hinge1 = s.find(StageKey("door1/hinge"));
    const Entity hinge2 = s.find(StageKey("door2/hinge"));
    CHECK(door1.isAlive() && hinge1.isAlive() && hinge2.isAlive() && hinge1 != hinge2);
    CHECK(s.parent(StageKey("door1/hinge")) == door1);   // 품은 노드의 자식
    CHECK(s.parent(StageKey("door1")) == Entity(nullptr));
    auto sp1 = hinge1.getComponent<SpinM>();
    auto sp2 = hinge2.getComponent<SpinM>();
    CHECK(sp1 && sp1->speed == 3.0f && sp1->label == "inner");   // 덮어쓰기는 그 칸만
    CHECK(sp2 && sp2->speed == 1.0f);
    // 안쪽 참조는 안쪽 장 안에서 풂
    auto k1 = s.find(StageKey("door1/knob")).getComponent<FollowM>();
    CHECK(k1 && k1->target == hinge1);
    // 덮어쓰기의 참조는 그것을 적은 바깥 장에서 풂
    auto k2 = s.find(StageKey("door2/knob")).getComponent<FollowM>();
    CHECK(k2 && k2->target == s.find(StageKey("player")));
    // 열쇠 없는 노드가 품은 것은 찾지 못하지만 안쪽 참조는 풀림
    CHECK(!s.find(StageKey("hinge")) && !s.find(StageKey("knob")));
    CHECK(s.stats().refsResolved == 4);   // knob 넷(door1·anon·house/inner 는 안쪽, door2 는 바깥 덮어쓰기)
    CHECK(s.stats().nodes == 1 + 3 * 3 + 4);   // player + 문 셋(품은 노드 + hinge·knob) + house·inner·hinge·knob
    // 겹겹 품기: house → door → 경로 house/inner/hinge
    const Entity deep = s.find(StageKey("house/inner/hinge"));
    CHECK(deep.isAlive());
    auto dsp = deep.getComponent<SpinM>();
    CHECK(dsp && dsp->speed == 7.0f);   // 바깥(main) 덮어쓰기가 안쪽(house) 덮어쓰기를 이김
    auto dk = s.find(StageKey("house/inner/knob")).getComponent<FollowM>();
    CHECK(dk && dk->target == deep);
    CHECK(s.parent(StageKey("house/inner/hinge")) == s.find(StageKey("house/inner")));

    {
        StageBuilder inner;
        inner.addPart(inner.addNode("hinge"), "Spin").set("speed", 1.0f);
        AssetRef<StageRecord> innerRef = makeShared<StageRecord, true>(inner.build());
        StageBuilder outer;
        const int32_t d = outer.addNode("d");
        outer.embed(d, "inner", innerRef);
        outer.addOverride(d, "hinge", "Follow").set("speed", 9.0f);
        Stage t;
        CHECK(t.place(outer.build(), reg));
        auto sp = t.find(StageKey("d/hinge")).getComponent<SpinM>();
        CHECK(sp && sp->speed == 1.0f);
        CHECK(t.failures() == 1 && t.lastReason() == Stage::Reason::OVERRIDE_TARGET);
    }
    // 같은 장 파일은 애셋 캐시에서 하나(두 번째 장도 같은 기록을 씀)
    Stage s2;
    CHECK(s2.loadSync(assets, "level/main.yrstage", reg));
    CHECK(s2.find(StageKey("door1")) != door1);   // 장마다 따로 엔티티
    s2.unload();
    reap();
    CHECK(door1.isAlive());   // 한 장을 내려도 다른 장은 그대로
}

static void testCycleAndLoadErrors(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(!s.loadSync(assets, "cycle/a.yrstage", reg));
    // 관리자는 고리를 닫는 쪽(b → a)에 CYCLE 을 매기고, 주문한 a 는 의존 실패(세부 = 의존의 결과 CYCLE)로 받습니다.
    CHECK(s.state() == Stage::State::FAILED && s.lastReason() == Stage::Reason::LOAD);
    CHECK(s.loadResult() == AssetLoadResult::CYCLE ||
          (s.loadResult() == AssetLoadResult::DEPENDENCY && s.loadDetail() == uint32_t(AssetLoadResult::CYCLE)));
    CHECK(s.nodeCount() == 0);
    Stage m;
    CHECK(!m.loadSync(assets, "missing.yrstage", reg));
    CHECK(m.state() == Stage::State::FAILED && m.loadResult() == AssetLoadResult::READ);
    Stage bad;
    CHECK(!bad.loadSync(assets, "bad.yrstage", reg));
    CHECK(bad.loadResult() == AssetLoadResult::DECODE && (bad.loadDetail() & 0xff) == uint32_t(StageRecord::Result::SYNTAX) &&
          (bad.loadDetail() >> 8) == 2);

    // 품은 기록을 잇지 않은 기록을 바로 놓으면 로드 오류
    Stage e;
    CHECK(!e.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Spin" } ] }, { "embed": "x" } ] })"), reg));
    CHECK(e.state() == Stage::State::FAILED && e.lastReason() == Stage::Reason::EMBED_MISSING && e.nodeCount() == 0);

    // 품은 것과 겹친 열쇠(파일 안 중복은 해석이 잡고, 경로 중복은 놓기가 잡음): 아무것도 남지 않음
    reap();
    const size_t before = liveParts();
    StageBuilder inner;
    inner.addPart(inner.addNode("x"), "Spin");
    AssetRef<StageRecord> innerRef = makeShared<StageRecord, true>(inner.build());
    StageBuilder outer;
    const int32_t a = outer.addNode("a");
    outer.addPart(a, "Spin");
    outer.embed(a, "inner", innerRef);
    // 경로 a/x 가 품은 것과 같음: 빌더는 '/' 열쇠를 거절하므로 기록을 직접 고쳐 만듦
    StageRecord rec = outer.build();
    StageNodeRecord dup;
    dup.key = "a/x";
    rec.nodes.pushBack(dup);
    Stage d;
    CHECK(!d.place(rec, reg));
    CHECK(d.state() == Stage::State::FAILED && d.lastReason() == Stage::Reason::DUPLICATE_KEY && d.nodeCount() == 0);
    reap();
    CHECK(liveParts() == before);

    // 놓인 장에 다시 놓기는 BUSY
    Stage ok;
    CHECK(ok.place(parseOk(DOOR), reg));
    CHECK(!ok.place(parseOk(DOOR), reg) && ok.lastReason() == Stage::Reason::BUSY);
    ok.unload();
    CHECK(ok.state() == Stage::State::UNLOADED);
    CHECK(ok.place(parseOk(DOOR), reg));   // 내린 뒤에는 다시 놓을 수 있음
}

static void testUnloadAndDetach(const StageRegistry& reg) {
    reap();
    CHECK(liveParts() == 0);
    Entity a{ nullptr }, b{ nullptr };
    ScopedEntity kept{ nullptr };
    {
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
            { "key": "a", "parts": [ { "type": "Spin" }, { "type": "Follow", "target": "@b" } ],
              "children": [ { "key": "b", "parts": [ { "type": "Spin" } ] } ] },
            { "key": "c", "parts": [ { "type": "Spin" } ] } ] })"), reg));
        CHECK(s.nodeCount() == 3);
        CHECK(SpinM::stats().live == 3 && FollowM::stats().live == 1);
        a = s.find(StageKey("a"));
        b = s.find(StageKey("b"));
        kept = s.detach(StageKey("c"));
        CHECK(bool(kept) && kept.get()->isAlive());
        CHECK(!s.find(StageKey("c")));
        CHECK(s.nodeCount() == 2);
        CHECK(!s.detach(StageKey("c")));   // 두 번 떼어 갈 수 없음
        CHECK(s.parent(StageKey("b")) == a);
        StageRecord w = parseOk(s.write(reg).cStr());   // 떼어 간 c 는 빠지고 a → b 계층은 남음
        CHECK(w.nodes.size() == 2 && w.nodes[1].key == "b" && w.nodes[1].parent == 0);
        CHECK(w.nodes.size() == 2 && w.nodes[0].parts.size() == 2 && w.nodes[0].parts[1].fields[0].value.text == "b");
    }   // 소멸 = 내림
    reap();
    CHECK(!a.isAlive() && !b.isAlive());
    CHECK(kept.get()->isAlive());          // 떼어 간 노드는 살아남음
    CHECK(SpinM::stats().live == 1 && FollowM::stats().live == 0);
    kept.reset();
    reap();
    CHECK(liveParts() == 0);

    {
        Stage p;
        CHECK(p.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "p", "children": [ { "key": "q" } ] } ] })"), reg));
        CHECK(p.parent(StageKey("q")) == p.find(StageKey("p")));
        ScopedEntity taken = p.detach(StageKey("p"));
        CHECK(!p.parent(StageKey("q")));   // 부모를 떼어 가면 장 안에서는 뿌리
    }
    reap();
    // unload 도 같음
    Stage s;
    CHECK(s.place(parseOk(DOOR), reg));
    CHECK(liveParts() == 2);   // hinge Spin + knob Follow
    s.unload();
    reap();
    CHECK(liveParts() == 0 && s.nodeCount() == 0 && s.state() == Stage::State::UNLOADED);
}

static void testHookOrder(AssetManager& assets, const StageRegistry& reg) {
    g_hookLog.clear();
    Stage s;
    CHECK(s.loadSync(assets, "hooks/outer.yrstage", reg));
    // 노드 순(전위, 품은 노드는 품은 노드 바로 뒤) → 노드 안 부품 순. 훅은 모든 노드·칸·참조가 채워진 뒤
    const char* const want[] = { "A1", "B2+a", "A10", "B11+a", "A3", "B4" };
    CHECK(g_hookLog.size() == 6);
    for (size_t i = 0; i < 6 && i < g_hookLog.size(); ++i) {
        CHECK(g_hookLog[i] == want[i]);
        if (g_hookLog[i] != want[i]) { std::printf("  hook %zu = %s\n", i, g_hookLog[i].cStr()); }
    }
    CHECK(s.stats().readyCalls == 6);
}

static void testLiveWrite(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    CHECK(s.loadSync(assets, "level/main.yrstage", reg));
    // 런타임에 칸을 바꾸고 쓰면 지금 값이 나옴
    auto lamp = s.find(StageKey("player")).addComponent<SpinM>();
    (void)lamp;
    auto h = s.find(StageKey("door1/hinge")).getComponent<SpinM>();
    if (h) { h->speed = 42.0f; h->mode = Mode::B; h->label = "@odd"; }
    auto k = s.find(StageKey("door2/knob")).getComponent<FollowM>();
    if (k) { k->other = s.find(StageKey("door1")); }
    const String text = s.write(reg);

    StageRecord r = parseOk(text.cStr());
    CHECK(r.nodes.size() >= 1 && r.nodes[0].key == "player" && r.nodes[0].parts.size() == 1);
    // 다시 쓰면 같은 장 파일 - 품은 장은 관리자가 이어 주므로 팩에 넣지 않고 기록을 이어 붙여 놓음
    StageRecord door = parseOk(DOOR);
    AssetRef<StageRecord> doorRef = makeShared<StageRecord, true>(std::move(door));
    for (size_t i = 0; i < r.nodes.size(); ++i) {
        if (r.nodes[i].embed == "prefabs/door.yrstage") { r.bindEmbed(i, doorRef); }
    }
    // house 는 안쪽에 door 를 또 품으므로 관리자 길로 읽은 기록을 씀
    Stage probe;
    CHECK(probe.loadSync(assets, "level/house.yrstage", reg));
    (void)probe;
    // house 안쪽 기록은 관리자 캐시에 있음 - 같은 경로로 주문해 받음
    AssetReceipt<StageRecord> houseSlot;
    assets.order<StageRecord>("level/house.yrstage", &houseSlot);
    assets.wait(houseSlot.order());
    for (size_t i = 0; i < r.nodes.size(); ++i) {
        if (r.nodes[i].embed == "level/house.yrstage" && houseSlot.ref().get()) { r.bindEmbed(i, houseSlot.ref()); }
    }
    Stage t;
    CHECK(t.place(r, reg));
    auto h2 = t.find(StageKey("door1/hinge")).getComponent<SpinM>();
    CHECK(h2 && h2->speed == 42.0f && h2->mode == Mode::B && h2->label == "@odd");
    auto k2 = t.find(StageKey("door2/knob")).getComponent<FollowM>();
    CHECK(k2 && k2->other == t.find(StageKey("door1")) && k2->target == t.find(StageKey("player")));
    CHECK(t.find(StageKey("player")).getComponent<SpinM>());   // 런타임에 붙인 부품도 쓰임
    auto d2 = t.find(StageKey("house/inner/hinge")).getComponent<SpinM>();
    CHECK(d2 && d2->speed == 7.0f);
    // 다시 쓰면 같음(왕복)
    CHECK(t.write(reg) == text);
    if (t.write(reg) != text) { std::printf("--- first\n%s--- second\n%s", text.cStr(), t.write(reg).cStr()); }
}

static void testAsyncLoad(AssetManager& assets, const StageRegistry& reg) {
    Stage s;
    const AssetOrder o = s.load(assets, "prefabs/door.yrstage", reg);
    CHECK(o != 0 || s.state() == Stage::State::READY);
    for (int i = 0; i < 2000 && s.state() == Stage::State::LOADING; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(s.state() == Stage::State::READY);
    CHECK(s.find(StageKey("hinge")).isAlive());
    // 로드 중에 내리면 주문 취소, 아무것도 놓이지 않음
    Stage c;
    const AssetOrder co = c.load(assets, "hooks/outer.yrstage", reg);
    CHECK(co != 0 && c.state() == Stage::State::LOADING);
    c.unload();
    assets.wait(co);   // 취소된 주문은 그냥 돌아옴. 취소가 빠졌다면 여기서 c 에 놓임
    for (int i = 0; i < 50; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(c.state() == Stage::State::UNLOADED && c.nodeCount() == 0);
}

static void testAssetFields(AssetManager& assets, const StageRegistry& reg) {
    // 다 준비되면 한 번에: 같은 경로는 한 번 주문, 옛 이름도 모음, 품은 장의 애셋도
    {
        Stage s;
        CHECK(s.loadSync(assets, "assets/ok.yrstage", reg));
        CHECK(s.failures() == 0 && s.stats().assets == 6 && s.stats().assetOrders == 6);
        const auto e = s.find(StageKey("e")).getComponent<Sign, NEVER>();
        CHECK(e && e->front && e->front->text == "old" && e->memo && e->memo->text == "memo");   // 옛 이름 칸도 모음, 형식이 다르면 따로
        const auto a = s.find(StageKey("a")).getComponent<Sign, NEVER>();
        const auto b = s.find(StageKey("b")).getComponent<Sign, NEVER>();
        CHECK(a && a->front && a->front->text == "hello" && a->back && a->back->text == "world" && a->width == 4);
        CHECK(b && b->front.get() == a->front.get() && !b->back);   // 같은 경로 = 같은 애셋, 빈 경로 = 칸 그대로
        const auto inner = s.find(StageKey("p/sign")).getComponent<Sign, NEVER>();
        CHECK(inner && inner->front && inner->front->text == "inner");
        // 쓰기는 놓을 때의 경로("@" 로 시작하면 "@@")
        const String w = s.write(reg);
        CHECK(w.find("\"front\": \"notes/hello\"") != String::NPOS && w.find("\"back\": \"\"") != String::NPOS);
        CHECK(w.find("\"front\": \"@@at\"") != String::NPOS);
        StageRecord rr = parseOk(w.cStr());
        CHECK(rr.write().find("notes/hello") != String::NPOS);
    }
    // 실패: 그 부품만 붙이지 않음, 장은 READY, 원인·결과 질의
    {
        Stage s;
        CHECK(s.loadSync(assets, "assets/fail.yrstage", reg));
        CHECK(s.state() == Stage::State::READY && s.failures() == 2 && s.stats().partsDropped == 2);
        CHECK(s.lastReason() == Stage::Reason::ASSET_FAILED);
        CHECK(!s.find(StageKey("bad")).getComponent<Sign, NEVER>() && s.find(StageKey("bad")).getComponent<Spin, NEVER>());
        CHECK(!s.find(StageKey("missing")).getComponent<Sign, NEVER>());
        CHECK(s.find(StageKey("fine")).getComponent<Sign, NEVER>());
        CHECK(s.loadResult() == AssetLoadResult::READ || (s.loadResult() == AssetLoadResult::DECODE && s.loadDetail() == 5));
    }
    {
        // 결과 하나만: decode 실패의 세부 값
        Stage s;
        CHECK(s.loadSync(assets, "assets/decode.yrstage", reg));
        CHECK(s.loadResult() == AssetLoadResult::DECODE && s.loadDetail() == 5 && s.stats().partsDropped == 1);
        // 형식이 맞지 않는 애셋 칸 값(수)은 칸 오류
        Stage t;
        StageRecord r = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Sign", "front": 3, "width": 2 } ] } ] })");
        CHECK(t.place(r, reg) && t.failures() == 1 && t.lastReason() == Stage::Reason::BAD_VALUE && t.stats().assets == 0);
        // 관리자 없는 place: 경로는 NO_LOADER 로 실패
        Stage u;
        StageRecord q = parseOk(R"({ "stage": 1, "nodes": [ { "key": "k", "parts": [ { "type": "Sign", "front": "notes/hello" } ] } ] })");
        CHECK(u.place(q, reg) && u.stats().partsDropped == 1 && u.loadResult() == AssetLoadResult::NO_LOADER && !u.find(StageKey("k")).getComponent<Sign, NEVER>());
    }
    // 비동기: 장 파일을 받은 뒤에도 애셋을 기다리는 동안 LOADING, 아무것도 놓이지 않음
    {
        Stage s;
        const AssetOrder o = s.load(assets, "assets/async.yrstage", reg);
        CHECK(o != 0 && s.state() == Stage::State::LOADING);
        assets.wait(o);
        CHECK(s.state() == Stage::State::LOADING && s.nodeCount() == 0 && s.stats().assetOrders == 1);
        for (int i = 0; i < 2000 && s.state() == Stage::State::LOADING; ++i) { Updator::update(Duration::ms(1)); }
        CHECK(s.state() == Stage::State::READY && s.find(StageKey("z")).getComponent<Sign, NEVER>()->front->text == "late");
        // 다시 load 는 바쁨
        CHECK(s.load(assets, "assets/async.yrstage", reg) == 0 && s.lastReason() == Stage::Reason::BUSY);
    }
    {
        // 애셋을 기다리는 동안 내리면 취소
        Stage c;
        const AssetOrder o = c.load(assets, "assets/async2.yrstage", reg);
        assets.wait(o);
        CHECK(c.state() == Stage::State::LOADING);
        c.unload();
        // 바로 다른 장을 올림: 취소되지 않은 옛 주문이 새 슬롯에 들어오면 값이 틀어짐
        const AssetOrder o2 = c.load(assets, "assets/after.yrstage", reg);
        assets.wait(o2);
        for (int i = 0; i < 2000 && c.state() == Stage::State::LOADING; ++i) { Updator::update(Duration::ms(1)); }
        for (int i = 0; i < 100; ++i) { Updator::update(Duration::ms(1)); }
        const auto w = c.find(StageKey("w")).getComponent<Sign, NEVER>();
        CHECK(c.state() == Stage::State::READY && w && w->front && w->front->text == "after" && c.failures() == 0);
        c.unload();
        // 그 뒤에 같은 장을 다시 올리면 됨
        CHECK(c.loadSync(assets, "assets/async2.yrstage", reg) && c.find(StageKey("y")).getComponent<Sign, NEVER>());
    }
}

static void testProperties(const StageRegistry& reg) {
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "g", "parts": [ { "type": "Gauge", "level": 2.5, "mode": "B", "tint": [1, 2, 3] } ] },
        { "key": "h", "parts": [ { "type": "Gauge", "level": -1, "mode": "C" } ] },
        { "key": "i", "parts": [ { "type": "Gauge", "level": "x", "mode": "Z" } ] } ] })");
    Stage s;
    CHECK(s.place(r, reg));
    const auto g = s.find(StageKey("g")).getComponent<Gauge, NEVER>();
    CHECK(g && g->level == 2.5f && g->sets == 1 && g->mode == Mode::B && g->tint.z == 3.0f);
    // setter 가 거절(음수, C) + 형식 불일치(글자, 모르는 이름) = 4
    CHECK(s.failures() == 4 && s.lastReason() == Stage::Reason::BAD_VALUE);
    const auto h = s.find(StageKey("h")).getComponent<Gauge, NEVER>();
    CHECK(h && h->level == 0 && h->mode == Mode::A && h->sets == 0);
    // 쓰기는 get 으로
    g->level = 7.0f;
    g->mode = Mode::C;
    const String w = s.write(reg);
    CHECK(w.find("\"level\": 7.0") != String::NPOS && w.find("\"mode\": \"C\"") != String::NPOS && w.find("\"tint\": [\n") != String::NPOS);
}

static void testAccessorRefs(const StageRegistry& reg) {
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "Link", "to": "@b" } ] },
        { "key": "b", "parts": [ { "type": "Link", "locked": true, "to": "@a" } ] } ] })");
    Stage s;
    CHECK(s.place(r, reg));
    const auto a = s.find(StageKey("a")).getComponent<Link, NEVER>();
    const auto b = s.find(StageKey("b")).getComponent<Link, NEVER>();
    CHECK(a && a->to == s.find(StageKey("b")) && b && detail::EntityInternal::isEmpty(b->to));
    CHECK(s.failures() == 1 && s.lastReason() == Stage::Reason::BAD_VALUE && s.stats().refsResolved == 1);   // set 이 거절
    const String w = s.write(reg);
    CHECK(w.find("\"to\": \"@b\"") != String::NPOS);
#if YR_STAGE_REF_CHECK
    // 겹침 판정은 접근자의 지금 값으로: 런타임 값이 있으면 시트 열쇠는 오류
    Stage t;
    StageBuilder bld;
    const int32_t n0 = bld.addNode("x");
    bld.addPart(n0, "Link");
    bld.set("to", s.find(StageKey("a")));
    bld.setRef("to", "y");
    bld.addNode("y");
    CHECK(t.place(bld.build(), reg) && t.failures() == 1 && t.lastReason() == Stage::Reason::REF_CONFLICT);
#endif
}

static StageValue::Kind fieldKind(const StageRecord& r, size_t field, uint8_t* count = nullptr, size_t* listSize = nullptr) {
    const StageValue& v = r.nodes[0].parts[0].fields[field].value;
    if (count) { *count = v.count; }
    if (listSize) { *listSize = v.list.size(); }
    return v.kind;
}

static uint32_t slotOf(const Stage& s, const char* path) {
    for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
        if (s.nodeView(i).path == path && !detail::EntityInternal::isEmpty(s.nodeView(i).entity)) { return i; }
    }
    return Stage::NONE;
}

// 배열 칸(J2D-2): 기록의 세 꼴(평평한 수·수 배열들의 배열·빈 배열)과 거절, 쓰기 왕복, 칸에 넣기·틀린 꼴, 빌더, setField·getField.
static void testArrays(const StageRegistry& reg) {
    using R = StageRecord::Result;
    // 기록의 꼴
    {
        StageRecord r = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Trail",
            "f": [0.5, 1, 2, 3, 4, 5], "p": [[1, 2], [3, 4.5]], "c": [[1, 0, 0, 1]], "e": [], "w": [[1], [2]], "n": [1, 2, 3] } ] } ] })");
        uint8_t count = 9;
        size_t size = 0;
        CHECK(fieldKind(r, 0, &count, &size) == StageValue::Kind::LIST && count == 1 && size == 6);
        CHECK(fieldKind(r, 1, &count, &size) == StageValue::Kind::LIST && count == 2 && size == 4 && r.nodes[0].parts[0].fields[1].value.list[3] == 4.5);
        CHECK(fieldKind(r, 2, &count, &size) == StageValue::Kind::LIST && count == 4 && size == 4);
        CHECK(fieldKind(r, 3, &count, &size) == StageValue::Kind::LIST && count == 0 && size == 0);
        CHECK(fieldKind(r, 4, &count, &size) == StageValue::Kind::LIST && count == 1 && size == 2);
        CHECK(fieldKind(r, 5, &count) == StageValue::Kind::NUMBERS && count == 3);   // 넷 이하는 그대로 수
        const String w1 = r.write();
        CHECK(w1.find("\"e\": []") != String::NPOS);
        CHECK(w1.find("\"w\": [\n            1,") != String::NPOS);   // 너비 1 은 평평하게 씀
        StageRecord r2 = parseOk(w1.cStr());
        CHECK(r2.write() == w1);
        CHECK(fieldKind(r2, 1, &count, &size) == StageValue::Kind::LIST && count == 2 && size == 4 && r2.nodes[0].parts[0].fields[1].value.list[3] == 4.5);
        CHECK(fieldKind(r2, 2, &count) == StageValue::Kind::LIST && count == 4);
    }
    for (const char* bad : { "[[1, 2], [3]]", "[[1, 2], 3]", "[1, [2, 3]]", "[[1, 2, 3, 4, 5]]", "[[]]", "[[\"a\", 1]]", "[[1, 2], [3, \"b\"]]",
                             "[1, 2, 3, 4, \"a\"]", "[[[1]]]", "[[1, 2], {}]" }) {
        const String text = String("{ \"stage\": 1, \"nodes\": [ { \"parts\": [ { \"type\": \"Trail\", \"p\": ") + bad + " } ] } ] }";
        CHECK(parseResult(text.cStr()) == R::BAD_VALUE);
        if (parseResult(text.cStr()) != R::BAD_VALUE) { std::printf("  accepted %s\n", bad); }
    }

    // 칸에 넣기: 수 넷 이하도 float 배열, 빈 배열, 너비가 다르면 그 칸만 버림
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "Trail", "f": [0.5, 1, 2], "p": [[1, 2], [3, 4]], "c": [[0.25, 0.5, 0.75, 1], [1, 1, 1, 0]],
                                 "v": [[1, 2, 3], [4, 5, 6.5]] } ] },
        { "key": "b", "parts": [ { "type": "Trail", "f": [7], "p": [], "c": [] } ] },
        { "key": "c", "parts": [ { "type": "Trail", "f": [[1, 2]], "p": [1, 2], "c": [[1, 2]] } ] },
        { "key": "d", "parts": [ { "type": "Trail", "f": "x", "p": [[1, 2, 3]], "c": 1 } ] } ] })");
    {
        Stage s;
        CHECK(s.place(r, reg));
        CHECK(s.failures() == 6 && s.lastReason() == Stage::Reason::BAD_VALUE);
        const auto a = s.find(StageKey("a")).getComponent<TrailM>();
        CHECK(a && a->f.size() == 3 && a->f[0] == 0.5f && a->f[2] == 2.0f);
        CHECK(a && a->p.size() == 2 && a->p[1].x == 3.0f && a->p[1].y == 4.0f);
        CHECK(a && a->c.size() == 2 && a->c[0].z == 0.75f && a->c[1].w == 0.0f);
        CHECK(a && a->v.size() == 2 && a->v[0].x == 1.0f && a->v[1].z == 6.5f);
        const auto b = s.find(StageKey("b")).getComponent<TrailM>();
        CHECK(b && b->f.size() == 1 && b->f[0] == 7.0f && b->p.empty() && b->c.empty());
        const auto c = s.find(StageKey("c")).getComponent<TrailM>();
        CHECK(c && c->f.empty() && c->p.empty() && c->c.empty());
        // 쓰기: float 은 평평하게, vec 은 원소마다
        const String w = s.write(reg);
        CHECK(w.find("[\n") != String::NPOS);
        Stage s2;
        CHECK(s2.place(parseOk(w.cStr()), reg) && s2.failures() == 0);
        CHECK(s2.write(reg) == w);
        const auto a2 = s2.find(StageKey("a")).getComponent<TrailM>();
        CHECK(a2 && a2->f.size() == 3 && a2->f[0] == 0.5f && a2->p.size() == 2 && a2->p[1].y == 4.0f && a2->c.size() == 2 && a2->c[0].y == 0.5f);
        CHECK(a2 && a2->v.size() == 2 && a2->v[1].y == 5.0f && a2->v[1].z == 6.5f);
        const auto b2 = s2.find(StageKey("b")).getComponent<TrailM>();
        CHECK(b2 && b2->f.size() == 1 && b2->f[0] == 7.0f && b2->p.empty());
    }
    reap();

    // 빌더
    {
        const float fs[4] = { 1.5f, -2, 0, 9 };
        const vec2 ps[3] = { vec2(1, 2), vec2(3, 4), vec2(5, 6) };
        const vec4 cs[1] = { vec4(0.5f, 0.25f, 0.125f, 1) };
        const vec3 vs[2] = { vec3(1, -1, 2), vec3(0, 0.5f, 3) };
        StageBuilder bld;
        const int32_t n = bld.addNode("t");
        bld.addPart(n, "Trail").set("f", fs, 4).set("p", ps, 3).set("c", cs, 1).set("v", vs, 2);
        const int32_t m = bld.addNode("u");
        bld.addPart(m, "Trail").set("f", fs, 0).set("p", ps, 0).set("c", cs, 0);
        const StageRecord built = bld.build();
        Stage s;
        CHECK(s.place(built, reg) && s.failures() == 0);
        const auto t = s.find(StageKey("t")).getComponent<TrailM>();
        CHECK(t && t->f.size() == 4 && t->f[0] == 1.5f && t->f[1] == -2.0f && t->f[3] == 9.0f);
        CHECK(t && t->p.size() == 3 && t->p[2].x == 5.0f && t->p[2].y == 6.0f && t->c.size() == 1 && t->c[0].z == 0.125f);
        const auto u = s.find(StageKey("u")).getComponent<TrailM>();
        CHECK(t && t->v.size() == 2 && t->v[0].y == -1.0f && t->v[1].z == 3.0f);
        CHECK(u && u->f.empty() && u->p.empty() && u->c.empty() && u->v.empty());
        CHECK(parseOk(built.write().cStr()).write() == built.write());

        // setField·getField
        const uint32_t slot = slotOf(s, "t");
        CHECK(slot != Stage::NONE);
        StageValue v;
        v.kind = StageValue::Kind::LIST;
        v.count = 2;
        v.list.pushBack(7); v.list.pushBack(8); v.list.pushBack(9); v.list.pushBack(10);
        CHECK(s.setField(slot, "Trail", "p", v, reg, nullptr) && t->p.size() == 2 && t->p[1].x == 9.0f && t->p[1].y == 10.0f);
        StageValue got;
        CHECK(s.getField(slot, "Trail", "p", &got) && got.kind == StageValue::Kind::LIST && got.count == 2 && got.list.size() == 4 && got.list[3] == 10.0);
        CHECK(s.getField(slot, "Trail", "c", &got) && got.kind == StageValue::Kind::LIST && got.count == 4 && got.list.size() == 4 && got.list[2] == 0.125);
        CHECK(s.getField(slot, "Trail", "v", &got) && got.kind == StageValue::Kind::LIST && got.count == 3 && got.list.size() == 6 && got.list[5] == 3.0);
        CHECK(!s.setField(slot, "Trail", "v", v, reg, nullptr) && t->v.size() == 2);   // 너비 2 ≠ 3
        CHECK(s.getField(slot, "Trail", "f", &got) && got.kind == StageValue::Kind::LIST && got.count == 1 && got.list.size() == 4 && got.list[1] == -2.0);
        CHECK(!s.setField(slot, "Trail", "c", v, reg, nullptr) && s.lastReason() == Stage::Reason::BAD_VALUE && t->c.size() == 1);   // 너비 2 ≠ 4
        CHECK(!s.setField(slot, "Trail", "f", v, reg, nullptr) && t->f.size() == 4);
        v.count = 0;
        v.list.clear();
        CHECK(s.setField(slot, "Trail", "c", v, reg, nullptr) && t->c.empty());
        CHECK(s.getField(slot, "Trail", "c", &got) && got.kind == StageValue::Kind::LIST && got.list.empty());
        StageValue nums;
        nums.kind = StageValue::Kind::NUMBERS;
        nums.count = 2;
        nums.numbers[0] = 3; nums.numbers[1] = 4;
        CHECK(s.setField(slot, "Trail", "f", nums, reg, nullptr) && t->f.size() == 2 && t->f[1] == 4.0f);
        CHECK(!s.setField(slot, "Trail", "p", nums, reg, nullptr) && t->p.size() == 2);   // vec2 배열에 평평한 수
    }
    reap();
}

static void testRegistry() {
    StageRegistry r;
    CHECK(r.registerPart<Spin, NEVER>("Spin", { StageRegistry::field<&Spin::speed>("speed") }));
    CHECK(!r.registerPart<Spin, NEVER>("Spin2", {}));                 // 같은 타입
    CHECK(!r.registerPart<Follow, NEVER>("Spin", {}));                // 같은 이름
    CHECK(!r.registerPart<Follow, NEVER>("F", { StageRegistry::field<&Follow::target>("type") }));   // 예약 이름
    CHECK(!r.registerPart<Follow, NEVER>("F", { StageRegistry::field<&Follow::target>("t"), StageRegistry::field<&Follow::other>("o", { "t" }) }));
    CHECK(r.registerPart<Follow, NEVER>("F", { StageRegistry::field<&Follow::target>("t") }));
    CHECK(r.find("Spin") && r.find<Spin>() == r.find("Spin") && r.find<Follow>()->name == "F");
    CHECK(r.find<Spin>()->typeId == typeId<Spin>() && typeId<Spin>() != typeId<Follow>());
    CHECK(!r.find("none") && !r.find<Preset>());
    // 다 채운 기술: add·get 이 없거나, 칸에 접근 길이 없거나, 애셋 칸에 주문 함수가 없으면 거절
    {
        StageRegistry::Part p;
        p.name = "NoAdd";
        p.typeId = typeId<HookA>();
        CHECK(!r.registerPart(std::move(p)));
    }
    auto base = [] {
        StageRegistry::Part p;
        p.name = "Raw";
        p.typeId = typeId<HookA>();
        p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<HookA, NEVER>().operator->(); };
        p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<HookA, NEVER>().operator->(); };
        return p;
    };
    {
        StageRegistry::Part p = base();
        StageFieldDesc f;
        f.name = "x";
        f.type = StageFieldType::INT32;   // 주소도 set 도 없음
        p.fields = { f };
        CHECK(!r.registerPart(std::move(p)));
    }
    {
        StageRegistry::Part p = base();
        StageFieldDesc f;
        f.name = "x";
        f.type = StageFieldType::INT32;
        f.set = +[](void*, const void*) { return true; };   // get 없음
        p.fields = { f };
        CHECK(!r.registerPart(std::move(p)));
    }
    // 펼치기 훅은 짝(expand·expandBuild), 더 받기도 짝(assetMore·assetJoin)
    {
        StageRegistry::Part p = base();
        p.expand = +[](void*, void*, const Entity&, Array<StageExpandNode>*) { return true; };
        CHECK(!r.registerPart(std::move(p)));
    }
    {
        StageRegistry::Part p = base();
        p.expandBuild = +[](void*, void*, size_t, const Entity&, const Entity&) { return true; };
        CHECK(!r.registerPart(std::move(p)));
    }
    {
        StageRegistry::Part p = base();
        StageFieldDesc f;
        f.name = "x";
        f.type = StageFieldType::ASSET;
        f.assetLoad = &StageAssetOrder<Note>::load;
        f.set = +[](void*, const void*) { return true; };
        f.assetMore = +[](const StageAssetHold*, Array<StageAssetNeed>*) {};   // assetJoin 없음
        p.fields = { f };
        CHECK(!r.registerPart(std::move(p)));
    }
    {
        StageRegistry::Part p = base();
        StageFieldDesc f;
        f.name = "x";
        f.type = StageFieldType::ASSET;
        f.address = +[](void* part) -> void* { return part; };   // 넣는 함수·주문 함수 없음
        p.fields = { f };
        CHECK(!r.registerPart(std::move(p)));
    }
    {
        StageRegistry::Part p = base();
        StageFieldDesc f;
        f.name = "x";
        f.type = StageFieldType::ASSET;
        f.set = +[](void*, const void*) { return true; };   // 애셋 접근자는 get 이 없어도 되지만 주문 함수는 있어야 함
        p.fields = { f };
        CHECK(!r.registerPart(std::move(p)));
        StageRegistry::Part q = base();
        f.assetLoad = &StageAssetOrder<Note>::load;
        q.fields = { f };
        CHECK(r.registerPart(std::move(q)));
    }
}

int main() {
    MemoryPack pack;
    pack.add("prefabs/door.yrstage", DOOR);
    pack.add("level/main.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "player" },
        { "key": "door1", "embed": "prefabs/door.yrstage",
          "override": [ { "node": "hinge", "type": "Spin", "speed": 3 } ] },
        { "key": "door2", "embed": "prefabs/door.yrstage",
          "override": [ { "node": "knob", "type": "Follow", "target": "@player" },
                        { "node": "ghost", "type": "Spin", "speed": 1 } ] },
        { "embed": "prefabs/door.yrstage" },
        { "key": "house", "embed": "level/house.yrstage",
          "override": [ { "node": "inner/hinge", "type": "Spin", "speed": 7 } ] }
    ] })");
    pack.add("level/house.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "inner", "embed": "prefabs/door.yrstage",
          "override": [ { "node": "hinge", "type": "Spin", "speed": 5 } ] }
    ] })");
    pack.add("cycle/a.yrstage", R"({ "stage": 1, "nodes": [ { "key": "x", "embed": "cycle/b.yrstage" } ] })");
    pack.add("cycle/b.yrstage", R"({ "stage": 1, "nodes": [ { "key": "y", "embed": "cycle/a.yrstage" } ] })");
    pack.add("bad.yrstage", "{ \"stage\": 1,\n  oops }");
    pack.add("hooks/inner.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "i", "parts": [ { "type": "HookA", "id": 10 }, { "type": "HookB", "id": 11 } ] } ] })");
    pack.add("hooks/outer.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "HookA", "id": 1 }, { "type": "HookB", "id": 2 } ],
          "embed": "hooks/inner.yrstage",
          "children": [ { "key": "c", "parts": [ { "type": "HookA", "id": 3 } ] } ] },
        { "key": "d", "parts": [ { "type": "HookB", "id": 4 } ] } ] })");
    pack.add("notes/hello", "hello", AssetType::BLOB);
    pack.add("notes/world", "world", AssetType::BLOB);
    pack.add("notes/inner", "inner", AssetType::BLOB);
    pack.add("notes/bad", "bad", AssetType::BLOB);
    pack.add("notes/late", "late", AssetType::BLOB);
    pack.add("notes/late2", "late2", AssetType::BLOB);
    pack.add("notes/old", "old", AssetType::BLOB);
    pack.add("notes/hello", "memo", AssetType::TEXTURE);
    pack.add("notes/after", "after", AssetType::BLOB);
    pack.add("assets/after.yrstage", R"({ "stage": 1, "nodes": [ { "key": "w", "parts": [ { "type": "Sign", "front": "notes/after" } ] } ] })");
    pack.add("@at", "at", AssetType::BLOB);
    pack.add("assets/ok.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "a", "parts": [ { "type": "Sign", "face": "notes/hello", "back": "notes/world", "width": 4 } ] },
        { "key": "b", "parts": [ { "type": "Sign", "front": "notes/hello", "back": "" } ] },
        { "key": "c", "parts": [ { "type": "Sign", "front": "@@at" } ] },
        { "key": "e", "parts": [ { "type": "Sign", "face": "notes/old", "memo": "notes/hello" } ] },
        { "key": "p", "embed": "assets/inner.yrstage" } ] })");
    pack.add("assets/inner.yrstage", R"({ "stage": 1, "nodes": [ { "key": "sign", "parts": [ { "type": "Sign", "front": "notes/inner" } ] } ] })");
    pack.add("assets/fail.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "bad", "parts": [ { "type": "Sign", "front": "notes/bad" }, { "type": "Spin", "speed": 1 } ] },
        { "key": "missing", "parts": [ { "type": "Sign", "front": "notes/hello", "back": "notes/none" } ] },
        { "key": "fine", "parts": [ { "type": "Sign", "front": "notes/hello" } ] } ] })");
    pack.add("assets/decode.yrstage", R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Sign", "front": "notes/bad" } ] } ] })");
    pack.add("assets/async.yrstage", R"({ "stage": 1, "nodes": [ { "key": "z", "parts": [ { "type": "Sign", "front": "notes/late" } ] } ] })");
    pack.add("assets/async2.yrstage", R"({ "stage": 1, "nodes": [ { "key": "y", "parts": [ { "type": "Sign", "front": "notes/late2" } ] } ] })");
    if (!pack.attach()) {
        std::printf("FAIL: attach pack\n");
        return 1;
    }

    StageRegistry reg;
    registerAll(&reg);
    {
        AssetManager assets(2);
        assets.addLoader<StageRecord>();
        assets.addLoader<Note>();
        assets.addLoader<Memo>();

        testKey();
        testParseRoundtrip();
        testParseErrors();
        testRegistry();
        testValuesAndFieldErrors(reg);
        testNodeRefs(reg);
        testPrefab(assets, reg);
        testCycleAndLoadErrors(assets, reg);
        testUnloadAndDetach(reg);
        testHookOrder(assets, reg);
        testLiveWrite(assets, reg);
        testAsyncLoad(assets, reg);
        testAssetFields(assets, reg);
        testProperties(reg);
        testAccessorRefs(reg);
        testArrays(reg);
    }
    reap();
    CHECK(liveParts() == 0);

    std::printf("%s: %d checks, %d failed (YR_STAGE_REF_CHECK=%d)\n", g_failed ? "FAILED" : "OK", g_checks, g_failed, YR_STAGE_REF_CHECK);
    return g_failed ? 1 : 0;
}
