// 해석 단위 컴파일러(spec-51 JR3) CPU 단위 시험. tests/unit/scriptc/build.bat 이 MSVC 로 직접 빌드합니다.
//   ① 맞대기: calc/ops.yrs 를 yr_scripting 으로 구운 C++ 와, 같은 원본을 ScriptCompiler → ScriptVm 으로 돌린 값을 끝값·무작위 입력으로
//      비트까지 맞댐(정수·float·변환·vec·quat·enum·흐름·재귀·짧은 셈·struct·String·람다).
//   ② 값 의미: 비싼 값을 쓰는 함수가 메모리 셈 0 으로 돌아오고, 단계 상한으로 모든 자리에서 끊어도 산 값이 한 번씩만 부서짐(ASan).
//   ③ 거부: 해석 부분집합 밖(Entity·C++ 함수·부품 꺼내기)·문법 오류의 진단(파일:줄).
//   ④ save → load 한 모듈이 같은 결과, 원본 해시가 compile 과 sourceHash() 에서 같음.
//   ⑤ (JR4) 엔진 표: 손으로 만든 시험 모듈(tnat)을 setApi 로 주고 C++ 값(싼·비싼)·칸·포인터 칸·메서드·static·T& 반환·String·StringView
//      인자를 C++ 로 직접 부른 값과 맞댐, 포인터 칸 null 은 NULL_ACCESS, 메모리 셈 0. 거부: 표에 없는 타입, 포인터 칸 대입, 쓰기 참조 받는 쪽 +
//      인자 부름, 닫힌 모듈·뺀 심볼·뺀 타입·바깥 꼬리표(modded), 표 없이 use. save → load 를 같은 표로 다시 묶음.
// 돌연변이 시험은 YR_MUT 갈래를 src 사본에 넣어 같은 시험으로 돌립니다(build.bat mut — COMPILER_SRC).

#include "../../../src/script/yr_script_compiler.h"
#include "../../../src/core/yr_log.h"
#include "ops.yrs.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static uint64_t nextRand(uint64_t* s) {
    uint64_t x = *s;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    *s = x;
    return x;
}

static bool contains(const String& s, const char* part) {
    const size_t n = std::strlen(part);
    if (n > s.size()) { return false; }
    for (size_t i = 0; i + n <= s.size(); ++i) {
        if (std::memcmp(s.data() + i, part, n) == 0) { return true; }
    }
    return false;
}

static uint32_t bitsOf(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
/// float 성분 n 개를 비트까지 맞댐 — NaN 은 둘 다 NaN 이면 같음(NaN 의 부호·payload 는 언어가 정하지 않음:
/// 컴파일러가 a*b 를 b*a 로 바꾸면 x86 은 다른 NaN 을 냄).
static bool sameFloats(const void* a, const void* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        float x, y;
        std::memcpy(&x, static_cast<const char*>(a) + i * 4, 4);
        std::memcpy(&y, static_cast<const char*>(b) + i * 4, 4);
        if (bitsOf(x) != bitsOf(y) && !(std::isnan(x) && std::isnan(y))) { return false; }
    }
    return true;
}
static bool sameBits(const void* a, const void* b, size_t bytes) { return sameFloats(a, b, bytes / 4); }

static String readFile(const char* path) {
    String s;
    FILE* f = std::fopen(path, "rb");
    if (!f) { return s; }
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) { s += StringView(buf, n); }
    std::fclose(f);
    return s;
}

/// VM 인자 칸 쌓기(컴파일러의 인자 꼴: 싼 값은 크기대로 칸, 빌림은 포인터 칸 하나).
struct Args {
    alignas(16) uint64_t s[16] = {};
    uint32_t n = 0;
    Args& i32(int32_t v) { s[n++] = uint32_t(v); return *this; }
    Args& u32(uint32_t v) { s[n++] = v; return *this; }
    Args& u8(uint8_t v) { s[n++] = v; return *this; }
    Args& i64(int64_t v) { s[n++] = uint64_t(v); return *this; }
    Args& b(bool v) { s[n++] = v ? 1 : 0; return *this; }
    Args& f32(float v) { s[n++] = bitsOf(v); return *this; }
    Args& raw(const void* p, uint32_t bytes) {
        std::memcpy(&s[n], p, bytes);
        n += (bytes + 7) / 8;
        return *this;
    }
    Args& ptr(const void* p) {
        std::memcpy(&s[n++], &p, sizeof(p));
        return *this;
    }
};

struct Ctx {
    ScriptModule m;
    ScriptVm vm{ 1 << 16 };
    ScriptBudget budget;
    uint32_t fn(const char* name) {
        const uint32_t f = m.findFunction(StringView(name));
        CHECK(f != ~0u);
        return f;
    }
    /// 부르고 OK 인지. 결과는 out 에(크기는 함수 반환 타입대로 VM 이 씀).
    bool run(uint32_t f, const Args& a, void* out) {
        const ScriptStatus st = vm.call(m, f, a.s, a.n * 8, out, ScriptLimits{}, &budget);
        if (st != ScriptStatus::OK) { std::printf("  call %u: %s\n", f, vm.lastReport().cStr()); }
        return st == ScriptStatus::OK;
    }
};

