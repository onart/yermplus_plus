// 해석 단위 VM 코어(spec-51 JR2) CPU 단위 시험. tests/unit/scriptvm/build.bat 이 MSVC 로 직접 빌드합니다.
//   ① 연산 의미: 정수 32·64·float·변환을 끝값과 무작위 값으로 시험 안 기준 함수(따로 쓴 꼴)와 맞대기, vec2·3·4.
//   ② 흐름: 루프 합·재귀 fib·빌림 인자(ADDR → 부른 프레임에 쓰기)·struct 칸 LD/ST·vec3 LDB/STB·상수.
//   ③ 값 의미: 기록하는 네이티브 타입으로 생성·복사·이동·대입·파괴 순서(struct 칸 역순 파괴), String 잇기·비교·길이·반환 이동·메모리 셈.
//   ④ 상한: 단계·깊이·스택·메모리·시간 — 중단 뒤 산 값이 모두 부서지고(생성 수 = 파괴 수) 예산이 0 으로, 보고에 파일:줄·콜 스택, VM 다시 씀.
//   ⑤ 중단 훅: 끼우면 그 pc 로 불리고 결과 같음, 빼면 안 불림.
//   ⑥ 검사 거부: 칸 범위·점프·끝 RET 없음·타입·부름·RET 겹침·파괴 표·나쁜 부름.
//   ⑦ (JR3) quat 곱·회전·vec/float 를 yr_math 와 비트까지, save → load 같은 결과·머리·자르기·비트 뒤집기 거부.
//   ⑧ (JR4) 엔진 연결: NCALL(값·const&·T&·StringView 인자, 값·String·T& 반환, 연결 함수가 부순 인자·반환값 메모리 셈), NFIELD·포인터 칸·
//      PCHECK·PGET·PHAS(null·떨어진 부품 → NULL_ACCESS, 산 값 정리), 검사 거부(홀수 칸·없는 표), save → load 이름 다시 묶기(성공·없음·크기 다름).
//   ⑨ (JR5) 부품 기술: 초깃값·update 함수를 값 ops(생성·이동·파괴·힙 셈)와 함께, save → load 로 그대로, finish 의 기술 거부 열다섯.
// 돌연변이 시험은 YR_MUT 갈래를 src 사본에 넣어 같은 시험으로 돌립니다(build.bat mut).

#include "../../../src/script/yr_script_vm.h"
#include "../../../src/script/yr_script_api.h"
#include "../../../src/core/yr_log.h"
#include "../../../src/core/yr_time.h"
#include "../../../src/math/yr_math.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

using namespace yr;
using Op = ScriptOpcode;
using B = ScriptModuleBuilder;

static int g_checks = 0;
static int g_failed = 0;
/// YR_STOP_FIRST 가 있으면 첫 실패에서 끝냅니다(돌연변이 판정).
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

/// 중단 보고가 로그로 나가는지 세는 받는 쪽.
static int g_logLines = 0;
static void quietSink(LogLevel level, const char*, size_t, void*) {
    if (level == LogLevel::FAILURE) { ++g_logLines; }
}

static bool build(B& b, ScriptModule* m) {
    String err;
    const bool ok = b.finish(m, &err);
    if (!ok) { std::printf("  finish: %s\n", err.cStr()); }
    return ok;
}

// ---------------------------------------------------------------- ① 연산 의미

static int32_t refDivI32(int32_t a, int32_t b) {
    if (b == 0) { return 0; }
    return int32_t(uint32_t(int64_t(a) / int64_t(b)));   // MIN / -1 = 2^31 → 감겨 MIN
}
static int32_t refModI32(int32_t a, int32_t b) {
    if (b == 0) { return a; }
    return int32_t(int64_t(a) % int64_t(b));
}
static int64_t refDivI64(int64_t a, int64_t b) {
    if (b == 0) { return 0; }
    if (b == -1) { return int64_t(0ull - uint64_t(a)); }   // 감기 부정
    return a / b;
}
static int64_t refModI64(int64_t a, int64_t b) {
    if (b == 0) { return a; }
    if (b == -1) { return 0; }
    return a % b;
}
static int64_t refSat(float f, double lo, double hi, int64_t loV, int64_t hiV) {
    if (std::isnan(f)) { return 0; }
    const double d = std::trunc(double(f));
    if (d <= lo) { return loV; }
    if (d >= hi) { return hiV; }
    return int64_t(d);
}
static uint64_t refSatU64(float f) {
    if (std::isnan(f) || f <= 0) { return 0; }
    const double d = std::trunc(double(f));
    if (d >= 18446744073709551616.0) { return UINT64_MAX; }
    return uint64_t(d);
}

/// 이항 연산 함수 하나: s0 op s1 → s2, RET 2.
static uint32_t binFn(B& b, uint32_t file, Op op, uint16_t ret) {
    const uint32_t f = b.function("bin", file, 2, 3, ret);
    b.emit(f, op, 2, 0, 1, 1);
    b.emit(f, Op::RET, 2, 0, 0, 1);
    return f;
}
static uint32_t unFn(B& b, uint32_t file, Op op, uint16_t ret) {
    const uint32_t f = b.function("un", file, 1, 2, ret);
    b.emit(f, op, 1, 0, 0, 1);
    b.emit(f, Op::RET, 1, 0, 0, 1);
    return f;
}

template<class R>
static R call2(ScriptVm& vm, const ScriptModule& m, uint32_t f, uint64_t x, uint64_t y) {
    uint64_t args[2] = { x, y };
    R r{};
    const ScriptStatus s = vm.call(m, f, args, sizeof(args), &r, ScriptLimits{}, nullptr);
    CHECK(s == ScriptStatus::OK);
    return r;
}
template<class R>
static R call1(ScriptVm& vm, const ScriptModule& m, uint32_t f, uint64_t x) {
    R r{};
    const ScriptStatus s = vm.call(m, f, &x, sizeof(x), &r, ScriptLimits{}, nullptr);
    CHECK(s == ScriptStatus::OK);
    return r;
}
static uint64_t fbits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
static uint32_t asBits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

static void testIntSemantics() {
    std::printf("  int semantics\n");
    B b;
    const uint32_t file = b.file("ops.yrs");
    enum { ADD, SUB, MUL, DIV, MOD, DIVU, MODU, AND_, OR_, XOR_, SHL, SHR, SHRU, EQ, NE, LT, LE, LTU, LEU, COUNT };
    const Op ops32[COUNT] = { Op::ADD_I32, Op::SUB_I32, Op::MUL_I32, Op::DIV_I32, Op::MOD_I32, Op::DIV_U32, Op::MOD_U32, Op::AND_I32, Op::OR_I32,
                              Op::XOR_I32, Op::SHL_I32, Op::SHR_I32, Op::SHR_U32, Op::EQ_I32, Op::NE_I32, Op::LT_I32, Op::LE_I32, Op::LT_U32, Op::LE_U32 };
    const Op ops64[COUNT] = { Op::ADD_I64, Op::SUB_I64, Op::MUL_I64, Op::DIV_I64, Op::MOD_I64, Op::DIV_U64, Op::MOD_U64, Op::AND_I64, Op::OR_I64,
                              Op::XOR_I64, Op::SHL_I64, Op::SHR_I64, Op::SHR_U64, Op::EQ_I64, Op::NE_I64, Op::LT_I64, Op::LE_I64, Op::LT_U64, Op::LE_U64 };
    uint32_t f32[COUNT], f64[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        const bool cmp = i >= EQ;
        f32[i] = binFn(b, file, ops32[i], cmp ? B::BOOL : B::I32);
        f64[i] = binFn(b, file, ops64[i], cmp ? B::BOOL : B::I64);
    }
    const uint32_t neg32 = unFn(b, file, Op::NEG_I32, B::I32), not32 = unFn(b, file, Op::NOT_I32, B::I32);
    const uint32_t neg64 = unFn(b, file, Op::NEG_I64, B::I64), not64 = unFn(b, file, Op::NOT_I64, B::I64);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);

    const int64_t edges[] = { 0, 1, -1, 2, -2, 3, 7, -7, 31, 32, 33, 63, 64, 65, INT32_MIN, INT32_MAX, int64_t(INT32_MIN) + 1, 0x7FFF, -0x8000,
                              INT64_MIN, INT64_MAX, int64_t(UINT32_MAX), 0x123456789ll, -0x123456789ll };
    const int nEdges = int(sizeof(edges) / sizeof(edges[0]));
    uint64_t rng = 0x5EEDull;
    for (int k = 0; k < nEdges * nEdges + 2000; ++k) {
        int64_t x, y;
        if (k < nEdges * nEdges) {
            x = edges[k / nEdges];
            y = edges[k % nEdges];
        }
        else {
            x = int64_t(nextRand(&rng));
            y = int64_t(nextRand(&rng));
            if (k & 1) { y = int64_t(int8_t(y)); }   // 작은 나눗수·시프트 수도
        }
        // 32비트: 아래 반.
        const int32_t a = int32_t(uint32_t(x)), c = int32_t(uint32_t(y));
        const uint32_t ua = uint32_t(a), uc = uint32_t(c);
        const uint64_t ax = uint64_t(uint32_t(a)), cx = uint64_t(uint32_t(c));
        CHECK(call2<int32_t>(vm, m, f32[ADD], ax, cx) == int32_t(ua + uc));
        CHECK(call2<int32_t>(vm, m, f32[SUB], ax, cx) == int32_t(ua - uc));
        CHECK(call2<int32_t>(vm, m, f32[MUL], ax, cx) == int32_t(ua * uc));
        CHECK(call2<int32_t>(vm, m, f32[DIV], ax, cx) == refDivI32(a, c));
        CHECK(call2<int32_t>(vm, m, f32[MOD], ax, cx) == refModI32(a, c));
        CHECK(call2<uint32_t>(vm, m, f32[DIVU], ax, cx) == (uc ? ua / uc : 0u));
        CHECK(call2<uint32_t>(vm, m, f32[MODU], ax, cx) == (uc ? ua % uc : ua));
        CHECK(call2<uint32_t>(vm, m, f32[AND_], ax, cx) == (ua & uc));
        CHECK(call2<uint32_t>(vm, m, f32[OR_], ax, cx) == (ua | uc));
        CHECK(call2<uint32_t>(vm, m, f32[XOR_], ax, cx) == (ua ^ uc));
        CHECK(call2<uint32_t>(vm, m, f32[SHL], ax, cx) == (ua << (uc % 32)));
        CHECK(call2<int32_t>(vm, m, f32[SHR], ax, cx) == int32_t(a < 0 ? ~(~ua >> (uc % 32)) : ua >> (uc % 32)));
        CHECK(call2<uint32_t>(vm, m, f32[SHRU], ax, cx) == (ua >> (uc % 32)));
        CHECK(call2<bool>(vm, m, f32[EQ], ax, cx) == (a == c));
        CHECK(call2<bool>(vm, m, f32[NE], ax, cx) == (a != c));
        CHECK(call2<bool>(vm, m, f32[LT], ax, cx) == (a < c));
        CHECK(call2<bool>(vm, m, f32[LE], ax, cx) == (a <= c));
        CHECK(call2<bool>(vm, m, f32[LTU], ax, cx) == (ua < uc));
        CHECK(call2<bool>(vm, m, f32[LEU], ax, cx) == (ua <= uc));
        CHECK(call1<int32_t>(vm, m, neg32, ax) == int32_t(0u - ua));
        CHECK(call1<uint32_t>(vm, m, not32, ax) == ~ua);
        // 위 반에 쓰레기가 있어도 32비트 연산은 아래만 봄.
        CHECK(call2<int32_t>(vm, m, f32[ADD], uint64_t(x), uint64_t(y)) == int32_t(ua + uc));
        CHECK(call2<bool>(vm, m, f32[LT], uint64_t(x), uint64_t(y)) == (a < c));

        const uint64_t ux = uint64_t(x), uy = uint64_t(y);
        CHECK(call2<uint64_t>(vm, m, f64[ADD], ux, uy) == ux + uy);
        CHECK(call2<uint64_t>(vm, m, f64[SUB], ux, uy) == ux - uy);
        CHECK(call2<uint64_t>(vm, m, f64[MUL], ux, uy) == ux * uy);
        CHECK(call2<int64_t>(vm, m, f64[DIV], ux, uy) == refDivI64(x, y));
        CHECK(call2<int64_t>(vm, m, f64[MOD], ux, uy) == refModI64(x, y));
        CHECK(call2<uint64_t>(vm, m, f64[DIVU], ux, uy) == (uy ? ux / uy : 0ull));
        CHECK(call2<uint64_t>(vm, m, f64[MODU], ux, uy) == (uy ? ux % uy : ux));
        CHECK(call2<uint64_t>(vm, m, f64[AND_], ux, uy) == (ux & uy));
        CHECK(call2<uint64_t>(vm, m, f64[OR_], ux, uy) == (ux | uy));
        CHECK(call2<uint64_t>(vm, m, f64[XOR_], ux, uy) == (ux ^ uy));
        CHECK(call2<uint64_t>(vm, m, f64[SHL], ux, uy) == (ux << (uy % 64)));
        CHECK(call2<int64_t>(vm, m, f64[SHR], ux, uy) == int64_t(x < 0 ? ~(~ux >> (uy % 64)) : ux >> (uy % 64)));
        CHECK(call2<uint64_t>(vm, m, f64[SHRU], ux, uy) == (ux >> (uy % 64)));
        CHECK(call2<bool>(vm, m, f64[EQ], ux, uy) == (x == y));
        CHECK(call2<bool>(vm, m, f64[NE], ux, uy) == (x != y));
        CHECK(call2<bool>(vm, m, f64[LT], ux, uy) == (x < y));
        CHECK(call2<bool>(vm, m, f64[LE], ux, uy) == (x <= y));
        CHECK(call2<bool>(vm, m, f64[LTU], ux, uy) == (ux < uy));
        CHECK(call2<bool>(vm, m, f64[LEU], ux, uy) == (ux <= uy));
        CHECK(call1<uint64_t>(vm, m, neg64, ux) == 0ull - ux);
        CHECK(call1<uint64_t>(vm, m, not64, ux) == ~ux);
    }
}

static void testFloatSemantics() {
    std::printf("  float semantics\n");
    B b;
    const uint32_t file = b.file("ops.yrs");
    const uint32_t add = binFn(b, file, Op::ADD_F32, B::F32), sub = binFn(b, file, Op::SUB_F32, B::F32);
    const uint32_t mul = binFn(b, file, Op::MUL_F32, B::F32), div = binFn(b, file, Op::DIV_F32, B::F32);
    const uint32_t eq = binFn(b, file, Op::EQ_F32, B::BOOL), ne = binFn(b, file, Op::NE_F32, B::BOOL);
    const uint32_t lt = binFn(b, file, Op::LT_F32, B::BOOL), le = binFn(b, file, Op::LE_F32, B::BOOL);
    const uint32_t neg = unFn(b, file, Op::NEG_F32, B::F32);
    const uint32_t i2f = unFn(b, file, Op::I32_F32, B::F32), u2f = unFn(b, file, Op::U32_F32, B::F32);
    const uint32_t l2f = unFn(b, file, Op::I64_F32, B::F32), ul2f = unFn(b, file, Op::U64_F32, B::F32);
    const uint32_t f2i = unFn(b, file, Op::F32_I32, B::I32), f2u = unFn(b, file, Op::F32_U32, B::U32);
    const uint32_t f2l = unFn(b, file, Op::F32_I64, B::I64), f2ul = unFn(b, file, Op::F32_U64, B::U64);
    const uint32_t i2l = unFn(b, file, Op::I32_I64, B::I64), u2ul = unFn(b, file, Op::U32_U64, B::U64), l2i = unFn(b, file, Op::I64_I32, B::I32);
    const uint32_t s8 = unFn(b, file, Op::SEXT8, B::I32), z8 = unFn(b, file, Op::ZEXT8, B::I32);
    const uint32_t s16 = unFn(b, file, Op::SEXT16, B::I32), z16 = unFn(b, file, Op::ZEXT16, B::I32);
    const uint32_t notb = unFn(b, file, Op::NOT_B, B::BOOL);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);

    const float nan = std::nanf("");
    const float fe[] = { 0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1.5f, -1.5f, 2.9f, -2.9f, 1e10f, -1e10f, 1e30f, -1e30f, 2147483520.0f, 2147483648.0f,
                         -2147483648.0f, -2147483904.0f, 4294967040.0f, 4294967296.0f, 9.2233715e18f, 9.2233720e18f, -9.2233720e18f, 1.8446743e19f,
                         1.8446744e19f, INFINITY, -INFINITY, nan, 1e-40f };
    const int n = int(sizeof(fe) / sizeof(fe[0]));
    uint64_t rng = 0xF10A7ull;
    for (int k = 0; k < n * n + 2000; ++k) {
        float x, y;
        if (k < n * n) {
            x = fe[k / n];
            y = fe[k % n];
        }
        else {
            const uint32_t bx = uint32_t(nextRand(&rng)), by = uint32_t(nextRand(&rng));
            std::memcpy(&x, &bx, 4);
            std::memcpy(&y, &by, 4);
        }
        // 위 반 쓰레기도 섞어 넣음.
        const uint64_t gx = fbits(x) | (nextRand(&rng) << 32), gy = fbits(y) | (nextRand(&rng) << 32);
        const float vx = x, vy = y;
        CHECK(asBits(call2<float>(vm, m, add, gx, gy)) == asBits(vx + vy));
        CHECK(asBits(call2<float>(vm, m, sub, gx, gy)) == asBits(vx - vy));
        CHECK(asBits(call2<float>(vm, m, mul, gx, gy)) == asBits(vx * vy));
        CHECK(asBits(call2<float>(vm, m, div, gx, gy)) == asBits(vx / vy));
        CHECK(call2<bool>(vm, m, eq, gx, gy) == (vx == vy));
        CHECK(call2<bool>(vm, m, ne, gx, gy) == (vx != vy));
        CHECK(call2<bool>(vm, m, lt, gx, gy) == (vx < vy));
        CHECK(call2<bool>(vm, m, le, gx, gy) == (vx <= vy));
        CHECK(asBits(call1<float>(vm, m, neg, gx)) == (asBits(vx) ^ 0x80000000u));
        CHECK(call1<int32_t>(vm, m, f2i, gx) == int32_t(refSat(vx, -2147483648.0, 2147483647.0, INT32_MIN, INT32_MAX)));
        CHECK(call1<uint32_t>(vm, m, f2u, gx) == uint32_t(refSat(vx, 0.0, 4294967295.0, 0, int64_t(UINT32_MAX))));
        CHECK(call1<int64_t>(vm, m, f2l, gx) == refSat(vx, -9223372036854775808.0, 9223372036854775807.0, INT64_MIN, INT64_MAX));
        CHECK(call1<uint64_t>(vm, m, f2ul, gx) == refSatU64(vx));
    }
    const int64_t ie[] = { 0, 1, -1, 16777217, -16777217, INT32_MIN, INT32_MAX, INT64_MIN, INT64_MAX, 0x80, 0xFF, 0x7F, 0x8000, 0xFFFF, 0x12345678 };
    for (int64_t v : ie) {
        const uint64_t u = uint64_t(v);
        const uint64_t g = uint64_t(uint32_t(v)) | 0xDEAD000000000000ull;   // 32비트 꼴은 위 쓰레기
        CHECK(asBits(call1<float>(vm, m, i2f, g)) == asBits(float(int32_t(uint32_t(v)))));
        CHECK(asBits(call1<float>(vm, m, u2f, g)) == asBits(float(uint32_t(v))));
        CHECK(asBits(call1<float>(vm, m, l2f, u)) == asBits(float(v)));
        CHECK(asBits(call1<float>(vm, m, ul2f, u)) == asBits(float(u)));
        CHECK(call1<int64_t>(vm, m, i2l, g) == int64_t(int32_t(uint32_t(v))));
        CHECK(call1<uint64_t>(vm, m, u2ul, g) == uint64_t(uint32_t(v)));
        CHECK(call1<int32_t>(vm, m, l2i, u) == int32_t(uint32_t(v)));
        CHECK(call1<int32_t>(vm, m, s8, g) == int32_t(int8_t(uint8_t(v))));
        CHECK(call1<int32_t>(vm, m, z8, g) == int32_t(uint8_t(v)));
        CHECK(call1<int32_t>(vm, m, s16, g) == int32_t(int16_t(uint16_t(v))));
        CHECK(call1<int32_t>(vm, m, z16, g) == int32_t(uint16_t(v)));
    }
    CHECK(call1<bool>(vm, m, notb, 0) == true);
    CHECK(call1<bool>(vm, m, notb, 1) == false);
    CHECK(call1<bool>(vm, m, notb, 0xFF00) == true);   // bool 은 아래 바이트만
}

