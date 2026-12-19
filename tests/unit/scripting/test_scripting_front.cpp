// 굽는 스크립트 생성기(tools/yr_scripting, spec-37 JIa·JIb·JId) 프런트엔드·내기 시험 — 생성기 소스를 직접 링크해 글 → Unit 을 봅니다.
//   JIb: 굽기 단위 보임(자기·직접 참조만)·단위 사이 이름 겹침·use(엔진 참조 필요)·스텁 C++ 타입(불투명 — @transient)·yr::AssetRef 애셋 칸·
//   다른 단위 struct 의 배치 해시 static_assert·HardPartsAccess 꼬리표 등록(스텁은 손으로 만든 표 — clang 은 test_scripting_units 가 씀).
//   오류 꼴(문법·이름 겹침·모르는 타입·값 순환·파일 순환·힌트 짝·초깃값·칸 이름·예약어·옛 이름 겹침·부품 칸·using 두 힌트·enum 범위·부품 속성 자리),
//   진단 글 꼴, 배치 해시(바뀌는 것·그대로인 것), 내기 글(Manager 고르기 특수화·friend·private·등록 줄).
//   tests/unit/scripting/build.bat 이 SCRIPTING_SRC(기본 tools/yr_scripting — 돌연변이는 사본)로 짓습니다.

#include "yr_scripting_emit.h"
#include "yr_script_front.h"

#include <cstdio>
#include <cstdlib>

using yr::Array;
using yr::String;
using yr::StringView;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

/// 파일 하나 또는 둘(a.yrs·b.yrs)을 읽고 풉니다. 진단은 diags.
struct Run {
    yrs::Unit unit;
    Array<yrs::Diag> diags;
    bool ok = false;
    /// 진단 하나라도 needle 을 담는지.
    bool says(const char* needle) const {
        for (const yrs::Diag& d : diags) {
            if (d.message.view().contains(needle)) { return true; }
        }
        return false;
    }
};

static Run run(const char* a, const char* b = nullptr, bool order = true) {
    Run r;
    bool ok = yrs::parseFile(StringView(a), "a.yrs", "a", &r.unit, &r.diags);
    if (b) { ok = yrs::parseFile(StringView(b), "b.yrs", "b", &r.unit, &r.diags) && ok; }
    ok = ok && yrs::resolve(&r.unit, &r.diags);
    if (order) {
        Array<uint32_t> files;
        ok = ok && yrs::fileOrder(r.unit, &files, &r.diags);
    }
    r.ok = ok;
    return r;
}

static uint64_t hashOf(const char* text, const char* decl) {
    Run r = run(text);
    CHECK(r.ok);
    for (uint32_t i = 0; i < r.unit.decls.size(); ++i) {
        if (r.unit.decls[i].name == StringView(decl)) { return yrs::layoutHash(r.unit, i); }
    }
    CHECK(false);
    return 0;
}