static const int32_t I32_EDGES[] = { 0, 1, -1, 2, -2, 7, -7, 31, 32, 33, 1000, -1000, 0x7FFFFFFF, int32_t(0x80000000), 0x7FFFFFFE, int32_t(0x80000001) };
static const uint32_t U32_EDGES[] = { 0, 1, 2, 3, 31, 32, 33, 1000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE };

static int32_t randI32(uint64_t* r) {
    const uint64_t k = nextRand(r);
    if (k % 4 == 0) { return I32_EDGES[(k >> 8) % (sizeof(I32_EDGES) / 4)]; }
    if (k % 4 == 1) { return int32_t(int64_t(k >> 16) % 200 - 100); }
    return int32_t(uint32_t(k >> 20));
}
static uint32_t randU32(uint64_t* r) {
    const uint64_t k = nextRand(r);
    if (k % 3 == 0) { return U32_EDGES[(k >> 8) % (sizeof(U32_EDGES) / 4)]; }
    return uint32_t(k >> 24);
}
static float randF(uint64_t* r) {
    const uint64_t k = nextRand(r);
    static const float edges[] = { 0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 3.0f, 1e30f, -1e30f, INFINITY, -INFINITY, NAN, 2147483648.0f, -2147483904.0f, 4294967296.0f, 2147483520.0f };
    if (k % 5 == 0) { return edges[(k >> 8) % (sizeof(edges) / 4)]; }
    return float(int32_t((k >> 16) % 20001) - 10000) / 64.0f;
}

// ---------------------------------------------------------------- ① 맞대기

static void testArith(Ctx& c) {
    std::printf("  arith\n");
    const uint32_t fIntOps = c.fn("intOps"), fUintOps = c.fn("uintOps"), fLit = c.fn("litLeft"), fDiv = c.fn("divEdges"), fInc = c.fn("incDec"),
                   fCmps = c.fn("cmps"), fFloat = c.fn("floatOps"), fToI = c.fn("toInt"), fToU = c.fn("toUint"), fFrom = c.fn("fromInt");
    uint64_t r = 0x5C0FFEEull;
    for (int k = 0; k < 3000; ++k) {
        const int32_t a = randI32(&r), b = randI32(&r);
        const uint32_t u = randU32(&r), v = randU32(&r);
        const float x = randF(&r), y = randF(&r);
        int32_t ri = 0;
        uint32_t ru = 0;
        bool rb = false;
        float rf = 0;
        CHECK(c.run(fIntOps, Args().i32(a).i32(b), &ri) && ri == sc::intOps(a, b));
        CHECK(c.run(fDiv, Args().i32(a).i32(b), &ri) && ri == sc::divEdges(a, b));
        CHECK(c.run(fInc, Args().i32(a), &ri) && ri == sc::incDec(a));
        CHECK(c.run(fUintOps, Args().u32(u).u32(v), &ru) && ru == sc::uintOps(u, v));
        CHECK(c.run(fLit, Args().u32(u), &ru) && ru == sc::litLeft(u));
        CHECK(c.run(fCmps, Args().i32(a).i32(b).u32(u).u32(v), &rb) && rb == sc::cmps(a, b, u, v));
        const float ef = sc::floatOps(x, y), ei = sc::fromInt(a, u);
        CHECK(c.run(fFloat, Args().f32(x).f32(y), &rf) && sameFloats(&rf, &ef, 1));
        CHECK(c.run(fToI, Args().f32(x), &ri) && ri == sc::toInt(x));
        CHECK(c.run(fToU, Args().f32(x), &ru) && ru == sc::toUint(x));
        CHECK(c.run(fFrom, Args().i32(a).u32(u), &rf) && sameFloats(&rf, &ei, 1));
        if (g_failed && k > 10) { break; }
    }
}

static void testVectors(Ctx& c) {
    std::printf("  vectors\n");
    const uint32_t fVec = c.fn("vecOps"), fV4 = c.fn("vec4Ops"), fV2 = c.fn("vec2Ops"), fQm = c.fn("quatMul"), fRot = c.fn("rotate"), fMake = c.fn("makeVec");
    uint64_t r = 0xFEC3ull;
    for (int k = 0; k < 1000; ++k) {
        float p[8];
        for (float& f : p) { f = float(int32_t(nextRand(&r) % 2001) - 1000) / 128.0f; }
        const float kf = k % 97 == 0 ? 0.0f : randF(&r);
        const vec3 a(p[0], p[1], p[2]), b(p[3], p[4], p[5]);
        alignas(16) unsigned char out[16];
        {
            const vec3 e = sc::vecOps(a, b, kf);
            CHECK(c.run(fVec, Args().raw(&a, 12).raw(&b, 12).f32(kf), out) && sameBits(out, &e, 12));
        }
        {
            const vec4 a4(p[0], p[1], p[2], p[3]), b4(p[4], p[5], p[6], p[7]);
            const vec4 e = sc::vec4Ops(a4, b4);
            CHECK(c.run(fV4, Args().raw(&a4, 16).raw(&b4, 16), out) && sameBits(out, &e, 16));
        }
        {
            const vec2 a2(p[0], p[1]);
            const vec2 e = sc::vec2Ops(a2, kf);
            CHECK(c.run(fV2, Args().raw(&a2, 8).f32(kf), out) && sameBits(out, &e, 8));
        }
        {
            quat q1, q2;
            std::memcpy(q1.entry, p, 16);
            std::memcpy(q2.entry, p + 4, 16);
            const quat e = sc::quatMul(q1, q2);
            CHECK(c.run(fQm, Args().raw(&q1, 16).raw(&q2, 16), out) && sameBits(out, &e, 16));
            const vec3 er = sc::rotate(q1, b);
            CHECK(c.run(fRot, Args().raw(&q1, 16).raw(&b, 12), out) && sameBits(out, &er, 12));
        }
        {
            const vec3 e = sc::makeVec(p[6]);
            CHECK(c.run(fMake, Args().f32(p[6]), out) && sameBits(out, &e, 12));
        }
    }
}