static void testVectors() {
    std::printf("  vectors\n");
    B b;
    const uint32_t file = b.file("vec.yrs");
    const Op bin[3][4] = { { Op::ADD_V2, Op::SUB_V2, Op::MUL_V2, Op::DIV_V2 },
                           { Op::ADD_V3, Op::SUB_V3, Op::MUL_V3, Op::DIV_V3 },
                           { Op::ADD_V4, Op::SUB_V4, Op::MUL_V4, Op::DIV_V4 } };
    const Op negs[3] = { Op::NEG_V2, Op::NEG_V3, Op::NEG_V4 };
    const Op scales[3] = { Op::SCALE_V2, Op::SCALE_V3, Op::SCALE_V4 };
    const uint16_t types[3] = { B::VEC2, B::VEC3, B::VEC4 };
    uint32_t fb[3][4], fn[3], fs[3];
    for (int w = 0; w < 3; ++w) {
        const uint16_t sl = w == 0 ? 1 : 2;
        for (int o = 0; o < 4; ++o) {
            fb[w][o] = b.function("vbin", file, uint16_t(sl * 2), uint16_t(sl * 3), types[w]);
            b.emit(fb[w][o], bin[w][o], uint16_t(sl * 2), 0, sl, 1);
            b.emit(fb[w][o], Op::RET, uint16_t(sl * 2), 0, 0, 1);
        }
        fn[w] = b.function("vneg", file, sl, uint16_t(sl * 2), types[w]);
        b.emit(fn[w], negs[w], sl, 0, 0, 1);
        b.emit(fn[w], Op::RET, sl, 0, 0, 1);
        fs[w] = b.function("vscale", file, uint16_t(sl + 1), uint16_t(sl * 2 + 1), types[w]);
        b.emit(fs[w], scales[w], uint16_t(sl + 1), 0, sl, 1);
        b.emit(fs[w], Op::RET, uint16_t(sl + 1), 0, 0, 1);
    }
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);
    uint64_t rng = 0xBEC7ull;
    for (int k = 0; k < 300; ++k) {
        float x[4], y[4];
        for (int i = 0; i < 4; ++i) {
            x[i] = float(int32_t(nextRand(&rng) % 2001) - 1000) / 8.0f;
            y[i] = float(int32_t(nextRand(&rng) % 2001) - 1000) / 16.0f;
        }
        const float kf = float(int32_t(nextRand(&rng) % 201) - 100) / 4.0f;
        for (int w = 0; w < 3; ++w) {
            const int nComp = w + 2;
            const uint32_t sl = w == 0 ? 1 : 2;
            alignas(16) uint64_t args[4] = { 0, 0, 0, 0 };
            std::memcpy(args, x, nComp * 4);
            std::memcpy(args + sl, y, nComp * 4);
            for (int o = 0; o < 4; ++o) {
                alignas(16) float r[4] = { 9, 9, 9, 9 };
                CHECK(vm.call(m, fb[w][o], args, sl * 16, r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
                for (int i = 0; i < nComp; ++i) {
                    const float e = o == 0 ? x[i] + y[i] : o == 1 ? x[i] - y[i] : o == 2 ? x[i] * y[i] : x[i] / y[i];
                    CHECK(asBits(r[i]) == asBits(e));
                }
                if (nComp < 4) { CHECK(r[nComp] == 9.0f); }   // 결과는 타입 크기만 씀
            }
            alignas(16) float r[4];
            CHECK(vm.call(m, fn[w], args, sl * 8, r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            for (int i = 0; i < nComp; ++i) { CHECK(asBits(r[i]) == asBits(-x[i])); }
            alignas(16) uint64_t sargs[3] = { 0, 0, 0 };
            std::memcpy(sargs, x, nComp * 4);
            std::memcpy(sargs + sl, &kf, 4);
            CHECK(vm.call(m, fs[w], sargs, (sl + 1) * 8, r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            for (int i = 0; i < nComp; ++i) { CHECK(asBits(r[i]) == asBits(x[i] * kf)); }
        }
    }
}

// ---------------------------------------------------------------- ② 흐름

/// sum(n) = 1 + … + n (루프). 단계 = 뒤로 가는 점프 수 = n.
static uint32_t sumFn(B& b, uint32_t file) {
    const uint32_t f = b.function("sum", file, 1, 5, B::I32);
    b.emitImm(f, Op::LOADI, 1, 0, 10);                         // 0 acc = 0
    b.emitImm(f, Op::LOADI, 2, 1, 11);                         // 1 i = 1
    b.emitImm(f, Op::LOADI, 3, 1, 11);                         // 2 one
    const uint32_t top = b.emit(f, Op::LE_I32, 4, 2, 0, 12);  // 3 i <= n
    const uint32_t jf = b.emitImm(f, Op::JF, 4, 0, 12);       // 4
    b.emit(f, Op::ADD_I32, 1, 1, 2, 13);                       // 5 acc += i
    b.emit(f, Op::ADD_I32, 2, 2, 3, 14);                       // 6 i++
    const uint32_t back = b.emitImm(f, Op::JMP, 0, 0, 14);    // 7
    b.patchJump(f, back, top);
    b.patchJump(f, jf, b.here(f));
    b.emit(f, Op::RET, 1, 0, 0, 15);                           // 8
    return f;
}

/// fib(n) 재귀. 부른 프레임은 칸 4·6 에서 시작해 부른 쪽 프레임 밖으로 자랍니다.
static uint32_t fibFn(B& b, uint32_t file) {
    const uint32_t f = b.function("fib", file, 1, 7, B::I32);
    b.emitImm(f, Op::LOADI, 1, 2, 20);                        // 0
    b.emit(f, Op::LT_I32, 2, 0, 1, 20);                       // 1 n < 2
    const uint32_t jf = b.emitImm(f, Op::JF, 2, 0, 20);      // 2
    b.emit(f, Op::RET, 0, 0, 0, 20);                          // 3 return n
    b.patchJump(f, jf, b.here(f));
    b.emitImm(f, Op::LOADI, 3, 1, 21);                        // 4
    b.emit(f, Op::SUB_I32, 4, 0, 3, 21);                      // 5 n - 1
    b.emit(f, Op::CALL, 4, uint16_t(f), 0, 21);               // 6
    b.emit(f, Op::SUB_I32, 6, 0, 1, 21);                      // 7 n - 2
    b.emit(f, Op::CALL, 6, uint16_t(f), 0, 21);               // 8
    b.emit(f, Op::ADD_I32, 5, 4, 6, 21);                      // 9
    b.emit(f, Op::RET, 5, 0, 0, 21);                          // 10
    return f;
}

static int32_t refFib(int32_t n) { return n < 2 ? n : refFib(n - 1) + refFib(n - 2); }

static void testFlow() {
    std::printf("  flow\n");
    B b;
    const uint32_t file = b.file("flow.yrs");
    const uint32_t sum = sumFn(b, file);
    const uint32_t fib = fibFn(b, file);
    // inc(int32& x): 포인터로 부른 쪽 프레임에 씀.
    const uint32_t inc = b.function("inc", file, 1, 3, B::VOID);
    b.emit(inc, Op::LD_32, 1, 0, 0, 30);
    b.emitImm(inc, Op::LOADI, 2, 1, 30);
    b.emit(inc, Op::ADD_I32, 1, 1, 2, 30);
    b.emit(inc, Op::ST_32, 0, 1, 0, 30);
    b.emit(inc, Op::RET, 0, 0, 0, 30);
    const uint32_t twice = b.function("twice", file, 1, 4, B::I32);
    b.emit(twice, Op::ADDR, 2, 0, 0, 31);
    b.emit(twice, Op::CALL, 2, uint16_t(inc), 0, 31);
    b.emit(twice, Op::ADDR, 2, 0, 0, 32);
    b.emit(twice, Op::CALL, 2, uint16_t(inc), 0, 32);
    b.emit(twice, Op::RET, 0, 0, 0, 33);
    // struct S { int32 a @0; float bf @4; vec3 c @8; int8 d @20; int16 e @22 } — 크기 24.
    const ScriptField sf[] = { { 0, B::I32 }, { 4, B::F32 }, { 8, B::VEC3 }, { 20, B::I8 }, { 22, B::I16 } };
    const uint16_t S = b.structType("S", 24, 4, sf, 5);
    // touch(S s) → S: a+1, bf*2, c*bf, d 부호 늘려 되쓰고 a 에 더함, e 0 늘림을 a 에 더함.
    const uint32_t touch = b.function("touch", file, 3, 14, S);
    b.emit(touch, Op::ADDR, 3, 0, 0, 40);
    b.emit(touch, Op::LD_32, 4, 3, 0, 40);         // a
    b.emitImm(touch, Op::LOADI, 5, 1, 40);
    b.emit(touch, Op::ADD_I32, 4, 4, 5, 40);
    b.emit(touch, Op::LD_32, 6, 3, 4, 41);         // bf
    b.emit(touch, Op::PADD, 7, 3, 8, 42);
    b.emit(touch, Op::LDB, 8, 7, 12, 42);          // c → 칸 8·9
    b.emit(touch, Op::SCALE_V3, 10, 8, 6, 42);
    b.emit(touch, Op::STB, 7, 10, 12, 42);         // c *= bf
    b.emit(touch, Op::ADD_F32, 6, 6, 6, 43);
    b.emit(touch, Op::ST_32, 3, 6, 4, 43);         // bf *= 2
    b.emit(touch, Op::LD_I8, 12, 3, 20, 44);       // d (부호 늘림)
    b.emit(touch, Op::ST_8, 3, 12, 20, 44);
    b.emit(touch, Op::ADD_I32, 4, 4, 12, 44);      // a += d(부호 있게)
    b.emit(touch, Op::LD_U16, 13, 3, 22, 45);      // e (0 늘림)
    b.emit(touch, Op::ADD_I32, 4, 4, 13, 45);
    b.emit(touch, Op::ST_32, 3, 4, 0, 45);
    b.emit(touch, Op::LD_I16, 12, 3, 22, 46);
    b.emit(touch, Op::ST_16, 3, 12, 22, 46);       // e 되쓰기(그대로)
    b.emit(touch, Op::RET, 0, 0, 0, 47);
    // 상수·MOV·MOVN·LD_64/ST_64·LD_U8.
    const uint64_t big = 0x0123456789ABCDEFull;
    const uint32_t k = b.constant(big);
    const uint64_t pair[2] = { 0x1111ull, 0x2222ull };
    const uint32_t kn = b.constants(pair, 16);
    const uint32_t consts = b.function("consts", file, 0, 9, B::U64);
    b.emitImm(consts, Op::LOADK, 0, k, 50);
    b.emit(consts, Op::LOADKN, 1, uint16_t(kn), 2, 50);
    b.emit(consts, Op::MOVN, 3, 1, 2, 51);          // 3·4 = 0x1111·0x2222
    b.emit(consts, Op::MOV, 5, 0, 0, 51);
    b.emit(consts, Op::ADDR, 6, 5, 0, 52);
    b.emit(consts, Op::LD_U8, 7, 6, 0, 52);         // 0xEF
    b.emit(consts, Op::LD_64, 8, 6, 0, 52);
    b.emit(consts, Op::ADD_I64, 8, 8, 7, 53);       // big + 0xEF
    b.emit(consts, Op::ADD_I64, 8, 8, 4, 53);       // + 0x2222
    b.emit(consts, Op::ST_64, 6, 8, 0, 54);
    b.emit(consts, Op::NOP, 0, 0, 0, 54);
    b.emit(consts, Op::RET, 5, 0, 0, 55);
    // 앞으로 가는 JT(뒤로 가는 점프는 단계).
    const uint32_t pick = b.function("pick", file, 1, 2, B::I32);
    const uint32_t jt = b.emitImm(pick, Op::JT, 0, 0, 60);
    b.emitImm(pick, Op::LOADI, 1, 20, 60);
    b.emit(pick, Op::RET, 1, 0, 0, 60);
    b.patchJump(pick, jt, b.here(pick));
    b.emitImm(pick, Op::LOADI, 1, 10, 61);
    b.emit(pick, Op::RET, 1, 0, 0, 61);
    // down(n): do { n--; cnt++; } while (n != 0) — 뒤로 가는 JT 도 단계(n - 1 번).
    const uint32_t down = b.function("down", file, 1, 5, B::I32);
    b.emitImm(down, Op::LOADI, 1, 1, 70);
    b.emitImm(down, Op::LOADI, 2, 0, 70);
    b.emitImm(down, Op::LOADI, 3, 0, 70);
    const uint32_t dTop = b.emit(down, Op::SUB_I32, 0, 0, 1, 71);
    b.emit(down, Op::ADD_I32, 3, 3, 1, 71);
    b.emit(down, Op::NE_I32, 4, 0, 2, 72);
    const uint32_t dj = b.emitImm(down, Op::JT, 4, 0, 72);
    b.patchJump(down, dj, dTop);
    b.emit(down, Op::RET, 3, 0, 0, 73);
    ScriptModule m;
    CHECK(build(b, &m));
    CHECK(m.findFunction("fib") == fib);
    CHECK(m.findFunction("nope") == ~0u);
    ScriptVm vm(64 * 1024);

    for (int32_t n = 0; n <= 100; n += 7) {
        int32_t r = -1;
        CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(r == n * (n + 1) / 2);
        CHECK(vm.lastSteps() == uint64_t(n));
    }
    for (int32_t n = 0; n <= 20; ++n) {
        int32_t r = -1;
        CHECK(vm.call(m, fib, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(r == refFib(n));
    }
    for (int32_t n = 1; n <= 30; n += 4) {
        int32_t r = -1;
        CHECK(vm.call(m, down, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(r == n);
        CHECK(vm.lastSteps() == uint64_t(n - 1));
    }
    int32_t x = 40, r = 0;
    CHECK(vm.call(m, twice, &x, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 42);
    CHECK(vm.lastSteps() == 2);   // 부름 둘

    struct alignas(4) SV {
        int32_t a;
        float bf;
        float c[3];
        int8_t d;
        uint8_t pad;
        int16_t e;
    };
    static_assert(sizeof(SV) == 24, "");
    SV in{ 5, 1.5f, { 1, 2, 3 }, -3, 0, -2 }, out{};
    CHECK(vm.call(m, touch, &in, sizeof(in), &out, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(out.a == 5 + 1 - 3 + 0xFFFE);
    CHECK(out.bf == 3.0f);
    CHECK(out.c[0] == 1.5f && out.c[1] == 3.0f && out.c[2] == 4.5f);
    CHECK(out.d == -3);
    CHECK(out.e == -2);

    uint64_t u = 0;
    CHECK(vm.call(m, consts, nullptr, 0, &u, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(u == big + 0xEF + 0x2222);
    int32_t flag = 1, pr = 0;
    CHECK(vm.call(m, pick, &flag, 4, &pr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(pr == 10);
    flag = 0;
    CHECK(vm.call(m, pick, &flag, 4, &pr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(pr == 20);
    CHECK(vm.lastSteps() == 0);
}

// ---------------------------------------------------------------- ③ 값 의미

/// 기록하는 네이티브 타입. id 는 만든 차례, 옮겨진 값은 moved.
struct Tracked {
    int32_t id;
    int32_t moved;
    int64_t heap;
};
struct Event {
    char kind;   // C 생성, c 복사 생성, m 이동 생성, = 복사 대입, < 이동 대입, D 파괴
    int32_t id;
    int32_t from;
};
static Event g_events[4096];
static int g_nEvents = 0;
static int g_nextId = 1;
static int g_live = 0;
static int64_t g_heapEach = 0;   // 0 이 아니면 만든 값마다 이만큼 힙을 쥔 것으로
static void ev(char k, int32_t id, int32_t from) {
    if (g_nEvents < 4096) { g_events[g_nEvents++] = Event{ k, id, from }; }
}
static void tConstruct(void*, void* at) {
    Tracked* t = static_cast<Tracked*>(at);
    t->id = g_nextId++;
    t->moved = 0;
    t->heap = g_heapEach;
    ++g_live;
    ev('C', t->id, 0);
}
static void tCopyConstruct(void*, void* at, const void* from) {
    Tracked* t = static_cast<Tracked*>(at);
    const Tracked* f = static_cast<const Tracked*>(from);
    t->id = g_nextId++;
    t->moved = 0;
    t->heap = f->heap;
    ++g_live;
    ev('c', t->id, f->id);
}
static void tMoveConstruct(void*, void* at, void* from) {
    Tracked* t = static_cast<Tracked*>(at);
    Tracked* f = static_cast<Tracked*>(from);
    t->id = g_nextId++;
    t->moved = 0;
    t->heap = f->heap;
    f->heap = 0;
    f->moved = 1;
    ++g_live;
    ev('m', t->id, f->id);
}
static void tCopyAssign(void*, void* at, const void* from) {
    Tracked* t = static_cast<Tracked*>(at);
    const Tracked* f = static_cast<const Tracked*>(from);
    t->heap = f->heap;
    ev('=', t->id, f->id);
}
static void tMoveAssign(void*, void* at, void* from) {
    Tracked* t = static_cast<Tracked*>(at);
    Tracked* f = static_cast<Tracked*>(from);
    t->heap = f->heap;
    f->heap = 0;
    f->moved = 1;
    ev('<', t->id, f->id);
}
static void tDestroy(void*, void* at) {
    Tracked* t = static_cast<Tracked*>(at);
    --g_live;
    ev('D', t->id, 0);
    t->id = -1;
}
static size_t tHeap(void*, const void* at) { return size_t(static_cast<const Tracked*>(at)->heap); }
static const ScriptTypeOps TRACKED_OPS = { tConstruct, tCopyConstruct, tMoveConstruct, tCopyAssign, tMoveAssign, tDestroy, tHeap };

static void resetEvents() {
    g_nEvents = 0;
    g_nextId = 1;
    g_live = 0;
    g_heapEach = 0;
}
static bool evIs(int i, char k, int32_t id, int32_t from) {
    return i < g_nEvents && g_events[i].kind == k && g_events[i].id == id && g_events[i].from == from;
}

static void testValueSemantics() {
    std::printf("  value semantics\n");
    B b;
    const uint32_t file = b.file("values.yrs");
    const uint16_t T = b.nativeType("Tracked", sizeof(Tracked), alignof(Tracked), &TRACKED_OPS, nullptr);
    // struct P { Tracked t1 @0; int32 x @16; Tracked t2 @24 } — 크기 40.
    const ScriptField pf[] = { { 0, T }, { 16, B::I32 }, { 24, T } };
    const uint16_t P = b.structType("P", 40, 8, pf, 3);
    // struct Q { int32 k @0; P p @8; String s @48 }
    const ScriptField qf[] = { { 0, B::I32 }, { 8, P }, { 48, B::STRING } };
    const uint16_t Q = b.structType("Q", 48 + uint32_t(sizeof(String)), 8, qf, 3);
    // vals() → int: 싼 칸(x)도 복사·이동·대입을 따라가는지 — clone 뒤 p2.x * 10000 + 이동 대입 뒤 p1.x * 100 + 복사 대입 뒤 p2.x.
    const uint32_t f = b.function("vals", file, 0, 17, B::I32);
    b.emit(f, Op::ADDR, 10, 0, 0, 1);
    b.emit(f, Op::VCONSTRUCT, 10, 0, P, 1);          // p1: C1 C2
    b.emit(f, Op::LD_32, 13, 10, 16, 1);             // 기본 생성은 0 채움 → 13 = 0
    b.emitImm(f, Op::LOADI, 12, 77, 1);
    b.emit(f, Op::ADD_I32, 12, 12, 13, 1);
    b.emit(f, Op::ST_32, 10, 12, 16, 1);             // p1.x = 77
    b.emit(f, Op::ADDR, 11, 5, 0, 2);
    b.emit(f, Op::VCOPY, 11, 10, P, 2);              // p2 = clone(p1): c3←1 c4←2
    b.emit(f, Op::LD_32, 13, 11, 16, 2);             // 13 = p2.x(77)
    b.emitImm(f, Op::LOADI, 14, 10000, 2);
    b.emit(f, Op::MUL_I32, 13, 13, 14, 2);
    b.emitImm(f, Op::LOADI, 12, 5, 2);
    b.emit(f, Op::ST_32, 11, 12, 16, 2);             // p2.x = 5
    b.emit(f, Op::VMOVE_ASSIGN, 10, 11, P, 3);       // p1 = move(p2): <1←3 <2←4
    b.emit(f, Op::LD_32, 15, 10, 16, 3);             // p1.x(5)
    b.emitImm(f, Op::LOADI, 14, 100, 3);
    b.emit(f, Op::MUL_I32, 15, 15, 14, 3);
    b.emit(f, Op::ADD_I32, 13, 13, 15, 3);
    b.emitImm(f, Op::LOADI, 12, 9, 3);
    b.emit(f, Op::ST_32, 10, 12, 16, 3);             // p1.x = 9
    b.emit(f, Op::VCOPY_ASSIGN, 11, 10, P, 4);       // p2 = clone(p1): =3←1 =4←2
    b.emit(f, Op::VCOPY_ASSIGN, 11, 11, P, 4);       // 자기 대입: 아무것도 안 함(struct)
    b.emit(f, Op::LD_32, 15, 11, 16, 4);             // p2.x(9)
    b.emit(f, Op::ADD_I32, 13, 13, 15, 4);
    b.emit(f, Op::VDESTROY, 11, 0, P, 5);            // D4 D3(역순)
    b.emit(f, Op::VMOVE, 11, 10, P, 6);              // p2 = 이동 생성(p1): m5←1 m6←2
    b.emit(f, Op::LD_32, 15, 11, 16, 6);             // p2.x(9)
    b.emit(f, Op::ADD_I32, 13, 13, 15, 6);
    b.emit(f, Op::VDESTROY, 11, 0, P, 7);            // D6 D5
    b.emit(f, Op::VDESTROY, 10, 0, P, 7);            // D2 D1
    b.emit(f, Op::RET, 13, 0, 0, 8);
    // q(): Q 하나 생성·복사·파괴 — 중첩 struct 의 순서.
    const uint32_t q = b.function("q", file, 0, 2 * 9 + 2, B::VOID);
    b.emit(q, Op::ADDR, 18, 0, 0, 1);
    b.emit(q, Op::VCONSTRUCT, 18, 0, Q, 1);          // C1 C2, String
    b.emit(q, Op::ADDR, 19, 9, 0, 1);
    b.emit(q, Op::VCOPY, 19, 18, Q, 2);              // c3←1 c4←2
    b.emit(q, Op::VDESTROY, 19, 0, Q, 3);            // D4 D3
    b.emit(q, Op::VDESTROY, 18, 0, Q, 3);            // D2 D1
    b.emit(q, Op::RET, 0, 0, 0, 4);
    // 비싼 값 반환: make() → P(이동 생성으로 칸 0 에, 부른 쪽 result 로 다시 이동).
    const uint32_t make = b.function("make", file, 0, 12, P);
    b.emit(make, Op::ADDR, 10, 5, 0, 1);
    b.emit(make, Op::VCONSTRUCT, 10, 0, P, 1);       // C1 C2
    b.emit(make, Op::RET, 5, 0, 0, 2);               // m3←1 m4←2, D2 D1
    const uint32_t outer = b.function("outer", file, 0, 12, P);
    b.emit(outer, Op::CALL, 5, uint16_t(make), 0, 3);
    b.emit(outer, Op::RET, 5, 0, 0, 4);              // m5←3 m6←4, D4 D3
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);

    resetEvents();
    int32_t xs = 0;
    CHECK(vm.call(m, f, nullptr, 0, &xs, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(xs == 770509 + 9);
    CHECK(g_nEvents == 16);
    CHECK(evIs(0, 'C', 1, 0) && evIs(1, 'C', 2, 0));
    CHECK(evIs(2, 'c', 3, 1) && evIs(3, 'c', 4, 2));
    CHECK(evIs(4, '<', 1, 3) && evIs(5, '<', 2, 4));
    CHECK(evIs(6, '=', 3, 1) && evIs(7, '=', 4, 2));
    CHECK(evIs(8, 'D', 4, 0) && evIs(9, 'D', 3, 0));
    CHECK(evIs(10, 'm', 5, 1) && evIs(11, 'm', 6, 2));
    CHECK(evIs(12, 'D', 6, 0) && evIs(13, 'D', 5, 0));
    CHECK(evIs(14, 'D', 2, 0) && evIs(15, 'D', 1, 0));
    CHECK(g_live == 0);

    resetEvents();
    CHECK(vm.call(m, q, nullptr, 0, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(g_nEvents == 8);
    CHECK(evIs(0, 'C', 1, 0) && evIs(1, 'C', 2, 0) && evIs(2, 'c', 3, 1) && evIs(3, 'c', 4, 2));
    CHECK(evIs(4, 'D', 4, 0) && evIs(5, 'D', 3, 0) && evIs(6, 'D', 2, 0) && evIs(7, 'D', 1, 0));
    CHECK(g_live == 0);

    resetEvents();
    g_heapEach = 100;
    ScriptBudget budget;
    alignas(8) unsigned char res[40];
    CHECK(vm.call(m, outer, nullptr, 0, res, ScriptLimits{}, &budget) == ScriptStatus::OK);
    CHECK(g_live == 2);
    CHECK(evIs(0, 'C', 1, 0) && evIs(1, 'C', 2, 0));
    CHECK(evIs(2, 'm', 3, 1) && evIs(3, 'm', 4, 2) && evIs(4, 'D', 2, 0) && evIs(5, 'D', 1, 0));
    CHECK(evIs(6, 'm', 5, 3) && evIs(7, 'm', 6, 4) && evIs(8, 'D', 4, 0) && evIs(9, 'D', 3, 0));
    const Tracked* r1 = reinterpret_cast<const Tracked*>(res);
    const Tracked* r2 = reinterpret_cast<const Tracked*>(res + 24);
    CHECK(r1->id == 7 && r2->id == 8);   // result 로 옮겨 나옴
    CHECK(budget.used == 200);           // 두 값의 힙이 그대로 셈에
    tDestroy(nullptr, res + 24);
    tDestroy(nullptr, res);
    g_heapEach = 0;
}

static void testStrings() {
    std::printf("  strings\n");
    B b;
    const uint32_t file = b.file("str.yrs");
    const char* longText = "a string that is clearly longer than the small buffer";
    const uint32_t kLong = b.string(longText);
    const uint32_t kShort = b.string("hi");
    // cat(String& a, String& b) → String
    const uint32_t cat = b.function("cat", file, 2, 5, B::STRING);
    b.emit(cat, Op::ADDR, 4, 2, 0, 1);
    b.emit(cat, Op::STR_CAT, 4, 0, 1, 1);
    b.emit(cat, Op::RET, 2, 0, 0, 2);
    // info(String& a, String& b) → u32: len(a) * 2 + (a == b)
    const uint32_t info = b.function("info", file, 2, 5, B::U32);
    b.emit(info, Op::STR_LEN, 2, 0, 0, 1);
    b.emit(info, Op::ADD_I32, 2, 2, 2, 1);
    b.emit(info, Op::STR_EQ, 3, 0, 1, 1);
    b.emit(info, Op::ADD_I32, 2, 2, 3, 1);
    b.emit(info, Op::RET, 2, 0, 0, 1);
    // konst() → String: 상수 둘 잇기, 임시는 파괴.
    const uint32_t konst = b.function("konst", file, 0, 9, B::STRING);
    b.emit(konst, Op::ADDR, 6, 2, 0, 1);
    b.emitImm(konst, Op::STR_K, 6, kLong, 1);
    b.emit(konst, Op::ADDR, 7, 4, 0, 1);
    b.emitImm(konst, Op::STR_K, 7, kShort, 1);
    b.emit(konst, Op::ADDR, 8, 0, 0, 2);
    b.emit(konst, Op::STR_CAT, 8, 6, 7, 2);
    b.emit(konst, Op::VDESTROY, 7, 0, B::STRING, 3);
    b.emit(konst, Op::VDESTROY, 6, 0, B::STRING, 3);
    b.emit(konst, Op::RET, 0, 0, 0, 4);
    // churn(): 긴 문자열 만들고 복사·대입·이동하고 모두 부숨 — 셈이 0 으로 돌아와야.
    const uint32_t churn = b.function("churn", file, 0, 10, B::VOID);
    b.emit(churn, Op::ADDR, 6, 0, 0, 1);
    b.emitImm(churn, Op::STR_K, 6, kLong, 1);
    b.emit(churn, Op::ADDR, 7, 2, 0, 1);
    b.emit(churn, Op::VCOPY, 7, 6, B::STRING, 2);
    b.emit(churn, Op::ADDR, 8, 4, 0, 2);
    b.emitImm(churn, Op::STR_K, 8, kShort, 2);
    b.emit(churn, Op::VCOPY_ASSIGN, 8, 7, B::STRING, 3);
    b.emit(churn, Op::VMOVE_ASSIGN, 7, 6, B::STRING, 3);
    b.emit(churn, Op::VDESTROY, 8, 0, B::STRING, 4);
    b.emit(churn, Op::VDESTROY, 7, 0, B::STRING, 4);
    b.emit(churn, Op::VDESTROY, 6, 0, B::STRING, 4);
    b.emit(churn, Op::RET, 0, 0, 0, 4);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);

    String a("hello "), w("world, and some more text to pass the small buffer");
    const String* args[2] = { &a, &w };
    alignas(String) unsigned char raw[sizeof(String)];
    ScriptBudget budget;
    CHECK(vm.call(m, cat, args, sizeof(args), raw, ScriptLimits{}, &budget) == ScriptStatus::OK);
    String* got = reinterpret_cast<String*>(raw);
    CHECK(got->view() == StringView("hello world, and some more text to pass the small buffer"));
    CHECK(budget.used == int64_t(got->capacity()));
    got->~String();

    uint32_t r = 0;
    CHECK(vm.call(m, info, args, sizeof(args), &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 12);
    const String* same[2] = { &w, &w };
    CHECK(vm.call(m, info, same, sizeof(same), &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == uint32_t(w.size()) * 2 + 1);

    ScriptBudget b2;
    CHECK(vm.call(m, konst, nullptr, 0, raw, ScriptLimits{}, &b2) == ScriptStatus::OK);
    CHECK(got->view() == (String(longText) + "hi").view());
    CHECK(b2.used == int64_t(got->capacity()));
    got->~String();

    ScriptBudget b3;
    CHECK(vm.call(m, churn, nullptr, 0, nullptr, ScriptLimits{}, &b3) == ScriptStatus::OK);
    CHECK(b3.used == 0);
}

// ---------------------------------------------------------------- ④ 상한

static void testLimits() {
    std::printf("  limits\n");
    B b;
    const uint32_t file = b.file("limits.yrs");
    const uint16_t T = b.nativeType("Tracked", sizeof(Tracked), alignof(Tracked), &TRACKED_OPS, nullptr);
    // spin(): Tracked 하나 쥐고 끝없는 루프.
    const uint32_t spin = b.function("spin", file, 0, 3, B::VOID);
    b.emit(spin, Op::ADDR, 2, 0, 0, 5);                   // 0
    b.emit(spin, Op::VCONSTRUCT, 2, 0, T, 6);             // 1
    const uint32_t loop = b.emitImm(spin, Op::JMP, 0, 0, 7);   // 2
    b.patchJump(spin, loop, loop);
    b.emit(spin, Op::VDESTROY, 2, 0, T, 8);               // 3
    b.emit(spin, Op::RET, 0, 0, 0, 9);                    // 4
    b.live(spin, 0, T, 2, 4);
    // outer(): Tracked 하나 쥐고 spin 을 부름.
    const uint32_t outerSpin = b.function("outerSpin", file, 0, 6, B::VOID);
    b.emit(outerSpin, Op::ADDR, 2, 0, 0, 20);             // 0
    b.emit(outerSpin, Op::VCONSTRUCT, 2, 0, T, 20);       // 1
    b.emit(outerSpin, Op::CALL, 4, uint16_t(spin), 0, 21);   // 2
    b.emit(outerSpin, Op::VDESTROY, 2, 0, T, 22);         // 3
    b.emit(outerSpin, Op::RET, 0, 0, 0, 22);              // 4
    b.live(outerSpin, 0, T, 2, 4);
    // deep(): 프레임마다 Tracked 하나 쥐고 끝없이 자기를 부름(칸 4 에서 — 스택이 자람).
    const uint32_t deep = b.function("deep", file, 0, 5, B::VOID);
    b.emit(deep, Op::ADDR, 2, 0, 0, 30);
    b.emit(deep, Op::VCONSTRUCT, 2, 0, T, 30);
    b.emit(deep, Op::CALL, 4, uint16_t(deep), 0, 31);
    b.emit(deep, Op::VDESTROY, 2, 0, T, 32);
    b.emit(deep, Op::RET, 0, 0, 0, 32);
    b.live(deep, 0, T, 2, 4);
    // flat(): 칸 0 에서 자기를 부름(스택이 안 자람 → 깊이만 걸림).
    const uint32_t flat = b.function("flat", file, 0, 1, B::VOID);
    b.emit(flat, Op::CALL, 0, uint16_t(flat), 0, 40);
    b.emit(flat, Op::RET, 0, 0, 0, 40);
    // bomb(): s = s + s 를 끝없이(메모리).
    const uint32_t kSeed = b.string("0123456789abcdef0123");
    const uint32_t bomb = b.function("bomb", file, 0, 6, B::VOID);
    b.emit(bomb, Op::ADDR, 4, 0, 0, 50);                  // 0
    b.emitImm(bomb, Op::STR_K, 4, kSeed, 50);             // 1  s
    b.emit(bomb, Op::ADDR, 5, 2, 0, 51);                  // 2
    const uint32_t bTop = b.emit(bomb, Op::STR_CAT, 5, 4, 4, 52);   // 3  t = s + s
    b.emit(bomb, Op::VMOVE_ASSIGN, 4, 5, B::STRING, 53);  // 4  s = move(t)
    b.emit(bomb, Op::VDESTROY, 5, 0, B::STRING, 54);      // 5
    const uint32_t bJmp = b.emitImm(bomb, Op::JMP, 0, 0, 55);   // 6
    b.patchJump(bomb, bJmp, bTop);
    b.emit(bomb, Op::VDESTROY, 4, 0, B::STRING, 56);      // 7
    b.emit(bomb, Op::RET, 0, 0, 0, 56);                   // 8
    b.live(bomb, 0, B::STRING, 2, 8);
    b.live(bomb, 2, B::STRING, 4, 6);
    const uint32_t sum = sumFn(b, file);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(16 * 1024);
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    g_logLines = 0;

    // 단계: 안쪽 프레임에서 걸리고 두 프레임의 값이 모두 부서짐.
    resetEvents();
    ScriptLimits lim;
    lim.steps = 1000;
    CHECK(vm.call(m, outerSpin, nullptr, 0, nullptr, lim, nullptr) == ScriptStatus::STEP_LIMIT);
    CHECK(vm.lastSteps() == 1001);
    CHECK(g_live == 0);
    CHECK(g_nEvents == 4 && evIs(2, 'D', 2, 0) && evIs(3, 'D', 1, 0));   // 안쪽부터
    CHECK(contains(vm.lastReport(), "step limit"));
    CHECK(contains(vm.lastReport(), "at spin (limits.yrs:7)"));
    CHECK(contains(vm.lastReport(), "at outerSpin (limits.yrs:21)"));
    CHECK(g_logLines == 1);

    // 다시 쓰기.
    int32_t n = 10, r = 0;
    CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 55);

    // 깊이: 프레임 수 상한.
    resetEvents();
    ScriptLimits dl;
    dl.depth = 50;
    CHECK(vm.call(m, deep, nullptr, 0, nullptr, dl, nullptr) == ScriptStatus::DEPTH_LIMIT);
    CHECK(g_nextId == 51);   // 프레임 50 개가 하나씩
    CHECK(g_live == 0);
    CHECK(g_events[g_nEvents - 1].kind == 'D' && g_events[g_nEvents - 1].id == 1);
    CHECK(contains(vm.lastReport(), "depth limit"));
    CHECK(contains(vm.lastReport(), "at deep (limits.yrs:31)"));
    CHECK(vm.call(m, flat, nullptr, 0, nullptr, dl, nullptr) == ScriptStatus::DEPTH_LIMIT);

    // 스택: 16 KiB = 2048 칸, 프레임마다 4 칸 자람.
    resetEvents();
    CHECK(vm.call(m, deep, nullptr, 0, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::STACK_LIMIT);
    CHECK(g_nextId - 1 == (2048 - 5) / 4 + 1);
    CHECK(g_live == 0);
    CHECK(contains(vm.lastReport(), "stack limit"));

    // 메모리: 문자열 불리기. 중단 뒤 예산은 0.
    ScriptBudget budget;
    budget.limit = 1 << 20;
    CHECK(vm.call(m, bomb, nullptr, 0, nullptr, ScriptLimits{}, &budget) == ScriptStatus::MEMORY_LIMIT);
    CHECK(budget.used == 0);
    CHECK(contains(vm.lastReport(), "memory limit"));
    CHECK(contains(vm.lastReport(), "at bomb (limits.yrs:52)"));
    // 예산은 단위가 나눠 씀: 이미 거의 찬 예산이면 일찍 걸림.
    ScriptBudget tight;
    tight.limit = 100;
    tight.used = 90;
    CHECK(vm.call(m, bomb, nullptr, 0, nullptr, ScriptLimits{}, &tight) == ScriptStatus::MEMORY_LIMIT);
    CHECK(tight.used == 90);

    // 시간.
    resetEvents();
    ScriptLimits tl;
    tl.timeNs = Duration::ms(30).nanoseconds();
    const TimePoint t0 = TimePoint::now();
    CHECK(vm.call(m, spin, nullptr, 0, nullptr, tl, nullptr) == ScriptStatus::TIME_LIMIT);
    const int64_t took = (TimePoint::now() - t0).nanoseconds();
    CHECK(took >= Duration::ms(30).nanoseconds());
    CHECK(took < Duration::s(5).nanoseconds());
    CHECK(g_live == 0);
    CHECK(contains(vm.lastReport(), "time limit"));

    // 상한 없이 짧은 부름은 그대로.
    CHECK(vm.call(m, sum, &n, 4, &r, lim, nullptr) == ScriptStatus::OK);
    CHECK(r == 55);
    setLogSink(prev, prevUser);
}

// ---------------------------------------------------------------- ⑤ 중단 훅

static int g_breakHits = 0;
static uint32_t g_breakPc = ~0u;
static void onBreak(void* user, ScriptVm&, const ScriptModule&, uint32_t func, uint32_t pc) {
    if (func == *static_cast<uint32_t*>(user)) {
        ++g_breakHits;
        g_breakPc = pc;
    }
}

static void testBreak() {
    std::printf("  break hook\n");
    B b;
    const uint32_t file = b.file("brk.yrs");
    uint32_t sum = sumFn(b, file);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);
    vm.setBreakHook(onBreak, &sum);
    int32_t n = 9, r = 0;
    CHECK(m.setBreak(sum, 5, true));
    CHECK(m.setBreak(sum, 5, true));       // 두 번 끼워도 하나
    CHECK(m.setBreak(sum, 7, true));       // 뒤로 가는 JMP 자리도(원래 명령이 그대로 돌아야)
    CHECK(!m.setBreak(sum, 99, true));
    CHECK(!m.setBreak(7, 0, true));
    g_breakHits = 0;
    CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 45);
    CHECK(g_breakHits == 18);
    CHECK(vm.lastSteps() == 9);
    CHECK(m.setBreak(sum, 7, false));
    g_breakHits = 0;
    CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 45 && g_breakHits == 9 && g_breakPc == 5);
    CHECK(m.setBreak(sum, 5, false));
    CHECK(m.setBreak(sum, 5, false));      // 이미 빠짐
    g_breakHits = 0;
    CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 45 && g_breakHits == 0);
    // 훅 없이 끼워도 원래 명령은 돎.
    vm.setBreakHook(nullptr, nullptr);
    CHECK(m.setBreak(sum, 0, true));
    CHECK(vm.call(m, sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 45);
}

// ---------------------------------------------------------------- ⑥ 검사 거부·나쁜 부름

/// 함수 하나짜리 모듈이 검사를 통과하는가.
static bool accepts(uint16_t paramSlots, uint16_t frameSlots, uint16_t ret, const ScriptOp* ops, int n, bool withLive = false,
                    uint16_t liveSlot = 0, uint32_t liveBegin = 0, uint32_t liveEnd = 0, uint16_t liveType = B::STRING) {
    B b;
    const uint32_t file = b.file("bad.yrs");
    b.string("s");
    b.constant(1);
    const uint32_t callee = b.function("callee", file, 2, 3, B::I32);
    b.emit(callee, Op::RET, 0, 0, 0, 1);
    const uint32_t f = b.function("f", file, paramSlots, frameSlots, ret);
    for (int i = 0; i < n; ++i) { b.emit(f, Op(ops[i].op), ops[i].a, ops[i].b, ops[i].c, 1); }
    if (withLive) { b.live(f, liveSlot, liveType, liveBegin, liveEnd); }
    ScriptModule m;
    String err;
    const bool ok = b.finish(&m, &err);
    if (!ok) { CHECK(!err.empty() && !m.valid()); }   // 거부면 까닭이 있고 모듈은 무효
    return ok && m.valid();
}
static ScriptOp O(Op op, uint16_t a = 0, uint16_t b = 0, uint16_t c = 0) { return ScriptOp{ uint16_t(op), a, b, c }; }

static void testValidation() {
    std::printf("  validation\n");
    {   // 좋은 것
        const ScriptOp ok[] = { O(Op::ADD_I32, 0, 1, 2), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::I32, ok, 2));
    }
    {   // 칸 범위
        const ScriptOp a[] = { O(Op::ADD_I32, 0, 1, 3), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::I32, a, 2));
        const ScriptOp v[] = { O(Op::ADD_V4, 0, 0, 2), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, v, 2));
        const ScriptOp v2[] = { O(Op::ADD_V4, 0, 0, 1), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::VOID, v2, 2));
        const ScriptOp mv[] = { O(Op::MOVN, 0, 2, 2), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, mv, 2));
        const ScriptOp ldb[] = { O(Op::LDB, 2, 0, 12), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, ldb, 2));
        const ScriptOp ldb2[] = { O(Op::LDB, 1, 0, 12), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::VOID, ldb2, 2));
        const ScriptOp stb0[] = { O(Op::STB, 0, 1, 0), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, stb0, 2));
        const ScriptOp addr[] = { O(Op::ADDR, 0, 3), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, addr, 2));
    }
    {   // 상수·문자열 번호
        const ScriptOp k[] = { O(Op::LOADK, 0, 1, 0), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, k, 2));
        const ScriptOp k0[] = { O(Op::LOADK, 0, 0, 0), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::VOID, k0, 2));
        const ScriptOp kn[] = { O(Op::LOADKN, 0, 0, 2), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, kn, 2));
        const ScriptOp sk[] = { O(Op::STR_K, 0, 1, 0), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, sk, 2));
    }
    {   // 점프
        const ScriptOp j[] = { O(Op::JMP, 0, 1, 0), O(Op::RET, 0) };   // 2 = 끝 밖
        CHECK(!accepts(0, 3, B::VOID, j, 2));
        const ScriptOp jb[] = { O(Op::JMP, 0, 0xFFFE, 0xFFFF), O(Op::RET, 0) };   // -2 → -1
        CHECK(!accepts(0, 3, B::VOID, jb, 2));
        const ScriptOp js[] = { O(Op::JMP, 0, 0xFFFF, 0xFFFF) };   // 제자리 — 끝이 JMP 라 받음
        CHECK(accepts(0, 3, B::VOID, js, 1));
        const ScriptOp jt[] = { O(Op::JT, 3, 0, 0), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, jt, 2));
    }
    {   // 끝
        const ScriptOp e[] = { O(Op::NOP) };
        CHECK(!accepts(0, 3, B::VOID, e, 1));
        CHECK(!accepts(0, 3, B::VOID, e, 0));
        const ScriptOp brk[] = { O(Op::BREAK), O(Op::RET, 0) };   // BREAK 는 직접 못 씀
        CHECK(!accepts(0, 3, B::VOID, brk, 2));
        const ScriptOp bad[] = { O(Op::COUNT_), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, bad, 2));
    }
    {   // 타입·프레임
        const ScriptOp vc[] = { O(Op::VCONSTRUCT, 0, 0, 999), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, vc, 2));
        const ScriptOp r[] = { O(Op::RET, 0) };
        CHECK(!accepts(0, 3, 999, r, 1));
        CHECK(!accepts(4, 3, B::VOID, r, 1));
        CHECK(!accepts(0, 1, B::VEC4, r, 1));
        CHECK(accepts(0, 2, B::VEC4, r, 1));
    }
    {   // RET 겹침
        const ScriptOp r1[] = { O(Op::RET, 1) };
        CHECK(!accepts(0, 4, B::VEC4, r1, 1));
        const ScriptOp r2[] = { O(Op::RET, 2) };
        CHECK(accepts(0, 4, B::VEC4, r2, 1));
        const ScriptOp r3[] = { O(Op::RET, 3) };
        CHECK(!accepts(0, 4, B::VEC4, r3, 1));
    }
    {   // 부름: 없는 함수, 인자·반환 칸이 프레임 밖
        const ScriptOp c[] = { O(Op::CALL, 0, 7), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, c, 2));
        const ScriptOp c1[] = { O(Op::CALL, 2, 0), O(Op::RET, 0) };
        CHECK(!accepts(0, 3, B::VOID, c1, 2));
        const ScriptOp c2[] = { O(Op::CALL, 1, 0), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::VOID, c2, 2));
    }
    {   // 파괴 표
        const ScriptOp r[] = { O(Op::NOP), O(Op::RET, 0) };
        CHECK(accepts(0, 3, B::VOID, r, 2, true, 1, 0, 2));
        CHECK(!accepts(0, 3, B::VOID, r, 2, true, 2, 0, 2));        // String 2 칸이 넘침
        CHECK(!accepts(0, 3, B::VOID, r, 2, true, 1, 0, 3));        // 끝 밖
        CHECK(!accepts(0, 3, B::VOID, r, 2, true, 1, 2, 1));        // 거꾸로
        CHECK(!accepts(0, 3, B::VOID, r, 2, true, 1, 0, 2, B::I32));   // 싼 타입
    }
    {   // 타입 만들기 실패
        B b;
        ScriptTypeOps missing = TRACKED_OPS;
        missing.moveAssign = nullptr;
        b.nativeType("X", 8, 8, &missing, nullptr);
        ScriptModule m;
        String err;
        CHECK(!b.finish(&m, &err) && !err.empty() && !m.valid());
        // 빌더는 비워져 다시 쓸 수 있음.
        const uint32_t f = b.function("ok", b.file("x.yrs"), 0, 1, B::VOID);
        b.emit(f, Op::RET, 0, 0, 0, 1);
        CHECK(b.finish(&m, &err) && m.valid());
    }
    {
        B b;
        const ScriptField overlap[] = { { 0, B::STRING }, { 8, B::STRING } };
        b.structType("O", 32, 8, overlap, 2);
        ScriptModule m;
        CHECK(!b.finish(&m, nullptr));
        B b2;
        const ScriptField out[] = { { 20, B::I32 } };
        b2.structType("O", 16, 4, out, 1);
        CHECK(!b2.finish(&m, nullptr));
        B b3;
        const ScriptField mis[] = { { 2, B::I32 } };
        b3.structType("O", 8, 4, mis, 1);
        CHECK(!b3.finish(&m, nullptr));
        B b4;
        ScriptTypeOps fine = TRACKED_OPS;
        CHECK(b4.nativeType("bad align", 8, 3, &fine, nullptr) == 0);
        CHECK(!b4.finish(&m, nullptr));
    }
    {   // 나쁜 부름
        B b;
        const uint32_t f = b.function("r", b.file("x.yrs"), 1, 2, B::I32);
        b.emit(f, Op::RET, 0, 0, 0, 1);
        ScriptModule m;
        ScriptVm vm(4096);
        int32_t x = 3, r = 0;
        CHECK(vm.call(m, 0, &x, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::BAD_CALL);   // 빈 모듈
        CHECK(build(b, &m));
        CHECK(vm.call(m, 1, &x, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::BAD_CALL);
        uint64_t two[2] = { 1, 2 };
        CHECK(vm.call(m, 0, two, 16, &r, ScriptLimits{}, nullptr) == ScriptStatus::BAD_CALL);
        CHECK(vm.call(m, 0, &x, 4, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::BAD_CALL);
        CHECK(vm.call(m, 0, &x, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK && r == 3);
        // 프레임이 스택보다 큼.
        B big;
        const uint32_t g = big.function("g", big.file("x.yrs"), 0, 4000, B::VOID);
        big.emit(g, Op::RET, 0, 0, 0, 1);
        ScriptModule mb;
        CHECK(build(big, &mb));
        void* prevUser = nullptr;
        const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
        CHECK(vm.call(mb, 0, nullptr, 0, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::STACK_LIMIT);
        setLogSink(prev, prevUser);
    }
}

// ---------------------------------------------------------------- ⑦ JR3: quat·DIVS·save/load

static void testQuatDivs() {
    std::printf("  quat·divs\n");
    B b;
    const uint32_t file = b.file("q.yrs");
    const uint32_t qm = b.function("qmul", file, 4, 6, B::QUAT);
    b.emit(qm, Op::QMUL, 4, 0, 2, 1);
    b.emit(qm, Op::RET, 4, 0, 0, 1);
    const uint32_t qr = b.function("qrot", file, 4, 6, B::VEC3);
    b.emit(qr, Op::QROT, 4, 0, 2, 1);
    b.emit(qr, Op::RET, 4, 0, 0, 1);
    const Op divs[3] = { Op::DIVS_V2, Op::DIVS_V3, Op::DIVS_V4 };
    const uint16_t types[3] = { B::VEC2, B::VEC3, B::VEC4 };
    uint32_t fd[3];
    for (int w = 0; w < 3; ++w) {
        const uint16_t sl = w == 0 ? 1 : 2;
        fd[w] = b.function("vdivs", file, uint16_t(sl + 1), uint16_t(sl * 2 + 1), types[w]);
        b.emit(fd[w], divs[w], uint16_t(sl + 1), 0, sl, 1);
        b.emit(fd[w], Op::RET, uint16_t(sl + 1), 0, 0, 1);
    }
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);
    uint64_t rng = 0x9A7ull;
    for (int k = 0; k < 300; ++k) {
        float x[4], y[4];
        for (int i = 0; i < 4; ++i) {
            x[i] = float(int32_t(nextRand(&rng) % 2001) - 1000) / 512.0f;
            y[i] = float(int32_t(nextRand(&rng) % 2001) - 1000) / 256.0f;
        }
        yr::quat p, q;
        std::memcpy(p.entry, x, 16);
        std::memcpy(q.entry, y, 16);
        alignas(16) uint64_t args[4];
        std::memcpy(args, x, 16);
        std::memcpy(args + 2, y, 16);
        alignas(16) float r[4] = { 9, 9, 9, 9 };
        CHECK(vm.call(m, qm, args, sizeof(args), r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        const yr::quat e = p * q;
        for (int i = 0; i < 4; ++i) { CHECK(asBits(r[i]) == asBits(e.entry[i])); }
        alignas(16) float r3[4] = { 9, 9, 9, 9 };
        CHECK(vm.call(m, qr, args, sizeof(args), r3, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        const yr::vec3 e3 = p.rotate(yr::vec3(y[0], y[1], y[2]));
        CHECK(asBits(r3[0]) == asBits(e3.x));
        CHECK(asBits(r3[1]) == asBits(e3.y));
        CHECK(asBits(r3[2]) == asBits(e3.z));
        CHECK(r3[3] == 9.0f);   // vec3 결과는 12 바이트만
        const float kf = k % 50 == 0 ? 0.0f : float(int32_t(nextRand(&rng) % 201) - 100) / 4.0f;
        for (int w = 0; w < 3; ++w) {
            const int nComp = w + 2;
            const uint32_t sl = w == 0 ? 1 : 2;
            alignas(16) uint64_t sargs[3] = { 0, 0, 0 };
            std::memcpy(sargs, x, nComp * 4);
            std::memcpy(sargs + sl, &kf, 4);
            alignas(16) float rv[4] = { 9, 9, 9, 9 };
            CHECK(vm.call(m, fd[w], sargs, (sl + 1) * 8, rv, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            // yr_math 의 vec / float 와 같은 값(성분마다 나누기 — 0 이면 ±inf·NaN 그대로)
            for (int i = 0; i < nComp; ++i) {
                float ev = 0.0f;
                if (w == 0) { ev = (yr::vec2(x[0], x[1]) / kf).entry[i]; }
                else if (w == 1) { const yr::vec3 v3 = yr::vec3(x[0], x[1], x[2]) / kf; ev = i == 0 ? v3.x : i == 1 ? v3.y : v3.z; }
                else { ev = (yr::vec4(x[0], x[1], x[2], x[3]) / kf).entry[i]; }
                CHECK(asBits(rv[i]) == asBits(ev));
            }
            if (nComp < 4) { CHECK(rv[nComp] == 9.0f); }
        }
    }
}

/// save → load 한 모듈이 같은 결과·같은 해시·같은 줄 표인지, 깨진 바이트는 거부되는지.
static void testSaveLoad() {
    std::printf("  save/load\n");
    B b;
    b.setSourceHash(0x1234567890ABCDEFull);
    const uint32_t file = b.file("s.yrs");
    b.file("t.yrs");
    const uint32_t kLong = b.string("a string that is clearly longer than the small buffer");
    const uint32_t kBig = b.constant(0xFEDCBA9876543210ull);
    const ScriptField pf[] = { { 0, B::I32 }, { 8, B::STRING } };
    const uint16_t P = b.structType("P", 8 + uint32_t(sizeof(String)), 8, pf, 2);
    (void)P;
    const uint32_t sum = sumFn(b, file);
    const uint32_t fib = fibFn(b, file);
    // big() → u64 상수
    const uint32_t big = b.function("big", file, 0, 1, B::U64);
    b.emitImm(big, Op::LOADK, 0, kBig, 7);
    b.emit(big, Op::RET, 0, 0, 0, 7);
    // str() → String: 긴 상수(파괴 표 하나)
    const uint16_t ss = uint16_t((sizeof(String) + 7) / 8);   // String 칸 수 — 값은 칸 ss, 포인터는 칸 2ss
    const uint32_t str = b.function("str", file, 0, uint16_t(ss * 2 + 1), B::STRING);
    b.emit(str, Op::ADDR, uint16_t(ss * 2), ss, 0, 8);
    b.emitImm(str, Op::STR_K, uint16_t(ss * 2), kLong, 8);
    b.live(str, ss, B::STRING, 2, 3);
    b.emit(str, Op::RET, ss, 0, 0, 9);
    ScriptModule m;
    CHECK(build(b, &m));
    Array<uint8_t> bytes;
    CHECK(m.save(&bytes));
    CHECK(bytes.size() > 16);
    ScriptModule n;
    CHECK(n.load(bytes.data(), bytes.size()));
    CHECK(n.sourceHash() == 0x1234567890ABCDEFull);
    ScriptVm vm(4096);
    for (int32_t i = 0; i < 20; ++i) {
        CHECK(call1<int32_t>(vm, n, sum, uint64_t(i)) == call1<int32_t>(vm, m, sum, uint64_t(i)));
        CHECK(call1<int32_t>(vm, n, fib, uint64_t(i)) == refFib(i));
    }
    uint64_t bv = 0;
    CHECK(vm.call(n, big, nullptr, 0, &bv, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(bv == 0xFEDCBA9876543210ull);
    {
        alignas(String) unsigned char raw[sizeof(String)];
        const bool called = vm.call(n, str, nullptr, 0, raw, ScriptLimits{}, nullptr) == ScriptStatus::OK;
        CHECK(called);
        if (called) {
            String* s = reinterpret_cast<String*>(raw);
            CHECK(*s == StringView("a string that is clearly longer than the small buffer"));
            s->~String();
        }
    }
    // 다시 save 하면 같은 바이트
    Array<uint8_t> again;
    CHECK(n.save(&again));
    CHECK(again.size() == bytes.size() && std::memcmp(again.data(), bytes.data(), bytes.size()) == 0);
    // 자른 바이트는 모두 거부(빈 모듈로)
    int truncAccepted = 0;
    for (size_t len = 0; len < bytes.size(); ++len) {
        ScriptModule t;
        if (t.load(bytes.data(), len)) { ++truncAccepted; }
    }
    CHECK(truncAccepted == 0);
    // 머리(마법 수·형식 판·명령 수·포인터 폭·체크섬)를 바꾸면 거부
    for (size_t i = 0; i < 24 && i < bytes.size(); ++i) {
        Array<uint8_t> c;
        for (uint8_t v : bytes) { c.pushBack(v); }
        c[i] ^= 0x01;
        ScriptModule t;
        CHECK(!t.load(c.data(), c.size()));
    }
    // 비트 하나씩 뒤집기: 체크섬이 모두 거부해야 함(받아들이면 검사를 지난 모듈 — 돌려도 터지지 않는지 ASan 으로 봄)
    int flipAccepted = 0;
    uint64_t rng = 0xF11Bull;
    for (int k = 0; k < 2000; ++k) {
        Array<uint8_t> c;
        for (uint8_t v : bytes) { c.pushBack(v); }
        const size_t at = size_t(nextRand(&rng) % c.size());
        c[at] ^= uint8_t(1u << (nextRand(&rng) % 8));
        ScriptModule t;
        if (!t.load(c.data(), c.size())) { continue; }
        ++flipAccepted;
        ScriptLimits lim;
        lim.steps = 10000;
        lim.depth = 64;
        // 인자 크기가 바뀌었으면 BAD_CALL. 돌려받은 값은 부수지 않음(뒤집기로 타입이 바뀌었을 수 있음 — 새는 것은 받아들임)
        const uint32_t fs[4] = { sum, fib, big, str };
        for (int i = 0; i < 4; ++i) {
            alignas(16) unsigned char ret[256] = {};
            uint64_t arg = 7;
            (void)vm.call(t, fs[i], i < 2 ? &arg : nullptr, i < 2 ? 8u : 0u, ret, lim, nullptr);
        }
    }
    CHECK(flipAccepted == 0);
}

// ---------------------------------------------------------------- ⑧ 엔진 연결(JR4)

namespace vmnat {
    struct Obj {
        int32_t a = 5;
        float f = 1.5f;
        Obj* next = nullptr;
        int32_t get() const { return a; }
        void add(int32_t k) { a += k; }
        int32_t& ref() { return a; }
    };
    int32_t addI(int32_t x, int32_t y) { return x + y; }
    vec3 scale3(const vec3& v, float k) { return v * k; }
    String cat(const String& a, StringView b) { return a.view() + b; }
    void bump(int32_t& x) { x += 1; }
    void* fieldA(void* o) { return &static_cast<Obj*>(o)->a; }
    void* fieldNext(void* o) { return &static_cast<Obj*>(o)->next; }
    /// 가짜 부품 찾기: context 가 돌려줄 객체(nullptr 이면 떨어진 부품).
    void* partGet(void* context, const Entity&) { return context; }
    int partAdds = 0, partRemoves = 0;
    void* partAdd(void* context, const Entity&) { ++partAdds; return context; }
    void partRemove(void*, const Entity&) { ++partRemoves; }

    const ScriptApiType TYPES[] = {
        { "vmnat::Obj", "struct", "", uint32_t(sizeof(Obj)), uint32_t(alignof(Obj)), nullptr, nullptr, ScriptApiType::VALUE | ScriptApiType::DEFAULT },
    };
    const ScriptApiField FIELDS[] = {
        { "vmnat::Obj", "a", "int32_t", &fieldA },
        { "vmnat::Obj", "next", "Obj *", &fieldNext },
    };
    const ScriptApiFunction FUNCTIONS[] = {
        { "", "vmnat::addI", "int32_t (int32_t, int32_t)", scriptapi::Thunk<&addI>::get(), 0 },
        { "", "vmnat::scale3", "vec3 (const vec3 &, float)", scriptapi::Thunk<&scale3>::get(), 0 },
        { "", "vmnat::cat", "String (const String &, StringView)", scriptapi::Thunk<&cat>::get(), 0 },
        { "", "vmnat::bump", "void (int32_t &)", scriptapi::Thunk<&bump>::get(), 0 },
        { "vmnat::Obj", "get", "int32_t () const", scriptapi::Thunk<&Obj::get>::get(), 0 },
        { "vmnat::Obj", "add", "void (int32_t)", scriptapi::Thunk<&Obj::add>::get(), 0 },
        { "vmnat::Obj", "ref", "int32_t &()", scriptapi::Thunk<&Obj::ref>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "vmnat", TYPES, 1, FIELDS, 2, FUNCTIONS, 7 };
    /// 크기가 다른 같은 이름 타입(엔진 판이 바뀐 꼴).
    const ScriptApiType TYPES_RESIZED[] = {
        { "vmnat::Obj", "struct", "", uint32_t(sizeof(Obj) + 8), uint32_t(alignof(Obj)), nullptr, nullptr, ScriptApiType::VALUE },
    };
    const ScriptApiModule MODULE_RESIZED = { "vmnat", TYPES_RESIZED, 1, FIELDS, 2, FUNCTIONS, 7 };
    const ScriptApiModule MODULE_NO_FUNCTIONS = { "vmnat", TYPES, 1, FIELDS, 2, FUNCTIONS, 0 };
}

static void testNative() {
    using namespace vmnat;
    const StringView mod("vmnat");
    B b;
    const uint32_t file = b.file("native.yrs");
    const uint16_t objType = b.apiType(mod, TYPES[0]);
    CHECK(objType == B::BUILTIN_COUNT);
    CHECK(b.apiType(mod, TYPES[0]) == objType);   // 같은 것은 한 번
    const uint32_t nAdd = b.native(mod, FUNCTIONS[0], 2, B::I32, false, nullptr, 0);
    const uint32_t nScale = b.native(mod, FUNCTIONS[1], 3, B::VEC3, false, nullptr, 0);
    const uint16_t ss = uint16_t((sizeof(String) + 7) / 8);
    ScriptField catArgs[2];
    catArgs[0].offset = 0;
    catArgs[0].type = B::STRING;
    catArgs[1].offset = ss;
    catArgs[1].type = B::STRING;
    const uint32_t nCat = b.native(mod, FUNCTIONS[2], uint16_t(2 * ss), B::STRING, false, catArgs, 2);
    const uint32_t nBump = b.native(mod, FUNCTIONS[3], 1, B::VOID, false, nullptr, 0);
    const uint32_t nGet = b.native(mod, FUNCTIONS[4], 1, B::I32, false, nullptr, 0);
    const uint32_t nAddM = b.native(mod, FUNCTIONS[5], 2, B::VOID, false, nullptr, 0);
    const uint32_t nRef = b.native(mod, FUNCTIONS[6], 1, B::VOID, true, nullptr, 0);
    const uint32_t fA = b.field(mod, FIELDS[0]);
    const uint32_t fNext = b.field(mod, FIELDS[1]);
    CHECK(b.field(mod, FIELDS[0]) == fA);

    // add(x, y) → addI(x, y)
    const uint32_t add = b.function("add", file, 2, 4, B::I32);
    b.emit(add, Op::MOV, 2, 0, 0, 1);
    b.emit(add, Op::MOV, 3, 1, 0, 1);
    b.emit(add, Op::NCALL, 2, uint16_t(nAdd), 0, 1);
    b.emit(add, Op::RET, 2, 0, 0, 1);
    // scale(v(2칸), k) → scale3(v, k): v 는 칸 2..3, k 칸 4
    // 칸 4..5 = v, 6 = k → 기저 4(짝수)
    const uint32_t scale = b.function("scale", file, 3, 8, B::VEC3);
    b.emit(scale, Op::MOVN, 4, 0, 2, 1);
    b.emit(scale, Op::MOV, 6, 2, 0, 1);
    b.emit(scale, Op::NCALL, 4, uint16_t(nScale), 0, 1);
    b.emit(scale, Op::RET, 4, 0, 0, 1);
    // catK() → String: 상수 둘을 인자 칸에 지어 cat(a, b) — 연결 함수가 둘을 부숨
    const uint32_t kA = b.string("the first long string part");
    const uint32_t kB = b.string("+ and the second long part");
    const uint32_t catK = b.function("catK", file, 0, uint16_t(2 * ss + 4), B::STRING);
    const uint16_t pa = uint16_t(2 * ss), pb = uint16_t(2 * ss + 1);
    b.emit(catK, Op::ADDR, pa, 0, 0, 1);
    b.emitImm(catK, Op::STR_K, pa, kA, 1);
    b.emit(catK, Op::ADDR, pb, ss, 0, 1);
    b.emitImm(catK, Op::STR_K, pb, kB, 2);
    const uint32_t catPc = b.emit(catK, Op::NCALL, 0, uint16_t(nCat), 0, 3);
    b.live(catK, 0, B::STRING, 1, catPc + 1);
    b.live(catK, ss, B::STRING, 3, catPc + 1);
    b.emit(catK, Op::RET, 0, 0, 0, 4);
    // inc(x) → bump(&x), x
    const uint32_t inc = b.function("inc", file, 1, 3, B::I32);
    b.emit(inc, Op::ADDR, 2, 0, 0, 1);
    b.emit(inc, Op::NCALL, 2, uint16_t(nBump), 0, 1);
    b.emit(inc, Op::RET, 0, 0, 0, 1);
    // method(obj*) → obj.add(10); obj.get() + obj.a(칸)
    const uint32_t method = b.function("method", file, 1, 8, B::I32);
    b.emit(method, Op::MOV, 2, 0, 0, 1);
    b.emitImm(method, Op::LOADI, 3, 10, 1);
    b.emit(method, Op::NCALL, 2, uint16_t(nAddM), 0, 1);
    b.emit(method, Op::MOV, 2, 0, 0, 2);
    b.emit(method, Op::NCALL, 2, uint16_t(nGet), 0, 2);
    b.emit(method, Op::NFIELD, 4, 0, uint16_t(fA), 3);
    b.emit(method, Op::LD_32, 5, 4, 0, 3);
    b.emit(method, Op::ADD_I32, 2, 2, 5, 3);
    b.emit(method, Op::RET, 2, 0, 0, 3);
    // viaRef(obj*) → obj.ref() = 9 를 쓰고 읽음
    const uint32_t viaRef = b.function("viaRef", file, 1, 6, B::I32);
    b.emit(viaRef, Op::MOV, 2, 0, 0, 1);
    b.emit(viaRef, Op::NCALL, 2, uint16_t(nRef), 0, 1);
    b.emit(viaRef, Op::PCHECK, 2, 0, 0, 1);
    b.emitImm(viaRef, Op::LOADI, 3, 9, 1);
    b.emit(viaRef, Op::ST_32, 2, 3, 0, 1);
    b.emit(viaRef, Op::LD_32, 4, 2, 0, 1);
    b.emit(viaRef, Op::RET, 4, 0, 0, 1);
    // nextA(obj*) → obj.next->a(포인터 칸 따라감, null 이면 중단 — 그 전에 지은 긴 String 은 파괴 표가 부숨)
    const uint32_t nextA = b.function("nextA", file, 1, uint16_t(4 + ss), B::I32);
    b.emit(nextA, Op::ADDR, 1, 4, 0, 1);
    b.emitImm(nextA, Op::STR_K, 1, kA, 1);
    b.emit(nextA, Op::NFIELD, 2, 0, uint16_t(fNext), 2);
    b.emit(nextA, Op::LDB, 3, 2, uint16_t(sizeof(void*)), 2);
    const uint32_t checkPc = b.emit(nextA, Op::PCHECK, 3, 0, 0, 3);
    b.emit(nextA, Op::NFIELD, 2, 3, uint16_t(fA), 4);
    b.emit(nextA, Op::LD_32, 3, 2, 0, 4);
    const uint32_t destroyPc = b.emit(nextA, Op::VDESTROY, 1, 0, B::STRING, 5);
    b.live(nextA, 4, B::STRING, 2, destroyPc + 1);
    b.emit(nextA, Op::RET, 3, 0, 0, 5);
    (void)checkPc;
    // part(ent*, which) → which ? (PHAS live) : get live.a / dead.a
    Obj partObj;
    partObj.a = 77;
    // 부품 표는 등록표 줄의 칸 주소를 듦(JR5b-2) — 여기서는 지역 칸
    static const ScriptPartGet getFn = &partGet;
    static const ScriptPartAdd addFn = &partAdd;
    static const ScriptPartRemove removeFn = &partRemove;
    void* const liveCtx = &partObj;
    void* const deadCtx = nullptr;
    ScriptPartBind live;
    live.get = &getFn;
    live.add = &addFn;
    live.remove = &removeFn;
    live.context = &liveCtx;
    ScriptPartBind dead = live;
    dead.context = &deadCtx;
    const uint32_t pLive = b.part(mod, "vmnat::Obj", live);
    const uint32_t pDead = b.part(StringView("other"), "vmnat::Obj", dead);
    CHECK(b.part(mod, "vmnat::Obj", live) == pLive);
    const uint32_t has = b.function("has", file, 1, 3, B::U32);
    b.emit(has, Op::PHAS, 1, 0, uint16_t(pLive), 1);
    b.emit(has, Op::PHAS, 2, 0, uint16_t(pDead), 1);
    b.emit(has, Op::ADD_I32, 1, 1, 1, 1);
    b.emit(has, Op::ADD_I32, 1, 1, 2, 1);
    b.emit(has, Op::RET, 1, 0, 0, 1);
    const uint32_t getLive = b.function("getLive", file, 1, 3, B::I32);
    b.emit(getLive, Op::PGET, 1, 0, uint16_t(pLive), 1);
    b.emit(getLive, Op::NFIELD, 2, 1, uint16_t(fA), 1);
    b.emit(getLive, Op::LD_32, 1, 2, 0, 1);
    b.emit(getLive, Op::RET, 1, 0, 0, 1);
    const uint32_t getDead = b.function("getDead", file, 1, 3, B::I32);
    b.emit(getDead, Op::PGET, 1, 0, uint16_t(pDead), 7);
    b.emit(getDead, Op::RET, 1, 0, 0, 7);
    // 붙이기·떼기(JR5b-2), 안 묶인 스크립트 부품 줄(늘 없음), remove 칸이 빈 줄(떼기는 아무것도 안 함)
    static const ScriptPartRemove noRemoveFn = nullptr;
    ScriptPartBind noRemove = live;
    noRemove.remove = &noRemoveFn;
    const uint32_t pNoRemove = b.part(StringView("third"), "vmnat::Obj", noRemove);
    const uint32_t pScript = b.part(StringView(), "Script", ScriptPartBind::unbound());
    const uint32_t attach = b.function("attach", file, 1, 2, B::VOID);
    b.emit(attach, Op::PATTACH, 0, 0, uint16_t(pLive), 8);
    b.emit(attach, Op::PATTACH, 0, 0, uint16_t(pScript), 8);
    b.emit(attach, Op::PREMOVE, 0, 0, uint16_t(pLive), 8);
    b.emit(attach, Op::PREMOVE, 0, 0, uint16_t(pNoRemove), 8);
    b.emit(attach, Op::PREMOVE, 0, 0, uint16_t(pScript), 8);
    b.emit(attach, Op::RET, 0, 0, 0, 8);
    const uint32_t hasScript = b.function("hasScript", file, 1, 2, B::U32);
    b.emit(hasScript, Op::PHAS, 1, 0, uint16_t(pScript), 9);
    b.emit(hasScript, Op::RET, 1, 0, 0, 9);
    const uint32_t getScript = b.function("getScript", file, 1, 3, B::I32);
    b.emit(getScript, Op::PGET, 1, 0, uint16_t(pScript), 10);
    b.emit(getScript, Op::NFIELD, 2, 1, uint16_t(fA), 10);
    b.emit(getScript, Op::LD_32, 1, 2, 0, 10);
    b.emit(getScript, Op::RET, 1, 0, 0, 10);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(16 * 1024);
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);

    CHECK(call2<int32_t>(vm, m, add, uint64_t(uint32_t(-7)), 30) == 23);
    {
        float args[6] = { 1, 2, 3, 0, 0, 0 };
        const float k = 2.5f;
        std::memcpy(&args[4], &k, 4);
        alignas(16) float r[4] = {};
        CHECK(vm.call(m, scale, args, 24, r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(r[0] == 2.5f && r[1] == 5.0f && r[2] == 7.5f);
    }
    {
        ScriptBudget budget;
        alignas(16) unsigned char raw[sizeof(String)];
        CHECK(vm.call(m, catK, nullptr, 0, raw, ScriptLimits{}, &budget) == ScriptStatus::OK);
        String* r = std::launder(reinterpret_cast<String*>(raw));
        CHECK(r->view() == "the first long string part+ and the second long part");
        // 인자 둘은 연결 함수가 부숨 — 셈에 남는 것은 돌려받은 값의 힙뿐
        CHECK(budget.used == int64_t(r->capacity() > 15 ? r->capacity() : 0));
        r->~String();
    }
    CHECK(call1<int32_t>(vm, m, inc, 41) == 42);
    {
        Obj o;
        uint64_t arg = 0;
        Obj* po = &o;
        std::memcpy(&arg, &po, sizeof(po));
        CHECK(call1<int32_t>(vm, m, method, arg) == 30);   // a = 15, get 15 + 칸 15
        CHECK(o.a == 15);
        CHECK(call1<int32_t>(vm, m, viaRef, arg) == 9);
        CHECK(o.a == 9);
        // 포인터 칸: 있으면 따라감
        Obj n;
        n.a = 123;
        o.next = &n;
        CHECK(call1<int32_t>(vm, m, nextA, arg) == 123);
        // null: NULL_ACCESS, 지은 String 은 부서져 셈 0, 보고에 줄
        o.next = nullptr;
        ScriptBudget budget;
        int32_t r = 0;
        g_logLines = 0;
        CHECK(vm.call(m, nextA, &arg, 8, &r, ScriptLimits{}, &budget) == ScriptStatus::NULL_ACCESS);
        CHECK(budget.used == 0);
        CHECK(g_logLines == 1);
        CHECK(contains(vm.lastReport(), "null access"));
        CHECK(contains(vm.lastReport(), "native.yrs:3"));
        CHECK(call1<int32_t>(vm, m, add, 1) == 1);   // 중단 뒤 VM 다시 씀
    }
    {
        uint64_t token = 0, arg = 0;
        uint64_t* pt = &token;
        std::memcpy(&arg, &pt, sizeof(pt));
        CHECK(call1<uint32_t>(vm, m, has, arg) == 2);
        CHECK(call1<int32_t>(vm, m, getLive, arg) == 77);
        int32_t r = 0;
        CHECK(vm.call(m, getDead, &arg, 8, &r, ScriptLimits{}, nullptr) == ScriptStatus::NULL_ACCESS);
        CHECK(contains(vm.lastReport(), "native.yrs:7"));
        // 붙이기·떼기: 묶인 줄은 add·remove 를 부르고, remove 칸이 빈 줄·안 묶인 줄은 아무것도 안 함
        partAdds = 0;
        partRemoves = 0;
        CHECK(vm.call(m, attach, &arg, 8, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(partAdds == 1 && partRemoves == 1);
        // 안 묶인 스크립트 부품 줄: 없음·꺼내면 중단
        CHECK(m.partRefCount() == 4 && m.partRefModule(pScript).empty() && m.partRefName(pScript) == "Script" && m.partRefModule(pLive) == mod);
        CHECK(call1<uint32_t>(vm, m, hasScript, arg) == 0);
        CHECK(vm.call(m, getScript, &arg, 8, &r, ScriptLimits{}, nullptr) == ScriptStatus::NULL_ACCESS);
        CHECK(contains(vm.lastReport(), "native.yrs:10"));
        // 묶으면 그 칸을 읽음 — 덜 채운 묶기는 거부
        ScriptPartBind half = live;
        half.add = nullptr;
        CHECK(!m.bindPart(pScript, half) && !m.bindPart(99, live));
        CHECK(m.bindPart(pScript, live));
        CHECK(call1<uint32_t>(vm, m, hasScript, arg) == 1 && call1<int32_t>(vm, m, getScript, arg) == 77);
        // 칸을 바꾸면(등록표 줄을 그 자리에서 바꾼 것처럼) 다음 부름이 새 것을 봄
        Obj other;
        other.a = 5;
        void* swapped = &other;
        ScriptPartBind moved = live;
        moved.context = &swapped;
        CHECK(m.bindPart(pScript, moved) && call1<int32_t>(vm, m, getScript, arg) == 5);
        swapped = nullptr;
        CHECK(call1<uint32_t>(vm, m, hasScript, arg) == 0);
    }
    setLogSink(prev, prevUser);

    // 검사 거부: 홀수 기저·없는 표 번호·인자 칸이 프레임 밖·비싼 인자 자리가 인자 칸 밖
    {
        // PATTACH·PREMOVE 의 없는 부품 표 번호·프레임 밖 Entity 칸, 묶기 없는 부품 줄
        for (int k = 0; k < 3; ++k) {
            B c;
            const uint32_t pp = c.part(mod, "vmnat::Obj", live);
            const uint32_t f = c.function("pa", 0, 1, 2, B::VOID);
            if (k == 0) { c.emit(f, Op::PATTACH, 0, 0, uint16_t(pp + 1), 1); }
            if (k == 1) { c.emit(f, Op::PREMOVE, 5, 0, uint16_t(pp), 1); }
            if (k == 2) {
                ScriptPartBind none;
                c.part(StringView("x"), "vmnat::Obj", none);
            }
            c.emit(f, Op::RET, 0, 0, 0, 1);
            ScriptModule x;
            String err;
            CHECK(!c.finish(&x, &err));
        }
    }
    {
        B c;
        const uint32_t n = c.native(mod, FUNCTIONS[0], 2, B::I32, false, nullptr, 0);
        const uint32_t f = c.function("odd", 0, 0, 4, B::VOID);
        c.emit(f, Op::NCALL, 1, uint16_t(n), 0, 1);
        c.emit(f, Op::RET, 0, 0, 0, 1);
        ScriptModule x;
        String err;
        CHECK(!c.finish(&x, &err));
    }
    {
        B c;
        const uint32_t f = c.function("missing", 0, 0, 4, B::VOID);
        c.emit(f, Op::NCALL, 0, 0, 0, 1);
        c.emit(f, Op::NFIELD, 0, 1, 0, 1);
        c.emit(f, Op::RET, 0, 0, 0, 1);
        ScriptModule x;
        String err;
        CHECK(!c.finish(&x, &err));
    }
    {
        B c;
        const uint32_t n = c.native(mod, FUNCTIONS[0], 2, B::I32, false, nullptr, 0);
        const uint32_t f = c.function("narrow", 0, 0, 2, B::VOID);
        c.emit(f, Op::NCALL, 2, uint16_t(n), 0, 1);
        c.emit(f, Op::RET, 0, 0, 0, 1);
        ScriptModule x;
        String err;
        CHECK(!c.finish(&x, &err));
    }
    {
        B c;
        ScriptField bad;
        bad.offset = 1;
        bad.type = B::STRING;
        const uint32_t n = c.native(mod, FUNCTIONS[2], 2, B::STRING, false, &bad, 1);
        const uint32_t f = c.function("costlyOut", 0, 0, 8, B::VOID);
        c.emit(f, Op::NCALL, 0, uint16_t(n), 0, 1);
        c.emit(f, Op::RET, 0, 0, 0, 1);
        ScriptModule x;
        String err;
        CHECK(!c.finish(&x, &err));
    }

    // save → load: 이름으로 다시 묶음(부품이 든 모듈은 등록표가 있어야 하므로 따로 — 여기서는 부품 없는 모듈)
    {
        B c;
        const uint32_t cf = c.file("saved.yrs");
        c.apiType(mod, TYPES[0]);
        const uint32_t n = c.native(mod, FUNCTIONS[0], 2, B::I32, false, nullptr, 0);
        const uint32_t fa = c.field(mod, FIELDS[0]);
        const uint32_t f = c.function("addThenA", cf, 2, 6, B::I32);
        c.emit(f, Op::MOV, 2, 0, 0, 1);
        c.emit(f, Op::MOV, 3, 1, 0, 1);
        c.emit(f, Op::NCALL, 2, uint16_t(n), 0, 1);
        c.emit(f, Op::NFIELD, 4, 0, uint16_t(fa), 1);   // 칸 0 은 인자 x 를 포인터로 씀(호출자가 Obj* 를 넘김)
        c.emit(f, Op::LD_32, 5, 4, 0, 1);
        c.emit(f, Op::ADD_I32, 2, 2, 5, 1);
        c.emit(f, Op::RET, 2, 0, 0, 1);
        ScriptModule sm;
        CHECK(build(c, &sm));
        Array<uint8_t> bytes;
        CHECK(sm.save(&bytes));
        const ScriptApiModule* good[] = { &MODULE };
        const ScriptApiModule* resized[] = { &MODULE_RESIZED };
        const ScriptApiModule* noFunctions[] = { &MODULE_NO_FUNCTIONS };
        const ScriptApi api(good, 1, nullptr), apiResized(resized, 1, nullptr), apiNoFunctions(noFunctions, 1, nullptr);
        ScriptModule back;
        CHECK(back.load(bytes.data(), bytes.size(), &api));
        Obj o;
        Obj* po = &o;
        uint64_t args[2] = { 0, 4 };
        std::memcpy(&args[0], &po, sizeof(po));
        int32_t r1 = 0, r2 = 0;
        CHECK(vm.call(sm, f, args, 16, &r1, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(vm.call(back, back.findFunction("addThenA"), args, 16, &r2, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(r1 == r2);
        CHECK(!back.load(bytes.data(), bytes.size(), nullptr));
        CHECK(!back.valid());
        CHECK(!back.load(bytes.data(), bytes.size(), &apiResized));
        CHECK(!back.load(bytes.data(), bytes.size(), &apiNoFunctions));
        // 손으로 만든 네이티브 타입(이름으로 못 묶음)은 save 거부
        B h;
        h.nativeType("hand", sizeof(Tracked), alignof(Tracked), &TRACKED_OPS, nullptr);
        const uint32_t hf = h.function("h", 0, 0, 1, B::VOID);
        h.emit(hf, Op::RET, 0, 0, 0, 1);
        ScriptModule hm;
        CHECK(build(h, &hm));
        Array<uint8_t> hb;
        CHECK(!hm.save(&hb));
    }
}

// ---------------------------------------------------------------- ⑨ (JR5) 부품 기술

namespace vmpart {
    /// 부품 P { int32_t a = 5; String s; } 와 그 초깃값 함수·update(self, dt, e)·onReady(self, e). parts 를 고쳐 거부를 봄.
    struct Built {
        uint32_t init = 0, update = 0, ready = 0, other = 0;
        uint16_t type = 0;
    };
    Built make(B& b) {
        Built r;
        const uint32_t file = b.file("part.yrs");
        const ScriptField pf[] = { { 8, B::STRING } };
        r.type = b.structType("P", 8 + uint32_t(sizeof(String)), 8, pf, 1);
        // P::$init(self): self->a = 5, self->s 빈 글(String 생성)
        r.init = b.function("P::$init", file, 1, 3, B::VOID);
        b.emitImm(r.init, Op::LOADI, 1, 5, 1);
        b.emit(r.init, Op::ST_32, 0, 1, 0, 1);
        b.emit(r.init, Op::PADD, 2, 0, 8, 1);
        b.emit(r.init, Op::VCONSTRUCT, 2, 0, B::STRING, 1);
        b.emit(r.init, Op::RET, 0, 0, 0, 1);
        // P::update(self, dt, e): a += 1
        r.update = b.function("P::update", file, 3, 5, B::VOID);
        b.emit(r.update, Op::LD_32, 3, 0, 0, 2);
        b.emitImm(r.update, Op::LOADI, 4, 1, 2);
        b.emit(r.update, Op::ADD_I32, 3, 3, 4, 2);
        b.emit(r.update, Op::ST_32, 0, 3, 0, 2);
        b.emit(r.update, Op::RET, 0, 0, 0, 2);
        r.ready = b.function("P::onReady", file, 2, 2, B::VOID);
        b.emit(r.ready, Op::RET, 0, 0, 0, 3);
        // 꼴이 다른 함수(인자 하나·값 반환)
        r.other = b.function("other", file, 1, 1, B::I32);
        b.emit(r.other, Op::RET, 0, 0, 0, 4);
        return r;
    }
    ScriptPartInfo info(const Built& r) {
        ScriptPartInfo p;
        p.name = "P";
        p.type = r.type;
        p.size = 8 + uint32_t(sizeof(String));
        p.align = 8;
        p.init = r.init;
        p.update = r.update;
        p.onReady = r.ready;
        p.onReload = r.ready;   // 꼴(self, e)이 같아 같은 함수를 둠(JR5b)
        ScriptPartField a;
        a.name = "a";
        a.oldNames.pushBack(String("alpha"));
        a.offset = 0;
        a.type = B::I32;
        p.fields.pushBack(static_cast<ScriptPartField&&>(a));
        ScriptPartField s;
        s.name = "s";
        s.offset = 8;
        s.type = B::STRING;
        p.fields.pushBack(static_cast<ScriptPartField&&>(s));
        ScriptPartField e;
        e.name = "mode";
        e.kind = ScriptPartField::Kind::ENUM;
        e.offset = 4;
        e.type = B::U8;
        e.enumNames.pushBack(String("X"));
        e.enumValues.pushBack(3);
        p.fields.pushBack(static_cast<ScriptPartField&&>(e));
        return p;
    }
    /// 고친 기술 하나로 지어 finish 가 거부하는지.
    template<class F> bool rejects(F&& mutate) {
        B b;
        const Built r = make(b);
        ScriptPartInfo p = info(r);
        mutate(p, r);
        b.partInfo(static_cast<ScriptPartInfo&&>(p));
        ScriptModule m;
        String err;
        const bool ok = b.finish(&m, &err);
        if (ok) { std::printf("    accepted a bad part info\n"); }
        return !ok && !m.valid() && err.view().contains("bad part info");
    }
}

static void testParts() {
    std::printf("  parts\n");
    using namespace vmpart;
    B b;
    const Built r = make(b);
    b.partInfo(info(r));
    ScriptModule m;
    CHECK(build(b, &m));
    CHECK(m.partCount() == 1);
    if (m.partCount() != 1) { return; }
    CHECK(m.partInfo(0).name.view() == "P" && m.partInfo(0).fields.size() == 3 && m.partInfo(0).onDestroy == ~0u);
    // 값 ops: 0 채운 자리 + 초깃값 함수, update, 힙 셈, 이동, 파괴
    struct alignas(8) Mem {
        int32_t a;
        uint8_t mode;
        String s;
    };
    static_assert(sizeof(Mem) == 8 + sizeof(String), "P 배치");
    alignas(8) unsigned char raw[sizeof(Mem)];
    alignas(8) unsigned char raw2[sizeof(Mem)];
    std::memset(raw, 0, sizeof(raw));
    ScriptVm vm(4096);
    uint64_t self = uint64_t(reinterpret_cast<uintptr_t>(raw));
    CHECK(vm.call(m, r.init, &self, 8, nullptr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    Mem* p = reinterpret_cast<Mem*>(raw);
    CHECK(p->a == 5 && p->s.empty());
    uint64_t args[3] = { self, 0, 0 };
    CHECK(vm.call(m, r.update, args, sizeof(args), nullptr, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(p->a == 6);
    p->s = String("a string that is clearly longer than the small buffer");
    CHECK(m.heapBytes(r.type, raw) == int64_t(p->s.capacity()));
    m.moveConstructValue(r.type, raw2, raw);
    Mem* q = reinterpret_cast<Mem*>(raw2);
    CHECK(q->a == 6 && q->s.size() > 15 && m.heapBytes(r.type, raw) == 0);
    m.destroyValue(r.type, raw);
    m.destroyValue(r.type, raw2);
    m.constructValue(r.type, raw);
    CHECK(reinterpret_cast<Mem*>(raw)->a == 0 && reinterpret_cast<Mem*>(raw)->s.empty());
    m.destroyValue(r.type, raw);

    // 캐시: 기술이 그대로
    Array<uint8_t> bytes;
    CHECK(m.save(&bytes));
    ScriptModule n;
    CHECK(n.load(bytes.data(), bytes.size()));
    CHECK(n.partCount() == 1);
    if (n.partCount() == 1) {
        const ScriptPartInfo& x = m.partInfo(0);
        const ScriptPartInfo& y = n.partInfo(0);
        CHECK(y.name.view() == "P" && y.type == x.type && y.size == x.size && y.align == x.align && y.init == x.init && y.update == x.update &&
              y.onReady == x.onReady && y.onDestroy == ~0u && y.onReload == x.onReload && y.onReload != ~0u && y.fields.size() == 3);
        if (y.fields.size() == 3) {
            CHECK(y.fields[0].name.view() == "a" && y.fields[0].oldNames.size() == 1 && y.fields[0].oldNames[0].view() == "alpha");
            CHECK(y.fields[1].type == B::STRING && y.fields[1].offset == 8 && y.fields[1].kind == ScriptPartField::Kind::VALUE);
            CHECK(y.fields[2].kind == ScriptPartField::Kind::ENUM && y.fields[2].enumNames.size() == 1 && y.fields[2].enumNames[0].view() == "X" &&
                  y.fields[2].enumValues[0] == 3);
        }
    }
    // 깨진 기술 바이트(체크섬 뒤 본문 끝 — 기술 칸)는 체크섬이 막음
    if (bytes.size() > 40) {
        Array<uint8_t> bad = bytes.clone();
        bad[bad.size() - 5] ^= 0x10;
        ScriptModule z;
        CHECK(!z.load(bad.data(), bad.size()));
    }

    // 거부(finish)
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.type = B::I32; }));                        // struct 아님
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.type = 999; }));                           // 없는 타입
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.size += 8; }));                            // 크기 다름
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.align = 4; }));                            // 정렬 다름
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.init = ~0u; }));                           // 초깃값 함수 없음
    CHECK(rejects([](ScriptPartInfo& p, const Built& r) { p.init = r.update; }));                    // 초깃값 꼴(인자 1)
    CHECK(rejects([](ScriptPartInfo& p, const Built& r) { p.update = r.ready; }));                   // update 꼴(인자 3)
    CHECK(rejects([](ScriptPartInfo& p, const Built& r) { p.onReady = r.other; }));                  // 값 반환
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.onDestroy = 77; }));                       // 없는 함수
    CHECK(rejects([](ScriptPartInfo& p, const Built& r) { p.onReload = r.update; }));                // onReload 꼴(인자 2)
    CHECK(rejects([](ScriptPartInfo& p, const Built& r) { p.onReload = r.other; }));                 // onReload 값 반환
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[1].offset = 9; }));                 // 칸이 부품 밖
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[0].type = B::I8; }));               // 장 칸 형식 아님
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[2].type = B::F32; }));              // enum 밑이 정수 아님
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[2].enumValues.pushBack(4); }));     // 이름·값 수 다름
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[0].kind = ScriptPartField::Kind::ENTITY; }));   // Entity 가 엔진 타입 아님
    CHECK(rejects([](ScriptPartInfo& p, const Built&) { p.fields[0].kind = ScriptPartField::Kind(9); }));
}

