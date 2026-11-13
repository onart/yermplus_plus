// 텐서(spec-13 A1) CPU 단위 시험과 기준선 측정. tests/unit/tensor/build.bat 이 MSVC 로 직접 빌드합니다(엔진 타겟과 따로).
//   check: 단계(스칼라·SSE2·AVX2, 그리고 SSE2 표로 가는 SSE3·AVX)마다 원소별 연산을 단계 식대로 계산한 기준과 비트 대조,
//          리덕션은 단계의 누산 꼴(누산기 넷 × 칸 수, 덩어리 4096)을 그대로 흉내 낸 기준과 비트 대조, 축 리덕션 모든 축,
//          꼬리 길이 0 ~ 40, 비정렬 뷰, 제자리, 결정성, 단계 사이 차(허용 차 안인지), 모양 불일치·겹침·빈 텐서 알림.
//   bench: 원소별·리덕션 GB/s 를 같은 크기 memcpy 대비로, 단계별, 크기 4K ~ 64M 원소.
// 알림(YR_DEBUG_ALERT)은 디버그 빌드에서 __debugbreak 이므로, 벡터 예외 처리기가 세고 다음 명령으로 넘깁니다.
// Context::hardware 는 이 파일이 정의합니다(yr_app.cpp 를 링크하지 않음). 단계를 바꿔 가며 같은 연산을 부릅니다.
// 돌연변이 시험은 YR_MUT 갈래를 src 사본에 넣어 같은 시험으로 돌립니다(build.bat mut).

#include "../../../src/math/yr_tensor.h"
#include "../../../src/core/yr_app.h"

#if defined(_WIN32)
#   define NOMINMAX
#   include <Windows.h>
#endif

#include <thread>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

using namespace yr;

// 기준식의 a * b + c 는 곱한 뒤 더하기입니다 — clang(NDK)은 기본으로 FMA 로 합치므로 엔진(yr_tensor.cpp)처럼 끕니다.
#if defined(__clang__)
#   pragma clang fp contract(off)
#endif

// ---------------------------------------------------------------- 시험 틀