static void testEnumsFlow(Ctx& c) {
    std::printf("  enums·flow\n");
    const uint32_t fMode = c.fn("modeOf"), fBig = c.fn("bigOf"), fNum = c.fn("modeNum"), fLoops = c.fn("loops"), fFib = c.fn("fib"), fShort = c.fn("shortCircuit");
    uint64_t r = 0xE11ull;
    for (int k = 0; k < 300; ++k) {
        const int32_t a = randI32(&r);
        const uint8_t m = uint8_t(k % 3);
        int32_t ri = 0;
        uint32_t ru = 0;
        CHECK(c.run(fMode, Args().u8(m).i32(a), &ri) && ri == sc::modeOf(sc::Mode(m), a));
        CHECK(c.run(fNum, Args().u8(m), &ru) && ru == sc::modeNum(sc::Mode(m)));
        const int64_t bv = k % 2 ? int64_t(sc::Big::HIGH) : int64_t(sc::Big::LOW);
        CHECK(c.run(fBig, Args().i64(bv), &ri) && ri == sc::bigOf(sc::Big(bv)));
        // 짧은 셈: 부른 수(쓰기 빌림)까지 같아야
        int32_t callsVm = k, callsCpp = k;
        CHECK(c.run(fShort, Args().i32(a).ptr(&callsVm), &ri) && ri == sc::shortCircuit(a, callsCpp));
        CHECK(callsVm == callsCpp);
    }
    for (int32_t n = -2; n < 60; ++n) {
        int32_t ri = 0;
        CHECK(c.run(fLoops, Args().i32(n), &ri) && ri == sc::loops(n));
    }
    for (int32_t n = 0; n < 22; ++n) {
        int32_t ri = 0;
        CHECK(c.run(fFib, Args().i32(n), &ri) && ri == sc::fib(n));
    }
}

static void testValues(Ctx& c) {
    std::printf("  struct·String·lambda\n");
    const uint32_t fStruct = c.fn("structOps"), fFill = c.fn("fillUse"), fGreet = c.fn("greet"), fCmp = c.fn("strCmp"), fPick = c.fn("pick"),
                   fLam = c.fn("lambdas");
    uint64_t r = 0x57Aull;
    for (int k = 0; k < 300; ++k) {
        const int32_t a = int32_t(nextRand(&r) % 2001) - 1000;
        int32_t ri = 0;
        c.budget.used = 0;
        CHECK(c.run(fStruct, Args().i32(a), &ri) && ri == sc::structOps(a));
        CHECK(c.run(fFill, Args().i32(a), &ri) && ri == sc::fillUse(a));
        CHECK(c.run(fLam, Args().i32(a), &ri) && ri == sc::lambdas(a));
        CHECK(c.budget.used == 0);   // 안에서 지은 String 은 모두 부서짐
    }
    const char* names[] = { "", "x", "zz", "bob", "a name long enough to leave the small string buffer" };
    for (const char* nm : names) {
        const String name(StringView(nm, std::strlen(nm)));
        for (int32_t t = 0; t < 9; ++t) {
            alignas(String) unsigned char raw[sizeof(String)];
            if (c.run(fGreet, Args().ptr(&name).i32(t), raw)) {
                String* s = reinterpret_cast<String*>(raw);
                CHECK(*s == sc::greet(name, t).view());
                s->~String();
            }
            else { CHECK(false); }
        }
        for (const char* other : names) {
            const String o(StringView(other, std::strlen(other)));
            bool rb = false;
            CHECK(c.run(fCmp, Args().ptr(&name).ptr(&o), &rb) && rb == sc::strCmp(name, o));
        }
    }
    for (int i = 0; i < 2; ++i) {
        alignas(String) unsigned char raw[sizeof(String)];
        if (c.run(fPick, Args().b(i == 1), raw)) {
            String* s = reinterpret_cast<String*>(raw);
            CHECK(*s == sc::pick(i == 1).view());
            s->~String();
        }
        else { CHECK(false); }
    }
}

