// 텐서 행렬 곱(spec-13 A2): 앞면·묶기·블록 루프와 스칼라·SSE2·NEON 마이크로 커널, 단계 고르기.
// AVX2 마이크로 커널은 yr_tensor_matmul_avx2.cpp 에 있습니다.
//
// 블록 꼴(BLIS 류): 열 NC → k KC → (B 를 nr 열 묶음으로 묶음) → 행 MC → (A 를 mr 행 묶음으로 묶음) → nr × mr 타일마다
// 마이크로 커널. k 블록이 둘째부터는 c 에 이어서 누산하므로 원소마다 k 가 0 부터 차례로 더해집니다(순진한 루프와 같은 순서).
// 가장자리 타일은 임시 타일에 계산해 유효한 칸만 옮깁니다(묶음의 모자란 행·열은 0 으로 채움).
#include "yr_tensor.h"
#include "../core/yr_app.h"
#include "../core/yr_log.h"

#include <cstring>
#include <new>

#if defined(YR_SIMD_SSE2)
#   include <emmintrin.h>
#elif defined(YR_SIMD_NEON)
#   include <arm_neon.h>
#endif

// 스칼라·SSE2 단계는 곱한 뒤 더하는 것이 정의입니다(yr_tensor.cpp 와 같은 까닭).
#if defined(__clang__)
#   pragma clang fp contract(off)
#endif

namespace yr {

    namespace {
        /// 블록 크기(원소). MC 는 모든 단계 mr(4·6·8)의, NC 는 모든 nr(4·8·16)의 배수입니다.
        constexpr size_t MATMUL_MC = 120;
        constexpr size_t MATMUL_KC = 256;
        constexpr size_t MATMUL_NC = 3072;
        /// 가장자리 임시 타일의 최대 크기(mr × nr).
        constexpr size_t MATMUL_MAX_TILE = 128;

        // ================================================================ 스칼라 단계(4 × 4)

        void microScalar(const float* a, const float* b, size_t kc, float* c, size_t ldc, bool accumulate) {
            float acc[4][4];
            for (size_t r = 0; r < 4; ++r) {
                for (size_t j = 0; j < 4; ++j) { acc[r][j] = accumulate ? c[r * ldc + j] : 0.0f; }
            }
            for (size_t k = 0; k < kc; ++k) {
                const float* ak = a + k * 4;
                const float* bk = b + k * 4;
                for (size_t r = 0; r < 4; ++r) {
                    for (size_t j = 0; j < 4; ++j) { acc[r][j] = acc[r][j] + ak[r] * bk[j]; }
                }
            }
            for (size_t r = 0; r < 4; ++r) {
                for (size_t j = 0; j < 4; ++j) { c[r * ldc + j] = acc[r][j]; }
            }
        }

        const detail::TensorMatmulKernel kMatmulScalar = { 4, 4, microScalar };

#if defined(YR_SIMD_SSE2)
        // ================================================================ SSE2 단계(4 × 8, 누산기 8 개, 곱한 뒤 더함)

        void microSse2(const float* a, const float* b, size_t kc, float* c, size_t ldc, bool accumulate) {
            __m128 c00, c01, c10, c11, c20, c21, c30, c31;
            if (accumulate) {
                c00 = _mm_loadu_ps(c);           c01 = _mm_loadu_ps(c + 4);
                c10 = _mm_loadu_ps(c + ldc);     c11 = _mm_loadu_ps(c + ldc + 4);
                c20 = _mm_loadu_ps(c + 2 * ldc); c21 = _mm_loadu_ps(c + 2 * ldc + 4);
                c30 = _mm_loadu_ps(c + 3 * ldc); c31 = _mm_loadu_ps(c + 3 * ldc + 4);
            }
            else {
                c00 = c01 = c10 = c11 = c20 = c21 = c30 = c31 = _mm_setzero_ps();
            }
            for (size_t k = 0; k < kc; ++k) {
                const __m128 b0 = _mm_loadu_ps(b + k * 8);
                const __m128 b1 = _mm_loadu_ps(b + k * 8 + 4);
                const float* ak = a + k * 4;
                __m128 av = _mm_set1_ps(ak[0]);
                c00 = _mm_add_ps(c00, _mm_mul_ps(av, b0)); c01 = _mm_add_ps(c01, _mm_mul_ps(av, b1));
                av = _mm_set1_ps(ak[1]);
                c10 = _mm_add_ps(c10, _mm_mul_ps(av, b0)); c11 = _mm_add_ps(c11, _mm_mul_ps(av, b1));
                av = _mm_set1_ps(ak[2]);
                c20 = _mm_add_ps(c20, _mm_mul_ps(av, b0)); c21 = _mm_add_ps(c21, _mm_mul_ps(av, b1));
                av = _mm_set1_ps(ak[3]);
                c30 = _mm_add_ps(c30, _mm_mul_ps(av, b0)); c31 = _mm_add_ps(c31, _mm_mul_ps(av, b1));
            }
            _mm_storeu_ps(c, c00);           _mm_storeu_ps(c + 4, c01);
            _mm_storeu_ps(c + ldc, c10);     _mm_storeu_ps(c + ldc + 4, c11);
            _mm_storeu_ps(c + 2 * ldc, c20); _mm_storeu_ps(c + 2 * ldc + 4, c21);
            _mm_storeu_ps(c + 3 * ldc, c30); _mm_storeu_ps(c + 3 * ldc + 4, c31);
        }