static HardwareInfo g_hw;
const HardwareInfo& Context::hardware = g_hw;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d [%s]: %s\n", __FILE__, __LINE__, g_stageName, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static volatile long g_alerts = 0;
#if defined(_WIN32)
static LONG CALLBACK onBreak(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT) {
        ++g_alerts;
        e->ContextRecord->Rip += 1;   // int3 한 바이트를 건너뜀
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif
// ARM(NDK clang)의 알림은 __builtin_trap(돌아오지 않음)이라 세고 넘길 수 없습니다 — 알림 시험은 Windows 에서만 돌고(단계와 무관한 앞면 검사),
// ARM 에서 뜻밖의 알림은 SIGTRAP 으로 죽어 실패로 드러납니다.
#define EXPECT_ALERTS(n, ...) do { const long before_ = g_alerts; __VA_ARGS__; CHECK(g_alerts - before_ == (n)); } while (0)

static const char* g_stageName = "-";

struct Stage {
    SimdLevel level;
    const char* name;
    int width;      // 칸 수(스칼라 1)
    bool fused;     // fma·axpy·lerp·dot 이 FMA 인지
};

static uint32_t g_rng = 0x12345678u;
static float rnd() {   // [-1, 1)
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return float(g_rng >> 8) / float(1u << 23) - 1.0f;
}
static float rndNonZero() {   // ±[0.5, 1.5)
    const float u = rnd();
    return (u < 0 ? -1.0f : 1.0f) * (0.5f + std::fabs(u));
}

/// 64 바이트 정렬 버퍼(시험용). off 칸만큼 밀린 자리를 돌려줍니다.
struct Buf {
    float* base = nullptr;
    size_t n = 0;
    explicit Buf(size_t count) : n(count + 32) { base = static_cast<float*>(::operator new(n * sizeof(float), std::align_val_t(64))); }
    ~Buf() { ::operator delete(base, std::align_val_t(64)); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
    float* at(size_t off) { return base + off; }
};

static bool sameBits(float a, float b) { uint32_t x, y; std::memcpy(&x, &a, 4); std::memcpy(&y, &b, 4); return x == y; }
static bool sameBits(const float* a, const float* b, size_t n) { return n == 0 || std::memcmp(a, b, n * sizeof(float)) == 0; }

// ---------------------------------------------------------------- 단계 식 기준

/// 덩어리 하나를 단계의 누산 꼴대로(W 칸 × 누산기 넷 → 남은 W 개씩 → (0+1)+(2+3) → 칸 접기 → 꼬리).
/// q 가 있으면 dot(fused 면 FMA 누산).
static float refChunk(const float* p, const float* q, size_t n, const Stage& st) {
    const int W = st.width;
    if (W == 1) {
        float s = 0.0f;
        for (size_t i = 0; i < n; ++i) { s += q ? p[i] * q[i] : p[i]; }
        return s;
    }
    float acc[4][8] = {};
    size_t i = 0;
    for (; i + 4 * W <= n; i += 4 * W) {
        for (int a = 0; a < 4; ++a) {
            for (int l = 0; l < W; ++l) {
                const size_t idx = i + a * W + l;
                acc[a][l] = q ? (st.fused ? std::fma(p[idx], q[idx], acc[a][l]) : acc[a][l] + p[idx] * q[idx]) : acc[a][l] + p[idx];
            }
        }
    }
    for (; i + W <= n; i += W) {
        for (int l = 0; l < W; ++l) {
            const size_t idx = i + l;
            acc[0][l] = q ? (st.fused ? std::fma(p[idx], q[idx], acc[0][l]) : acc[0][l] + p[idx] * q[idx]) : acc[0][l] + p[idx];
        }
    }
    float s[8];
    for (int l = 0; l < W; ++l) { s[l] = (acc[0][l] + acc[1][l]) + (acc[2][l] + acc[3][l]); }
    if (W == 8) { for (int l = 0; l < 4; ++l) { s[l] = s[l] + s[l + 4]; } }
    float r = (s[0] + s[1]) + (s[2] + s[3]);
    for (; i < n; ++i) { r = q ? (st.fused ? std::fma(p[i], q[i], r) : r + p[i] * q[i]) : r + p[i]; }
    return r;
}

static float refReduce(const float* p, const float* q, size_t n, const Stage& st) {
    float total = 0.0f;
    for (size_t c = 0; c < n; c += TENSOR_REDUCE_CHUNK) {
        const size_t len = n - c < TENSOR_REDUCE_CHUNK ? n - c : TENSOR_REDUCE_CHUNK;
        total += refChunk(p + c, q ? q + c : nullptr, len, st);
    }
    return total;
}

static float refMax(const float* p, size_t n) { float m = -INFINITY; for (size_t i = 0; i < n; ++i) { m = p[i] > m ? p[i] : m; } return m; }
static float refMin(const float* p, size_t n) { float m = INFINITY; for (size_t i = 0; i < n; ++i) { m = p[i] < m ? p[i] : m; } return m; }

enum class Ew { ADD, SUB, MUL, DIV, MINIMUM, MAXIMUM, ADD_S, SUB_S, S_SUB, MUL_S, DIV_S, S_DIV, FMA, AXPY, LERP, COUNT };
static const char* const EW_NAMES[] = { "add", "sub", "mul", "div", "minimum", "maximum", "addS", "subS", "sSub", "mulS", "divS", "sDiv", "fma", "axpy", "lerp" };

static float refEw(Ew op, float a, float b, float c, float s, bool fused) {
    switch (op) {
    case Ew::ADD: return a + b;
    case Ew::SUB: return a - b;
    case Ew::MUL: return a * b;
    case Ew::DIV: return a / b;
    case Ew::MINIMUM: return a < b ? a : b;
    case Ew::MAXIMUM: return a > b ? a : b;
    case Ew::ADD_S: return a + s;
    case Ew::SUB_S: return a - s;
    case Ew::S_SUB: return s - a;
    case Ew::MUL_S: return a * s;
    case Ew::DIV_S: return a / s;
    case Ew::S_DIV: return s / b;   // 나누는 쪽은 0 이 아닌 b
    case Ew::FMA: return fused ? std::fma(a, b, c) : a * b + c;
    case Ew::AXPY: return fused ? std::fma(s, a, b) : s * a + b;
    case Ew::LERP: return fused ? std::fma(s, b - a, a) : a + s * (b - a);
    default: return 0.0f;
    }
}

static void runEw(Ew op, TensorMutView out, TensorView a, TensorView b, TensorView c, float s) {
    switch (op) {
    case Ew::ADD: tensor::add(out, a, b); return;
    case Ew::SUB: tensor::sub(out, a, b); return;
    case Ew::MUL: tensor::mul(out, a, b); return;
    case Ew::DIV: tensor::div(out, a, b); return;
    case Ew::MINIMUM: tensor::minimum(out, a, b); return;
    case Ew::MAXIMUM: tensor::maximum(out, a, b); return;
    case Ew::ADD_S: tensor::add(out, a, s); return;
    case Ew::SUB_S: tensor::sub(out, a, s); return;
    case Ew::S_SUB: tensor::sub(out, s, a); return;
    case Ew::MUL_S: tensor::mul(out, a, s); return;
    case Ew::DIV_S: tensor::div(out, a, s); return;
    case Ew::S_DIV: tensor::div(out, s, b); return;
    case Ew::FMA: tensor::fma(out, a, b, c); return;
    case Ew::AXPY: tensor::axpy(out, s, a, b); return;
    case Ew::LERP: tensor::lerp(out, a, b, s); return;
    default: return;
    }
}

// ---------------------------------------------------------------- 원소별

static void testElementwise(const Stage& st) {
    static const size_t extra[] = { 63, 64, 65, 1000, 4097 };
    std::vector<size_t> lens;
    for (size_t n = 0; n <= 40; ++n) { lens.push_back(n); }
    for (size_t n : extra) { lens.push_back(n); }
    static const size_t offs[] = { 0, 1, 2, 3, 5, 7 };
    const long alerts0 = g_alerts;
    for (int opi = 0; opi < int(Ew::COUNT); ++opi) {
        const Ew op = Ew(opi);
        for (size_t n : lens) {
            for (size_t off : offs) {
                Buf ba(n), bb(n), bc(n), bo(n), br(n);
                float* a = ba.at(off);
                float* b = bb.at((off + 1) % 8);
                float* c = bc.at((off + 3) % 8);
                float* o = bo.at((off + 2) % 8);
                float* ref = br.at(0);
                const float s = rndNonZero();
                for (size_t i = 0; i < n; ++i) { a[i] = rnd() * 3.0f; b[i] = rndNonZero(); c[i] = rnd(); }
                for (size_t i = 0; i < n; ++i) { ref[i] = refEw(op, a[i], b[i], c[i], s, st.fused); }
                // out 칸 뒤 경계: 쓰지 않아야 함
                o[n] = 12345.0f;
                runEw(op, TensorMutView(o, { n }), TensorView(a, { n }), TensorView(b, { n }), TensorView(c, { n }), s);
                const bool ok = sameBits(o, ref, n);
                CHECK(ok);
                CHECK(o[n] == 12345.0f);
                if (!ok) { std::printf("  op %s n %zu off %zu\n", EW_NAMES[opi], n, off); }
                // 제자리: out == a, out == b
                if (n > 0 && off == 1) {
                    std::vector<float> keepA(a, a + n), keepB(b, b + n);
                    runEw(op, TensorMutView(a, { n }), TensorView(a, { n }), TensorView(b, { n }), TensorView(c, { n }), s);
                    CHECK(sameBits(a, ref, n));
                    std::memcpy(a, keepA.data(), n * sizeof(float));
                    runEw(op, TensorMutView(b, { n }), TensorView(a, { n }), TensorView(b, { n }), TensorView(c, { n }), s);
                    CHECK(sameBits(b, ref, n));
                    std::memcpy(b, keepB.data(), n * sizeof(float));
                }
            }
        }
        // 여러 차원 모양(1차원 훑기라 결과는 같음)
        {
            Buf ba(120), bb(120), bc(120), bo(120);
            for (size_t i = 0; i < 120; ++i) { ba.base[i] = rnd(); bb.base[i] = rndNonZero(); bc.base[i] = rnd(); }
            runEw(op, TensorMutView(bo.base, { 2, 3, 4, 5 }), TensorView(ba.base, { 2, 3, 4, 5 }), TensorView(bb.base, { 2, 3, 4, 5 }), TensorView(bc.base, { 2, 3, 4, 5 }), 0.75f);
            bool ok = true;
            for (size_t i = 0; i < 120; ++i) { ok = ok && sameBits(bo.base[i], refEw(op, ba.base[i], bb.base[i], bc.base[i], 0.75f, st.fused)); }
            CHECK(ok);
        }
    }
    CHECK(g_alerts == alerts0);
}

// ---------------------------------------------------------------- 전체 리덕션

static void testReduce(const Stage& st) {
    std::vector<size_t> lens;
    for (size_t n = 0; n <= 40; ++n) { lens.push_back(n); }
    static const size_t extra[] = { 63, 64, 65, 127, 128, 129, 1000, 4095, 4096, 4097, 8191, 8192, 8193, 12287, 12288, 12289, 100003 };
    for (size_t n : extra) { lens.push_back(n); }
    const long alerts0 = g_alerts;
    for (size_t n : lens) {
        Buf ba(n), bb(n), bc(n);
        float* a = ba.at(0);
        float* b = bb.at(3);
        for (size_t i = 0; i < n; ++i) { a[i] = rnd() * 2.0f + 0.25f; b[i] = rnd(); }
        const float s = tensor::sum(TensorView(a, { n }));
        CHECK(sameBits(s, refReduce(a, nullptr, n, st)));
        const float d = tensor::dot(TensorView(a, { n }), TensorView(b, { n }));
        CHECK(sameBits(d, refReduce(a, b, n, st)));
        if (!sameBits(s, refReduce(a, nullptr, n, st)) || !sameBits(d, refReduce(a, b, n, st))) {
            std::printf("  n %zu sum %.9g ref %.9g dot %.9g ref %.9g\n", n, s, refReduce(a, nullptr, n, st), d, refReduce(a, b, n, st));
        }
        if (n > 0) {
            CHECK(tensor::max(TensorView(a, { n })) == refMax(a, n));
            CHECK(tensor::min(TensorView(a, { n })) == refMin(a, n));
            // 큰 값·작은 값이 어느 자리(덩어리 경계·꼬리)에 있어도
            const size_t spots[] = { 0, n / 2, n - 1, n > 4096 ? size_t(4096) : size_t(0), n > 4095 ? size_t(4095) : size_t(0) };
            for (size_t at : spots) {
                const float keep = a[at];
                a[at] = 100.0f;
                CHECK(tensor::max(TensorView(a, { n })) == 100.0f);
                a[at] = -100.0f;
                CHECK(tensor::min(TensorView(a, { n })) == -100.0f);
                a[at] = keep;
            }
        }
        // 결정성: 여러 번, 다른 자리(비정렬)로 옮겨도 같은 비트
        float* a2 = bc.at(5);
        std::memcpy(a2, a, n * sizeof(float));
        for (int r = 0; r < 3; ++r) {
            CHECK(sameBits(tensor::sum(TensorView(a2, { n })), s));
            CHECK(sameBits(tensor::sum(TensorView(a, { n })), s));
        }
        CHECK(sameBits(tensor::dot(TensorView(a2, { n }), TensorView(b, { n })), d));
        // 여러 차원으로 봐도 같음
        if (n == 4096 * 3) {
            CHECK(sameBits(tensor::sum(TensorView(a, { 3, 64, 64 })), s));
        }
    }
    CHECK(g_alerts == alerts0);
}

// ---------------------------------------------------------------- 축 리덕션

enum class Ax { SUM, MAX, MIN, MEAN };

static void refAxis(Ax op, const float* a, const size_t* dims, uint32_t ndim, uint32_t axis, float* out, const Stage& st) {
    size_t outer = 1, inner = 1;
    for (uint32_t i = 0; i < axis; ++i) { outer *= dims[i]; }
    for (uint32_t i = axis + 1; i < ndim; ++i) { inner *= dims[i]; }
    const size_t len = dims[axis];
    for (size_t r = 0; r < outer; ++r) {
        const float* base = a + r * len * inner;
        if (inner == 1) {
            float v = 0.0f;
            if (op == Ax::SUM || op == Ax::MEAN) { v = refReduce(base, nullptr, len, st); }
            if (op == Ax::MAX) { v = refMax(base, len); }
            if (op == Ax::MIN) { v = refMin(base, len); }
            if (op == Ax::MEAN) { v = v / float(len); }
            out[r] = v;
            continue;
        }
        for (size_t j = 0; j < inner; ++j) {
            float total = 0.0f;
            for (size_t c = 0; c < len; c += TENSOR_REDUCE_CHUNK) {
                const size_t e = len - c < TENSOR_REDUCE_CHUNK ? len : c + TENSOR_REDUCE_CHUNK;
                float part = op == Ax::MAX ? -INFINITY : op == Ax::MIN ? INFINITY : 0.0f;
                for (size_t k = c; k < e; ++k) {
                    const float x = base[k * inner + j];
                    if (op == Ax::SUM || op == Ax::MEAN) { part = part + x; }
                    if (op == Ax::MAX) { part = part > x ? part : x; }
                    if (op == Ax::MIN) { part = part < x ? part : x; }
                }
                if (c == 0) { total = part; }
                else if (op == Ax::SUM || op == Ax::MEAN) { total = total + part; }
                else if (op == Ax::MAX) { total = total > part ? total : part; }
                else { total = total < part ? total : part; }
            }
            out[r * inner + j] = op == Ax::MEAN ? total / float(len) : total;
        }
    }
}

static void runAxis(Ax op, TensorMutView out, TensorView a, uint32_t axis) {
    switch (op) {
    case Ax::SUM: tensor::sumAxis(out, a, axis); return;
    case Ax::MAX: tensor::maxAxis(out, a, axis); return;
    case Ax::MIN: tensor::minAxis(out, a, axis); return;
    case Ax::MEAN: tensor::meanAxis(out, a, axis); return;
    }
}

static void testAxis(const Stage& st) {
    std::vector<std::vector<size_t>> shapes = {
        { 7 }, { 3, 5 }, { 4, 1, 6 }, { 2, 3, 4, 5 }, { 3, 4100 }, { 2, 4100, 3 }, { 1, 9000, 2 }, { 2, 5, 37 },
        { 2, 8193 }, { 4, 33, 17 }, { 3, 2, 70 }, { 1, 1, 1, 1 }, { 5, 4097, 1, 9 },
    };
    for (size_t n = 1; n <= 40; ++n) { shapes.push_back({ 2, 7, n }); }
    const long alerts0 = g_alerts;
    for (const auto& sh : shapes) {
        const uint32_t nd = uint32_t(sh.size());
        size_t count = 1;
        for (size_t d : sh) { count *= d; }
        Buf ba(count), bo(count), br(count);
        float* a = ba.at(1);   // 비정렬
        for (size_t i = 0; i < count; ++i) { a[i] = rnd() * 2.0f; }
        for (uint32_t axis = 0; axis < nd; ++axis) {
            size_t od[TENSOR_MAX_DIMS];
            size_t ocount = 1;
            for (uint32_t i = 0; i < nd; ++i) { od[i] = i == axis ? 1 : sh[i]; ocount *= od[i]; }
            for (int opi = 0; opi < 4; ++opi) {
                const Ax op = Ax(opi);
                float* o = bo.at(3);
                o[ocount] = 777.0f;
                runAxis(op, TensorMutView(o, od, nd), TensorView(a, sh.data(), nd), axis);
                refAxis(op, a, sh.data(), nd, axis, br.base, st);
                const bool ok = sameBits(o, br.base, ocount);
                CHECK(ok);
                CHECK(o[ocount] == 777.0f);
                if (!ok) {
                    std::printf("  axis op %d shape", opi);
                    for (size_t d : sh) { std::printf(" %zu", d); }
                    std::printf(" axis %u\n", axis);
                }
                // 제자리(out 이 a 와 같은 시작 주소): 사본으로 해 보고 같은지
                std::vector<float> copy(a, a + count);
                runAxis(op, TensorMutView(copy.data(), od, nd), TensorView(copy.data(), sh.data(), nd), axis);
                CHECK(sameBits(copy.data(), br.base, ocount));
            }
        }
    }
    CHECK(g_alerts == alerts0);
}

// ---------------------------------------------------------------- 단계 사이 차

/// 스칼라 단계 결과와 이 단계 결과의 차가 허용 차 안인지. 가장 큰 비율을 기록합니다.
static double g_worstEw = 0, g_worstSum = 0, g_worstDot = 0;
static void testCrossStage(const Stage& st, const Stage& scalar) {
    const size_t n = 1 << 20;
    Buf ba(n), bb(n), bc(n), bo(n), bs(n);
    for (size_t i = 0; i < n; ++i) { ba.base[i] = rnd() * 4.0f; bb.base[i] = rnd() * 4.0f; bc.base[i] = rnd() * 4.0f; }
    const float t = 0.3f;
    // 원소별 FMA 꼴: |fused − unfused| ≤ 2^-23 (|곱| + |결과|). FMA 아닌 연산은 비트가 같아야 함(testElementwise 의 기준이 단계와 무관).
    const Ew fusedOps[] = { Ew::FMA, Ew::AXPY, Ew::LERP };
    for (Ew op : fusedOps) {
        g_hw.simd = st.level;
        runEw(op, TensorMutView(bo.base, { n }), TensorView(ba.base, { n }), TensorView(bb.base, { n }), TensorView(bc.base, { n }), t);
        g_hw.simd = scalar.level;
        runEw(op, TensorMutView(bs.base, { n }), TensorView(ba.base, { n }), TensorView(bb.base, { n }), TensorView(bc.base, { n }), t);
        bool ok = true;
        for (size_t i = 0; i < n; ++i) {
            const float a = ba.base[i], b = bb.base[i], c = bc.base[i];
            const double prod = op == Ew::FMA ? double(a) * b : op == Ew::AXPY ? double(t) * a : double(t) * (double(b) - a);
            const double bound = std::ldexp(1.0, -23) * (std::fabs(prod) + std::fabs(double(bs.base[i])));
            const double d = std::fabs(double(bo.base[i]) - bs.base[i]);
            if (bound > 0) { g_worstEw = d / bound > g_worstEw ? d / bound : g_worstEw; }
            ok = ok && d <= bound;
            (void)c;
        }
        CHECK(ok);
    }
    // 리덕션: |단계 − 스칼라| ≤ 2 (덩어리 + 덩어리 수) 2^-24 Σ|x|(두 합산 순서의 최악 경계를 더함)
    const size_t lens[] = { 1000, 4096, 100000, n };
    for (size_t len : lens) {
        double absSum = 0, absDot = 0;
        for (size_t i = 0; i < len; ++i) { absSum += std::fabs(ba.base[i]); absDot += std::fabs(double(ba.base[i]) * bb.base[i]); }
        const double gamma = 2.0 * double(TENSOR_REDUCE_CHUNK + (len + TENSOR_REDUCE_CHUNK - 1) / TENSOR_REDUCE_CHUNK) * std::ldexp(1.0, -24);
        g_hw.simd = st.level;
        const float s1 = tensor::sum(TensorView(ba.base, { len }));
        const float d1 = tensor::dot(TensorView(ba.base, { len }), TensorView(bb.base, { len }));
        g_hw.simd = scalar.level;
        const float s0 = tensor::sum(TensorView(ba.base, { len }));
        const float d0 = tensor::dot(TensorView(ba.base, { len }), TensorView(bb.base, { len }));
        const double rs = std::fabs(double(s1) - s0) / absSum, rd = std::fabs(double(d1) - d0) / absDot;
        g_worstSum = rs > g_worstSum ? rs : g_worstSum;
        g_worstDot = rd > g_worstDot ? rd : g_worstDot;
        CHECK(rs <= gamma);
        CHECK(rd <= gamma);
    }
    g_hw.simd = st.level;
}

// ---------------------------------------------------------------- 알림·Tensor

static void testAlertsAndTensor() {
    // 모양 불일치: out 을 건드리지 않음
    {
        Buf ba(16), bb(16), bo(16);
        for (int i = 0; i < 16; ++i) { ba.base[i] = 1.0f; bb.base[i] = 2.0f; bo.base[i] = -9.0f; }
        const TensorView a(ba.base, { 4, 4 }), b16(bb.base, { 16 }), b44(bb.base, { 4, 4 });
        const TensorMutView o44(bo.base, { 4, 4 }), o16(bo.base, { 16 }), o28(bo.base, { 2, 8 });
        for (int opi = 0; opi < int(Ew::COUNT); ++opi) {
            const Ew op = Ew(opi);
            const bool usesB = !(op == Ew::ADD_S || op == Ew::SUB_S || op == Ew::S_SUB || op == Ew::MUL_S || op == Ew::DIV_S);
            EXPECT_ALERTS(1, runEw(op, o16, a, b44, b44, 2.0f));          // out 모양 다름
            EXPECT_ALERTS(1, runEw(op, o28, a, b44, b44, 2.0f));          // 원소 수는 같아도 모양 다름
            if (usesB) { EXPECT_ALERTS(1, runEw(op, o44, a, b16, b16, 2.0f)); }
            bool untouched = true;
            for (int i = 0; i < 16; ++i) { untouched = untouched && bo.base[i] == -9.0f; }
            CHECK(untouched);
        }
        EXPECT_ALERTS(1, tensor::fma(o44, a, b44, b16));                  // c 만 다름
        EXPECT_ALERTS(1, CHECK(tensor::dot(a, b16) == 0.0f));
        // 축 리덕션: 축 범위, out 차원 수, out 모양
        EXPECT_ALERTS(1, tensor::sumAxis(TensorMutView(bo.base, { 1, 4 }), a, 2));
        EXPECT_ALERTS(1, tensor::sumAxis(TensorMutView(bo.base, { 4 }), a, 0));
        EXPECT_ALERTS(1, tensor::maxAxis(TensorMutView(bo.base, { 4, 4 }), a, 0));
        EXPECT_ALERTS(1, tensor::minAxis(TensorMutView(bo.base, { 1, 3 }), a, 0));
        EXPECT_ALERTS(1, tensor::meanAxis(TensorMutView(bo.base, { 4, 4 }), a, 1));
        bool untouched = true;
        for (int i = 0; i < 16; ++i) { untouched = untouched && bo.base[i] == -9.0f; }
        CHECK(untouched);
    }
    // 일부 겹침(디버그 빌드에서 알림, 건드리지 않음). 완전히 같은 곳은 됨.
    {
        Buf ba(32);
        for (int i = 0; i < 32; ++i) { ba.base[i] = float(i); }
        EXPECT_ALERTS(1, tensor::add(TensorMutView(ba.base + 1, { 8 }), TensorView(ba.base, { 8 }), TensorView(ba.base + 16, { 8 })));
        EXPECT_ALERTS(1, tensor::mul(TensorMutView(ba.base, { 8 }), TensorView(ba.base + 16, { 8 }), TensorView(ba.base + 7, { 8 })));
        EXPECT_ALERTS(1, tensor::add(TensorMutView(ba.base, { 8 }), TensorView(ba.base + 16, { 8 }), TensorView(ba.base + 3, { 8 })));   // b 만 겹침
        EXPECT_ALERTS(1, tensor::lerp(TensorMutView(ba.base + 4, { 8 }), TensorView(ba.base + 16, { 8 }), TensorView(ba.base, { 8 }), 0.5f));
        EXPECT_ALERTS(1, tensor::add(TensorMutView(ba.base + 2, { 8 }), TensorView(ba.base, { 8 }), 1.0f));
        EXPECT_ALERTS(1, tensor::sumAxis(TensorMutView(ba.base + 1, { 1, 4 }), TensorView(ba.base, { 4, 4 }), 0));
        bool untouched = true;
        for (int i = 0; i < 32; ++i) { untouched = untouched && ba.base[i] == float(i); }
        CHECK(untouched);
        EXPECT_ALERTS(0, tensor::add(TensorMutView(ba.base, { 8 }), TensorView(ba.base, { 8 }), TensorView(ba.base + 8, { 8 })));   // 제자리
        CHECK(ba.base[0] == 8.0f && ba.base[7] == 22.0f);
        EXPECT_ALERTS(0, tensor::add(TensorMutView(ba.base + 24, { 8 }), TensorView(ba.base + 16, { 8 }), TensorView(ba.base + 8, { 8 })));   // 맞닿기만
    }
    // 빈 텐서
    {
        float x = 5.0f;
        EXPECT_ALERTS(0, CHECK(tensor::sum(TensorView(&x, { 0 })) == 0.0f));
        EXPECT_ALERTS(0, CHECK(tensor::sum(TensorView()) == 0.0f));
        EXPECT_ALERTS(0, CHECK(tensor::dot(TensorView(&x, { 3, 0 }), TensorView(&x, { 3, 0 })) == 0.0f));
        EXPECT_ALERTS(1, CHECK(std::isnan(tensor::max(TensorView(&x, { 0 })))));
        EXPECT_ALERTS(1, CHECK(std::isnan(tensor::min(TensorView()))));
        EXPECT_ALERTS(0, tensor::add(TensorMutView(), TensorView(), TensorView()));
        float o[3] = { 1, 1, 1 };
        EXPECT_ALERTS(0, tensor::sumAxis(TensorMutView(o, { 3, 1 }), TensorView(&x, { 3, 0 }), 1));
        CHECK(o[0] == 0.0f && o[2] == 0.0f);
        EXPECT_ALERTS(0, tensor::meanAxis(TensorMutView(o, { 3, 1 }), TensorView(&x, { 3, 0 }), 1));
        CHECK(std::isnan(o[0]) && std::isnan(o[2]));
        EXPECT_ALERTS(1, tensor::maxAxis(TensorMutView(o, { 3, 1 }), TensorView(&x, { 3, 0 }), 1));
        CHECK(std::isnan(o[1]));
        EXPECT_ALERTS(1, tensor::minAxis(TensorMutView(o, { 3, 1 }), TensorView(&x, { 3, 0 }), 1));
        o[0] = 4.0f;
        EXPECT_ALERTS(0, tensor::sumAxis(TensorMutView(o, { 0, 1 }), TensorView(&x, { 0, 5 }), 1));   // out 원소 0
        CHECK(o[0] == 4.0f);
    }
    // 뷰: 차원이 너무 많으면 알리고 빈 뷰
    {
        float x[4] = {};
        TensorView v;
        EXPECT_ALERTS(1, v = TensorView(x, { 1, 1, 1, 1, 1 }));
        CHECK(v.ndim() == 0 && v.count() == 0 && v.data() == nullptr);
        const size_t d5[5] = { 1, 1, 1, 1, 1 };
        EXPECT_ALERTS(1, v = TensorView(x, d5, 5));
        CHECK(v.ndim() == 0);
        const TensorView w(x, { 2, 2 });
        CHECK(w.count() == 4 && w.dim(0) == 2 && w.dim(3) == 1 && w.ndim() == 2);
    }
    // Tensor: 정렬·용량·reshape·resize·복사·이동
    {
        Tensor t({ 3, 5 });
        CHECK(t.count() == 15 && t.ndim() == 2 && t.dim(1) == 5);
        CHECK((uintptr_t(t.data()) & 63) == 0);
        CHECK(t.capacity() == 16);   // 60 바이트 → 64
        float* p = t.data();
        for (int i = 0; i < 15; ++i) { p[i] = float(i); }
        EXPECT_ALERTS(0, t.reshape({ 5, 3 }));
        CHECK(t.dim(0) == 5 && t.data() == p && p[14] == 14.0f);
        EXPECT_ALERTS(1, t.reshape({ 4, 4 }));
        CHECK(t.dim(0) == 5 && t.dim(1) == 3);
        EXPECT_ALERTS(1, t.reshape({ 1, 1, 1, 15, 1 }));
        CHECK(t.ndim() == 2);
        t.resize({ 2, 8 });   // 16 ≤ 용량: 다시 할당 없음
        CHECK(t.data() == p && t.count() == 16);
        t.resize({ 2 });      // 줄이지 않음
        CHECK(t.data() == p && t.capacity() == 16 && t.count() == 2);
        t.resize({ 17 });
        CHECK(t.capacity() == 32 && (uintptr_t(t.data()) & 63) == 0 && t.count() == 17);
        for (int i = 0; i < 17; ++i) { t.data()[i] = float(i) * 0.5f; }
        Tensor c = t;
        CHECK(c.data() != t.data() && c.count() == 17 && c.data()[16] == 8.0f && c.capacity() == 32);
        Tensor little({ 2 });
        float* sp = little.data();
        little = t;
        CHECK(little.data() != sp && little.count() == 17 && little.data()[3] == 1.5f);
        Tensor big({ 100 });
        float* bp = big.data();
        big = t;   // 용량 넉넉: 그 자리에
        CHECK(big.data() == bp && big.count() == 17 && big.capacity() == 112 && big.data()[16] == 8.0f);
        float* tp = t.data();
        Tensor m = std::move(t);
        CHECK(m.data() == tp && t.data() == nullptr && t.count() == 0 && t.capacity() == 0);
        Tensor m2;
        m2 = std::move(m);
        CHECK(m2.data() == tp && m.data() == nullptr);
        Tensor e;
        CHECK(e.count() == 0 && e.data() == nullptr && e.ndim() == 0);
        Tensor zero({ 4, 0 });
        CHECK(zero.count() == 0 && zero.ndim() == 2 && zero.data() == nullptr);
    }
    // 편의 연산자·복합 대입
    {
        Tensor a({ 2, 9 }), b({ 2, 9 });
        for (int i = 0; i < 18; ++i) { a.data()[i] = rnd(); b.data()[i] = rndNonZero(); }
        Tensor r = a + b;
        bool ok = r.ndim() == 2 && r.dim(1) == 9;
        for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] + b.data()[i]; }
        r = a - b; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] - b.data()[i]; }
        r = a * b; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] * b.data()[i]; }
        r = a / b; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] / b.data()[i]; }
        r = a + 2.0f; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] + 2.0f; }
        r = a - 2.0f; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] - 2.0f; }
        r = a * 2.0f; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] * 2.0f; }
        r = a / 3.0f; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == a.data()[i] / 3.0f; }
        r = 2.0f + a; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == 2.0f + a.data()[i]; }
        r = 2.0f - a; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == 2.0f - a.data()[i]; }
        r = 2.0f * a; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == 2.0f * a.data()[i]; }
        r = 3.0f / b; for (int i = 0; i < 18; ++i) { ok = ok && r.data()[i] == 3.0f / b.data()[i]; }
        CHECK(ok);
        Tensor c = a;
        float* cp = c.data();
        c += b; c -= a; c *= 2.0f; c /= b; c += 1.0f; c -= 0.5f; c *= b; c /= 4.0f;
        ok = c.data() == cp;
        for (int i = 0; i < 18; ++i) {
            float v = a.data()[i];
            v = v + b.data()[i]; v = v - a.data()[i]; v = v * 2.0f; v = v / b.data()[i]; v = v + 1.0f; v = v - 0.5f; v = v * b.data()[i]; v = v / 4.0f;
            ok = ok && c.data()[i] == v;
        }
        CHECK(ok);
        Tensor wrong({ 3, 6 });
        Tensor bad;
        EXPECT_ALERTS(1, bad = a + wrong);
        CHECK(bad.count() == 0 && bad.data() == nullptr);
        EXPECT_ALERTS(1, bad = a - wrong);
        CHECK(bad.count() == 0 && bad.data() == nullptr);
        EXPECT_ALERTS(1, bad = a * wrong);
        CHECK(bad.count() == 0 && bad.data() == nullptr);
        EXPECT_ALERTS(1, bad = a / wrong);
        CHECK(bad.count() == 0 && bad.data() == nullptr);
        EXPECT_ALERTS(1, c += wrong);
        CHECK(c.data()[0] == cp[0]);
        // 뷰를 섞어도 됨(std::vector 를 감싸기)
        std::vector<float> v(18, 1.0f);
        Tensor s = a + TensorView(v.data(), { 2, 9 });
        CHECK(s.data()[5] == a.data()[5] + 1.0f);
    }
}