/// 칸 초깃값·이스케이프·작은 enum·quat 기본값·잡은 값 둘·반복 안 String·부른 결과 임시·uint 복합·float 뒤 ++.
static void testMore(Ctx& c) {
    std::printf("  more\n");
    const uint32_t fInts = c.fn("bagInts"), fText = c.fn("bagText"), fQuat = c.fn("bagQuat"), fDir = c.fn("bagDir"), fL2 = c.fn("lambda2"),
                   fLoops = c.fn("strLoops"), fTemps = c.fn("callTemps"), fUc = c.fn("uintCompound"), fPost = c.fn("floatPost"),
                   fQr = c.fn("quatReuse");
    int32_t ri = 0;
    c.budget.used = 0;
    CHECK(c.run(fInts, Args(), &ri) && ri == sc::bagInts());
    alignas(16) unsigned char out[16];
    {
        const quat e = sc::bagQuat();
        std::memset(out, 0x5A, sizeof(out));
        CHECK(c.run(fQuat, Args(), out) && sameBits(out, &e, 16));
    }
    {
        alignas(String) unsigned char raw[sizeof(String)];
        if (c.run(fText, Args(), raw)) {
            String* s = reinterpret_cast<String*>(raw);
            CHECK(*s == sc::bagText().view());
            s->~String();
        }
        else { CHECK(false); }
    }
    c.budget.used = 0;
    uint64_t r = 0xB46ull;
    for (int k = 0; k < 200; ++k) {
        const float kf = randF(&r);
        const vec3 e = sc::bagDir(kf);
        CHECK(c.run(fDir, Args().f32(kf), out) && sameBits(out, &e, 12));
        const int32_t a = int32_t(nextRand(&r) % 2001) - 1000;
        CHECK(c.run(fL2, Args().i32(a), &ri) && ri == sc::lambda2(a));
        const uint32_t u = randU32(&r), v = randU32(&r);
        uint32_t ru = 0;
        CHECK(c.run(fUc, Args().u32(u).u32(v), &ru) && ru == sc::uintCompound(u, v));
        float rf = 0;
        const float x = randF(&r), ef = sc::floatPost(x), eq = sc::quatReuse(x);
        CHECK(c.run(fPost, Args().f32(x), &rf) && sameFloats(&rf, &ef, 1));
        CHECK(c.run(fQr, Args().f32(x), &rf) && sameFloats(&rf, &eq, 1));
    }
    for (int32_t n = -1; n < 12; ++n) { CHECK(c.run(fLoops, Args().i32(n), &ri) && ri == sc::strLoops(n)); }
    for (int i = 0; i < 2; ++i) { CHECK(c.run(fTemps, Args().b(i == 1), &ri) && ri == sc::callTemps(i == 1)); }
    CHECK(c.budget.used == 0);   // 안에서 지은 긴 String(struct 칸·클로저·반복 지역·부른 결과)은 모두 부서짐
}

// ---------------------------------------------------------------- ② 상한으로 끊기

/// 단계 상한을 1 부터 늘려 가며 끊음: 매번 STEP_LIMIT 이거나(산 값이 파괴 표로 부서짐) OK — 끝까지 ASan 깨끗, 셈 0.
/// 끊긴 수(단계 · 메모리) — 최적화 켜고/끄고가 같아야 함(spec-57 JO2: 단계 셈·값 셈 자리 그대로).
static int g_abortSteps = 0;
static int g_abortMemory = 0;

static void testAbortEverywhere(Ctx& c) {
    std::printf("  abort everywhere\n");
    const uint32_t fGreet = c.fn("greet"), fStruct = c.fn("structOps"), fLam = c.fn("lambdas");
    const String name("a name long enough to leave the small string buffer");
    int aborts = 0;
    for (int which = 0; which < 3; ++which) {
        for (uint64_t steps = 1; steps < 400; ++steps) {
            ScriptLimits lim;
            lim.steps = steps;
            c.budget.used = 0;
            alignas(String) unsigned char raw[sizeof(String)];
            ScriptStatus st;
            if (which == 0) { st = c.vm.call(c.m, fGreet, Args().ptr(&name).i32(8).s, 16, raw, lim, &c.budget); }
            else if (which == 1) { st = c.vm.call(c.m, fStruct, Args().i32(5).s, 8, raw, lim, &c.budget); }
            else { st = c.vm.call(c.m, fLam, Args().i32(5).s, 8, raw, lim, &c.budget); }
            if (st == ScriptStatus::OK) {
                if (which == 0) {
                    String* s = reinterpret_cast<String*>(raw);
                    CHECK(*s == sc::greet(name, 8).view());
                    s->~String();
                }
                break;
            }
            CHECK(st == ScriptStatus::STEP_LIMIT);
            ++aborts;
            CHECK(c.budget.used == 0);
        }
    }
    // 메모리 상한: String 을 짓거나 늘리는 자리마다 끊김(단계는 뒤 점프에서만 셈 — 둘을 함께 써야 자리가 고루 덮임)
    int memAborts = 0;
    for (int64_t limit = 1; limit < 4000; limit += 7) {
        c.budget.used = 0;
        c.budget.limit = limit;
        alignas(String) unsigned char raw[sizeof(String)];
        const ScriptStatus st = c.vm.call(c.m, fGreet, Args().ptr(&name).i32(8).s, 16, raw, ScriptLimits{}, &c.budget);
        if (st == ScriptStatus::OK) {
            String* s = reinterpret_cast<String*>(raw);
            CHECK(*s == sc::greet(name, 8).view());
            s->~String();
            break;
        }
        CHECK(st == ScriptStatus::MEMORY_LIMIT);
        ++memAborts;
        CHECK(c.budget.used == 0);
    }
    c.budget.limit = 0;
    CHECK(aborts >= 5 && memAborts > 20);
    std::printf("    aborts: steps %d, memory %d\n", aborts, memAborts);
    g_abortSteps = aborts;
    g_abortMemory = memAborts;
}