static void testErrors() {
    // 문법: 자리(줄·칸)와 진단 글 꼴
    {
        Run r = run("part A {\n    float x = 1\n}\n");
        CHECK(!r.ok && r.diags.size() == 1);
        if (r.diags.size() == 1) {
            CHECK(r.diags[0].pos.line == 3 && r.diags[0].pos.column == 1);
            CHECK(yrs::formatDiag(r.unit, r.diags[0]) == StringView("a.yrs(3,1): error YRS: ';' 가 와야 합니다"));
        }
    }
    {   // 줄 안의 칸(UTF-8 글자는 한 칸)
        Run c = run("part A { float x = 1 y; }");
        CHECK(c.diags.size() == 1 && c.diags[0].pos.line == 1 && c.diags[0].pos.column == 22);
        Run k = run("/* 한 */ part A { float x = 1 y; }");
        CHECK(k.diags.size() == 1 && k.diags[0].pos.column == 30);
    }
    CHECK(run("part A [priority = 1] { }").says("\"parts\" 표"));                  // 부품 속성은 프로젝트 파일
    CHECK(run("part A { float x; } struct").says("struct 이름"));
    CHECK(run("namespace a; namespace b;").says("맨 앞에 한 번"));
    CHECK(run("part A { @nope float x; }").says("모르는 꼬리표"));
    CHECK(run("part A { float<wobble> x; }").says("모르는 UI 힌트"));
    CHECK(run("part A { float x = 1f; }").says("접미사"));
    CHECK(run("part A { String s = \"a\\q\"; }").says("이스케이프"));
    CHECK(run("/* open").says("닫히지 않은 /*"));
    CHECK(run("enum E { }").says("값이 없습니다"));
    // 이름
    CHECK(run("part A { } struct A { }").says("겹칩니다"));
    CHECK(run("part A { }", "enum A { X }").says("겹칩니다"));                        // 파일 사이도(단위 이름 접두 없음)
    CHECK(run("using S = float; part S { }").says("겹칩니다"));
    CHECK(run("part float { }").says("예약어"));
    CHECK(run("part String { }").says("기본 타입 이름"));
    CHECK(run("part A { float class; }").says("예약어"));
    CHECK(run("part A { float x; int32_t x; }").says("안에서 이름 'x' 가 겹칩니다"));
    // 타입
    CHECK(run("part A { Missing m; }").says("모르는 타입 'Missing'"));
    {
        // 안 풀린 타입에는 힌트·초깃값 검사를 하지 않음(자리 메움 bool 로 "초깃값이 'bool' 에 맞지 않습니다" 가 따라붙던 것)
        const Run r = run("part A { int<slider(0, 9, 1)> n = 4; }");
        CHECK(!r.ok && r.diags.size() == 1 && r.says("모르는 타입 'int'"));
    }
    CHECK(run("part B { } part A { B b; }").says("칸 타입이 될 수 없습니다"));
    CHECK(run("struct S { T t; } struct T { S s; } part A { S s; }").says("자기 자신을 품습니다"));
    CHECK(run("struct S { S s; }").says("자기 자신을 품습니다"));
    CHECK(run("using X = Y; using Y = X; part A { X x; }").says("서로를 가리킵니다"));
    CHECK(run("using S = float<slider(0, 1)>; part A { S<color> s; }").says("힌트는 하나만"));
    // 파일 사이 순환(헤더 순환)
    CHECK(run("enum E1 { A } struct S1 { E2 e; }", "enum E2 { B } struct S2 { E1 e; }").says("헤더 순환"));
    CHECK(run("enum E1 { A }", "struct S2 { E1 e; } part P { S2 s; }").ok);   // 한쪽 방향은 됨
    // 힌트 짝
    CHECK(run("part A { bool<slider(0, 1)> b; }").says("맞지 않습니다"));
    CHECK(run("part A { vec3<color> c; }").says("맞지 않습니다"));
    CHECK(run("part A { vec3<slider(0, 1)> v; }").says("맞지 않습니다"));
    CHECK(run("enum E { X } part A { E<text> e; }").says("맞지 않습니다"));
    CHECK(run("part A { vec3<input> v; int32_t<slider(0, 5)> i; String<text> s; bool<check> b; vec4<color> c; }").ok);
    // 초깃값
    CHECK(run("part A { uint32_t u = -1; }").says("맞지 않습니다"));
    CHECK(run("part A { int32_t i = 1.5; }").says("맞지 않습니다"));
    CHECK(run("part A { float f = \"x\"; }").says("맞지 않습니다"));
    CHECK(run("part A { vec3 v = { 1, 2 }; }").says("맞지 않습니다"));
    CHECK(run("enum E { X } part A { E e = Y; }").says("값 이름"));
    CHECK(run("part A { Entity e = 1; }").says("Entity 칸에는 초깃값"));
    CHECK(run("struct S { float f; } part A { S s = 1; }").says("struct 칸에는 초깃값"));
    // enum 범위
    CHECK(run("enum E : uint8_t { X = 256 }").says("범위"));
    CHECK(run("enum E : int8_t { X = -129 }").says("범위"));
    CHECK(run("enum E : uint8_t { X = 255 } enum F : int16_t { Y = -32768 }").ok);
    CHECK(run("enum E { X = 1.5 }").says("정수"));
    CHECK(run("enum E : float { X }").says("enum 밑 타입"));
    // 칸 이름(등록표 규칙을 빌드 때)
    CHECK(run("part A { float type; }").says("장 파일이 쓰는 이름"));
    CHECK(run("part A { @old(\"node\") float x; }").says("장 파일이 쓰는 이름"));
    CHECK(run("part A { @old(\"y\") float x; float y; }").says("겹칩니다(옛 이름 포함)"));
    CHECK(run("struct S { float b; } part A { @old(\"c\") S a; S c; }").says("겹칩니다(옛 이름 포함)"));
    CHECK(run("part A { @transient float type; }").ok);   // 칸 아님은 칸 이름 규칙 밖
}

static void testHash() {
    const char* base = "struct S { float a; int32_t b; } part P { S s; vec3 v; }";
    const uint64_t h = hashOf(base, "P");
    CHECK(h != 0);
    // 그대로: 힌트·초깃값·접근·꼬리표·주석·using·이름 붙은 별칭
    CHECK(hashOf("// c\nstruct S { float<slider(0,1)> a = 3; private int32_t b = 4; } part P { @old(\"q\") S s; @transient vec3<input> v = {1,2,3}; }", "P") == h);
    CHECK(hashOf("using F = float; struct S { F a; int32_t b; } part P { using V = vec3; S s; V v; }", "P") == h);
    // 바뀜: 이름·타입·차례·안쪽 struct·enum 밑 타입
    CHECK(hashOf("struct S { float a; int32_t b; } part P { S s; vec3 w; }", "P") != h);
    CHECK(hashOf("struct S { float a; int32_t b; } part P { S s; vec4 v; }", "P") != h);
    CHECK(hashOf("struct S { float a; int32_t b; } part P { vec3 v; S s; }", "P") != h);
    CHECK(hashOf("struct S { float a; uint32_t b; } part P { S s; vec3 v; }", "P") != h);
    CHECK(hashOf("struct S { float a; int32_t b; float c; } part P { S s; vec3 v; }", "P") != h);
    CHECK(hashOf("enum E : uint8_t { X } part P { E e; }", "P") != hashOf("enum E : uint16_t { X } part P { E e; }", "P"));
    CHECK(hashOf("enum E : uint8_t { X } part P { E e; }", "P") == hashOf("enum E : uint8_t { X, Y = 9 } part P { E e = Y; }", "P"));
}

