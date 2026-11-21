// 텐서 전용 작업 스레드 풀(spec-13 A3). parallel_for 하나만 합니다: [begin, end) 를 조각으로 나눠 작업 스레드와
// 부른 스레드가 원자 카운터로 조각을 집어 갑니다(기다리는 스레드도 일함). 한 번에 일 하나(다른 스레드가 쓰는 중이면
// 그 자리에서 단일 스레드), 텐서 작업 안의 중첩 호출도 그 자리에서 단일 스레드라 교착이 없습니다.
#include "yr_tensor.h"
#include "../core/yr_log.h"

#include <atomic>
#include "../core/yr_time.h"
#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>
#include "../core/yr_array.h"

#if defined(_M_X64) || defined(__x86_64__) || defined(__i386__) || defined(_M_IX86)
#   include <immintrin.h>
#endif

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
#   define YR_TENSOR_NO_THREADS 1
#endif

namespace yr {

    namespace {
        /// 문턱 기본값: 나눈 판이 단일 스레드보다 뚜렷이(1.3 배 넘게) 빨라지는 첫 크기
        /// (Ryzen 5 5600, 작업 스레드 11, AVX2, 연달아 부를 때 — 작업 스레드가 잠들었다 깨면 지연이 더 붙음).
        /// add 16K 0.8 배·64K 1.8 배, sum 64K 1.3 배·128K 2.2 배, matmul 96³(88 만) 1.3 배·128³(210 만) 1.7 배.
        /// DRAM 을 넘는 원소별(4M 이상)은 나눠도 대역폭에 묶여 0.8 ~ 1.0 배입니다(위 문턱이 없음, 엔진이 고르지 않음).
        constexpr size_t DEFAULT_THRESHOLD_ELEMENTWISE = size_t(1) << 16;
        constexpr size_t DEFAULT_THRESHOLD_REDUCE = size_t(1) << 17;
        constexpr size_t DEFAULT_THRESHOLD_MATMUL = size_t(1) << 20;
        /// 조각 수 = (작업 스레드 + 1) × 이 값(늦게 끝나는 스레드를 고르게 메움).
        constexpr size_t PIECES_PER_THREAD = 4;
        /// 일을 마친 작업 스레드가 잠들기 전에 다음 일을 회전하며 기다리는 시간(연달아 부르는 연산의 깨우기 지연을 줄임).
        constexpr Duration SPIN_BEFORE_SLEEP = Duration::us(50);

        /// 지금 이 스레드가 텐서 작업 조각을 돌리는 중인지(중첩 호출은 그 자리에서 단일 스레드).
        thread_local bool t_inTensorTask = false;

        /// 부른 스레드의 임시(리덕션 부분 결과).
        struct TensorScratch {
            float* data = nullptr;
            size_t capacity = 0;
            ~TensorScratch() { if (data) { ::operator delete(data, std::align_val_t(64)); } }
        };
        thread_local TensorScratch t_scratch;

        /// 회전 대기 한 번(코어에 쉬어 가라는 힌트, 같은 코어의 다른 하이퍼스레드에 자리를 내줌).
        inline void spinPause() {
#if defined(_M_X64) || defined(__x86_64__) || defined(__i386__) || defined(_M_IX86)
            _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
            __asm__ __volatile__("yield");
#endif
        }

        /// 손잡기(잠금 없음, seqlock 꼴):
        ///   부른 스레드: 세대를 홀수(쓰는 중)로 → 들어온 작업 스레드(active_)가 0 이 될 때까지 회전 → 일을 쓰고 →
        ///     세대를 짝수(준비됨)로 → 잠든 스레드가 있으면 깨움 → 자기도 조각을 집음 → active_ 가 0 이 될 때까지 회전.
        ///   작업 스레드: 짝수이고 새 세대를 보면 active_ 를 올리고 세대가 그대로인지 다시 봄(바뀌었으면 내리고 다시) →
        ///     일을 복사해 조각을 집음 → active_ 를 내림. 한동안 새 일이 없으면 잠금 아래 조건 변수로 잠듦.
        /// 부른 스레드가 집을 조각이 없고 active_ 가 0 이면 모든 조각이 끝난 것입니다(조각은 들어온 스레드만 집음).
        /// 결과 쓰기는 작업 스레드의 active_ 내리기(release)와 부른 스레드의 읽기로 보입니다.
        /// 조각 집기(next_)와 부른 스레드의 마지막 active_ 읽기는 seq_cst: 작업 스레드의 active_ 올리기 → 조각 집기가 하나의 전체 순서에
        /// 놓여, 부른 스레드가 그 집기를 본 뒤 읽는 active_ 는 올린 값 이후입니다. relaxed·acquire 였을 때는 ARM 에서 부른 스레드가
        /// 집힌 next_ 를 보고도 active_ 0 을 읽어 덜 끝난 조각을 두고 돌아왔습니다(S23 forcepar, 2026-11-21).
        class TensorPool {
        public:
            std::atomic<bool> singleThreaded{ false };
            std::atomic<size_t> thresholds[3] = { { DEFAULT_THRESHOLD_ELEMENTWISE }, { DEFAULT_THRESHOLD_REDUCE }, { DEFAULT_THRESHOLD_MATMUL } };