// ---------------------------------------------------------------- ③ 거부

static bool compileText(const char* text, String* firstDiag) {
    ScriptCompiler sc;
    sc.addSource("bad.yrs", StringView(text, std::strlen(text)));
    ScriptModule m;
    const bool ok = sc.compile(&m);
    if (!ok) {
        CHECK(!m.valid());
        CHECK(sc.diagnostics().size() > 0);
        if (sc.diagnostics().size() > 0) { *firstDiag = sc.diagnostics()[0].clone(); }
    }
    return ok;
}

static void testReject() {
    std::printf("  reject\n");
    String d;
    CHECK(!compileText("namespace t;\npart P { float x; void update(float dt, Entity self) { x += dt; } }\nint32_t f(Entity e) { return 1; }\n", &d));
    CHECK(contains(d, "bad.yrs") && contains(d, "JR4"));
    CHECK(!compileText("namespace t;\nint32_t f(int32_t a) {\n    return a +;\n}\n", &d));
    CHECK(contains(d, "bad.yrs(3"));
    CHECK(!compileText("namespace t;\nint32_t f(int32_t a) { return nope(a); }\n", &d));
    CHECK(contains(d, "bad.yrs(2"));
    // 순수 스크립트는 지어짐(수명 훅은 건너뜀 — JR5)
    CHECK(compileText("namespace t;\npart P { float x; void onReady(Entity self) { x = 1; } float twice() const { return x * 2; } }\nint32_t f(int32_t a) { return a * 2; }\n", &d));
}

// ---------------------------------------------------------------- ⑤ 엔진 표(JR4)

static void quietSink(LogLevel, const char*, size_t, void*) {}