// ---------------------------------------------------------------- 행렬 곱

/// 순진한 3중 루프(원소마다 k 를 0 부터 차례로, 단계의 FMA 여부대로). 원소 (i, k) 는 transA 면 a[k * M + i].
static void refMatmul(const float* a, const float* b, float* c, size_t M, size_t K, size_t N, bool ta, bool tb, bool fused) {
    for (size_t i = 0; i < M; ++i) {
        for (size_t j = 0; j < N; ++j) {
            float s = 0.0f;
            for (size_t k = 0; k < K; ++k) {
                const float x = ta ? a[k * M + i] : a[i * K + k];
                const float y = tb ? b[j * K + k] : b[k * N + j];
                s = fused ? std::fma(x, y, s) : s + x * y;
            }
            c[i * N + j] = s;
        }
    }
}

static void testMatmul(const Stage& st) {
    struct Case { size_t M, K, N; };
    static const Case cases[] = {
        { 1, 1, 1 }, { 2, 3, 4 }, { 5, 7, 9 }, { 4, 8, 8 }, { 6, 16, 16 }, { 8, 8, 8 }, { 7, 17, 33 }, { 12, 32, 48 },
        { 13, 257, 19 }, { 9, 513, 17 }, { 121, 5, 8 }, { 241, 3, 20 }, { 3, 4, 3075 }, { 2, 2, 6150 }, { 37, 300, 45 },
        { 1, 64, 1 }, { 64, 1, 64 }, { 0, 3, 4 }, { 3, 4, 0 }, { 3, 0, 4 },
    };
    const long alerts0 = g_alerts;
    for (const Case& cs : cases) {
        for (int t = 0; t < 4; ++t) {
            const bool ta = (t & 1) != 0, tb = (t & 2) != 0;
            const size_t M = cs.M, K = cs.K, N = cs.N;
            Buf ba(M * K), bb(K * N), bo(M * N), br(M * N);
            float* a = ba.at(1);
            float* b = bb.at(2);
            float* o = bo.at(3);
            for (size_t i = 0; i < M * K; ++i) { a[i] = rnd(); }
            for (size_t i = 0; i < K * N; ++i) { b[i] = rnd(); }
            for (size_t i = 0; i < M * N; ++i) { o[i] = 99.0f; }   // K = 0 이면 0 으로 덮여야 함
            o[M * N] = 4321.0f;
            refMatmul(a, b, br.base, M, K, N, ta, tb, st.fused);
            tensor::matmul(TensorMutView(o, { M, N }), TensorView(a, { ta ? K : M, ta ? M : K }), TensorView(b, { tb ? N : K, tb ? K : N }), ta, tb);
            const bool ok = sameBits(o, br.base, M * N);
            CHECK(ok);
            CHECK(o[M * N] == 4321.0f);
            if (!ok) { std::printf("  matmul M %zu K %zu N %zu ta %d tb %d\n", M, K, N, int(ta), int(tb)); }
        }
    }
    // 배치 {2, 3, M, K} · {2, 3, K, N}
    {
        const size_t M = 7, K = 19, N = 22, B = 6;
        Buf ba(B * M * K), bb(B * K * N), bo(B * M * N), br(M * N);
        for (size_t i = 0; i < B * M * K; ++i) { ba.base[i] = rnd(); }
        for (size_t i = 0; i < B * K * N; ++i) { bb.base[i] = rnd(); }
        tensor::matmul(TensorMutView(bo.base, { 2, 3, M, N }), TensorView(ba.base, { 2, 3, K, M }), TensorView(bb.base, { 2, 3, K, N }), true, false);
        bool ok = true;
        for (size_t bi = 0; bi < B; ++bi) {
            refMatmul(ba.base + bi * M * K, bb.base + bi * K * N, br.base, M, K, N, true, false, st.fused);
            ok = ok && sameBits(bo.base + bi * M * N, br.base, M * N);
        }
        CHECK(ok);
    }
    // 배치 + K = 0: 모든 배치가 0
    {
        float o[2 * 3 * 4];
        for (float& v : o) { v = 5.0f; }
        float dummy = 0.0f;
        tensor::matmul(TensorMutView(o, { 2, 3, 4 }), TensorView(&dummy, { 2, 3, 0 }), TensorView(&dummy, { 2, 0, 4 }));
        bool ok = true;
        for (float v : o) { ok = ok && v == 0.0f; }
        CHECK(ok);
    }
    // 꼭 맞는 버퍼(끝 너머 읽기는 ASan 판이 잡음): 가장자리 열·행이 배열 끝에 닿는 모양
    for (int t = 0; t < 4; ++t) {
        const bool ta = (t & 1) != 0, tb = (t & 2) != 0;
        const size_t M = 7, K = 5, N = 19;
        std::vector<float> a(M * K), b(K * N), o(M * N), r(M * N);
        for (float& v : a) { v = rnd(); }
        for (float& v : b) { v = rnd(); }
        refMatmul(a.data(), b.data(), r.data(), M, K, N, ta, tb, st.fused);
        tensor::matmul(TensorMutView(o.data(), { M, N }), TensorView(a.data(), { ta ? K : M, ta ? M : K }), TensorView(b.data(), { tb ? N : K, tb ? K : N }), ta, tb);
        CHECK(sameBits(o.data(), r.data(), M * N));
    }
    // 결정성: 같은 입력을 다른 자리에서 여러 번
    {
        const size_t M = 50, K = 600, N = 70;
        Buf ba(M * K), bb(K * N), b2(K * N), bo(M * N), bo2(M * N);
        for (size_t i = 0; i < M * K; ++i) { ba.base[i] = rnd(); }
        for (size_t i = 0; i < K * N; ++i) { bb.base[i] = rnd(); }
        std::memcpy(b2.at(5), bb.base, K * N * sizeof(float));
        tensor::matmul(TensorMutView(bo.base, { M, N }), TensorView(ba.base, { M, K }), TensorView(bb.base, { K, N }));
        for (int r = 0; r < 3; ++r) {
            tensor::matmul(TensorMutView(bo2.at(1), { M, N }), TensorView(ba.base, { M, K }), TensorView(b2.at(5), { K, N }));
            CHECK(sameBits(bo.base, bo2.at(1), M * N));
        }
    }
    CHECK(g_alerts == alerts0);
}