            ~TensorPool() { stopThreads(); }

            uint32_t workers() {
                const uint32_t w = workers_.load(std::memory_order_relaxed);
                if (w != UNSET) { return w; }
#if defined(YR_TENSOR_NO_THREADS)
                const uint32_t def = 0;
#else
                const uint32_t hc = std::thread::hardware_concurrency();
                const uint32_t def = hc > 1 ? hc - 1 : 0;
#endif
                uint32_t expected = UNSET;
                workers_.compare_exchange_strong(expected, def);
                return workers_.load(std::memory_order_relaxed);
            }

            void setWorkers(uint32_t n) {
#if defined(YR_TENSOR_NO_THREADS)
                if (n != 0) { YR_DEBUG_ALERT("tensor: no threads in this build; worker count stays 0", n); }
                n = 0;
#endif
                std::lock_guard<std::mutex> submit(submit_);   // 연산 중이면 끝날 때까지 기다림
                stopThreads();
                workers_.store(n, std::memory_order_relaxed);
            }

            void parallelFor(size_t begin, size_t end, size_t align, detail::TensorTaskFn fn, void* ctx) {
                if (end <= begin) { return; }
                const uint32_t w = workers();
                if (t_inTensorTask || w == 0) { runInline(begin, end, fn, ctx); return; }
                std::unique_lock<std::mutex> submit(submit_, std::try_to_lock);
                if (!submit.owns_lock()) { runInline(begin, end, fn, ctx); return; }   // 다른 스레드가 쓰는 중
                if (threads_.empty()) { startThreads(w); }

                // 조각 크기: align 의 배수, 조각 수는 대략 (작업 스레드 + 1) × PIECES_PER_THREAD.
                const size_t len = end - begin;
                const size_t want = (size_t(w) + 1) * PIECES_PER_THREAD;
                size_t piece = (len + want - 1) / want;
                piece = (piece + align - 1) / align * align;
                if (piece == 0) { piece = align; }
                const size_t pieces = (len + piece - 1) / piece;
                if (pieces <= 1) { runInline(begin, end, fn, ctx); return; }

                const uint64_t g = generation_.load(std::memory_order_relaxed);
                generation_.store(g + 1, std::memory_order_seq_cst);                 // 홀수: 쓰는 중
                while (active_.load(std::memory_order_seq_cst) != 0) { spinPause(); }   // 앞 일을 늦게 집어 든 스레드
                job_ = { fn, ctx, begin, end, piece, pieces };
                next_.store(0, std::memory_order_relaxed);
                generation_.store(g + 2, std::memory_order_seq_cst);                 // 짝수: 준비됨
                if (sleepers_.load(std::memory_order_seq_cst) > 0) {
                    std::lock_guard<std::mutex> lock(m_);
                    wake_.notify_all();
                }
                t_inTensorTask = true;
                runPieces(job_);
                t_inTensorTask = false;
                while (active_.load(std::memory_order_seq_cst) != 0) { spinPause(); }
            }

        private:
            static constexpr uint32_t UNSET = 0xFFFFFFFFu;

            struct Job {
                detail::TensorTaskFn fn = nullptr;
                void* ctx = nullptr;
                size_t begin = 0;
                size_t end = 0;
                size_t piece = 0;
                size_t pieces = 0;
            };

            static void runInline(size_t begin, size_t end, detail::TensorTaskFn fn, void* ctx) {
                const bool outer = t_inTensorTask;
                t_inTensorTask = true;
                fn(ctx, begin, end);
                t_inTensorTask = outer;
            }

            void runPieces(const Job& job) {
                for (;;) {
                    const size_t i = next_.fetch_add(1, std::memory_order_seq_cst);
                    if (i >= job.pieces) { return; }
                    const size_t b = job.begin + i * job.piece;
                    const size_t e = job.end - b < job.piece ? job.end : b + job.piece;
                    job.fn(job.ctx, b, e);
                }
            }

            /// 짝수이고 seen 과 다른 세대(새 일).
            bool hasNewJob(uint64_t seen) const {
                const uint64_t g = generation_.load(std::memory_order_seq_cst);
                return (g & 1) == 0 && g != seen;
            }