namespace tnat {
    struct Counter {
        int32_t n;
        float scale;
        Counter* peer;
        void add(int32_t k) { n += k; }
        int32_t get() const { return n; }
        int32_t& ref() { return n; }
        Counter& self() { return *this; }
        static Counter make(int32_t v) {
            Counter c{};
            c.n = v;
            c.scale = 1.5f;
            return c;
        }
    };
    struct Named {
        String label;
        int32_t id = 0;
        Named() = default;
        Named(const Named& o) : label(o.label.clone()), id(o.id) {}
        Named(Named&& o) noexcept : label(static_cast<String&&>(o.label)), id(o.id) {}
        Named& operator=(const Named& o) {
            label = o.label.clone();
            id = o.id;
            return *this;
        }
        Named& operator=(Named&& o) noexcept {
            label = static_cast<String&&>(o.label);
            id = o.id;
            return *this;
        }
        void rename(StringView s) { label = String(s); }
        String describe() const {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "#%d", int(id));
            return label + StringView(buf, std::strlen(buf));
        }
    };
    int32_t twice(int32_t v) { return v * 2; }
    vec3 scaled(const vec3& v, float k) { return v * k; }
    String greet(StringView who) { return String("hi, ") + who; }
    void bump(int32_t& x) { x += 1; }
    int32_t secret() { return 7; }
    int32_t outsideFn() { return 9; }
    int32_t opaque() { return 0; }

    void* fN(void* o) { return &static_cast<Counter*>(o)->n; }
    void* fScale(void* o) { return &static_cast<Counter*>(o)->scale; }
    void* fPeer(void* o) { return &static_cast<Counter*>(o)->peer; }
    void* fId(void* o) { return &static_cast<Named*>(o)->id; }
    size_t noId() { return 0; }

    const ScriptApiType TYPES[] = {
        { "tnat::Counter", "struct", "", uint32_t(sizeof(Counter)), uint32_t(alignof(Counter)), scriptapi::TypeOf<Counter>::ops(), &noId, scriptapi::TypeOf<Counter>::flags(false) },
        { "tnat::Named", "struct", "", uint32_t(sizeof(Named)), uint32_t(alignof(Named)), scriptapi::TypeOf<Named>::ops(), &noId, scriptapi::TypeOf<Named>::flags(false) },
    };
    const ScriptApiField FIELDS[] = {
        { "tnat::Counter", "n", "int32_t", &fN },
        { "tnat::Counter", "scale", "float", &fScale },
        { "tnat::Counter", "peer", "Counter *", &fPeer },
        { "tnat::Named", "id", "int32_t", &fId },
    };
    const ScriptApiFunction FUNCTIONS[] = {
        { "tnat::Counter", "add", "void (int32_t)", scriptapi::Thunk<&Counter::add>::get(), 0 },
        { "tnat::Counter", "get", "int32_t () const", scriptapi::Thunk<&Counter::get>::get(), 0 },
        { "tnat::Counter", "ref", "int32_t &()", scriptapi::Thunk<&Counter::ref>::get(), 0 },
        { "tnat::Counter", "self", "Counter &()", scriptapi::Thunk<&Counter::self>::get(), 0 },
        { "tnat::Counter", "make", "Counter (int32_t)", scriptapi::Thunk<&Counter::make>::get(), ScriptApiFunction::STATIC },
        { "tnat::Named", "rename", "void (StringView)", scriptapi::Thunk<&Named::rename>::get(), 0 },
        { "tnat::Named", "describe", "String () const", scriptapi::Thunk<&Named::describe>::get(), 0 },
        { "", "tnat::twice", "int32_t (int32_t)", scriptapi::Thunk<&twice>::get(), 0 },
        { "", "tnat::scaled", "vec3 (const vec3 &, float)", scriptapi::Thunk<&scaled>::get(), 0 },
        { "", "tnat::greet", "String (StringView)", scriptapi::Thunk<&greet>::get(), 0 },
        { "", "tnat::bump", "void (int32_t &)", scriptapi::Thunk<&bump>::get(), 0 },
        { "", "tnat::secret", "int32_t ()", scriptapi::Thunk<&secret>::get(), 0 },
        { "", "tnat::outsideFn", "int32_t ()", scriptapi::Thunk<&outsideFn>::get(), ScriptApiFunction::OUTSIDE },
        { "", "tnat::opaque", "Opaque ()", scriptapi::Thunk<&opaque>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "tnat", TYPES, 2, FIELDS, 4, FUNCTIONS, 14 };
    const ScriptApiModule* const MODULES[] = { &MODULE };

    const char* const SOURCE =
        "namespace t;\n"
        "use tnat;\n"
        "int32_t counter(int32_t a) {\n"
        "    tnat::Counter c = tnat::Counter::make(a);\n"
        "    c.add(3);\n"
        "    c.n += 1;\n"
        "    c.ref() = c.ref() + 10;\n"
        "    c.self().add(2);\n"
        "    tnat::Counter d = clone(c);\n"
        "    d.add(100);\n"
        "    return c.get() + tnat::twice(c.n) + d.n;\n"
        "}\n"
        "float scaleOf(int32_t a) { tnat::Counter c = tnat::Counter::make(a); return c.scale; }\n"
        "vec3 scale(vec3 v, float k) { return tnat::scaled(v, k); }\n"
        "String hello(String who) { return tnat::greet(who); }\n"
        "int32_t bumped(int32_t a) { int32_t x = a; tnat::bump(x); tnat::bump(x); return x; }\n"
        "int32_t peerN(tnat::Counter& c) { return c.peer.n; }\n"
        "String named(int32_t id) {\n"
        "    tnat::Named x;\n"
        "    x.rename(\"a label long enough to leave the small buffer\");\n"
        "    x.id = id;\n"
        "    tnat::Named y = clone(x);\n"
        "    y.id = id + 1;\n"
        "    return x.describe() + \"/\" + y.describe();\n"
        "}\n"
        "int32_t sec() { return tnat::secret(); }\n";
}

static bool compileApi(const char* text, const ScriptApi* api, const ScriptPermissions& perm, ScriptModule* m, String* firstDiag) {
    ScriptCompiler sc;
    if (api) { sc.setApi(api, perm); }
    sc.addSource("api.yrs", StringView(text, std::strlen(text)));
    const bool ok = sc.compile(m);
    if (!ok && sc.diagnostics().size() > 0) { *firstDiag = sc.diagnostics()[0].clone(); }
    return ok;
}