        const detail::TensorMatmulKernel kMatmulSse2 = { 4, 8, microSse2 };
#endif

#if defined(YR_SIMD_NEON)
        // ================================================================ NEON 단계(8 × 8, 누산기 16 개, FMA)

        void microNeon(const float* a, const float* b, size_t kc, float* c, size_t ldc, bool accumulate) {
            float32x4_t c0[8], c1[8];
            for (size_t r = 0; r < 8; ++r) {
                c0[r] = accumulate ? vld1q_f32(c + r * ldc) : vdupq_n_f32(0.0f);
                c1[r] = accumulate ? vld1q_f32(c + r * ldc + 4) : vdupq_n_f32(0.0f);
            }
            for (size_t k = 0; k < kc; ++k) {
                const float32x4_t b0 = vld1q_f32(b + k * 8);
                const float32x4_t b1 = vld1q_f32(b + k * 8 + 4);
                const float32x4_t a0 = vld1q_f32(a + k * 8);
                const float32x4_t a1 = vld1q_f32(a + k * 8 + 4);
                c0[0] = vfmaq_laneq_f32(c0[0], b0, a0, 0); c1[0] = vfmaq_laneq_f32(c1[0], b1, a0, 0);
                c0[1] = vfmaq_laneq_f32(c0[1], b0, a0, 1); c1[1] = vfmaq_laneq_f32(c1[1], b1, a0, 1);
                c0[2] = vfmaq_laneq_f32(c0[2], b0, a0, 2); c1[2] = vfmaq_laneq_f32(c1[2], b1, a0, 2);
                c0[3] = vfmaq_laneq_f32(c0[3], b0, a0, 3); c1[3] = vfmaq_laneq_f32(c1[3], b1, a0, 3);
                c0[4] = vfmaq_laneq_f32(c0[4], b0, a1, 0); c1[4] = vfmaq_laneq_f32(c1[4], b1, a1, 0);
                c0[5] = vfmaq_laneq_f32(c0[5], b0, a1, 1); c1[5] = vfmaq_laneq_f32(c1[5], b1, a1, 1);
                c0[6] = vfmaq_laneq_f32(c0[6], b0, a1, 2); c1[6] = vfmaq_laneq_f32(c1[6], b1, a1, 2);
                c0[7] = vfmaq_laneq_f32(c0[7], b0, a1, 3); c1[7] = vfmaq_laneq_f32(c1[7], b1, a1, 3);
            }
            for (size_t r = 0; r < 8; ++r) {
                vst1q_f32(c + r * ldc, c0[r]);
                vst1q_f32(c + r * ldc + 4, c1[r]);
            }
        }

        const detail::TensorMatmulKernel kMatmulNeon = { 8, 8, microNeon };
#endif

        /// 이 기기의 단계에 맞는 마이크로 커널. 호출마다 고릅니다(분기 하나).
        const detail::TensorMatmulKernel& matmulKernel() {
            switch (Context::hardware.simd) {
#if defined(YR_SIMD_X86_DISPATCH)
            case SimdLevel::AVX2:
                return detail::tensorMatmulAvx2;
#endif
#if defined(YR_SIMD_SSE2)
            case SimdLevel::SSE2:
            case SimdLevel::SSE3:
            case SimdLevel::SSSE3:
            case SimdLevel::SSE4_1:
            case SimdLevel::SSE4_2:
            case SimdLevel::AVX:
                return kMatmulSse2;
#endif
#if defined(YR_SIMD_NEON)
            case SimdLevel::NEON:
                return kMatmulNeon;
#endif
            case SimdLevel::NONE:
                return kMatmulScalar;
            default:
                break;
            }
            YR_DEBUG_ALERT("tensor: SIMD level not built for this target", int(Context::hardware.simd));
            return kMatmulScalar;
        }

