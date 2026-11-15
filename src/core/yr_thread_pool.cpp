#include "yr_thread_pool.h"
#include "yr_log.h"

#include "yr_function.h"
#include "yr_algorithm.h"

namespace yr {

    ThreadPool::ThreadPool(uint32_t threads) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        if (threads != 0) {
            YR_DEBUG_ALERT("ThreadPool: this build has no threads; using 0 worker threads", threads);
            threads = 0;
        }
#endif
        workers.reserve(threads);
        for (uint32_t i = 0; i < threads; ++i) { workers.emplaceBack([this] { workerMain(); }); }
    }

    ThreadPool::~ThreadPool() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            queue.clear();
        }
        changed.notify_all();
        for (std::thread& t : workers) { t.join(); }
    }

    ThreadPool::Ticket ThreadPool::post(Function<variant8()> work, Function<void(variant8)> handler, uint8_t strand) {
        if (!work) { return 0; }
        if (workers.empty()) {
            // 그 자리에서 돌리고 콜백은 플러시 때
            Ticket t;
            {
                std::lock_guard<std::mutex> lock(mutex);
                t = nextTicket++;
            }
            const variant8 r = work();
            std::lock_guard<std::mutex> lock(mutex);
            done.pushBack({ t, std::move(handler), r });
            return t;
        }
        Ticket t;
        {
            std::lock_guard<std::mutex> lock(mutex);
            t = nextTicket++;
            queue.pushBack({ t, std::move(work), std::move(handler), strand });
        }
        changed.notify_all();
        return t;
    }

    void ThreadPool::flush() {
        Array<Done> now;
        {
            std::lock_guard<std::mutex> lock(mutex);
            now.swap(done);
        }
        for (Done& d : now) {
            if (d.handler) { d.handler(d.result); }
        }
    }

    void ThreadPool::flushAll() {
        std::unique_lock<std::mutex> lock(mutex);
        // 부른 때까지 넣은 표만 기다립니다(그 뒤 표는 last 보다 큼).
        const Ticket last = nextTicket - 1;
        for (;;) {
            bool waiting = false;
            for (const Job& j : queue) { if (j.ticket <= last) { waiting = true; break; } }
            if (!waiting) {
                for (Ticket t : running) { if (t <= last) { waiting = true; break; } }
            }
            if (!waiting) { break; }
            // 큐에서 지금 돌릴 수 있는 것(strand 가 빈 것)을 이 스레드도 집어 돌림
            auto it = queue.begin();
            for (; it != queue.end(); ++it) {
                if (it->ticket <= last && (it->strand == 0 || !strandRunning[it->strand])) { break; }
            }
            if (it == queue.end()) {
                changed.wait(lock);
                continue;
            }
            Job job = std::move(*it);
            queue.erase(it);
            if (job.strand) { strandRunning[job.strand] = true; }
            running.pushBack(job.ticket);
            lock.unlock();
            const variant8 r = job.work();
            lock.lock();
            if (job.strand) { strandRunning[job.strand] = false; }
            running.erase(yr::find(running.begin(), running.end(), job.ticket));
            done.pushBack({ job.ticket, std::move(job.handler), r });
            changed.notify_all();
        }
        lock.unlock();
        flush();
    }

    bool ThreadPool::finish(Ticket ticket) {
        if (ticket == 0) { return false; }
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            auto d = yr::findIf(done.begin(), done.end(), [&](const Done& x) { return x.ticket == ticket; });
            if (d != done.end()) {
                Done mine = std::move(*d);
                done.erase(d);
                lock.unlock();
                if (mine.handler) { mine.handler(mine.result); }
                return true;
            }
            auto q = queue.begin();
            for (; q != queue.end(); ++q) {
                if (q->ticket == ticket) { break; }
            }
            // 빈 작업 스레드가 있으면 그쪽이 곧 집으므로 기다립니다. 다 바쁠 때만 이 스레드에서 돌립니다.
            const bool workersBusy = running.size() >= workers.size();
            if (q != queue.end() && workersBusy && (q->strand == 0 || !strandRunning[q->strand])) {
                // 같은 strand 의 앞선 work 가 큐에 남아 있으면 순서를 지키려고 기다립니다(작업 스레드가 먼저 집음).
                const uint8_t s = q->strand;
                bool earlier = false;
                for (auto e = queue.begin(); s != 0 && !earlier && e != q; ++e) { earlier = e->strand == s; }
                if (!earlier) {
                    Job job = std::move(*q);
                    queue.erase(q);
                    if (job.strand) { strandRunning[job.strand] = true; }
                    running.pushBack(job.ticket);
                    lock.unlock();
                    const variant8 r = job.work();
                    lock.lock();
                    if (job.strand) { strandRunning[job.strand] = false; }
                    running.erase(yr::find(running.begin(), running.end(), job.ticket));
                    changed.notify_all();
                    lock.unlock();
                    if (job.handler) { job.handler(r); }
                    return true;
                }
            }
            const bool pending = q != queue.end() || yr::find(running.begin(), running.end(), ticket) != running.end();
            if (!pending) { return false; }
            changed.wait(lock);
        }
    }

    ThreadPool::Ticket ThreadPool::finishAny(const Array<Ticket>& tickets) {
        auto listed = [&](Ticket t) { return t != 0 && yr::find(tickets.begin(), tickets.end(), t) != tickets.end(); };
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            auto d = yr::findIf(done.begin(), done.end(), [&](const Done& x) { return listed(x.ticket); });
            if (d != done.end()) {
                Done mine = std::move(*d);
                done.erase(d);
                lock.unlock();
                if (mine.handler) { mine.handler(mine.result); }
                return mine.ticket;
            }
            bool anyRunning = false;
            for (Ticket t : running) { if (listed(t)) { anyRunning = true; break; } }
            // 빈 작업 스레드가 있으면 그쪽이 곧 집으므로 기다립니다(이 스레드가 긴 work 에 묶이면 다른 표의 콜백을 못 부름).
            const bool workersBusy = running.size() >= workers.size();
            bool anyQueued = false;
            if (!anyRunning && !workersBusy) {
                for (const Job& j : queue) { if (listed(j.ticket)) { anyQueued = true; break; } }
            }
            else if (!anyRunning) {
                for (auto q = queue.begin(); q != queue.end(); ++q) {
                    if (!listed(q->ticket)) { continue; }
                    anyQueued = true;
                    if (q->strand != 0 && strandRunning[q->strand]) { continue; }
                    const uint8_t s = q->strand;
                    bool earlier = false;
                    for (auto e = queue.begin(); s != 0 && !earlier && e != q; ++e) { earlier = e->strand == s; }
                    if (earlier) { continue; }
                    Job job = std::move(*q);
                    queue.erase(q);
                    if (job.strand) { strandRunning[job.strand] = true; }
                    running.pushBack(job.ticket);
                    lock.unlock();
                    const variant8 r = job.work();
                    lock.lock();
                    if (job.strand) { strandRunning[job.strand] = false; }
                    running.erase(yr::find(running.begin(), running.end(), job.ticket));
                    changed.notify_all();
                    lock.unlock();
                    if (job.handler) { job.handler(r); }
                    return job.ticket;
                }
            }
            else {
                for (const Job& j : queue) { if (listed(j.ticket)) { anyQueued = true; break; } }
            }
            if (!anyRunning && !anyQueued) { return 0; }
            changed.wait(lock);
        }
    }

    void ThreadPool::cancelAll() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            queue.clear();
        }
        changed.notify_all();
    }

    bool ThreadPool::busy() const {
        std::lock_guard<std::mutex> lock(mutex);
        return !queue.empty() || !running.empty();
    }

    void ThreadPool::workerMain() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            if (stopping) { return; }
            // 넣은 순서대로 보며 strand 가 빈 첫 work. 같은 strand 의 앞선 것이 먼저 걸리므로 strand 안의 순서가 지켜집니다.
            auto it = queue.begin();
            for (; it != queue.end(); ++it) {
                if (it->strand == 0 || !strandRunning[it->strand]) { break; }
            }
            if (it == queue.end()) {
                changed.wait(lock);
                continue;
            }
            Job job = std::move(*it);
            queue.erase(it);
            if (job.strand) { strandRunning[job.strand] = true; }
            running.pushBack(job.ticket);
            lock.unlock();
            const variant8 r = job.work();
            lock.lock();
            if (job.strand) { strandRunning[job.strand] = false; }
            running.erase(yr::find(running.begin(), running.end(), job.ticket));
            done.pushBack({ job.ticket, std::move(job.handler), r });
            changed.notify_all();
        }
    }
}