static void testApi() {
    std::printf("  engine api\n");
    using namespace tnat;
    const ScriptApi api(MODULES, 1, nullptr);
    Ctx c;
    String d;
    const bool ok = compileApi(SOURCE, &api, ScriptPermissions::delivered(), &c.m, &d);
    if (!ok) { std::printf("  %s\n", d.cStr()); }
    CHECK(ok);
    if (!ok) { return; }
    const uint32_t fCounter = c.fn("counter"), fScaleOf = c.fn("scaleOf"), fScale = c.fn("scale"), fHello = c.fn("hello"), fBumped = c.fn("bumped"),
                   fPeer = c.fn("peerN"), fNamed = c.fn("named"), fSec = c.fn("sec");
    auto refCounter = [](int32_t a) {
        Counter x = Counter::make(a);
        x.add(3);
        x.n += 1;
        x.ref() = x.ref() + 10;
        x.self().add(2);
        Counter y = x;
        y.add(100);
        return x.get() + twice(x.n) + y.n;
    };
    uint64_t r = 0xA91ull;
    for (int k = 0; k < 200; ++k) {
        const int32_t a = int32_t(nextRand(&r) % 20001) - 10000;
        int32_t ri = 0;
        CHECK(c.run(fCounter, Args().i32(a), &ri) && ri == refCounter(a));
        CHECK(c.run(fBumped, Args().i32(a), &ri) && ri == a + 2);
        float rf = 0;
        CHECK(c.run(fScaleOf, Args().i32(a), &rf) && rf == 1.5f);
        const vec3 v(randF(&r), randF(&r), randF(&r));
        const float kf = randF(&r);
        alignas(16) float rv[4] = {};
        CHECK(c.run(fScale, Args().raw(&v, 12).f32(kf), rv));
        const vec3 want = scaled(v, kf);
        CHECK(sameFloats(rv, &want, 3));
    }
    {
        int32_t ri = 0;
        CHECK(c.run(fSec, Args(), &ri) && ri == 7);
    }
    c.budget.used = 0;
    const char* names[] = { "", "bob", "a name long enough to leave the small string buffer" };
    for (const char* nm : names) {
        const String name(StringView(nm, std::strlen(nm)));
        alignas(String) unsigned char raw[sizeof(String)];
        if (c.run(fHello, Args().ptr(&name), raw)) {
            String* s = reinterpret_cast<String*>(raw);
            CHECK(*s == greet(name.view()).view());
            // 셈에 남는 것은 돌려받은 값의 힙뿐(인자 String 은 연결 함수가 부숨)
            CHECK(c.budget.used == int64_t(s->capacity() > 15 ? s->capacity() : 0));
            c.budget.used = 0;
            s->~String();
        }
        else { CHECK(false); }
    }
    for (int32_t id = -2; id < 3; ++id) {
        alignas(String) unsigned char raw[sizeof(String)];
        if (c.run(fNamed, Args().i32(id), raw)) {
            String* s = reinterpret_cast<String*>(raw);
            Named x;
            x.rename("a label long enough to leave the small buffer");
            x.id = id;
            Named y = x;
            y.id = id + 1;
            CHECK(*s == (x.describe() + "/" + y.describe()).view());
            // Named 지역 둘·describe 임시는 모두 부서짐 — 돌려받은 값의 힙만 남음
            CHECK(c.budget.used == int64_t(s->capacity() > 15 ? s->capacity() : 0));
            c.budget.used = 0;
            s->~String();
        }
        else { CHECK(false); }
    }
    {
        Counter o = Counter::make(1), p = Counter::make(55);
        o.peer = &p;
        int32_t ri = 0;
        CHECK(c.run(fPeer, Args().ptr(&o), &ri) && ri == 55);
        o.peer = nullptr;
        void* prevUser = nullptr;
        const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
        CHECK(c.vm.call(c.m, fPeer, Args().ptr(&o).s, 8, &ri, ScriptLimits{}, nullptr) == ScriptStatus::NULL_ACCESS);
        setLogSink(prev, prevUser);
        CHECK(contains(c.vm.lastReport(), "api.yrs:17"));
    }
    // save → load: 같은 표로 다시 묶어 같은 결과
    {
        Array<uint8_t> bytes;
        CHECK(c.m.save(&bytes));
        Ctx e;
        CHECK(e.m.load(bytes.data(), bytes.size(), &api));
        CHECK(!Ctx().m.load(bytes.data(), bytes.size(), nullptr));
        int32_t r1 = 0;
        CHECK(e.run(e.fn("counter"), Args().i32(41), &r1) && r1 == refCounter(41));
    }

    // 거부
    auto rejects = [&](const char* body, const ScriptPermissions& perm, const char* where) {
        String text = String("namespace t;\nuse tnat;\n") + StringView(body, std::strlen(body));
        ScriptModule m;
        String diag;
        const bool built = compileApi(text.cStr(), &api, perm, &m, &diag);
        CHECK(!built);
        CHECK(!m.valid());
        if (!contains(diag, where)) { std::printf("    diag: %s\n", diag.cStr()); }
        CHECK(contains(diag, where));
    };
    const ScriptPermissions all = ScriptPermissions::delivered();
    rejects("int32_t f() { return tnat::opaque(); }\n", all, "api.yrs(3");
    rejects("void f(tnat::Counter& c) {\n    c.peer = c.peer;\n}\n", all, "api.yrs(4");
    rejects("void f(tnat::Counter& c) {\n    c.self().add(tnat::twice(1));\n}\n", all, "api.yrs(4");
    ScriptPermissions closed = ScriptPermissions::delivered();
    closed.allModules = false;
    closed.modules.pushBack(String("other"));
    rejects("int32_t f() { return tnat::twice(1); }\n", closed, "api.yrs(");
    ScriptPermissions noSecret = ScriptPermissions::delivered();
    noSecret.removed.pushBack(String("tnat::secret"));
    rejects("int32_t f() { return tnat::secret(); }\n", noSecret, "api.yrs(3");
    ScriptPermissions noNamed = ScriptPermissions::delivered();
    noNamed.removed.pushBack(String("tnat::Named"));
    rejects("int32_t f() {\n    tnat::Named x;\n    return x.id;\n}\n", noNamed, "api.yrs(4");
    ScriptPermissions noAdd = ScriptPermissions::delivered();
    noAdd.removed.pushBack(String("tnat::Counter::add"));
    rejects("void f(tnat::Counter& c) {\n    c.add(1);\n}\n", noAdd, "api.yrs(4");
    rejects("int32_t f() { return tnat::outsideFn(); }\n", ScriptPermissions::modded(), "api.yrs(3");
    {
        ScriptModule m;
        String diag;
        CHECK(compileApi("namespace t;\nuse tnat;\nint32_t f() { return tnat::outsideFn(); }\n", &api, all, &m, &diag));
        CHECK(!compileApi("namespace t;\nuse tnat;\nint32_t f() { return tnat::twice(2); }\n", nullptr, all, &m, &diag));
    }
    // 같은 쓰기 참조 받는 쪽이라도 인자에 부름이 없으면 됨
    {
        ScriptModule m;
        String diag;
        CHECK(compileApi("namespace t;\nuse tnat;\nvoid f(tnat::Counter& c) { c.self().add(1); }\n", &api, all, &m, &diag));
    }
}