static void testEmit() {
    Run r = run("namespace n::m; enum E : uint8_t { X, Y } struct S { private float p = 1; } part P { using H = float<slider(0, 2)>; H h = 0.5; @old(\"t\") S s; E<dropdown> e = Y; @transient float z; uint32_t u = 7; }");
    CHECK(r.ok);
    if (!r.ok) { return; }
    Array<yrs::PartMeta> meta;
    String h0 = yrs::emitFileHeader(r.unit, 0, &meta);
    CHECK(!h0.view().contains("ManagerFor"));   // 표 없음 = 기본 Manager
    CHECK(h0.view().contains("namespace n::m {") && h0.view().contains("enum class E : uint8_t { X = 0, Y = 1 };"));
    CHECK(h0.view().contains("    private:\n        float p = 1.0f;\n    public:\n"));
    CHECK(h0.view().contains("template<class UnitTag> friend struct ::yr::game::HardPartsAccess;"));
    CHECK(h0.view().contains("using H = float;") && h0.view().contains("float h = 0.5f;") && h0.view().contains("::n::m::E e = ::n::m::E::Y;"));
    CHECK(h0.view().contains("float z{};") && h0.view().contains("uint32_t u = 7u;") && h0.view().contains("YRS_LAYOUT_HASH = 0x"));
    // 표: 기본과 다르면 특수화, 같으면 없음
    yrs::PartMeta pm;
    pm.name = "P";
    pm.periodMS = yrs::PERIOD_NEVER;
    pm.priority = -3;
    pm.reap = 2;
    meta.pushBack(std::move(pm));
    String h1 = yrs::emitFileHeader(r.unit, 0, &meta);
    CHECK(meta[0].matched);
    CHECK(h1.view().contains("template<> struct ManagerFor<::n::m::P, 0, 0, ::yr::Reap::MarkCompact, ::yr::Atomic::No>"));
    CHECK(h1.view().contains("::yr::Manager<::n::m::P, ::yr::NEVER, -3, ::yr::Reap::MarkOnly, ::yr::Atomic::No>"));
    const String reg = yrs::emitRegistration(r.unit, meta, "game", "registerHardParts", yrs::ALL_UNITS);
    CHECK(reg.view().contains("template<> struct HardPartsAccess<HardPartsUnit_game>") && reg.view().contains("#include \"game.yrs.h\""));
    CHECK(reg.view().contains("void registerHardParts(StageRegistry& registry) { HardPartsAccess<HardPartsUnit_game>::run(registry); }"));
    CHECK(reg.view().contains("registry.registerPart<::n::m::P, ::yr::NEVER, -3, Reap::MarkOnly>(\"P\", {"));
    CHECK(reg.view().contains("StageRegistry::field<&::n::m::P::h, UiSlider>(\"h\", UiSlider{ 0.0f, 2.0f, 0.0f }),"));
    CHECK(reg.view().contains("StageRegistry::nestedField<&::n::m::P::s, &::n::m::S::p>(\"s.p\", { \"t.p\" }),"));
    CHECK(reg.view().contains("StageRegistry::enumField<&::n::m::P::e, UiDropdown>(\"e\", { { \"X\", 0 }, { \"Y\", 1 } }, UiDropdown{}),"));
    CHECK(!reg.view().contains("\"z\"") && reg.view().contains("}, ::n::m::P::YRS_LAYOUT_HASH);"));
    meta[0].periodMS = 0;
    meta[0].priority = 0;
    meta[0].reap = 1;
    CHECK(!yrs::emitFileHeader(r.unit, 0, &meta).view().contains("ManagerFor"));
    // 부품이 없으면 빈 등록
    Run e = run("struct S { float f; }");
    CHECK(e.ok && yrs::emitRegistration(e.unit, meta, "game", "registerHardParts", yrs::ALL_UNITS).view().contains("void registerHardParts(StageRegistry&) {}"));
    // 묶음 헤더는 기대는 파일이 먼저
    Run two = run("struct S2 { E1 e; } part P { S2 s; }", "enum E1 { A }", false);
    CHECK(two.ok);
    Array<uint32_t> order;
    CHECK(yrs::fileOrder(two.unit, &order, &two.diags) && order.size() == 2 && order[0] == 1 && order[1] == 0);
    const String unitHeader = yrs::emitUnitHeader(two.unit, order, "game", yrs::ALL_UNITS);
    CHECK(unitHeader.view().find("\"b.yrs.h\"") < unitHeader.view().find("\"a.yrs.h\""));
    CHECK(yrs::emitFileHeader(two.unit, 0, &meta).view().contains("#include \"b.yrs.h\""));
    // 같은 파일 안에서는 값으로 쓰는 struct 가 먼저
    Run inner = run("part P { S s; } struct S { T t; } struct T { float f; }");
    CHECK(inner.ok);
    const String ih = yrs::emitFileHeader(inner.unit, 0, &meta);
    CHECK(ih.view().find("struct T {") < ih.view().find("struct S {") && ih.view().find("struct S {") < ih.view().find("struct P {"));
}

// ---------------------------------------------------------------- JIb: 굽기 단위·스텁

/// 손으로 만든 스텁 타입 하나.
static yrs::StubType stubType(const char* name, const char* kind, bool isTemplate, const char* header) {
    yrs::StubType t;
    t.name = name;
    t.kind = kind;
    t.isTemplate = isTemplate;
    t.header = header;
    return t;
}