// ---------------------------------------------------------------- 최적화(spec-57 JO2)

/// 같은 몸을 지어(optimize 를 부르거나 말거나) 결과·단계·중단 보고·파괴 표가 같은지.
static void buildOptimizeCase(bool optimize, ScriptModule* m, uint32_t* sumOut, uint32_t* bombOut) {
    B b;
    const uint32_t file = b.file("opt.yrs");
    // sum(n): 임시에 계산 → MOV 꼴(컴파일러가 짓는 모양), 뒤로 가는 점프 하나.
    const uint32_t sum = b.function("osum", file, 1, 12, B::I32);
    b.emitImm(sum, Op::LOADI, 3, 0, 1);
    b.emit(sum, Op::MOV, 1, 3, 0, 1);
    b.emitImm(sum, Op::LOADI, 4, 0, 2);
    b.emit(sum, Op::MOV, 2, 4, 0, 2);
    const uint32_t top = b.emit(sum, Op::LT_I32, 5, 2, 0, 3);
    b.emit(sum, Op::MOV, 6, 5, 0, 3);
    const uint32_t jf = b.emitImm(sum, Op::JF, 6, 0, 3);
    b.emit(sum, Op::ADD_I32, 7, 1, 2, 4);
    b.emit(sum, Op::MOV, 1, 7, 0, 4);
    b.emitImm(sum, Op::LOADI, 8, 1, 5);
    b.emit(sum, Op::MOV, 9, 8, 0, 5);
    b.emit(sum, Op::ADD_I32, 10, 2, 9, 5);
    b.emit(sum, Op::MOV, 2, 10, 0, 5);
    const uint32_t back = b.emitImm(sum, Op::JMP, 0, 0, 6);
    b.patchJump(sum, back, top);
    const uint32_t end = b.emit(sum, Op::MOV, 11, 1, 0, 7);
    b.emit(sum, Op::RET, 11, 0, 0, 7);
    b.patchJump(sum, jf, end);
    // bomb(): s = s + s 끝없이 + 죽은 임시(지워져 파괴 표 pc 가 당겨짐).
    const uint32_t kSeed = b.string("0123456789abcdef0123");
    const uint32_t bomb = b.function("obomb", file, 0, 12, B::VOID);
    b.emit(bomb, Op::ADDR, 4, 0, 0, 50);                  // 0
    b.emitImm(bomb, Op::STR_K, 4, kSeed, 50);             // 1  s
    b.emitImm(bomb, Op::LOADI, 10, 1, 51);                // 2  죽은 임시(String 칸 밖)
    b.emit(bomb, Op::MOV, 11, 10, 0, 51);                 // 3
    b.emit(bomb, Op::ADDR, 5, 2, 0, 51);                  // 4
    const uint32_t bTop = b.emit(bomb, Op::STR_CAT, 5, 4, 4, 52);   // 5  t = s + s
    b.emit(bomb, Op::VMOVE_ASSIGN, 4, 5, B::STRING, 53);  // 6  s = move(t)
    b.emit(bomb, Op::VDESTROY, 5, 0, B::STRING, 54);      // 7
    const uint32_t bJmp = b.emitImm(bomb, Op::JMP, 0, 0, 55);   // 8
    b.patchJump(bomb, bJmp, bTop);
    b.emit(bomb, Op::VDESTROY, 4, 0, B::STRING, 56);      // 9
    b.emit(bomb, Op::RET, 0, 0, 0, 56);                   // 10
    b.live(bomb, 0, B::STRING, 2, 10);
    b.live(bomb, 2, B::STRING, 6, 8);
    if (optimize) {
        b.optimize(sum);
        b.optimize(bomb);
        b.optimize(99);   // 없는 함수는 그냥 돌아감
    }
    CHECK(build(b, m));
    *sumOut = sum;
    *bombOut = bomb;
}