            /// seen0 은 띄울 때의 세대입니다. 스레드가 실제로 돌기 전에 낸 첫 일을 "이미 본 것"으로 잡지 않게, 띄우는 쪽이 넘깁니다.
            void workerLoop(uint64_t seen0) {
                t_inTensorTask = true;
                uint64_t seen = seen0;
                for (;;) {
                    // 잠깐 회전하며 새 일을 기다리고, 없으면 잠듦.
                    const TimePoint spinUntil = TimePoint::now() + SPIN_BEFORE_SLEEP;
                    for (uint32_t i = 0; !hasNewJob(seen) && !stop_.load(std::memory_order_relaxed); ++i) {
                        spinPause();
                        if ((i & 255) == 255 && TimePoint::now() >= spinUntil) {
                            std::unique_lock<std::mutex> lock(m_);
                            sleepers_.fetch_add(1, std::memory_order_seq_cst);
                            wake_.wait(lock, [&] { return stop_.load(std::memory_order_relaxed) || hasNewJob(seen); });
                            sleepers_.fetch_sub(1, std::memory_order_seq_cst);
                            break;
                        }
                    }
                    if (stop_.load(std::memory_order_relaxed)) { return; }
                    const uint64_t g = generation_.load(std::memory_order_seq_cst);
                    if ((g & 1) != 0 || g == seen) { continue; }
                    active_.fetch_add(1, std::memory_order_seq_cst);
                    if (generation_.load(std::memory_order_seq_cst) != g) {   // 그새 다음 일을 쓰기 시작함
                        active_.fetch_sub(1, std::memory_order_seq_cst);
                        continue;
                    }
                    seen = g;
                    const Job job = job_;
                    runPieces(job);
                    active_.fetch_sub(1, std::memory_order_release);
                }
            }

            void startThreads(uint32_t n) {
                stop_.store(false, std::memory_order_relaxed);
                threads_.reserve(n);
                const uint64_t g0 = generation_.load(std::memory_order_seq_cst) & ~uint64_t(1);
                for (uint32_t i = 0; i < n; ++i) { threads_.emplaceBack([this, g0] { workerLoop(g0); }); }
            }

            /// submit_ 를 쥔 채(또는 소멸 때) 부릅니다.
            void stopThreads() {
                {
                    std::lock_guard<std::mutex> lock(m_);
                    stop_.store(true, std::memory_order_relaxed);
                }
                wake_.notify_all();
                for (std::thread& th : threads_) { th.join(); }
                threads_.clear();
            }

            std::atomic<uint32_t> workers_{ UNSET };
            std::mutex submit_;   // 한 번에 일 하나
            std::mutex m_;        // 잠들기·깨우기만
            std::condition_variable wake_;
            Array<std::thread> threads_;
            Job job_;   // 세대가 홀수이고 active_ 가 0 일 때만 씀
            std::atomic<uint64_t> generation_{ 0 };
            std::atomic<uint32_t> active_{ 0 };
            std::atomic<uint32_t> sleepers_{ 0 };
            std::atomic<size_t> next_{ 0 };
            std::atomic<bool> stop_{ false };
        };

        TensorPool& pool() {
            static TensorPool p;
            return p;
        }
    }

    namespace tensor {
        void setWorkerCount(uint32_t workers) { pool().setWorkers(workers); }
        uint32_t workerCount() { return pool().workers(); }
        void setSingleThreaded(bool on) { pool().singleThreaded.store(on, std::memory_order_relaxed); }
        bool singleThreaded() { return pool().singleThreaded.load(std::memory_order_relaxed); }

        void setParallelThreshold(TensorWork kind, size_t work) {
            if (kind == TensorWork::ELEMENTWISE || kind == TensorWork::REDUCE || kind == TensorWork::MATMUL) {
                pool().thresholds[size_t(kind)].store(work, std::memory_order_relaxed);
                return;
            }
            YR_DEBUG_ALERT("tensor: unknown TensorWork", int(kind));
        }

        size_t parallelThreshold(TensorWork kind) {
            if (kind == TensorWork::ELEMENTWISE || kind == TensorWork::REDUCE || kind == TensorWork::MATMUL) {
                return pool().thresholds[size_t(kind)].load(std::memory_order_relaxed);
            }
            YR_DEBUG_ALERT("tensor: unknown TensorWork", int(kind));
            return ~size_t(0);
        }
    }

    namespace detail {
        bool tensorShouldParallelize(TensorWork kind, size_t work) {
            if (t_inTensorTask) { return false; }
            TensorPool& p = pool();
            if (p.singleThreaded.load(std::memory_order_relaxed)) { return false; }
            if (p.workers() == 0) { return false; }
            return work >= tensor::parallelThreshold(kind);
        }

        void tensorParallelFor(size_t begin, size_t end, size_t align, TensorTaskFn fn, void* ctx) {
            pool().parallelFor(begin, end, align == 0 ? 1 : align, fn, ctx);
        }

        float* tensorScratch(size_t n) {
            TensorScratch& s = t_scratch;
            if (n > s.capacity) {
                if (s.data) { ::operator delete(s.data, std::align_val_t(64)); }
                const size_t cap = (n + 15) & ~size_t(15);
                s.data = static_cast<float*>(::operator new(cap * sizeof(float), std::align_val_t(64)));
                s.capacity = cap;
            }
            return s.data;
        }
    }
}