        /// 스레드마다 한 벌인 묶기 임시(처음 쓸 때 한 번 할당, 스레드가 끝날 때 놓음).
        struct MatmulPackBuffers {
            float* a = nullptr;
            float* b = nullptr;
            ~MatmulPackBuffers() {
                if (a) { ::operator delete(a, std::align_val_t(64)); }
                if (b) { ::operator delete(b, std::align_val_t(64)); }
            }
        };
        thread_local MatmulPackBuffers t_matmulPack;

        /// matmul 하나(검사를 마친 뒤). 원소마다 k 순서가 같으므로 어느 범위로 나눠도 결과가 같습니다.
        ///   단일 스레드: 배치마다 열 NC → k KC → B 묶기 → 행 [0, M) 계산(computeRows).
        ///   배치가 작업 스레드보다 많음: 배치를 나눔(배치마다 위 꼴, 묶기 임시는 스레드마다).
        ///   그 밖: (열 블록, k 블록)마다 B 를 한 번 묶어(묶기도 nr 열 묶음 단위로 나눔) 모든 스레드가 같이 읽고,
        ///   행을 mr 배수 조각으로 나눠 각자 A 만 묶습니다(BLIS 꼴). 행이 조각을 나누기에 너무 적으면 열을 나누고
        ///   조각마다 A 를 다시 묶습니다(그때 A 는 작음).
        struct MatmulTask {
            /// 지금 계산하는 (배치, 열 블록, k 블록)과 그 B 묶음.
            struct Step {
                size_t bi = 0;
                size_t jc = 0;
                size_t nc = 0;
                size_t pc = 0;
                size_t kc = 0;
                float* packedB = nullptr;
            };

            const detail::TensorMatmulKernel* mk;
            const float* a;
            const float* b;
            float* c;
            size_t batch;
            size_t M;
            size_t K;
            size_t N;
            bool transA;
            bool transB;
            Step step;   // 행·묶기 나눔 때 부른 스레드가 정하고 조각들이 읽음

            static float* threadPackA() {
                MatmulPackBuffers& pack = t_matmulPack;
                if (!pack.a) {
                    pack.a = static_cast<float*>(::operator new(MATMUL_MC * MATMUL_KC * sizeof(float), std::align_val_t(64)));
                    pack.b = static_cast<float*>(::operator new(MATMUL_KC * MATMUL_NC * sizeof(float), std::align_val_t(64)));
                }
                return pack.a;
            }

            /// B 의 nr 열 묶음 q 의 [qBegin, qEnd) 를 s.packedB 에 묶음(모자란 열은 0).
            void packB(const Step& s, size_t qBegin, size_t qEnd) const {
                const size_t NR = mk->nr;
                const float* B = b + s.bi * K * N;
                for (size_t q = qBegin; q < qEnd; ++q) {
                    float* dst = s.packedB + q * NR * s.kc;
                    const size_t jq = s.jc + q * NR;
                    const size_t cols = s.nc - q * NR < NR ? s.nc - q * NR : NR;
                    if (transB) {
                        for (size_t j = 0; j < NR; ++j) {
                            const float* src = B + (jq + j) * K + s.pc;
                            for (size_t k = 0; k < s.kc; ++k) { dst[k * NR + j] = j < cols ? src[k] : 0.0f; }
                        }
                    }
                    else {
                        for (size_t k = 0; k < s.kc; ++k) {
                            const float* src = B + (s.pc + k) * N + jq;
                            for (size_t j = 0; j < NR; ++j) { dst[k * NR + j] = j < cols ? src[j] : 0.0f; }
                        }
                    }
                }
            }