/// 단계 사이: FMA 단계와 스칼라 단계의 matmul 차가 |차| ≤ K 2^-23 Σ_k |a b| 안인지(합산 순서는 같고 반올림 횟수만 다름).
static double g_worstMatmul = 0;
static void testMatmulCrossStage(const Stage& st, const Stage& scalar) {
    const size_t M = 33, K = 700, N = 41;
    Buf ba(M * K), bb(K * N), bo(M * N), bs(M * N);
    for (size_t i = 0; i < M * K; ++i) { ba.base[i] = rnd(); }
    for (size_t i = 0; i < K * N; ++i) { bb.base[i] = rnd(); }
    g_hw.simd = st.level;
    tensor::matmul(TensorMutView(bo.base, { M, N }), TensorView(ba.base, { M, K }), TensorView(bb.base, { K, N }));
    g_hw.simd = scalar.level;
    tensor::matmul(TensorMutView(bs.base, { M, N }), TensorView(ba.base, { M, K }), TensorView(bb.base, { K, N }));
    g_hw.simd = st.level;
    bool ok = true;
    for (size_t i = 0; i < M; ++i) {
        for (size_t j = 0; j < N; ++j) {
            double absSum = 0;
            for (size_t k = 0; k < K; ++k) { absSum += std::fabs(double(ba.base[i * K + k]) * bb.base[k * N + j]); }
            const double bound = double(K) * std::ldexp(1.0, -23) * absSum;
            const double d = std::fabs(double(bo.base[i * N + j]) - bs.base[i * N + j]);
            g_worstMatmul = d / bound > g_worstMatmul ? d / bound : g_worstMatmul;
            ok = ok && d <= bound;
        }
    }
    CHECK(ok);
}