/// 단위 셋(a: 엔진 참조, b: a 와 엔진 참조, c: 참조 없음), 스텁 둘(단위 a 의 C++ 와 엔진 모듈 asset). 파일 셋은 차례로 a·b·c 단위.
static Run runUnits(const char* a, const char* b, const char* c) {
    Run r;
    yrs::BuildUnit ua, ub, uc;
    ua.name = "a";
    ua.engine = true;
    ub.name = "b";
    ub.engine = true;
    ub.refs.pushBack(0);
    uc.name = "c";
    r.unit.buildUnits.pushBack(std::move(ua));
    r.unit.buildUnits.pushBack(std::move(ub));
    r.unit.buildUnits.pushBack(std::move(uc));
    yrs::Stub cpp;
    cpp.name = "a";
    cpp.types.pushBack(stubType("lib::Tween", "struct", false, "C:/p/a/tween.h"));
    cpp.types.pushBack(stubType("lib::Mode", "enum", false, "C:/p/a/tween.h"));
    yrs::Stub asset;
    asset.name = "asset";
    asset.types.pushBack(stubType("yr::AssetRef", "alias", true, "core/yr_asset_manager.h"));
    asset.types.pushBack(stubType("yr::MeshAsset", "class", false, "core/yr_mesh_asset.h"));
    asset.types.pushBack(stubType("yr::AssetId", "struct", false, "core/yr_asset_manager.h"));
    asset.types.pushBack(stubType("yr::Holder", "class", true, "core/yr_asset_manager.h"));
    r.unit.stubs.pushBack(std::move(cpp));
    // 엔진 모듈 함수(JIc 시그니처 맞대기): 읽을 수 있는 것·못 읽는 것, 단위 C++ 함수(그대로 넘김), 빌트인 부품(scene)
    yrs::StubFunction twice;
    twice.name = "yr::twice";
    twice.type = "float (float)";
    asset.functions.pushBack(std::move(twice));
    yrs::StubFunction raw;
    raw.name = "yr::raw";
    raw.type = "void (int *)";
    asset.functions.pushBack(std::move(raw));
    yrs::StubFunction poke;
    poke.name = "lib::poke";
    poke.type = "int (lib::Tween &, float)";
    r.unit.stubs[0].functions.pushBack(std::move(poke));
    r.unit.stubs.pushBack(std::move(asset));
    yrs::Stub scene;
    scene.name = "scene";
    scene.types.pushBack(stubType("yr::StageTransform", "struct", false, "scene/yr_stage_scene.h"));
    scene.types.pushBack(stubType("yr::StageTransform2D", "struct", false, "scene/yr_stage_scene2d.h"));
    r.unit.stubs.pushBack(std::move(scene));
    bool ok = yrs::parseFile(StringView(a), "a.yrs", "a", &r.unit, &r.diags, 0);
    ok = yrs::parseFile(StringView(b), "b.yrs", "b", &r.unit, &r.diags, 1) && ok;
    ok = yrs::parseFile(StringView(c), "c.yrs", "c", &r.unit, &r.diags, 2) && ok;
    ok = ok && yrs::resolve(&r.unit, &r.diags);
    Array<uint32_t> files;
    ok = ok && yrs::fileOrder(r.unit, &files, &r.diags);
    r.ok = ok;
    return r;
}