            /// 행 [i0, i1) 의 이 단계(열 블록·k 블록) 몫: A 를 이 스레드 임시에 묶고 타일마다 마이크로 커널.
            void computeRows(const Step& s, size_t i0, size_t i1) const {
                const size_t MR = mk->mr, NR = mk->nr;
                float* packA = threadPackA();
                float tile[MATMUL_MAX_TILE];
                const float* A = a + s.bi * M * K;
                float* C = c + s.bi * M * N;
                for (size_t ic = i0; ic < i1; ic += MATMUL_MC) {
                    const size_t mc = i1 - ic < MATMUL_MC ? i1 - ic : MATMUL_MC;
                    // A 묶기: mr 행 묶음마다 k 순서로 mr 개(모자란 행은 0).
                    for (size_t pp = 0; pp * MR < mc; ++pp) {
                        float* dst = packA + pp * MR * s.kc;
                        const size_t ip = ic + pp * MR;
                        const size_t rows = mc - pp * MR < MR ? mc - pp * MR : MR;
                        if (transA) {
                            for (size_t k = 0; k < s.kc; ++k) {
                                const float* src = A + (s.pc + k) * M + ip;
                                for (size_t r = 0; r < MR; ++r) { dst[k * MR + r] = r < rows ? src[r] : 0.0f; }
                            }
                        }
                        else {
                            for (size_t r = 0; r < MR; ++r) {
                                const float* src = A + (ip + r) * K + s.pc;
                                for (size_t k = 0; k < s.kc; ++k) { dst[k * MR + r] = r < rows ? src[k] : 0.0f; }
                            }
                        }
                    }
                    for (size_t q = 0; q * NR < s.nc; ++q) {
                        const size_t cols = s.nc - q * NR < NR ? s.nc - q * NR : NR;
                        for (size_t pp = 0; pp * MR < mc; ++pp) {
                            const size_t rows = mc - pp * MR < MR ? mc - pp * MR : MR;
                            float* cblk = C + (ic + pp * MR) * N + s.jc + q * NR;
                            const float* ap = packA + pp * MR * s.kc;
                            const float* bp = s.packedB + q * NR * s.kc;
                            if (rows == MR && cols == NR) {
                                mk->micro(ap, bp, s.kc, cblk, N, s.pc > 0);
                                continue;
                            }
                            // 가장자리: 임시 타일에 계산하고 유효한 칸만 옮김.
                            if (s.pc > 0) {
                                std::memset(tile, 0, MR * NR * sizeof(float));   // 버리는 칸도 정해진 값으로
                                for (size_t r = 0; r < rows; ++r) {
                                    for (size_t j = 0; j < cols; ++j) { tile[r * NR + j] = cblk[r * N + j]; }
                                }
                            }
                            mk->micro(ap, bp, s.kc, tile, NR, s.pc > 0);
                            for (size_t r = 0; r < rows; ++r) {
                                for (size_t j = 0; j < cols; ++j) { cblk[r * N + j] = tile[r * NR + j]; }
                            }
                        }
                    }
                }
            }

            /// 배치 bi 의 열 [j0, j1) 를 이 스레드 혼자 계산(B 묶음도 이 스레드 임시).
            void serial(size_t bi, size_t j0, size_t j1) const {
                const size_t NR = mk->nr;
                threadPackA();
                Step s;
                s.bi = bi;
                s.packedB = t_matmulPack.b;
                for (s.jc = j0; s.jc < j1; s.jc += MATMUL_NC) {
                    s.nc = j1 - s.jc < MATMUL_NC ? j1 - s.jc : MATMUL_NC;
                    for (s.pc = 0; s.pc < K; s.pc += MATMUL_KC) {
                        s.kc = K - s.pc < MATMUL_KC ? K - s.pc : MATMUL_KC;
                        packB(s, 0, (s.nc + NR - 1) / NR);
                        computeRows(s, 0, M);
                    }
                }
            }

            static void runBatch(void* ctx, size_t begin, size_t end) {
                const MatmulTask* t = static_cast<const MatmulTask*>(ctx);
                for (size_t bi = begin; bi < end; ++bi) { t->serial(bi, 0, t->N); }
            }
            static void runCols(void* ctx, size_t begin, size_t end) {
                const MatmulTask* t = static_cast<const MatmulTask*>(ctx);
                for (size_t bi = 0; bi < t->batch; ++bi) { t->serial(bi, begin, end); }
            }
            static void runPackB(void* ctx, size_t begin, size_t end) {
                const MatmulTask* t = static_cast<const MatmulTask*>(ctx);
                t->packB(t->step, begin, end);
            }
            static void runRows(void* ctx, size_t begin, size_t end) {
                const MatmulTask* t = static_cast<const MatmulTask*>(ctx);
                t->computeRows(t->step, begin, end);
            }

