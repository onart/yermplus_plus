#ifndef YR_THREAD_POOL_H_
#define YR_THREAD_POOL_H_

// 작업 풀(spec-07a K2). 옛 YERM 의 ThreadPool 꼴입니다: work 는 작업 스레드에서 돌고, 끝난 work 의 완료 콜백은
// 풀을 가진 스레드가 플러시할 때 그 스레드에서 불립니다. IO 처럼 오래 막히는 일이 관계없는 일을 막지 않게 하는 용도이고,
// 쓰임마다 따로 만듭니다(그래픽스 기록의 갈라졌다 모이는 일은 RecordPool).
//
//   ThreadPool pool(2);
//   pool.post([] { return variant8(load()); }, [](variant8 r) { use(r.vp); });
//   ...
//   pool.flush();   // tick 에서: 끝난 것의 콜백을 이 스레드에서 부름
//
// 스레드:
//   post·cancelAll·busy 는 아무 스레드에서나(work 안에서도) 부를 수 있습니다.
//   flush·flushAll·finish 는 풀을 가진 스레드(콜백을 받을 스레드) 하나에서만 부릅니다. work 안에서 부르지 않습니다.
// 작업 스레드가 0 이면 post 가 그 자리에서 work 를 돌리고, 콜백은 다른 경우와 같이 플러시 때 불립니다(web).
// strand 는 1~255 이고 같은 번호의 work 는 동시에 돌지 않으며 넣은 순서대로 돕니다. 0 은 묶음 없음입니다.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace yr {

    /// work 의 결과. 8 바이트 안의 값 하나를 담습니다. 더 큰 결과는 vp 로 넘기고 수명은 work·콜백이 맡습니다.
    union variant8 {
        uint8_t bytedata1[8];
        uint16_t bytedata2[4];
        uint32_t bytedata4[2];
        int8_t i8;
        uint8_t u8;
        int16_t i16;
        uint16_t u16;
        int32_t i32;
        uint32_t u32;
        int64_t i64;
        uint64_t u64;
        float f;
        double db;
        void* vp;

        variant8() : u64(0) {}
        variant8(int8_t v) : u64(0) { i8 = v; }
        variant8(uint8_t v) : u64(0) { u8 = v; }
        variant8(int16_t v) : u64(0) { i16 = v; }
        variant8(uint16_t v) : u64(0) { u16 = v; }
        variant8(int32_t v) : u64(0) { i32 = v; }
        variant8(uint32_t v) : u64(0) { u32 = v; }
        variant8(int64_t v) : i64(v) {}
        variant8(uint64_t v) : u64(v) {}
        variant8(float v) : u64(0) { f = v; }
        variant8(double v) : db(v) {}
        variant8(void* v) : u64(0) { vp = v; }
    };
    static_assert(sizeof(variant8) == 8, "variant8");

    class ThreadPool {
    public:
        /// post 가 돌려주는 표. 0 은 없음입니다.
        using Ticket = uint64_t;

        /// 작업 스레드 threads 개를 띄웁니다. 0 이면 띄우지 않습니다.
        /// 스레드를 쓸 수 없는 빌드(pthread 없는 web)에서 1 이상을 주면 디버그 알림 후 0 으로 만듭니다.
        explicit ThreadPool(uint32_t threads);
        /// 기다리는 work 는 버리고, 도는 work 가 끝나기를 기다려 스레드를 거둡니다. 부르지 않은 콜백도 버립니다.
        ~ThreadPool();
        ThreadPool(const ThreadPool&) = delete;
        ThreadPool& operator=(const ThreadPool&) = delete;

        uint32_t threads() const noexcept { return static_cast<uint32_t>(workers.size()); }

        /// work 를 넣습니다. 끝나면 handler(work 의 리턴값)가 플러시(또는 finish) 때 불립니다. handler 는 비워도 됩니다.
        /// work 가 비었으면 아무것도 하지 않고 0 을 돌려줍니다.
        Ticket post(std::function<variant8()> work, std::function<void(variant8)> handler = {}, uint8_t strand = 0);
        /// 지금까지 끝난 work 의 콜백을 끝난 순서대로 부릅니다. 기다리지 않습니다.
        void flush();
        /// 부른 때까지 넣은 work 가 다 끝날 때까지 기다린 뒤(그동안 큐의 work 를 이 스레드도 집어 돌림) flush 합니다.
        /// 콜백 안에서 새로 넣은 work 는 기다리지 않습니다.
        void flushAll();
        /// 표 하나를 끝냅니다. 아직 큐에 있고 작업 스레드가 다 바쁘면 이 스레드에서 바로 돌리고(strand 가 비었을 때),
        /// 빈 작업 스레드가 있거나 도는 중이면 끝나기를 기다린 뒤
        /// 그 work 의 콜백만 지금 부릅니다. 그 콜백을 지금 불렀으면(handler 가 비었으면 끝냄을 확인했으면) true,
        /// 이미 플러시됐거나 취소됐거나 모르는 표면 false.
        bool finish(Ticket ticket);
        /// 표 여럿 중 먼저 끝나는 하나를 끝내고(그 콜백만 지금 부름) 그 표를 돌려줍니다. 이미 끝난 것이 있으면 그것을 바로.
        /// 목록 중 도는 것이 없고 작업 스레드가 다 바쁘면 큐의 목록 항목(strand 가 빈 것)을 이 스레드에서 돌립니다.
        /// 도는 것이 있거나 빈 작업 스레드가 있으면 기다립니다(이 스레드가 긴 work 에 묶이면 다른 표의 콜백을 못 부르므로).
        /// 목록에 아는 표가 하나도 없으면 0.
        Ticket finishAny(const std::vector<Ticket>& tickets);
        /// 큐에서 기다리는 work 를 모두 버립니다(콜백도 불리지 않음). 도는 work 는 끝까지 돌고 콜백도 남습니다.
        void cancelAll();
        /// 큐에서 기다리거나 도는 work 가 있는가(콜백만 남은 것은 셈하지 않음).
        bool busy() const;

    private:
        struct Job {
            Ticket ticket;
            std::function<variant8()> work;
            std::function<void(variant8)> handler;
            uint8_t strand;
        };
        struct Done {
            Ticket ticket;
            std::function<void(variant8)> handler;
            variant8 result;
        };
        void workerMain();

        std::vector<std::thread> workers;
        std::deque<Job> queue;            // 기다리는 work(넣은 순서)
        std::vector<Done> done;           // 끝났고 콜백이 남은 것(끝난 순서)
        std::vector<Ticket> running;      // 도는 work 의 표
        bool strandRunning[256] = {};     // 그 strand 의 work 가 도는 중
        Ticket nextTicket = 1;
        mutable std::mutex mutex;
        std::condition_variable changed;  // 넣음·끝남·취소·멈춤
        bool stopping = false;
    };
}

#endif // YR_THREAD_POOL_H_
