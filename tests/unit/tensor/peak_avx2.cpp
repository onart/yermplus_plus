// matmul 측정의 기준(spec-13 A2): 단일 스레드 AVX2 FMA 최고치와 코어 클럭. build.bat 이 /arch:AVX2 로 컴파일합니다.
// 반복 루프는 호출이 없는 함수로 뗍니다. 루프 함수 안에 시간 재는 호출이 있으면 MSVC 가 누산기를 스택에 두어
// (Windows ABI 에서 ymm 의 윗부분은 호출 너머로 남지 않음) 메모리 왕복에 묶입니다.
#include <immintrin.h>

#include <chrono>
#include <cstddef>

/// 반복 수는 volatile 로 읽어 컴파일러가 루프를 미리 계산하지 못하게 합니다.
static volatile size_t g_peakIters = 0;

static double nowSecPeak() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/// 서로 독립인 FMA 사슬 12 개를 iters 번.
__declspec(noinline) static float fmaChains12(size_t iters) {
    __m256 a0 = _mm256_set1_ps(0.000f), a1 = _mm256_set1_ps(0.001f), a2 = _mm256_set1_ps(0.002f), a3 = _mm256_set1_ps(0.003f);
    __m256 a4 = _mm256_set1_ps(0.004f), a5 = _mm256_set1_ps(0.005f), a6 = _mm256_set1_ps(0.006f), a7 = _mm256_set1_ps(0.007f);
    __m256 a8 = _mm256_set1_ps(0.008f), a9 = _mm256_set1_ps(0.009f), a10 = _mm256_set1_ps(0.010f), a11 = _mm256_set1_ps(0.011f);
    const __m256 x = _mm256_set1_ps(0.999999f), y = _mm256_set1_ps(0.000001f);
    for (size_t it = 0; it < iters; ++it) {
        a0 = _mm256_fmadd_ps(a0, x, y); a1 = _mm256_fmadd_ps(a1, x, y); a2 = _mm256_fmadd_ps(a2, x, y);
        a3 = _mm256_fmadd_ps(a3, x, y); a4 = _mm256_fmadd_ps(a4, x, y); a5 = _mm256_fmadd_ps(a5, x, y);
        a6 = _mm256_fmadd_ps(a6, x, y); a7 = _mm256_fmadd_ps(a7, x, y); a8 = _mm256_fmadd_ps(a8, x, y);
        a9 = _mm256_fmadd_ps(a9, x, y); a10 = _mm256_fmadd_ps(a10, x, y); a11 = _mm256_fmadd_ps(a11, x, y);
    }
    const __m256 s = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(a0, a1), _mm256_add_ps(a2, a3)),
        _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(a4, a5), _mm256_add_ps(a6, a7)), _mm256_add_ps(_mm256_add_ps(a8, a9), _mm256_add_ps(a10, a11))));
    return _mm256_cvtss_f32(s);
}

/// FMA 한 사슬을 iters 번(지연에 묶임).
__declspec(noinline) static float fmaChain1(size_t iters) {
    __m256 a = _mm256_set1_ps(0.5f);
    const __m256 x = _mm256_set1_ps(0.999999f), y = _mm256_set1_ps(0.000001f);
    for (size_t it = 0; it < iters; ++it) { a = _mm256_fmadd_ps(a, x, y); }
    return _mm256_cvtss_f32(a);
}

/// 서로 독립인 ymm FMA 사슬 12 개(지연 × 포트 수를 넘김)의 GFLOPS. 가장 빠른 판.
double measureFmaPeakGflops(float* sink) {
    g_peakIters = 50'000'000;
    const size_t iters = g_peakIters;
    double best = 1e30;
    float s = 0;
    for (int rep = 0; rep < 5; ++rep) {
        const double t0 = nowSecPeak();
        s += fmaChains12(g_peakIters);
        const double dt = nowSecPeak() - t0;
        best = dt < best ? dt : best;
    }
    *sink = s;
    return double(iters) * 12 * 8 * 2 / best / 1e9;
}

/// FMA 하나의 사슬이 1 초에 몇 번 도는지. 지연(사이클)을 곱하면 코어 클럭입니다.
double measureFmaChainPerSec(float* sink) {
    g_peakIters = 100'000'000;
    const size_t iters = g_peakIters;
    double best = 1e30;
    float s = 0;
    for (int rep = 0; rep < 3; ++rep) {
        const double t0 = nowSecPeak();
        s += fmaChain1(g_peakIters);
        const double dt = nowSecPeak() - t0;
        best = dt < best ? dt : best;
    }
    *sink = s;
    return double(iters) / best;
}
