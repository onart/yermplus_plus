// 굽기 단위 꼴(spec-37 JIb) 생성 코드 시험. tests/unit/scripting/build.bat 이 실제 clang-cl 로 스텁(단위 core 의 C++ note.h·엔진 모듈 asset 의
// yr_asset_manager.h)을 만들고, 단위마다(core·play) 생성기를 돌린 뒤 이 파일과 함께 짓습니다.
//   스텁(타입·정의 헤더 넣는 꼴·템플릿 표시·메서드 없음/있음), 단위 등록 함수 둘(registerHardParts_core·_play), 다른 단위 struct 의 private 칸
//   (HardPartsAccess 꼬리표 friend), 단위 C++ 타입 @transient, 애셋 칸 yr::AssetRef<yu::Note>(형식·애셋 타입·주문 함수), 프로젝트 "parts" 의 Manager,
//   장 글 → 놓기 → 쓰기 왕복. 인자: <스텁 폴더>

#include "core/yr_stage.h"
#include "core.yrs.h"
#include "play.yrs.h"
#include "yr_scripting_stub.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

using namespace yr;
using yu::Kind;
using yu::Pad;
using yu::game::Player;

namespace yr::game {
    /// 생성 등록(단위 꼴 — core.yrs.cpp·play.yrs.cpp). 모으는 registerHardParts 는 CMake 가 만드는 것이라 시험이 차례대로 부름.
    void registerHardParts_core(StageRegistry& registry);
    void registerHardParts_play(StageRegistry& registry);
}

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 컴파일 때 확인
static_assert(std::is_same_v<decltype(Player::pad), Pad>, "다른 단위 struct 칸");
static_assert(std::is_same_v<decltype(Player::kind), Kind>, "다른 단위 enum 칸");
static_assert(std::is_same_v<decltype(Player::note), AssetRef<yu::Note>>, "애셋 칸은 yr::AssetRef<T>");
static_assert(std::is_same_v<decltype(Player::tween), yu::Tween>, "단위 C++ 타입은 그대로 값 멤버");
static_assert(std::is_same_v<detail::PointerFor<Player, 0, 0, Reap::MarkCompact, Atomic::No>, Manager<Player, NEVER, 3, Reap::MarkCompact>::Pointer>,
              "프로젝트 parts 표의 Manager 고르기");
static_assert(std::is_same_v<detail::PointerFor<yu::Beacon, 0, 0, Reap::MarkCompact, Atomic::No>, Manager<yu::Beacon>::Pointer>, "표 없음 = 기본");

static const StageFieldDesc* fieldOf(const StageRegistry::Part* p, const char* name) {
    if (!p) { return nullptr; }
    for (const StageFieldDesc& f : p->fields) {
        if (f.name == StringView(name)) { return &f; }
    }
    return nullptr;
}

static const yrs::StubType* stubType(const yrs::Stub& s, const char* name) {
    for (const yrs::StubType& t : s.types) {
        if (t.name == StringView(name)) { return &t; }
    }
    return nullptr;
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r);
    CHECK(res == StageRecord::Result::OK);
    return r;
}