static void testMatmulAlerts() {
    Buf ba(64), bb(64), bo(64);
    for (int i = 0; i < 64; ++i) { ba.base[i] = 1.0f; bb.base[i] = 1.0f; bo.base[i] = -7.0f; }
    const TensorMutView o34(bo.base, { 3, 4 });
    EXPECT_ALERTS(1, tensor::matmul(o34, TensorView(ba.base, { 6 }), TensorView(bb.base, { 2, 4 })));                    // 1 차원
    EXPECT_ALERTS(1, tensor::matmul(o34, TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 1, 2, 4 })));              // 차원 수 다름
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(bo.base, { 2, 3, 4 }), TensorView(ba.base, { 2, 3, 2 }), TensorView(bb.base, { 3, 2, 4 })));   // 배치 다름
    EXPECT_ALERTS(1, tensor::matmul(o34, TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 3, 4 })));                 // K 다름
    EXPECT_ALERTS(1, tensor::matmul(o34, TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 }), true, false));    // transA 면 M = 2
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(bo.base, { 4, 3 }), TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 })));   // out 모양
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(bo.base, { 2, 4 }), TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 })));   // out 의 M 만
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(bo.base, { 3, 3, 4 }), TensorView(ba.base, { 2, 3, 2 }), TensorView(bb.base, { 2, 2, 4 })));   // out 의 배치만
    bool untouched = true;
    for (int i = 0; i < 64; ++i) { untouched = untouched && bo.base[i] == -7.0f; }
    CHECK(untouched);
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(ba.base, { 3, 4 }), TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 })));          // out == a
    EXPECT_ALERTS(1, tensor::matmul(TensorMutView(bb.base + 5, { 3, 4 }), TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 })));      // b 와 일부 겹침
    EXPECT_ALERTS(0, tensor::matmul(TensorMutView(bb.base + 8, { 3, 4 }), TensorView(ba.base, { 3, 2 }), TensorView(bb.base, { 2, 4 })));      // 맞닿기만
    CHECK(bb.base[8] == 2.0f && bb.base[19] == 2.0f);
}