static void testUnits() {
    // 보임: b 는 a 를 참조 → a 의 struct·enum·맨 위 using 이 보임, c 는 아무도 참조하지 않음
    const char* a = "namespace na; using Speed = float<slider(0, 2)>; enum E { X, Y } struct S { float f = 1; private int32_t p = 2; } part A { Speed s; }";
    Run ok = runUnits(a, "namespace nb; part B { S s; E e = Y; Speed v; }", "part C { float z; }");
    CHECK(ok.ok);
    CHECK(runUnits(a, "part B { float x; }", "part C { S s; }").says("참조하지 않아 보이지 않습니다"));
    CHECK(runUnits(a, "part B { float x; }", "part C { Speed s; }").says("모르는 타입 'Speed'"));        // 맨 위 using 도 참조 단위만
    CHECK(runUnits(a, "part B { float x; }", "part A { float y; }").says("겹칩니다(단위들 사이도"));      // 참조하지 않는 단위 사이도 겹침 금지
    // use: 모듈 있음·엔진 참조
    CHECK(runUnits("use asset; part A { yr::AssetRef<yr::MeshAsset> m; }", "part B { float x; }", "part C { float z; }").ok);
    CHECK(runUnits("use nope; part A { float x; }", "part B { float x2; }", "part C { float z; }").says("모르는 엔진 모듈 'nope'"));
    CHECK(runUnits("part A { float x; }", "part B { float x2; }", "use asset; part C { float z; }").says("\"engine\" 을 참조하지 않아"));
    CHECK(runUnits("part A { float x; } use asset;", "part B { float x2; }", "part C { float z; }").says("use 는 namespace 다음"));
    // C++ 타입: 단위 C++ 는 자기·참조 단위에서 보이고 불투명(@transient 만), 모듈은 use 한 파일에서만
    CHECK(runUnits("part A { @transient lib::Tween t; @transient lib::Mode m; }", "part B { @transient lib::Tween t; }", "part C { float z; }").ok);
    CHECK(runUnits("part A { lib::Tween t; }", "part B { float x; }", "part C { float z; }").says("@transient 를 붙이십시오"));
    CHECK(runUnits("part A { float x; }", "part B { float y; }", "part C { @transient lib::Tween t; }").says("모르는 타입 'lib::Tween'"));
    CHECK(runUnits("part A { @transient yr::AssetId id; }", "part B { float y; }", "part C { float z; }").says("엔진 모듈 'asset' 에 있습니다 — 파일 위에 use asset;"));   // use 없음: 빠진 모듈을 짚음
    CHECK(runUnits("part A { @transient lib::Tween t = 1; }", "part B { float y; }", "part C { float z; }").says("초깃값을 적지 않습니다"));
    CHECK(!runUnits("part A { @transient lib::Tween<slider(0, 1)> t; }", "part B { float y; }", "part C { float z; }").ok);   // C++ 이름 뒤 < > 는 템플릿 인자 자리
    // 애셋 칸
    CHECK(runUnits("use asset; struct S { yr::AssetRef<yr::MeshAsset> m; } part A { S s; }", "part B { float y; }", "part C { float z; }").says("부품 바로 아래에만"));
    CHECK(runUnits("use asset; part A { yr::AssetRef<yr::AssetRef> m; }", "part B { float y; }", "part C { float z; }").says("class·struct 가 아닙니다"));
    CHECK(runUnits("use asset; part A { yr::AssetRef<lib::Mode> m; }", "part B { float y; }", "part C { float z; }").says("class·struct 가 아닙니다"));
    CHECK(runUnits("use asset; part A { yr::AssetRef m; }", "part B { float y; }", "part C { float z; }").says("yr::AssetRef<T> 만"));
    CHECK(runUnits("use asset; part A { @transient yr::Holder<yr::MeshAsset> h; }", "part B { float y; }", "part C { float z; }").says("yr::AssetRef<T> 만"));
    CHECK(runUnits("use asset; part A { @transient yr::AssetId<yr::MeshAsset> h; }", "part B { float y; }", "part C { float z; }").says("템플릿이 아닙니다"));
    CHECK(runUnits("use asset; part A { yr::AssetRef<yr::MeshAsset, yr::AssetId> m; }", "part B { float y; }", "part C { float z; }").says("하나만"));

    // 내기: 단위 b 의 파일 헤더 — 다른 단위 struct 의 배치 해시 static_assert, C++ 헤더·애셋 넣기, 등록은 b 의 부품만
    Run u = runUnits("namespace na; use asset; struct S { float f; private int32_t p; } part A { yr::AssetRef<yr::MeshAsset> m; @transient lib::Tween t; }",
                     "namespace nb; part B { S s; @transient lib::Tween t; }", "part C { float z; }");
    CHECK(u.ok);
    if (!u.ok) { return; }
    Array<yrs::PartMeta> meta;
    const String hb = yrs::emitFileHeader(u.unit, 1, &meta);
    char expect[160];
    uint32_t s = 0;
    for (uint32_t i = 0; i < u.unit.decls.size(); ++i) {
        if (u.unit.decls[i].name == StringView("S")) { s = i; }
    }
    std::snprintf(expect, sizeof(expect), "static_assert(::na::S::YRS_LAYOUT_HASH == 0x%016llxull", static_cast<unsigned long long>(yrs::layoutHash(u.unit, s)));
    CHECK(hb.view().contains(expect) && hb.view().contains("굽기 단위 'a' 의 S 배치가"));
    CHECK(hb.view().contains("#include \"a.yrs.h\"") && hb.view().contains("#include \"C:/p/a/tween.h\"") && hb.view().contains("::lib::Tween t{};"));
    const String ha = yrs::emitFileHeader(u.unit, 0, &meta);
    CHECK(!ha.view().contains("static_assert"));   // 자기 단위 struct 는 맞대지 않음
    CHECK(ha.view().contains("#include \"core/yr_asset_manager.h\"") && ha.view().contains("#include \"core/yr_mesh_asset.h\""));
    CHECK(ha.view().contains("::yr::AssetRef<::yr::MeshAsset> m{};"));
    const String rb = yrs::emitRegistration(u.unit, meta, "b", "registerHardParts_b", 1);
    CHECK(rb.view().contains("void registerHardParts_b(StageRegistry& registry) { HardPartsAccess<HardPartsUnit_b>::run(registry); }"));
    CHECK(rb.view().contains("registerPart<::nb::B") && !rb.view().contains("registerPart<::na::A") && rb.view().contains("#include \"b.yrs.h\""));
    CHECK(rb.view().contains("StageRegistry::nestedField<&::nb::B::s, &::na::S::p>(\"s.p\")"));   // 다른 단위 struct 의 private 칸(꼬리표 friend)
    const String ra = yrs::emitRegistration(u.unit, meta, "a", "registerHardParts_a", 0);
    CHECK(ra.view().contains("StageRegistry::field<&::na::A::m>(\"m\")") && !ra.view().contains("\"t\""));
    Array<uint32_t> order;
    CHECK(yrs::fileOrder(u.unit, &order, &u.diags));
    const String hu = yrs::emitUnitHeader(u.unit, order, "b", 1);
    CHECK(hu.view().contains("#include \"b.yrs.h\"") && !hu.view().contains("#include \"a.yrs.h\"") && hu.view().contains("YRS_UNIT_B_H_"));
    // 배치 해시: C++ 타입·애셋 칸도 이름·차례로 셈
    CHECK(yrs::layoutHash(u.unit, 0) != 0);
}