// ---------------------------------------------------------------- ④ save/load

static uint64_t hashOf(const char* p1, const char* t1, const char* p2 = nullptr, const char* t2 = nullptr) {
    ScriptCompiler sc;
    sc.addSource(StringView(p1, std::strlen(p1)), StringView(t1, std::strlen(t1)));
    if (p2) { sc.addSource(StringView(p2, std::strlen(p2)), StringView(t2, std::strlen(t2))); }
    return sc.sourceHash();
}

static void testSaveLoad(Ctx& c, const ScriptCompiler& compiler) {
    std::printf("  save/load\n");
    CHECK(c.m.sourceHash() == compiler.sourceHash());
    CHECK(c.m.sourceHash() != 0);
    // 원본 해시: 경로·글·차례·경계가 모두 들어감
    CHECK(hashOf("a.yrs", "int") == hashOf("a.yrs", "int"));
    CHECK(hashOf("a.yrs", "int") != hashOf("b.yrs", "int"));
    CHECK(hashOf("a.yrs", "ab") != hashOf("a.yrs", "ba"));
    CHECK(hashOf("ab", "c") != hashOf("a", "bc"));
    CHECK(hashOf("a", "x", "b", "y") != hashOf("b", "y", "a", "x"));
    Array<uint8_t> bytes;
    CHECK(c.m.save(&bytes));
    Ctx d;
    CHECK(d.m.load(bytes.data(), bytes.size()));
    CHECK(d.m.sourceHash() == c.m.sourceHash());
    const uint32_t f = d.fn("intOps"), g = d.fn("greet");
    uint64_t r = 0x10ADull;
    for (int k = 0; k < 200; ++k) {
        const int32_t a = randI32(&r), b = randI32(&r);
        int32_t ri = 0;
        CHECK(d.run(f, Args().i32(a).i32(b), &ri) && ri == sc::intOps(a, b));
    }
    const String name("n");
    alignas(String) unsigned char raw[sizeof(String)];
    if (d.run(g, Args().ptr(&name).i32(3), raw)) {
        String* s = reinterpret_cast<String*>(raw);
        CHECK(*s == sc::greet(name, 3).view());
        s->~String();
    }
    else { CHECK(false); }
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // 터져도 어디까지 왔는지 보이게
    std::printf("unit/scriptc\n");
    if (argc < 2) {
        std::printf("usage: test_script_compiler <ops.yrs>\n");
        return 2;
    }
    const String text = readFile(argv[1]);
    CHECK(text.size() > 0);
    // 최적화 켜고(기본)·끄고 같은 시험 — 둘 다 굽기와 같고, 끊긴 수도 같아야 함(spec-57 JO2)
    int abortSteps[2] = {}, abortMemory[2] = {};
    for (int pass = 0; pass < 2; ++pass) {
        std::printf("  optimize %s\n", pass == 0 ? "on" : "off");
        ScriptCompiler compiler;
        compiler.setOptimize(pass == 0);
        compiler.addSource("calc/ops.yrs", text.view());
        Ctx c;
        const bool ok = compiler.compile(&c.m);
        for (const String& d : compiler.diagnostics()) { std::printf("  %s\n", d.cStr()); }
        CHECK(ok);
        if (ok) {
            testArith(c);
            testVectors(c);
            testEnumsFlow(c);
            testValues(c);
            testMore(c);
            // 중단 보고가 로그로 나감 — 끊기 시험에선 조용히
            void* prevUser = nullptr;
            const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
            testAbortEverywhere(c);
            setLogSink(prev, prevUser);
            abortSteps[pass] = g_abortSteps;
            abortMemory[pass] = g_abortMemory;
            if (pass == 0) { testSaveLoad(c, compiler); }
        }
    }
    CHECK(abortSteps[0] == abortSteps[1]);
    CHECK(abortMemory[0] == abortMemory[1]);
    testReject();
    testApi();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