static void testOptimize() {
    std::printf("  optimize\n");
    ScriptModule plain, opt;
    uint32_t sumP = 0, bombP = 0, sumO = 0, bombO = 0;
    buildOptimizeCase(false, &plain, &sumP, &bombP);
    buildOptimizeCase(true, &opt, &sumO, &bombO);
    Array<uint8_t> bytesP, bytesO;
    CHECK(plain.save(&bytesP) && opt.save(&bytesO));
    CHECK(bytesO.size() + 8 * 8 <= bytesP.size());   // 명령이 줄었음(osum 6 이상·obomb 2 — 명령 하나 8 바이트)
    ScriptVm vm(16 * 1024);
    for (int32_t n = 0; n <= 20; ++n) {
        int32_t rp = -1, ro = -2;
        CHECK(vm.call(plain, sumP, &n, 4, &rp, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        const uint64_t stepsP = vm.lastSteps();
        CHECK(vm.call(opt, sumO, &n, 4, &ro, ScriptLimits{}, nullptr) == ScriptStatus::OK);
        CHECK(rp == n * (n - 1) / 2 && ro == rp);
        CHECK(vm.lastSteps() == stepsP);
    }
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    // 단계 상한: 같은 자리(뒤로 가는 점프 — 줄 6)에서 끊김
    ScriptLimits lim;
    lim.steps = 5;
    int32_t n = 100, r = 0;
    CHECK(vm.call(plain, sumP, &n, 4, &r, lim, nullptr) == ScriptStatus::STEP_LIMIT);
    const String reportP = vm.lastReport().clone();
    CHECK(vm.call(opt, sumO, &n, 4, &r, lim, nullptr) == ScriptStatus::STEP_LIMIT);
    CHECK(contains(reportP, "at osum (opt.yrs:6)"));
    CHECK(vm.lastReport() == reportP.view());
    // 메모리 상한: 당겨진 파괴 표로 산 String 이 모두 부서짐(셈 0)
    for (int k = 0; k < 2; ++k) {
        ScriptBudget budget;
        budget.limit = 4096;
        CHECK(vm.call(k ? opt : plain, k ? bombO : bombP, nullptr, 0, nullptr, ScriptLimits{}, &budget) == ScriptStatus::MEMORY_LIMIT);
        CHECK(budget.used == 0);
        CHECK(contains(vm.lastReport(), "at obomb (opt.yrs:52)"));
    }
    setLogSink(prev, prevUser);
}

/// 루프 빼기(spec-57 JO2b) 꼴 — kind 0: 빼짐(파라미터 포인터 읽기·상수, 칸 다시 씀 → 새 칸), 1: 몸 안 쓰기, 2: 몸 안 부름,
/// 3: 몸 안 값이 0번 도는 루프 뒤에 읽힘. 1~3 은 빼면 결과가 달라지는 꼴.
static void buildHoistCase(int kind, bool optimize, ScriptModule* m, uint32_t* fnOut) {
    B b;
    const uint32_t file = b.file("hoist.yrs");
    // inc(int32& x)
    const uint32_t inc = b.function("hinc", file, 1, 3, B::VOID);
    b.emit(inc, Op::LD_32, 1, 0, 0, 90);
    b.emitImm(inc, Op::LOADI, 2, 1, 90);
    b.emit(inc, Op::ADD_I32, 1, 1, 2, 90);
    b.emit(inc, Op::ST_32, 0, 1, 0, 90);
    b.emit(inc, Op::RET, 0, 0, 0, 90);
    // lsum(int32* p, int32 n) — 칸 0 p, 1 n, 2 acc, 3 i, 4 cond, 5 임시
    const uint32_t f = b.function("lsum", file, 2, 9, B::I32);
    b.emitImm(f, Op::LOADI, 2, 0, 1);
    b.emitImm(f, Op::LOADI, 3, 0, 1);
    const uint32_t top = b.emit(f, Op::LT_I32, 4, 3, 1, 2);
    const uint32_t jf = b.emitImm(f, Op::JF, 4, 0, 2);
    if (kind == 1) { b.emit(f, Op::ST_32, 0, 2, 0, 3); }                     // p[0] = acc
    if (kind == 2) {
        b.emit(f, Op::PADD, 7, 0, 4, 3);
        b.emit(f, Op::CALL, 7, uint16_t(inc), 0, 3);                       // ++p[1]
    }
    if (kind == 3) { b.emitImm(f, Op::LOADI, 2, 7, 3); }                     // acc = 7 (n == 0 이면 0 그대로)
    else {
        b.emit(f, Op::LD_32, 5, 0, kind == 1 ? 0 : 4, 4);                    // p[1](1 은 p[0])
        b.emit(f, Op::ADD_I32, 2, 2, 5, 4);
    }
    b.emitImm(f, Op::LOADI, 5, 1, 5);
    b.emit(f, Op::ADD_I32, 3, 3, 5, 5);
    const uint32_t back = b.emitImm(f, Op::JMP, 0, 0, 6);
    b.patchJump(f, back, top);
    const uint32_t end = b.emit(f, Op::RET, 2, 0, 0, 7);
    b.patchJump(f, jf, end);
    if (optimize) { b.optimize(f); }
    CHECK(build(b, m));
    *fnOut = f;
}

static bool hasOps(const Array<uint8_t>& bytes, const ScriptOp* ops, uint32_t count) {
    uint8_t pat[64];
    for (uint32_t i = 0; i < count; i++) {
        const uint16_t v[4] = { ops[i].op, ops[i].a, ops[i].b, ops[i].c };
        for (uint32_t k = 0; k < 4; k++) {
            pat[i * 8 + k * 2] = uint8_t(v[k]);
            pat[i * 8 + k * 2 + 1] = uint8_t(v[k] >> 8);
        }
    }
    const size_t len = size_t(count) * 8;
    for (size_t at = 0; at + len <= bytes.size(); at++) {
        if (std::memcmp(bytes.data() + at, pat, len) == 0) { return true; }
    }
    return false;
}

static void testHoist() {
    std::printf("  hoist\n");
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    ScriptVm vm(16 * 1024);
    for (int kind = 0; kind < 4; ++kind) {
        ScriptModule plain, opt;
        uint32_t fp = 0, fo = 0;
        buildHoistCase(kind, false, &plain, &fp);
        buildHoistCase(kind, true, &opt, &fo);
        if (kind == 0) {
            // 루프 앞: LD_32 5 ← p[1], 그다음 머리. JO3 부터 i += 1 이 ADDI_I32 3 3 1 로 합쳐져 칸 5 를 몸에서 한 번만 써서 이름을
            // 안 바꿈(JO2b 는 새 칸 9), 머리 LT + JF 는 JLE_I32 1 3
            Array<uint8_t> bytes;
            CHECK(opt.save(&bytes));
            ScriptOp want[2];
            want[0].op = uint16_t(Op::LD_32); want[0].a = 5; want[0].b = 0; want[0].c = 4;
            want[1].op = uint16_t(Op::JLE_I32); want[1].a = 1; want[1].b = 3; want[1].c = 3;
            CHECK(hasOps(bytes, want, 2));
            ScriptOp inc;
            inc.op = uint16_t(Op::ADDI_I32); inc.a = 3; inc.b = 3; inc.c = 1;
            CHECK(hasOps(bytes, &inc, 1));
        }
        for (int32_t n = 0; n <= 12; ++n) {
            int32_t cellsP[2] = { 3, 5 }, cellsO[2] = { 3, 5 };
            uint64_t argsP[2] = {}, argsO[2] = {};
            int32_t* pp = cellsP;
            int32_t* po = cellsO;
            std::memcpy(&argsP[0], &pp, sizeof(pp));
            std::memcpy(&argsO[0], &po, sizeof(po));
            argsP[1] = uint32_t(n);
            argsO[1] = uint32_t(n);
            int32_t rp = -1, ro = -2;
            CHECK(vm.call(plain, fp, argsP, 16, &rp, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            const uint64_t stepsP = vm.lastSteps();
            CHECK(vm.call(opt, fo, argsO, 16, &ro, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(ro == rp && vm.lastSteps() == stepsP);
            CHECK(cellsO[0] == cellsP[0] && cellsO[1] == cellsP[1]);
            if (kind == 0) { CHECK(rp == 5 * n); }
            if (kind == 3) { CHECK(rp == (n ? 7 : 0)); }
        }
        // 단계 상한: 같은 자리(뒤로 가는 점프 줄 6, 부름 꼴은 부름 줄 3)·같은 보고
        int32_t cells[2] = { 3, 5 };
        int32_t* pc = cells;
        uint64_t args[2] = {};
        std::memcpy(&args[0], &pc, sizeof(pc));
        args[1] = 100;
        ScriptLimits lim;
        lim.steps = 4;
        int32_t r = 0;
        CHECK(vm.call(plain, fp, args, 16, &r, lim, nullptr) == ScriptStatus::STEP_LIMIT);
        const String reportP = vm.lastReport().clone();
        cells[0] = 3;
        cells[1] = 5;
        CHECK(vm.call(opt, fo, args, 16, &r, lim, nullptr) == ScriptStatus::STEP_LIMIT);
        CHECK(contains(reportP, kind == 2 ? "at lsum (hoist.yrs:3)" : "at lsum (hoist.yrs:6)"));   // 2 는 부름도 단계
        CHECK(vm.lastReport() == reportP.view());
    }
    setLogSink(prev, prevUser);
}

/// 칸 막기 좁히기(spec-57 JO2c) 꼴. kind 0: 칸에 쓴 값을 ADDR+LD 로 읽음(쓰기가 살아야 함), 1: 포인터를 MOV 로 넘겨 읽음(막아야 함),
/// 2: 포인터가 덩이를 넘어 읽힘(막아야 함). 셋 다 (n + n) + n 을 돌려줌.
static void buildPinCase(int kind, bool optimize, ScriptModule* m, uint32_t* fnOut) {
    B b;
    const uint32_t file = b.file("pin.yrs");
    const uint32_t f = b.function("pin", file, 1, 8, B::I32);
    b.emit(f, Op::ADD_I32, 2, 0, 0, 1);              // s2 = n + n
    b.emit(f, Op::ADDR, 3, 2, 0, 2);                 // p = &s2
    uint16_t ptr = 3;
    if (kind == 1) {
        b.emit(f, Op::MOV, 5, 3, 0, 2);
        ptr = 5;
    }
    if (kind == 2) {
        b.emit(f, Op::LT_I32, 6, 0, 0, 2);           // 거짓
        const uint32_t jf = b.emitImm(f, Op::JF, 6, 0, 2);
        b.patchJump(f, jf, jf + 1);                   // 다음 명령이 도착 자리 — 덩이가 끊김
    }
    b.emit(f, Op::LD_32, 4, ptr, 0, 3);
    b.emit(f, Op::ADD_I32, 4, 4, 0, 3);
    b.emit(f, Op::RET, 4, 0, 0, 3);
    if (optimize) { b.optimize(f); }
    CHECK(build(b, m));
    *fnOut = f;
}

/// 파괴 표 칸 S(String)를 앞에선 bool 임시로 씀 — 구간 밖이라 MOV 사슬이 지워져야 하고, 구간 안 루프에서 끊겨도 String 이 부서짐.
static uint32_t buildRangeCase(bool optimize, ScriptModule* m, uint32_t* fnOut) {
    B b;
    const uint32_t file = b.file("pin.yrs");
    const uint16_t S = 2;
    const uint16_t ss = uint16_t((sizeof(String) + 7) / 8);
    const uint16_t i = uint16_t(S + ss), t1 = uint16_t(i + 1), t2 = uint16_t(i + 2), p = uint16_t(i + 3);
    const uint32_t kStr = b.string("a string long enough to leave the small string buffer for sure");
    const uint32_t f = b.function("lstr", file, 1, uint16_t(i + 4), B::I32);
    b.emitImm(f, Op::LOADI, t1, 1, 1);                // 0
    b.emit(f, Op::NOT_B, t2, t1, 0, 1);               // 1
    b.emit(f, Op::MOV, S, t2, 0, 1);                  // 2  bool 임시가 String 칸에
    b.emit(f, Op::MOV, uint16_t(S + 1), S, 0, 1);     // 3
    const uint32_t jt = b.emitImm(f, Op::JT, uint16_t(S + 1), 0, 1);   // 4
    b.patchJump(f, jt, jt + 1);
    b.emit(f, Op::ADDR, p, S, 0, 2);                  // 5
    b.emitImm(f, Op::STR_K, p, kStr, 2);              // 6
    b.emitImm(f, Op::LOADI, i, 0, 3);                 // 7
    const uint32_t top = b.emit(f, Op::LT_I32, t1, i, 0, 4);   // 8
    const uint32_t jf = b.emitImm(f, Op::JF, t1, 0, 4);       // 9
    b.emitImm(f, Op::LOADI, t2, 1, 5);                // 10
    b.emit(f, Op::ADD_I32, i, i, t2, 5);              // 11
    const uint32_t back = b.emitImm(f, Op::JMP, 0, 0, 5);      // 12
    b.patchJump(f, back, top);
    const uint32_t end = b.emit(f, Op::ADDR, p, S, 0, 6);      // 13
    b.patchJump(f, jf, end);
    b.emit(f, Op::VDESTROY, p, 0, B::STRING, 6);      // 14
    b.emit(f, Op::RET, i, 0, 0, 6);                   // 15
    b.live(f, S, B::STRING, 7, 15);
    if (optimize) { b.optimize(f); }
    CHECK(build(b, m));
    *fnOut = f;
    return S;
}

static void testPinRanges() {
    std::printf("  pin ranges\n");
    ScriptVm vm(16 * 1024);
    for (int kind = 0; kind < 3; ++kind) {
        ScriptModule plain, opt;
        uint32_t fp = 0, fo = 0;
        buildPinCase(kind, false, &plain, &fp);
        buildPinCase(kind, true, &opt, &fo);
        for (int32_t n = -3; n <= 3; ++n) {
            int32_t rp = -1, ro = -2;
            CHECK(vm.call(plain, fp, &n, 4, &rp, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(vm.call(opt, fo, &n, 4, &ro, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(rp == 3 * n && ro == rp);
        }
    }
    ScriptModule plain, opt;
    uint32_t fp = 0, fo = 0;
    const uint16_t S = uint16_t(buildRangeCase(false, &plain, &fp));
    buildRangeCase(true, &opt, &fo);
    // 구간 밖 사슬: NOT_B 가 바로 S + 1 에 쓰고 JT 가 읽음
    Array<uint8_t> bytes;
    CHECK(opt.save(&bytes));
    ScriptOp want[2];
    want[0].op = uint16_t(Op::NOT_B);
    want[0].a = uint16_t(S + 1);
    want[0].b = uint16_t(S + uint16_t((sizeof(String) + 7) / 8) + 1);
    want[1].op = uint16_t(Op::JT);
    want[1].a = uint16_t(S + 1);
    CHECK(hasOps(bytes, want, 2));
    for (int32_t n = 0; n <= 8; ++n) {
        int32_t rp = -1, ro = -2;
        ScriptBudget bp, bo;
        CHECK(vm.call(plain, fp, &n, 4, &rp, ScriptLimits{}, &bp) == ScriptStatus::OK);
        const uint64_t stepsP = vm.lastSteps();
        CHECK(vm.call(opt, fo, &n, 4, &ro, ScriptLimits{}, &bo) == ScriptStatus::OK);
        CHECK(rp == n && ro == rp && vm.lastSteps() == stepsP);
        CHECK(bp.used == 0 && bo.used == 0);
    }
    // 구간 안 루프에서 단계 상한 — String 이 부서지고(셈 0) 보고가 같음
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    ScriptLimits lim;
    lim.steps = 3;
    int32_t n = 100, r = 0;
    ScriptBudget bp, bo;
    CHECK(vm.call(plain, fp, &n, 4, &r, lim, &bp) == ScriptStatus::STEP_LIMIT);
    const String reportP = vm.lastReport().clone();
    CHECK(vm.call(opt, fo, &n, 4, &r, lim, &bo) == ScriptStatus::STEP_LIMIT);
    CHECK(bp.used == 0 && bo.used == 0);
    CHECK(contains(reportP, "at lstr (pin.yrs:5)"));
    CHECK(vm.lastReport() == reportP.view());
    setLogSink(prev, prevUser);
}

// ---------------------------------------------------------------- 합친 명령(spec-57 JO3)

/// (x, y) → 점프했으면 1 아니면 0. op 이 즉치 꼴이면 y 대신 imm.
static uint32_t fusedJumpFn(B& b, uint32_t file, Op op, bool immForm, int16_t imm) {
    const uint32_t f = b.function("fj", file, 2, 3, B::I32);
    b.emit(f, op, 0, immForm ? uint16_t(imm) : 1, 2, 1);   // 맞으면 LOADI 2 1 로
    b.emitImm(f, Op::LOADI, 2, 0, 2);
    b.emit(f, Op::RET, 2, 0, 0, 2);
    b.emitImm(f, Op::LOADI, 2, 1, 3);
    b.emit(f, Op::RET, 2, 0, 0, 3);
    return f;
}

static void testFusedOps() {
    std::printf("  fused ops\n");
    const Op regOps[4] = { Op::JLT_I32, Op::JLE_I32, Op::JEQ_I32, Op::JNE_I32 };
    const Op immOps[6] = { Op::JLTI_I32, Op::JLEI_I32, Op::JGTI_I32, Op::JGEI_I32, Op::JEQI_I32, Op::JNEI_I32 };
    const int16_t imms[] = { -32768, -32767, -2, -1, 0, 1, 2, 7, 32766, 32767 };
    const int nImm = int(sizeof(imms) / sizeof(imms[0]));
    const int32_t xs[] = { INT32_MIN, INT32_MIN + 1, -32769, -32768, -32767, -2, -1, 0, 1, 2, 7, 32766, 32767, 32768, INT32_MAX - 1, INT32_MAX };
    const int nX = int(sizeof(xs) / sizeof(xs[0]));
    B b;
    const uint32_t file = b.file("fused.yrs");
    uint32_t regF[4], immF[6][16], addF[16];
    for (int o = 0; o < 4; ++o) { regF[o] = fusedJumpFn(b, file, regOps[o], false, 0); }
    for (int o = 0; o < 6; ++o) {
        for (int k = 0; k < nImm; ++k) { immF[o][k] = fusedJumpFn(b, file, immOps[o], true, imms[k]); }
    }
    for (int k = 0; k < nImm; ++k) {
        addF[k] = b.function("addi", file, 1, 2, B::I32);
        b.emit(addF[k], Op::ADDI_I32, 1, 0, uint16_t(imms[k]), 1);
        b.emit(addF[k], Op::RET, 1, 0, 0, 1);
    }
    // 뒤로 가는 합친 점프: i = 0; do { i += 1 } while (i < 100) — 단계 99
    const uint32_t loop = b.function("floop", file, 0, 2, B::I32);
    b.emitImm(loop, Op::LOADI, 0, 0, 10);
    const uint32_t top = b.emit(loop, Op::ADDI_I32, 0, 0, 1, 11);
    const uint32_t back = b.emit(loop, Op::JLTI_I32, 0, 100, 0, 12);
    b.patchJump(loop, back, top);
    b.emit(loop, Op::RET, 0, 0, 0, 13);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);
    for (int i = 0; i < nX; ++i) {
        for (int j = 0; j < nX; ++j) {
            const int32_t x = xs[i], y = xs[j];
            const bool want[4] = { x < y, x <= y, x == y, x != y };
            for (int o = 0; o < 4; ++o) {
                uint64_t args[2] = { uint32_t(x), uint32_t(y) };
                int32_t r = -1;
                CHECK(vm.call(m, regF[o], args, 16, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
                CHECK(r == (want[o] ? 1 : 0));
            }
        }
        for (int k = 0; k < nImm; ++k) {
            const int32_t x = xs[i], y = imms[k];
            const bool want[6] = { x < y, x <= y, x > y, x >= y, x == y, x != y };
            for (int o = 0; o < 6; ++o) {
                uint64_t args[2] = { uint32_t(x), 0x5555 };
                int32_t r = -1;
                CHECK(vm.call(m, immF[o][k], args, 16, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
                CHECK(r == (want[o] ? 1 : 0));
            }
            uint64_t arg = uint32_t(x);
            uint32_t r = 0;
            CHECK(vm.call(m, addF[k], &arg, 8, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(r == uint32_t(x) + uint32_t(int32_t(y)));
        }
    }
    int32_t r = 0;
    CHECK(vm.call(m, loop, nullptr, 0, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK);
    CHECK(r == 100 && vm.lastSteps() == 99);
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    ScriptLimits lim;
    lim.steps = 10;
    CHECK(vm.call(m, loop, nullptr, 0, &r, lim, nullptr) == ScriptStatus::STEP_LIMIT);
    CHECK(vm.lastSteps() == 11);
    CHECK(contains(vm.lastReport(), "at floop (fused.yrs:12)"));
    setLogSink(prev, prevUser);
    // 검사 거부: 프레임 밖 칸·범위 밖 점프
    for (int bad = 0; bad < 4; ++bad) {
        B bb;
        const uint32_t fb = bb.function("bad", bb.file("bad.yrs"), 0, 2, B::VOID);
        if (bad == 0) { bb.emit(fb, Op::JLT_I32, 0, 2, 0, 1); }        // b 가 프레임 밖
        if (bad == 1) { bb.emit(fb, Op::JGEI_I32, 2, 0, 0, 1); }       // a 가 프레임 밖
        if (bad == 2) { bb.emit(fb, Op::JNE_I32, 0, 1, 5, 1); }        // 점프가 끝 밖
        if (bad == 3) { bb.emit(fb, Op::ADDI_I32, 2, 0, 1, 1); }       // a 가 프레임 밖
        bb.emit(fb, Op::RET, 0, 0, 0, 1);
        ScriptModule mb;
        String err;
        CHECK(!bb.finish(&mb, &err));
        CHECK(contains(err, "bad operands"));
    }
}

/// 합치기 꼴: f(n) = (n < 2 ? 10 : 20) + (n - 3) + 1. live 면 비교 결과가 뒤에서 읽혀 합치면 안 됨(결과에 bool 을 더함).
static void buildFuseCase(bool live, bool optimize, ScriptModule* m, uint32_t* fnOut) {
    B b;
    const uint32_t file = b.file("fuse.yrs");
    const uint32_t f = b.function("fz", file, 1, 8, B::I32);
    b.emitImm(f, Op::LOADI, 1, 2, 1);
    b.emit(f, Op::LT_I32, 2, 0, 1, 1);
    const uint32_t jf = b.emitImm(f, Op::JF, 2, 0, 1);
    b.emitImm(f, Op::LOADI, 3, 10, 2);
    const uint32_t jmp = b.emitImm(f, Op::JMP, 0, 0, 2);
    const uint32_t other = b.emitImm(f, Op::LOADI, 3, 20, 3);
    b.patchJump(f, jf, other);
    const uint32_t join = b.emitImm(f, Op::LOADI, 4, 3, 4);
    b.patchJump(f, jmp, join);
    b.emit(f, Op::SUB_I32, 5, 0, 4, 4);          // n - 3
    b.emit(f, Op::ADD_I32, 3, 3, 5, 4);
    b.emitImm(f, Op::LOADI, 6, 1, 5);
    b.emit(f, Op::ADD_I32, 3, 6, 3, 5);          // 1 + …(k 가 왼쪽)
    if (live) { b.emit(f, Op::ADD_I32, 3, 3, 2, 6); }   // + (n < 2)
    b.emit(f, Op::RET, 3, 0, 0, 6);
    if (optimize) { b.optimize(f); }
    CHECK(build(b, m));
    *fnOut = f;
}

static void testFuse() {
    std::printf("  fuse\n");
    ScriptVm vm(4096);
    for (int live = 0; live < 2; ++live) {
        ScriptModule plain, opt;
        uint32_t fp = 0, fo = 0;
        buildFuseCase(live != 0, false, &plain, &fp);
        buildFuseCase(live != 0, true, &opt, &fo);
        Array<uint8_t> bytes;
        CHECK(opt.save(&bytes));
        ScriptOp j;
        j.op = uint16_t(Op::JGEI_I32);
        j.a = 0;
        j.b = 2;
        j.c = 2;   // LOADI 3 10; JMP 를 건너
        ScriptOp sub;
        sub.op = uint16_t(Op::ADDI_I32);
        sub.a = 5;
        sub.b = 0;
        sub.c = uint16_t(int16_t(-3));
        ScriptOp inc;
        inc.op = uint16_t(Op::ADDI_I32);
        inc.a = 3;
        inc.b = 3;
        inc.c = 1;
        CHECK(hasOps(bytes, &j, 1) == (live == 0));
        CHECK(hasOps(bytes, &sub, 1));
        CHECK(hasOps(bytes, &inc, 1));
        for (int32_t n = -5; n <= 5; ++n) {
            int32_t rp = -1, ro = -2;
            CHECK(vm.call(plain, fp, &n, 4, &rp, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(vm.call(opt, fo, &n, 4, &ro, ScriptLimits{}, nullptr) == ScriptStatus::OK);
            CHECK(rp == (n < 2 ? 10 : 20) + (n - 3) + 1 + (live && n < 2 ? 1 : 0));
            CHECK(ro == rp);
        }
    }
}

// ---------------------------------------------------------------- callEach(spec-57 JO4b)

struct EachState {
    ScriptVm* vm = nullptr;
    const ScriptModule* m = nullptr;
    uint32_t sum = 0;
    int idx = 0;
    int count = 0;
    int32_t ns[6] = {};
    int32_t rec[6] = {};
    int nextCalls = 0;
    int nested = 0;
    bool busyInNext = false;
};
static bool eachNext(void* user, uint64_t* args, uint32_t* argBytes) {
    EachState& st = *static_cast<EachState*>(user);
    st.nextCalls++;
    st.busyInNext = st.busyInNext || st.vm->busy();
    // next 안에서 다른 부름(앞 부름의 뒤처리 자리 — 해석 런타임의 onDestroy 훅)
    int32_t n = 10, r = 0;
    if (st.vm->call(*st.m, st.sum, &n, 4, &r, ScriptLimits{}, nullptr) == ScriptStatus::OK && r == 55) { st.nested++; }
    if (st.idx >= st.count) { return false; }
    const int k = st.idx++;
    args[0] = 0;
    void* p = &st.rec[k];
    std::memcpy(&args[0], &p, sizeof(p));
    args[1] = uint32_t(st.ns[k]);
    *argBytes = 16;
    return true;
}

static void testCallEach() {
    std::printf("  callEach\n");
    B b;
    const uint32_t file = b.file("each.yrs");
    const uint16_t T = b.nativeType("Tracked", sizeof(Tracked), alignof(Tracked), &TRACKED_OPS, nullptr);
    // work(p, n): Tracked 하나 쥐고 i 를 n 까지 세며(뒤로 가는 점프 n - 1 번), *p = n.
    const uint32_t work = b.function("work", file, 2, 6, B::VOID);
    b.emit(work, Op::ADDR, 4, 2, 0, 1);                   // 0
    b.emit(work, Op::VCONSTRUCT, 4, 0, T, 1);             // 1
    b.emitImm(work, Op::LOADI, 5, 0, 2);                  // 2
    const uint32_t top = b.emit(work, Op::ADDI_I32, 5, 5, 1, 3);   // 3
    const uint32_t back = b.emit(work, Op::JLT_I32, 5, 1, 0, 4);   // 4
    b.patchJump(work, back, top);
    b.emit(work, Op::ST_32, 0, 1, 0, 5);                  // 5
    b.emit(work, Op::VDESTROY, 4, 0, T, 6);               // 6
    b.emit(work, Op::RET, 0, 0, 0, 6);                    // 7
    b.live(work, 2, T, 2, 6);
    const uint32_t sum = sumFn(b, file);
    const uint32_t ret = b.function("ret", file, 0, 1, B::I32);
    b.emit(ret, Op::RET, 0, 0, 0, 9);
    ScriptModule m;
    CHECK(build(b, &m));
    ScriptVm vm(4096);
    void* prevUser = nullptr;
    const LogSink prev = setLogSink(quietSink, nullptr, &prevUser);
    ScriptLimits lim;
    lim.steps = 5;

    // 다섯 부름 각 단계 2 — 합은 상한을 넘지만 부름마다 새로 셈
    EachState a;
    a.vm = &vm;
    a.m = &m;
    a.sum = sum;
    a.count = 5;
    for (int k = 0; k < 5; ++k) { a.ns[k] = 3; }
    resetEvents();
    CHECK(vm.callEach(m, work, eachNext, &a, lim, nullptr) == ScriptStatus::OK);
    CHECK(a.nextCalls == 6 && a.nested == 6 && !a.busyInNext && !vm.busy());
    for (int k = 0; k < 5; ++k) { CHECK(a.rec[k] == 3); }
    CHECK(g_live == 0 && g_nextId == 6);
    // (lastSteps 는 마지막 next 안의 sum 부름 것 — 부름마다 새로 셈)

    // 가운데(셋째) 부름이 상한에 걸림: 그 부름만 풀리고(보고·파괴) 돌아옴, 다시 부르면 넷째부터 이어 감
    EachState c;
    c.vm = &vm;
    c.m = &m;
    c.sum = sum;
    c.count = 5;
    const int32_t ns[5] = { 3, 4, 100, 2, 5 };
    for (int k = 0; k < 5; ++k) { c.ns[k] = ns[k]; }
    resetEvents();
    CHECK(vm.callEach(m, work, eachNext, &c, lim, nullptr) == ScriptStatus::STEP_LIMIT);
    CHECK(c.idx == 3 && c.rec[0] == 3 && c.rec[1] == 4 && c.rec[2] == 0);
    CHECK(vm.lastSteps() == 6);
    CHECK(contains(vm.lastReport(), "step limit") && contains(vm.lastReport(), "at work (each.yrs:4)"));
    CHECK(g_live == 0 && g_nextId == 4);
    CHECK(!vm.busy());
    CHECK(vm.callEach(m, work, eachNext, &c, lim, nullptr) == ScriptStatus::OK);
    CHECK(c.rec[3] == 2 && c.rec[4] == 5 && c.idx == 5);
    CHECK(g_live == 0 && g_nextId == 6);

    // 빈 차례·반환값 있는 함수·부름 중
    EachState e;
    e.vm = &vm;
    e.m = &m;
    e.sum = sum;
    CHECK(vm.callEach(m, work, eachNext, &e, lim, nullptr) == ScriptStatus::OK && e.nextCalls == 1);
    CHECK(vm.callEach(m, ret, eachNext, &e, lim, nullptr) == ScriptStatus::BAD_CALL);
    CHECK(vm.callEach(m, work, nullptr, &e, lim, nullptr) == ScriptStatus::BAD_CALL);
    setLogSink(prev, prevUser);
}

int main() {
    std::printf("unit/scriptvm\n");
    testIntSemantics();
    testFloatSemantics();
    testVectors();
    testFlow();
    testValueSemantics();
    testStrings();
    testLimits();
    testBreak();
    testValidation();
    testQuatDivs();
    testSaveLoad();
    testNative();
    testParts();
    testOptimize();
    testHoist();
    testPinRanges();
    testFusedOps();
    testFuse();
    testCallEach();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