// ---------------------------------------------------------------- JIc: 몸
static void testBodies() {
    // 문법
    CHECK(run("part A { void f() { switch (1) { } } }").says("switch"));
    CHECK(run("part A { void f() { auto x; } }").says("auto 지역 변수에는 초깃값"));
    CHECK(run("part A { @transient void f() { } }").says("꼬리표"));
    CHECK(run("part A { void f() { auto g = [&]() { }; } }").says("참조 잡기"));
    CHECK(run("part A { void f() { auto g = [this]() { }; } }").says("this"));
    CHECK(run("int32_t x = 1;").says("파일 맨 위"));
    // 값 의미
    CHECK(run("part A { void f() { String a = \"x\"; String b = a; String c = a; } }").says("옮긴 뒤"));
    CHECK(run("part A { void f() { String a = \"x\"; String b = a; a = \"y\"; String c = a; } }").ok);   // 다시 대입하면 됨
    CHECK(run("part A { void f() { String a = \"x\"; if (true) { String b = a; } String c = a; } }").ok);   // 갈래 안 옮김은 밖에서 안 따짐
    CHECK(run("part A { String s; void f() { String b = s; } }").says("clone(s)"));
    CHECK(run("part A { String s; void f() { String b = clone(s); } }").ok);
    CHECK(run("part A { void f(String p) { String b = p; } }").says("clone(p)"));
    CHECK(run("part A { float x; void f() { float y = x; y = x; } }").ok);   // 싼 타입은 복사
    CHECK(run("struct S { float a; String t; } part A { S s; void f() { S c = s; } }").says("clone(s)"));   // String 든 struct 는 비쌈
    CHECK(run("struct S { float a; } part A { S s; void f() { S c = s; } }").ok);   // 싼 struct
    CHECK(run("part A { void f() { String a = \"x\"; auto g = [a]() { }; String b = a; } }").says("옮긴 뒤"));   // 이름 잡기도 옮김
    CHECK(run("part A { void f() { String a = \"x\"; auto g = [t = clone(a)]() { }; String b = a; } }").ok);
    // 빌림·const
    CHECK(run("part A { float x; void f() const { x = 1; } }").says("const 메서드 안에서 칸"));
    CHECK(run("part A { float g() { return 1; } float f() const { return g(); } }").says("const 메서드 안에서 const 가 아닌"));
    CHECK(run("part A { float g() const { return 1; } float f() const { return g(); } }").ok);
    CHECK(run("part A { void f(float a) { a = 1; } }").says("읽기 빌림"));
    CHECK(run("part A { void f(float& a) { a = 1; } void g() { float b = 0; f(b); } }").ok);
    CHECK(run("part A { void f(float& a) { a = 1; } void g() { f(1); } }").says("대입할 수 있는"));
    CHECK(run("struct S { float a; void bump() { a += 1; } } part A { void f(S s) { s.bump(); } }").says("읽기 전용 값"));
    CHECK(run("part A { void f() { auto g = [k = 1](float x) -> float { k = 2; return x; }; } }").says("잡은 값"));
    CHECK(run("part A { float x; void f() { auto g = [](float y) -> float { return x; }; } }").says("람다 안에서는 칸"));
    // 타입
    CHECK(run("part A { void f() { int32_t i = 1; float x = i; } }").says("넣을 수 없습니다"));
    CHECK(run("part A { void f() { int32_t i = 1; float x = float(i); float y = 2; } }").ok);
    CHECK(run("part A { void f() { uint32_t u = -1; } }").says("음수"));
    CHECK(run("part A { void f() { float x = 1 + 2.5; int32_t y = 3 * 4; } }").ok);
    CHECK(run("part A { void f() { int32_t i = 1; float x = i * 2.5; } }").says("쓸 수 없습니다"));
    CHECK(run("part A { float f() { return true; } }").says("돌려줄 수 없습니다"));
    CHECK(run("part A { void f() { return 1; } }").says("void 함수"));
    CHECK(run("part A { float f() { return; } }").says("돌려줘야"));
    CHECK(run("part A { void f() { break; } }").says("반복 안에서만"));
    CHECK(run("part A { void f() { if (1) { } } }").says("조건은 bool"));
    CHECK(run("part A { void f(float a) { float a2 = 0; float a = 1; } }").says("가립니다"));
    CHECK(run("part A { void f() { nope(); } }").says("모르는 이름 'nope'"));
    CHECK(run("float lerp(float a, float b, float t) { return a + (b - a) * t; } part A { float f() { return lerp(0, 1, 0.5); } }").ok);
    CHECK(run("float lerp(float a, float b) { return a; } part A { float f() { return lerp(0, 1, 0.5); } }").says("인자 수"));
    CHECK(run("enum E { X, Y } part A { E e = X; void f() { e = Y; if (e == E::X) { e = E::Y; } } }").ok);   // 맨 이름 enum 은 타입이 정해진 자리
    CHECK(run("enum E { X, Y } part A { void f() { auto v = Y; } }").says("모르는 이름 'Y'"));
    CHECK(run("part A { void f() { vec3 v = vec3(1, 2, 3); float l = v.length() + 1; } }").says("타입을 밝히십시오"));   // 모르는 C++ 값
    CHECK(run("part A { void f() { vec3 v = vec3(1, 2, 3); float l = float(v.length()) + 1; v.x = l; } }").ok);
    CHECK(run("part A { float x; float x2() { return 1; } float x() { return 2; } }").says("칸과 겹칩니다"));
    CHECK(run("part A { void g() { } void g() { } }").says("메서드 'g' 가 겹칩니다"));
    CHECK(run("void h() { } void h() { }").says("함수 'h' 가 겹칩니다"));
    // 수명 훅
    CHECK(run("part A { void update(float dt, Entity self) { } void onReady(Entity e) { } void onDestroy(Entity e) { } }").ok);
    CHECK(run("part A { void update(float dt) { } }").says("void update(float dt, Entity self)"));
    CHECK(run("part A { void onReady(Entity& e) { } }").says("void onReady(Entity self)"));
    CHECK(run("part A { void onReload(Entity e) { } }").ok);                                        // 해석 리로드 전용(JR5b)
    CHECK(run("part A { int32_t onReload(Entity e) { return 1; } }").says("void onReload(Entity self)"));
    CHECK(run("struct S { void update(float dt) { } }").ok);   // struct 의 update 는 훅이 아님
    CHECK(run("part A { void update(float dt, Entity self) { } void f(Entity e) { update(1, e); } }").says("수명 훅은 엔진이 부릅니다"));
    // 부품 꺼내기
    CHECK(run("part B { float v; } part A { void f(Entity e) { auto b = e.getComponent<B>(); if (b) { b.v = 1; } auto c = e.addComponent<B>(); e.removeComponent<B>(); bool alive = e.isAlive(); } }").ok);
    CHECK(run("part A { void f(Entity e) { auto b = e.getComponent<Nope>(); } }").says("보이는 스크립트 부품"));
    CHECK(run("part A { void f(Entity e) { auto b = e.getComponent(); } }").says("<T>"));
    CHECK(run("part A { void f(Entity e) { e.jump(); } }").says("Entity 에 'jump'"));
    CHECK(run("part B { private float v; } part A { void f(Entity e) { auto b = e.getComponent<B>(); b.v = 1; } }").says("private"));
    CHECK(run("part B { } part A { void f(B b) { } }").says("값 타입이 아닙니다"));
    // 엔진 모듈(손 스텁): 시그니처 맞대기, 못 읽는 것·단위 C++ 는 그대로, 빌트인 부품
    CHECK(runUnits("use asset; part A { float f() { return yr::twice(2); } }", "part B { float y; }", "part C { float z; }").ok);
    CHECK(runUnits("use asset; part A { float f() { return yr::twice(true); } }", "part B { float y; }", "part C { float z; }").says("시그니처"));
    CHECK(runUnits("use asset; part A { void f() { yr::raw(1, 2, 3); } }", "part B { float y; }", "part C { float z; }").ok);   // 못 읽는 시그니처: 그대로
    CHECK(runUnits("part A { void f() { yr::twice(1); } }", "part B { float y; }", "part C { float z; }").says("모르는 이름 'yr::twice'"));   // use 없음
    CHECK(runUnits("part A { @transient lib::Tween t; void f() { lib::poke(true, \"x\"); } }", "part B { float y; }", "part C { float z; }").ok);   // 단위 C++: 그대로
    CHECK(runUnits("use scene; part A { void update(float dt, Entity self) { auto t = self.getComponent<yr::StageTransform>(); if (t) { t.transform.spin(dt); } } }",
                   "part B { float y; }", "part C { float z; }").ok);   // 빌트인 부품 + 데이터 멤버·메서드는 그대로
    CHECK(runUnits("part A { void f(Entity self) { auto t = self.getComponent<yr::StageTransform>(); } }", "part B { float y; }", "part C { float z; }").says("빌트인 부품"));
    // 2D 빌트인(spec-53 J2D-3): use scene 으로 열림, 스텁에 없는 2D 부품은 거절
    CHECK(runUnits("use scene; part A { void update(float dt, Entity self) { auto t = self.getComponent<yr::StageTransform2D>(); if (t) { t.transform.spin(dt); } } }",
                   "part B { float y; }", "part C { float z; }").ok);
    CHECK(runUnits("use scene; part A { void f(Entity self) { auto c = self.getComponent<yr::StageCamera2D>(); } }", "part B { float y; }",
                   "part C { float z; }").says("빌트인 부품"));
    // J2D-4 부품(Mask2D·Light2D·Lighting2D)도 빌트인 목록에
    CHECK(runUnits("use scene; part A { void f(Entity self) { auto c = self.getComponent<yr::StageLight2D>(); } }", "part B { float y; }",
                   "part C { float z; }").says("빌트인 부품"));
    CHECK(runUnits("use scene; part A { void f(Entity self) { auto c = self.getComponent<yr::StageLighting2D>(); } }", "part B { float y; }",
                   "part C { float z; }").says("빌트인 부품"));

    // 내기: 헤더는 선언만, 몸 파일은 #line·옮김·clone·deref·훅 감싸기
    Run b = run("namespace n; part P { String s; float k = 1; float g(float a) const { return a * k; } "
                "void update(float dt, Entity self) { String t = \"x\"; String u = t; s = clone(u); auto h = self.getComponent<P>(); if (h) { h.k = g(dt); } } }");
    CHECK(b.ok);
    if (!b.ok) { return; }
    Array<yrs::PartMeta> meta;
    const String header = yrs::emitFileHeader(b.unit, 0, &meta);
    CHECK(header.view().contains("float g(float a) const;") && header.view().contains("void update(size_t yrs_dt, const ::yr::Entity& self);"));
    CHECK(header.view().contains("#include <cstddef>") && !header.view().contains("return"));
    const String body = yrs::emitBody(b.unit, 0);
    CHECK(body.view().contains("#line 1 \"a.yrs\"") && body.view().contains("auto ::n::P::g(float a) const -> float {"));
    CHECK(body.view().contains("void ::n::P::update(size_t yrs_dt, const ::yr::Entity& self) {") && body.view().contains("const float dt = float(double(yrs_dt) * 1e-9);"));
    CHECK(body.view().contains("::yr::String u = std::move(t);") && body.view().contains("s = ::yr::detail::cloneOf(u);"));
    CHECK(body.view().contains("auto h = self.getComponent<::n::P>();") && body.view().contains("::yr::scripting::deref(h).k = g(dt);"));
    CHECK(body.view().contains("#include \"a.yrs.h\"") && body.view().contains("#include \"core/yr_scripting.h\""));
    // onReload 는 해석 리로드 전용 — 굽기는 선언·몸 모두 버림(JR5b)
    Run rl = run("namespace n; part Q { int32_t k = 1; void onReload(Entity self) { k = 2; } void onReady(Entity self) { k = 3; } }");
    CHECK(rl.ok);
    if (!rl.ok) { return; }
    const String rh = yrs::emitFileHeader(rl.unit, 0, &meta);
    const String rb = yrs::emitBody(rl.unit, 0);
    CHECK(!rh.view().contains("onReload") && !rb.view().contains("onReload"));
    CHECK(rh.view().contains("void onReady(const ::yr::Entity& self);") && rb.view().contains("void ::n::Q::onReady("));
}