            void execute() {
                if (!detail::tensorShouldParallelize(TensorWork::MATMUL, batch * M * N * K)) {
                    for (size_t bi = 0; bi < batch; ++bi) { serial(bi, 0, N); }
                    return;
                }
                const size_t parts = size_t(tensor::workerCount()) + 1;
                if (batch >= parts) {
                    detail::tensorParallelFor(0, batch, 1, runBatch, this);
                    return;
                }
                const size_t MR = mk->mr, NR = mk->nr;
                if (M < 2 * parts * MR) {
                    // 행이 적음: 열을 스레드마다 한 조각으로(조각마다 A 를 다시 묶지만 A 가 작음).
                    const size_t piece = ((N + parts - 1) / parts + NR - 1) / NR * NR;
                    detail::tensorParallelFor(0, N, piece, runCols, this);
                    return;
                }
                const size_t rowPiece = ((M + parts - 1) / parts + MR - 1) / MR * MR;
                threadPackA();
                step.packedB = t_matmulPack.b;   // 부른 스레드의 B 묶음을 모든 스레드가 읽음
                for (step.bi = 0; step.bi < batch; ++step.bi) {
                    for (step.jc = 0; step.jc < N; step.jc += MATMUL_NC) {
                        step.nc = N - step.jc < MATMUL_NC ? N - step.jc : MATMUL_NC;
                        for (step.pc = 0; step.pc < K; step.pc += MATMUL_KC) {
                            step.kc = K - step.pc < MATMUL_KC ? K - step.pc : MATMUL_KC;
                            detail::tensorParallelFor(0, (step.nc + NR - 1) / NR, 1, runPackB, this);
                            detail::tensorParallelFor(0, M, rowPiece, runRows, this);
                        }
                    }
                }
            }
        };
    }

    namespace tensor {

        void matmul(TensorMutView out, TensorView a, TensorView b, bool transA, bool transB) {
            const uint32_t nd = a.ndim();
            if (nd < 2 || b.ndim() != nd || out.ndim() != nd) {
                YR_DEBUG_ALERT("tensor: matmul rank mismatch", a.ndim(), b.ndim(), out.ndim());
                return;
            }
            size_t batch = 1;
            for (uint32_t i = 0; i + 2 < nd; ++i) {
                if (b.dim(i) != a.dim(i) || out.dim(i) != a.dim(i)) {
                    YR_DEBUG_ALERT("tensor: matmul batch mismatch", i, a.dim(i), b.dim(i), out.dim(i));
                    return;
                }
                batch *= a.dim(i);
            }
            const size_t M = transA ? a.dim(nd - 1) : a.dim(nd - 2);
            const size_t K = transA ? a.dim(nd - 2) : a.dim(nd - 1);
            const size_t kb = transB ? b.dim(nd - 1) : b.dim(nd - 2);
            const size_t N = transB ? b.dim(nd - 2) : b.dim(nd - 1);
            if (kb != K || out.dim(nd - 2) != M || out.dim(nd - 1) != N) {
                YR_DEBUG_ALERT("tensor: matmul shape mismatch", M, K, kb, N, out.dim(nd - 2), out.dim(nd - 1));
                return;
            }
#ifndef NDEBUG
            {
                const uintptr_t o0 = uintptr_t(out.data()), o1 = o0 + out.count() * sizeof(float);
                const uintptr_t a0 = uintptr_t(a.data()), a1 = a0 + a.count() * sizeof(float);
                const uintptr_t b0 = uintptr_t(b.data()), b1 = b0 + b.count() * sizeof(float);
                if (o1 > o0 && ((a1 > a0 && o0 < a1 && a0 < o1) || (b1 > b0 && o0 < b1 && b0 < o1))) {
                    YR_DEBUG_ALERT("tensor: matmul out overlaps input");
                    return;
                }
            }
#endif
            if (batch * M * N == 0) { return; }
            float* const outData = out.data();
            if (K == 0) {
                std::memset(outData, 0, batch * M * N * sizeof(float));
                return;
            }

            MatmulTask task{ &matmulKernel(), a.data(), b.data(), outData, batch, M, K, N, transA, transB };
            task.execute();
        }
    }
}