// ---------------------------------------------------------------- 스레드(A3)

/// 스레드로 나눠 돌린 결과 묶음. 같은 입력이면 단일 스레드와 비트가 같아야 합니다.
struct ThreadResults {
    std::vector<float> add, mulS, fmaR, axis[9], mm[3];
    float sum = 0, max = 0, dot = 0, sumLong = 0;
};

static void runThreadOps(ThreadResults* r, const float* a, const float* b, const float* c, size_t n) {
    r->add.assign(n, 0); r->mulS.assign(n, 0); r->fmaR.assign(n, 0);
    tensor::add(TensorMutView(r->add.data(), { n }), TensorView(a, { n }), TensorView(b, { n }));
    tensor::mul(TensorMutView(r->mulS.data(), { n }), TensorView(a, { n }), 1.5f);
    tensor::fma(TensorMutView(r->fmaR.data(), { n }), TensorView(a, { n }), TensorView(b, { n }), TensorView(c, { n }));
    r->sum = tensor::sum(TensorView(a, { n }));
    r->max = tensor::max(TensorView(a, { n }));
    r->dot = tensor::dot(TensorView(a, { n }), TensorView(b, { n }));
    // 축: 안쪽 > 1(37, 2049, 3), 안쪽 1 줄 적음(3, 100000), 안쪽 1 줄 많음(5000, 60)
    const size_t s3[3] = { 37, 2049, 3 };
    for (uint32_t ax = 0; ax < 3; ++ax) {
        size_t od[3] = { 37, 2049, 3 };
        od[ax] = 1;
        r->axis[ax].assign(od[0] * od[1] * od[2], 0);
        tensor::sumAxis(TensorMutView(r->axis[ax].data(), od, 3), TensorView(a, s3, 3), ax);
        r->axis[3 + ax].assign(od[0] * od[1] * od[2], 0);
        tensor::maxAxis(TensorMutView(r->axis[3 + ax].data(), od, 3), TensorView(a, s3, 3), ax);
    }
    r->axis[6].assign(3, 0);
    tensor::meanAxis(TensorMutView(r->axis[6].data(), { 3, 1 }), TensorView(a, { 3, 100000 }), 1);
    r->axis[7].assign(5000, 0);
    tensor::minAxis(TensorMutView(r->axis[7].data(), { 5000, 1 }), TensorView(a, { 5000, 60 }), 1);
    r->axis[8].assign(60, 0);
    tensor::meanAxis(TensorMutView(r->axis[8].data(), { 1, 60 }), TensorView(a, { 5000, 60 }), 0);
    // matmul: 열 나눔(70 × 300 × 90), 행 나눔(300 × 40 × 7, transA), 배치 나눔({16, 9, 11} · {16, 11, 13})
    r->mm[0].assign(70 * 90, 0);
    tensor::matmul(TensorMutView(r->mm[0].data(), { 70, 90 }), TensorView(a, { 70, 300 }), TensorView(b, { 300, 90 }));
    r->mm[1].assign(300 * 7, 0);
    tensor::matmul(TensorMutView(r->mm[1].data(), { 300, 7 }), TensorView(a, { 40, 300 }), TensorView(b, { 40, 7 }), true, false);
    r->mm[2].assign(16 * 9 * 13, 0);
    tensor::matmul(TensorMutView(r->mm[2].data(), { 16, 9, 13 }), TensorView(a, { 16, 9, 11 }), TensorView(b, { 16, 11, 13 }));
    r->sumLong = tensor::sum(TensorView(c, { n }));
}

static bool sameResults(const ThreadResults& x, const ThreadResults& y) {
    bool ok = sameBits(x.add.data(), y.add.data(), x.add.size()) && sameBits(x.mulS.data(), y.mulS.data(), x.mulS.size())
        && sameBits(x.fmaR.data(), y.fmaR.data(), x.fmaR.size()) && sameBits(x.sum, y.sum) && sameBits(x.max, y.max)
        && sameBits(x.dot, y.dot) && sameBits(x.sumLong, y.sumLong);
    for (int i = 0; i < 9; ++i) { ok = ok && x.axis[i].size() == y.axis[i].size() && sameBits(x.axis[i].data(), y.axis[i].data(), x.axis[i].size()); }
    for (int i = 0; i < 3; ++i) { ok = ok && sameBits(x.mm[i].data(), y.mm[i].data(), x.mm[i].size()); }
    return ok;
}

/// 흔들기: 아주 작은 일을 연달아 부름. 조각마다 자기 일의 칸에 자기 번호를 씁니다.
/// 늦게 들어온 작업 스레드가 옛 일의 ctx 로 새 일의 조각을 집으면 새 일 칸이 비어 드러납니다.
struct StressTask {
    int32_t id;
    int32_t* slots;
    static void run(void* ctx, size_t begin, size_t end) {
        const StressTask* t = static_cast<const StressTask*>(ctx);
        for (size_t i = begin; i < end; ++i) { t->slots[i] = t->id; }
    }
};

struct NestedTask {
    const float* a;
    size_t n;
    float results[8];
    static void run(void* ctx, size_t begin, size_t end) {
        NestedTask* t = static_cast<NestedTask*>(ctx);
        for (size_t i = begin; i < end; ++i) { t->results[i] = tensor::sum(TensorView(t->a, { t->n })); }   // 중첩: 그 자리에서 단일 스레드
    }
};

