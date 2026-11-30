// 굽는 스크립트 생성기(tools/yr_scripting, spec-37 JIa) 프런트엔드·내기 시험 — 생성기 소스를 직접 링크해 글 → Unit 을 봅니다.
//   오류 꼴(문법·이름 겹침·모르는 타입·값 순환·파일 순환·힌트 짝·초깃값·칸 이름·예약어·옛 이름 겹침·부품 칸·using 두 힌트·enum 범위·부품 속성 자리),
//   진단 글 꼴, 배치 해시(바뀌는 것·그대로인 것), 내기 글(Manager 고르기 특수화·friend·private·등록 줄).
//   tests/unit/scripting/build.bat 이 SCRIPTING_SRC(기본 tools/yr_scripting — 돌연변이는 사본)로 짓습니다.

#include "yr_scripting_emit.h"
#include "yr_scripting_front.h"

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
    CHECK(h0.view().contains("friend void ::yr::game::registerHardParts(::yr::StageRegistry& registry);"));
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
    const String reg = yrs::emitRegistration(r.unit, meta);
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
    CHECK(e.ok && yrs::emitRegistration(e.unit, meta).view().contains("void registerHardParts(StageRegistry&) {}"));
    // 묶음 헤더는 기대는 파일이 먼저
    Run two = run("struct S2 { E1 e; } part P { S2 s; }", "enum E1 { A }", false);
    CHECK(two.ok);
    Array<uint32_t> order;
    CHECK(yrs::fileOrder(two.unit, &order, &two.diags) && order.size() == 2 && order[0] == 1 && order[1] == 0);
    const String unitHeader = yrs::emitUnitHeader(two.unit, order);
    CHECK(unitHeader.view().find("\"b.yrs.h\"") < unitHeader.view().find("\"a.yrs.h\""));
    CHECK(yrs::emitFileHeader(two.unit, 0, &meta).view().contains("#include \"b.yrs.h\""));
    // 같은 파일 안에서는 값으로 쓰는 struct 가 먼저
    Run inner = run("part P { S s; } struct S { T t; } struct T { float f; }");
    CHECK(inner.ok);
    const String ih = yrs::emitFileHeader(inner.unit, 0, &meta);
    CHECK(ih.view().find("struct T {") < ih.view().find("struct S {") && ih.view().find("struct S {") < ih.view().find("struct P {"));
}

int main() {
    testErrors();
    testHash();
    testEmit();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