/// 파서 복구(JId, LSP): 오류를 모두 적고 건너뛰어 읽어 낸 선언·몸체를 남김. 굽기(recover 끔)는 첫 오류 하나·선언 없음 그대로.
static void testRecover() {
    auto parse = [](const char* text, Run* r, bool recover) {
        r->ok = yrs::parseFile(StringView(text), "a.yrs", "a", &r->unit, &r->diags, 0, recover);
    };
    auto findDecl = [](const Run& r, const char* name) -> const yrs::Decl* {
        for (const yrs::Decl& d : r.unit.decls) {
            if (d.name == StringView(name)) { return &d; }
        }
        return nullptr;
    };
    {   // 멤버 하나가 깨져도 뒤 멤버·다음 선언이 남음, 오류는 둘
        const char* text = "part A {\n    float x = 1\n    int32_t y;\n    vec3 = 2;\n    float z;\n}\nstruct B { float w; }\n";
        Run off;
        parse(text, &off, false);
        CHECK(!off.ok && off.diags.size() == 1 && off.unit.decls.empty());
        Run on;
        parse(text, &on, true);
        CHECK(!on.ok && on.diags.size() == 2);
        const yrs::Decl* a = findDecl(on, "A");
        CHECK(a != nullptr && a->members.size() == 1 && a->members[0].name == StringView("z"));
        CHECK(findDecl(on, "B") != nullptr);
    }
    {   // 몸체: 깨진 문만 빠지고 메서드는 남음(뒤 문·지역 그대로)
        Run r;
        parse("part A {\n    float s;\n    void update(float dt, Entity self) {\n        float a = ;\n        float b = 2;\n        s = b;\n    }\n}\n", &r, true);
        CHECK(!r.ok && r.diags.size() == 1 && r.diags[0].pos.line == 4);
        const yrs::Decl* a = findDecl(r, "A");
        CHECK(a != nullptr && a->methods.size() == 1);
        if (a != nullptr && a->methods.size() == 1) {
            const yrs::Stmt& body = r.unit.stmts[r.unit.functions[a->methods[0]].body];
            CHECK(body.list.size() == 2 && r.unit.stmts[body.list[0]].name == StringView("b"));
        }
    }
    {   // 치는 중(닫히지 않은 몸·선언): 읽은 만큼 남음
        Run r;
        parse("part A {\n    float s;\n    void update(float dt, Entity self) {\n        float b = 2;\n        s.", &r, true);
        CHECK(!r.ok && r.diags.size() >= 2);
        const yrs::Decl* a = findDecl(r, "A");
        CHECK(a != nullptr && a->members.size() == 1 && a->methods.size() == 1);
    }
    {   // 맨 위: 모르는 것은 다음 선언까지 건너뜀, 모르는 글자·닫히지 않은 글도 계속
        Run r;
        parse("garbage ( ) ; part A { float x; } $ struct B { String t = \"x; }\n", &r, true);
        CHECK(!r.ok && r.diags.size() >= 2);
        CHECK(findDecl(r, "A") != nullptr);
    }
    {   // 멤버 복구: 머리가 깨진 메서드는 닫힌 몸까지가 한 멤버 — 다음 멤버를 먹지 않음
        Run r;
        parse("part A {\n    float s;\n    void f(float dt) oops { s = 1; }\n    float z;\n}\n", &r, true);
        CHECK(!r.ok && r.diags.size() == 1);
        const yrs::Decl* a = findDecl(r, "A");
        CHECK(a != nullptr && a->members.size() == 2 && a->members[1].name == StringView("z"));
    }
    {   // 오류 없는 글은 recover 여도 똑같이 통과
        Run r;
        parse("part A { float x = 1; void update(float dt, Entity self) { x = x + dt; } }", &r, true);
        CHECK(r.ok && r.diags.empty() && r.unit.decls.size() == 1);
    }
}

int main() {
    testRecover();
    testErrors();
    testUnits();
    testBodies();
    testHash();
    testEmit();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