static void testThreads() {
    const uint32_t defWorkers = tensor::workerCount();
    const uint32_t hc = std::thread::hardware_concurrency();
    CHECK(defWorkers == (hc > 1 ? hc - 1 : 0));
    const size_t keep[3] = { tensor::parallelThreshold(TensorWork::ELEMENTWISE), tensor::parallelThreshold(TensorWork::REDUCE), tensor::parallelThreshold(TensorWork::MATMUL) };
    const size_t n = 300007;
    std::vector<float> a(n), b(n), c(n);
    for (size_t i = 0; i < n; ++i) { a[i] = rnd(); b[i] = rnd(); c[i] = rnd() * 3.0f; }
    tensor::setParallelThreshold(TensorWork::ELEMENTWISE, 0);
    tensor::setParallelThreshold(TensorWork::REDUCE, 0);
    tensor::setParallelThreshold(TensorWork::MATMUL, 0);
    CHECK(tensor::parallelThreshold(TensorWork::REDUCE) == 0);

    ThreadResults ref;
    tensor::setSingleThreaded(true);
    CHECK(tensor::singleThreaded());
    CHECK(!detail::tensorShouldParallelize(TensorWork::REDUCE, ~size_t(0)));   // 강제 중에는 나누지 않음
    tensor::setSingleThreaded(false);
    CHECK(detail::tensorShouldParallelize(TensorWork::REDUCE, ~size_t(0)) == (defWorkers > 0));
    tensor::setSingleThreaded(true);
    runThreadOps(&ref, a.data(), b.data(), c.data(), n);
    tensor::setSingleThreaded(false);
    const uint32_t counts[] = { 0, 1, 2, 3, 4, defWorkers };
    for (uint32_t w : counts) {
        tensor::setWorkerCount(w);
        CHECK(tensor::workerCount() == w);
        for (int rep = 0; rep < 2; ++rep) {
            ThreadResults r;
            runThreadOps(&r, a.data(), b.data(), c.data(), n);
            CHECK(sameResults(ref, r));
            if (!sameResults(ref, r)) { std::printf("  workers %u differ\n", w); }
        }
    }
    // 흔들기: 작은 일 2 만 번(작업 스레드가 회전 중일 때 손잡기 경쟁 창을 자주 엶)
    {
        const int32_t jobs = 20000;
        const size_t width = 24;
        std::vector<int32_t> slots(size_t(jobs) * width, -1);
        for (int32_t j = 0; j < jobs; ++j) {
            StressTask task{ j, slots.data() + size_t(j) * width };
            detail::tensorParallelFor(0, width, 1, StressTask::run, &task);
        }
        size_t bad = 0;
        for (int32_t j = 0; j < jobs; ++j) {
            for (size_t i = 0; i < width; ++i) { bad += slots[size_t(j) * width + i] != j; }
        }
        CHECK(bad == 0);
        if (bad != 0) { std::printf("  stress: %zu slots wrong\n", bad); }
    }
    // 중첩: 작업 안에서 다시 부르면 그 자리에서 단일 스레드(교착 없음, 같은 결과)
    {
        NestedTask task{ a.data(), n, {} };
        detail::tensorParallelFor(0, 8, 1, NestedTask::run, &task);
        bool ok = true;
        for (float v : task.results) { ok = ok && sameBits(v, ref.sum); }
        CHECK(ok);
    }
    // 두 스레드가 동시에: 하나가 풀을 쓰면 다른 하나는 그 자리에서 단일 스레드
    {
        bool okA = true, okB = true;
        std::thread t1([&] { for (int i = 0; i < 10; ++i) { ThreadResults r; runThreadOps(&r, a.data(), b.data(), c.data(), n); okA = okA && sameResults(ref, r); } });
        std::thread t2([&] { for (int i = 0; i < 10; ++i) { ThreadResults r; runThreadOps(&r, a.data(), b.data(), c.data(), n); okB = okB && sameResults(ref, r); } });
        t1.join();
        t2.join();
        CHECK(okA && okB);
    }
    // 조절 API: 모르는 갈래는 알림(알림 시험이라 Windows 에서만)
#if defined(_WIN32)
    EXPECT_ALERTS(1, tensor::setParallelThreshold(TensorWork(7), 5));
    EXPECT_ALERTS(1, CHECK(tensor::parallelThreshold(TensorWork(7)) == ~size_t(0)));
#endif
    tensor::setWorkerCount(defWorkers);
    tensor::setParallelThreshold(TensorWork::ELEMENTWISE, keep[0]);
    tensor::setParallelThreshold(TensorWork::REDUCE, keep[1]);
    tensor::setParallelThreshold(TensorWork::MATMUL, keep[2]);
}

template<class F>
static double bestOf(int batches, int reps, F&& f);

/// 문턱 측정: 단일 스레드와 나눈 판(문턱 0)의 걸린 시간 비.
static void parbench(SimdLevel level) {
    g_hw.simd = level;
    if (const char* w = std::getenv("YR_WORKERS")) { tensor::setWorkerCount(uint32_t(std::atoi(w))); }
    const size_t maxN = size_t(16) << 20;
    Buf ba(maxN), bb(maxN), bo(maxN);
    for (size_t i = 0; i < maxN; ++i) { ba.base[i] = rnd(); bb.base[i] = rnd(); }
    std::printf("workers %u (+ caller). speedup = single / parallel\n", tensor::workerCount());
    const size_t sizes[] = { size_t(16) << 10, size_t(64) << 10, size_t(128) << 10, size_t(256) << 10, size_t(512) << 10, size_t(1) << 20, size_t(4) << 20, size_t(16) << 20 };
    std::printf("%-8s %12s %12s %12s %12s\n", "n", "add 1T(us)", "add x", "sum 1T(us)", "sum x");
    for (size_t n : sizes) {
        const int reps = int((size_t(64) << 20) / n > 2000 ? 2000 : (size_t(64) << 20) / n);
        float* a = ba.base; float* o = bo.base;
        tensor::setSingleThreaded(true);
        const double a1 = bestOf(9, reps, [&] { tensor::add(TensorMutView(o, { n }), TensorView(a, { n }), TensorView(bb.base, { n })); std::swap(o, a); });
        const double s1 = bestOf(9, reps, [&] { const float s = tensor::sum(TensorView(ba.base, { n })); ba.base[0] = s * 0.0f + ba.base[0]; });
        tensor::setSingleThreaded(false);
        tensor::setParallelThreshold(TensorWork::ELEMENTWISE, 0);
        tensor::setParallelThreshold(TensorWork::REDUCE, 0);
        a = ba.base; o = bo.base;
        const double aP = bestOf(9, reps, [&] { tensor::add(TensorMutView(o, { n }), TensorView(a, { n }), TensorView(bb.base, { n })); std::swap(o, a); });
        const double sP = bestOf(9, reps, [&] { const float s = tensor::sum(TensorView(ba.base, { n })); ba.base[0] = s * 0.0f + ba.base[0]; });
        std::printf("%-8zu %12.2f %12.2f %12.2f %12.2f   par(us) add %.2f sum %.2f\n", n, a1 * 1e6, a1 / aP, s1 * 1e6, s1 / sP, aP * 1e6, sP * 1e6);
        std::fflush(stdout);
    }
    std::printf("%-8s %12s %12s\n", "matmul", "1T(us)", "x");
    const size_t ms[] = { 16, 24, 32, 48, 64, 96, 128, 256, 512 };
    for (size_t m : ms) {
        const int reps = m <= 64 ? 200 : m <= 128 ? 20 : 3;
        tensor::setSingleThreaded(true);
        const double t1 = bestOf(7, reps, [&] { tensor::matmul(TensorMutView(bo.base, { m, m }), TensorView(ba.base, { m, m }), TensorView(bb.base, { m, m })); ba.base[0] = bo.base[0] * 0.0f + ba.base[0]; });
        tensor::setSingleThreaded(false);
        tensor::setParallelThreshold(TensorWork::MATMUL, 0);
        const double tP = bestOf(7, reps, [&] { tensor::matmul(TensorMutView(bo.base, { m, m }), TensorView(ba.base, { m, m }), TensorView(bb.base, { m, m })); ba.base[0] = bo.base[0] * 0.0f + ba.base[0]; });
        std::printf("%-8zu %12.2f %12.2f   (M*N*K = %zu)   par(us) %.2f\n", m, t1 * 1e6, t1 / tP, m * m * m, tP * 1e6);
        std::fflush(stdout);
    }
}

// ---------------------------------------------------------------- 측정

static double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static volatile float g_sink = 0;

/// 가장 빠른 판의 걸린 시간(초). reps 번을 한 판으로 batches 판.
template<class F>
static double bestOf(int batches, int reps, F&& f) {
    double best = 1e30;
    for (int b = 0; b < batches; ++b) {
        const double t0 = nowSec();
        for (int r = 0; r < reps; ++r) { f(); }
        const double dt = (nowSec() - t0) / reps;
        best = dt < best ? dt : best;
    }
    return best;
}

static void bench(const std::vector<Stage>& stages) {
    const size_t sizes[] = { size_t(4) << 10, size_t(64) << 10, size_t(1) << 20, size_t(16) << 20, size_t(64) << 20 };
    const size_t maxN = sizes[4];
    Buf ba(maxN), bb(maxN), bc(maxN), bo(maxN);
    for (size_t i = 0; i < maxN; ++i) { ba.base[i] = rnd(); bb.base[i] = rndNonZero(); bc.base[i] = rnd(); bo.base[i] = 0.0f; }
    std::printf("GB/s (bytes moved: read+write), ratio to memcpy of the same element count in [ ]\n");
    std::printf("%-8s %-7s %10s %16s %16s %16s %16s %16s %16s %16s\n", "size", "stage", "memcpy", "add(3)", "mulS(2)", "fma(4)", "sum(1)", "dot(2)", "max(1)", "sumAx0(1+)");
    for (size_t n : sizes) {
        const double bytes = double(n) * sizeof(float);
        const int reps = int(n >= (size_t(16) << 20) ? 2 : (size_t(64) << 20) / n);
        const int batches = n >= (size_t(16) << 20) ? 5 : 15;
        float* a = ba.base; float* b = bb.base; float* c = bc.base; float* o = bo.base;
        // memcpy: 사슬(앞 결과를 다음 원본으로)
        const double tc = bestOf(batches, reps, [&] { std::memcpy(o, a, n * sizeof(float)); std::swap(o, a); });
        a = ba.base; o = bo.base;
        const double memcpyGBs = 2 * bytes / tc / 1e9;
        for (const Stage& st : stages) {
            g_hw.simd = st.level;
            // 원소별은 앞 결과를 다음 입력으로 잇는 사슬(o = a + b → a = o + b ...)
            const double tAdd = bestOf(batches, reps, [&] { tensor::add(TensorMutView(o, { n }), TensorView(a, { n }), TensorView(b, { n })); std::swap(o, a); });
            a = ba.base; o = bo.base;
            const double tMulS = bestOf(batches, reps, [&] { tensor::mul(TensorMutView(o, { n }), TensorView(a, { n }), 1.0000001f); std::swap(o, a); });
            a = ba.base; o = bo.base;
            const double tFma = bestOf(batches, reps, [&] { tensor::fma(TensorMutView(o, { n }), TensorView(a, { n }), TensorView(b, { n }), TensorView(c, { n })); std::swap(o, a); });
            a = ba.base; o = bo.base;
            // 리덕션은 결과를 다음 호출의 입력 첫 원소에 섞는 사슬
            const double tSum = bestOf(batches, reps, [&] { const float s = tensor::sum(TensorView(a, { n })); a[0] = s * 0.0f + a[0]; g_sink = s; });
            const double tDot = bestOf(batches, reps, [&] { const float s = tensor::dot(TensorView(a, { n }), TensorView(b, { n })); a[0] = s * 0.0f + a[0]; g_sink = s; });
            const double tMax = bestOf(batches, reps, [&] { const float s = tensor::max(TensorView(a, { n })); a[0] = s * 0.0f + a[0]; g_sink = s; });
            // 축 리덕션(축 0, 안쪽 256): {n/256, 256} → {1, 256}
            const double tAx = bestOf(batches, reps, [&] { tensor::sumAxis(TensorMutView(o, { 1, 256 }), TensorView(a, { n / 256, 256 }), 0); a[0] = o[0] * 0.0f + a[0]; });
            auto col = [&](double t, double streams) {
                const double gbs = streams * bytes / t / 1e9;
                static char buf[8][32];
                static int k = 0;
                k = (k + 1) & 7;
                std::snprintf(buf[k], sizeof(buf[k]), "%7.1f [%4.2f]", gbs, gbs / memcpyGBs);
                return buf[k];
            };
            char sizeName[16];
            if (n >= (size_t(1) << 20)) { std::snprintf(sizeName, sizeof(sizeName), "%zuM", n >> 20); }
            else { std::snprintf(sizeName, sizeof(sizeName), "%zuK", n >> 10); }
            std::printf("%-8s %-7s %10.1f %16s %16s %16s %16s %16s %16s %16s\n", sizeName, st.name, memcpyGBs,
                col(tAdd, 3), col(tMulS, 2), col(tFma, 4), col(tSum, 1), col(tDot, 2), col(tMax, 1), col(tAx, 1));
            std::fflush(stdout);
        }
    }
}