static void testStubs(const char* dir) {
    String why;
    yrs::Stub core, asset;
    CHECK(yrs::readStub(String(dir) + "/core.yrstub", &core, &why));
    CHECK(yrs::readStub(String(dir) + "/asset.yrstub", &asset, &why));
    CHECK(core.name == StringView("core") && asset.name == StringView("asset"));
    // 단위 C++: 대상 헤더의 namespace 범위 struct 만(넣은 엔진 헤더의 것은 없음), 넣는 꼴은 절대 경로('/')
    const yrs::StubType* note = stubType(core, "yu::Note");
    CHECK(note && note->kind == StringView("struct") && !note->isTemplate && note->header.view().endsWith("units/core/note.h"));
    CHECK(stubType(core, "yu::Tween") != nullptr && stubType(core, "yr::AssetManager") == nullptr);
    CHECK(core.types.size() == 3 && stubType(core, "yu::Gauge") && stubType(core, "yu::Gauge")->kind == StringView("class"));
    bool level = false, secret = false;
    for (const yrs::StubFunction& f : core.functions) {
        level = level || (f.owner == StringView("yu::Gauge") && f.name == StringView("level") && f.type == StringView("float () const"));
        secret = secret || f.name == StringView("secret");
    }
    CHECK(level && !secret);   // 공개 메서드만
    // 엔진 모듈: --spell-root(src) 기준 넣는 꼴, 템플릿 표시, detail 빼기, class 의 공개 메서드
    const yrs::StubType* ref = stubType(asset, "yr::AssetRef");
    CHECK(ref && ref->isTemplate && ref->kind == StringView("alias") && ref->header == StringView("core/yr_asset_manager.h"));
    const yrs::StubType* manager = stubType(asset, "yr::AssetManager");   // using AssetManager = AssetManagerT<false>
    CHECK(manager && !manager->isTemplate && manager->kind == StringView("alias"));
    const yrs::StubType* id = stubType(asset, "yr::AssetId");
    CHECK(id && id->kind == StringView("struct") && stubType(asset, "yr::AssetLoadResult") && stubType(asset, "yr::AssetLoadResult")->kind == StringView("enum"));
    bool detailSeen = false, publicMethod = false;
    for (const yrs::StubType& t : asset.types) { detailSeen = detailSeen || t.name.view().contains("detail::"); }
    for (const yrs::StubFunction& f : asset.functions) {
        publicMethod = publicMethod || (f.owner == StringView("yr::AssetDeadline") && f.name == StringView("afterFrames") && !f.type.empty());
    }
    CHECK(!detailSeen && publicMethod);
}

static void testRegistry(const StageRegistry& reg) {
    const StageRegistry::Part* beacon = reg.find("Beacon");
    const StageRegistry::Part* player = reg.find("Player");
    CHECK(beacon && player && reg.partCount() == 2);
    CHECK(reg.partAt(0) == beacon);   // 참조되는 단위 먼저
    if (!player) { return; }
    CHECK(player->layoutHash == Player::YRS_LAYOUT_HASH);
    const char* const names[] = { "pad.a", "pad.hidden", "kind", "note", "speed" };
    CHECK(player->fields.size() == 5);
    for (size_t i = 0; i < player->fields.size() && i < 5; ++i) { CHECK(player->fields[i].name == StringView(names[i])); }
    CHECK(!fieldOf(player, "tween"));
    CHECK(fieldOf(player, "pad.hidden")->type == StageFieldType::INT32 && fieldOf(player, "kind")->type == StageFieldType::ENUM);
    const StageFieldDesc* note = fieldOf(player, "note");
    CHECK(note->type == StageFieldType::ASSET && note->assetType == typeId<yu::Note>() && note->assetLoad && note->assetAssign);
}

static void testStage(const StageRegistry& reg) {
    const StageRegistry::Part* player = reg.find("Player");
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "p", "parts": [ { "type": "Player", "pad.a": 4.5, "pad.hidden": 7, "kind": "SMALL", "note": "", "speed": 9 } ] },
        { "key": "b", "parts": [ { "type": "Beacon", "power": 8 } ] },
        { "key": "d", "parts": [ { "type": "Player" } ] } ] })"), reg));
    CHECK(s.failures() == 0);
    auto p = s.find(StageKey("p")).getComponent<Player>();   // 생성 헤더의 Manager 고르기(never·3)
    CHECK(p);
    if (p) {
        CHECK(p->pad.a == 4.5f && p->kind == Kind::SMALL && p->speed == 9.0f && !p->note.get() && p->tween.t == 0.5f);
        const StageFieldDesc* hidden = fieldOf(player, "pad.hidden");
        CHECK(hidden && *static_cast<int32_t*>(hidden->address(p.operator->())) == 7);   // 다른 단위 struct 의 private 칸
    }
    auto d = s.find(StageKey("d")).getComponent<Player>();
    CHECK(d && d->pad.a == 1.0f && d->kind == Kind::LARGE && d->speed == 2.0f);
    auto b = s.find(StageKey("b")).getComponent<yu::Beacon>();
    CHECK(b && b->power == 8.0f);
    const String written = s.write(reg);
    CHECK(written.view().contains("\"pad.hidden\"") && !written.view().contains("tween"));
    Stage again;
    CHECK(again.place(parseOk(written.cStr()), reg) && again.failures() == 0);
    CHECK(again.write(reg) == written.view());
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: test_scripting_units <stub dir>\n");
        return 2;
    }
    testStubs(argv[1]);
    StageRegistry reg;
    game::registerHardParts_core(reg);
    game::registerHardParts_play(reg);
    testRegistry(reg);
    testStage(reg);
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