#if !defined(YR_SIMD_NEON)
// peak_avx2.cpp(/arch:AVX2): 단일 스레드 FMA 최고치(GFLOPS)와 FMA 한 사슬의 초당 횟수.
double measureFmaPeakGflops(float* sink);
double measureFmaChainPerSec(float* sink);
#endif

static void mmbench(const std::vector<Stage>& stages, bool hasAvx2) {
#if !defined(YR_SIMD_NEON)
    if (hasAvx2) {
        float s0 = 0, s1 = 0;
        const double peak = measureFmaPeakGflops(&s0);
        const double chain = measureFmaChainPerSec(&s1);
        g_sink = s0 + s1;
        // Zen 3 의 FMA 지연은 4 사이클, 256 비트 FMA 파이프 2 개 → 사이클당 32 FLOP.
        const double ghz = chain * 4 / 1e9;
        std::printf("measured single-thread AVX2 FMA peak: %.1f GFLOPS (12 independent chains); clock from FMA latency chain: %.2f GHz -> theoretical %.1f GFLOPS\n", peak, ghz, ghz * 32);
    }
#else
    (void)hasAvx2;
#endif
    const size_t sizes[] = { 128, 256, 512, 1024 };
    for (size_t n : sizes) {
        Buf ba(n * n), bb(n * n), bo(n * n);
        for (size_t i = 0; i < n * n; ++i) { ba.base[i] = rnd(); bb.base[i] = rnd(); }
        const double flops = 2.0 * double(n) * n * n;
        // 순진한 3중 루프(i, j, k 의 내적 꼴, 단일 스레드)
        const int naiveReps = n <= 256 ? 3 : 1;
        const double tNaive = bestOf(naiveReps, 1, [&] { refMatmul(ba.base, bb.base, bo.base, n, n, n, false, false, false); g_sink = bo.base[n]; });
        std::printf("%4zu^3 naive        %8.2f GFLOPS (%.3f s)\n", n, flops / tNaive / 1e9, tNaive);
        for (const Stage& st : stages) {
            g_hw.simd = st.level;
            for (int t = 0; t < 4; ++t) {
                const bool ta = (t & 1) != 0, tb = (t & 2) != 0;
                if (st.level != SimdLevel::AVX2 && t != 0) { continue; }
                const int reps = n <= 256 ? 20 : n <= 512 ? 5 : 2;
                const double tm = bestOf(5, reps, [&] {
                    tensor::matmul(TensorMutView(bo.base, { n, n }), TensorView(ba.base, { n, n }), TensorView(bb.base, { n, n }), ta, tb);
                    ba.base[0] = bo.base[0] * 0.0f + ba.base[0];   // 사슬
                });
                std::printf("%4zu^3 %-7s %s%s  %8.2f GFLOPS  x%.1f vs naive\n", n, st.name, ta ? "tA" : "  ", tb ? "tB" : "  ", flops / tm / 1e9, tNaive / tm);
                std::fflush(stdout);
            }
        }
    }
}

int main(int argc, char** argv) {
#if defined(_WIN32)
    AddVectoredExceptionHandler(1, onBreak);
#endif
    const SimdLevel native = detail::detectHardware().simd;
    if (argc > 1 && std::strcmp(argv[1], "mmbench") == 0) {
#if defined(YR_SIMD_NEON)
        std::vector<Stage> st = { { SimdLevel::NONE, "scalar", 1, false }, { SimdLevel::NEON, "neon", 4, true } };
#else
        std::vector<Stage> st = { { SimdLevel::NONE, "scalar", 1, false }, { SimdLevel::SSE2, "sse2", 4, false } };
        if (native == SimdLevel::AVX2) { st.push_back({ SimdLevel::AVX2, "avx2", 8, true }); }
#endif
        mmbench(st, native == SimdLevel::AVX2);
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "parbench") == 0) {
        parbench(native);
        return 0;
    }
    // forcepar: 모든 연산을 풀로 나눔(문턱 0). 같은 기준(단일 스레드 식)과 비트가 같아야 합니다.
    const bool forcePar = argc > 1 && std::strcmp(argv[1], "forcepar") == 0;
    if (forcePar) {
        tensor::setParallelThreshold(TensorWork::ELEMENTWISE, 0);
        tensor::setParallelThreshold(TensorWork::REDUCE, 0);
        tensor::setParallelThreshold(TensorWork::MATMUL, 0);
        std::printf("forcepar: thresholds 0, %u workers\n", tensor::workerCount());
    }
    const bool benchMode = argc > 1 && std::strcmp(argv[1], "bench") == 0;
#if defined(YR_SIMD_NEON)
    // NEON 단계: 4 칸, fma·axpy·lerp·dot·matmul 이 FMA(yr_tensor.cpp·yr_tensor_matmul.cpp 의 NEON 판)
    std::vector<Stage> stages = { { SimdLevel::NONE, "scalar", 1, false }, { SimdLevel::NEON, "neon", 4, true } };
#else
    std::vector<Stage> stages = { { SimdLevel::NONE, "scalar", 1, false }, { SimdLevel::SSE2, "sse2", 4, false } };
    if (!benchMode) {
        stages.push_back({ SimdLevel::SSE3, "sse3>sse2", 4, false });
        stages.push_back({ SimdLevel::AVX, "avx>sse2", 4, false });
    }
    if (native == SimdLevel::AVX2) { stages.push_back({ SimdLevel::AVX2, "avx2", 8, true }); }
    else { std::printf("note: this CPU has no AVX2+FMA; avx2 stage not tested\n"); }
#endif

    if (benchMode) {
        bench(stages);
        return 0;
    }
    for (const Stage& st : stages) {
        g_hw.simd = st.level;
        g_stageName = st.name;
        testElementwise(st);
        testReduce(st);
        testAxis(st);
        testMatmul(st);
        if (st.level != SimdLevel::NONE) {
            testCrossStage(st, stages[0]);
            testMatmulCrossStage(st, stages[0]);
        }
    }
    g_hw.simd = native;
#if defined(_WIN32)
    g_stageName = "alerts";
    testAlertsAndTensor();
    testMatmulAlerts();
#else
    std::printf("note: alert tests skipped (trap cannot be counted on this platform)\n");
#endif
    g_stageName = "threads";
    for (const Stage& st : stages) {
        g_hw.simd = st.level;
        testThreads();
    }
    g_hw.simd = native;
    if (forcePar) {
        tensor::setParallelThreshold(TensorWork::ELEMENTWISE, 0);
        tensor::setParallelThreshold(TensorWork::REDUCE, 0);
        tensor::setParallelThreshold(TensorWork::MATMUL, 0);
    }
    std::printf("cross-stage worst ratio to tolerance: fused elementwise %.3f, sum %.3g, dot %.3g (relative to sum|x|), matmul %.3g\n", g_worstEw, g_worstSum, g_worstDot, g_worstMatmul);
    std::printf("%s: %d checks, %d failed, %ld alerts caught\n", g_failed ? "FAILED" : "OK", g_checks, g_failed, long(g_alerts));
    return g_failed ? 1 : 0;
}
