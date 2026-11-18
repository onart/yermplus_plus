#include "yr_gputest_lock.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif YR_GPUTEST_LOCK_SUPPORTED
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace yr {

    const char* const GpuTestLock::NAME = "yerm_gpu_test";
    const char* const GpuTestLock::HELD_ENV = "YR_GPULOCK_HELD";

#if YR_GPUTEST_LOCK_SUPPORTED
    namespace {
        // 플랫폼 잠금 파일 한 개: 열기 · 기다리지 않고 잡아 보기(1 잡음, 0 남이 쥠, -1 오류) · 놓기 · 닫기.
#ifdef _WIN32
        using LockFile = HANDLE;
        const LockFile NO_FILE = INVALID_HANDLE_VALUE;

        std::string lockPath(const char* name) {
            char dir[MAX_PATH + 1] = {};
            const DWORD n = GetTempPathA(MAX_PATH + 1, dir);
            return std::string(n ? dir : ".\\") + name + ".lock";
        }

        LockFile openLock(const std::string& path, std::string& why) {
            const HANDLE h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if(h == INVALID_HANDLE_VALUE) { why = "open " + path + " failed, error " + std::to_string(GetLastError()); }
            return h;
        }

        int tryLock(LockFile f, bool exclusive, std::string& why) {
            OVERLAPPED ov{};
            if(LockFileEx(f, (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0) | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) { return 1; }
            const DWORD e = GetLastError();
            if(e == ERROR_LOCK_VIOLATION || e == ERROR_IO_PENDING) { return 0; }
            why = "LockFileEx failed, error " + std::to_string(e);
            return -1;
        }

        void unlock(LockFile f) {
            OVERLAPPED ov{};
            UnlockFileEx(f, 0, 1, 0, &ov);
        }

        void closeLock(LockFile f) { CloseHandle(f); }
#else
        using LockFile = int;
        const LockFile NO_FILE = -1;

        std::string lockPath(const char* name) {
            const char* dir = std::getenv("XDG_RUNTIME_DIR");
            return std::string(dir && *dir ? dir : "/tmp") + "/" + name + ".lock";
        }

        LockFile openLock(const std::string& path, std::string& why) {
            const int f = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
            if(f < 0) { why = "open " + path + " failed: " + std::strerror(errno); }
            return f;
        }

        int tryLock(LockFile f, bool exclusive, std::string& why) {
            for(;;) {
                if(flock(f, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0) { return 1; }
                if(errno == EINTR) { continue; }
                if(errno == EWOULDBLOCK) { return 0; }
                why = std::string("flock failed: ") + std::strerror(errno);
                return -1;
            }
        }

        void unlock(LockFile f) { flock(f, LOCK_UN); }

        void closeLock(LockFile f) { close(f); }
#endif
    }
#endif

    GpuTestLock::~GpuTestLock() {
        release();
    }

    GpuTestLock::Result GpuTestLock::acquire(Mode mode, bool wait, int timeoutSeconds, const char* tag, const char* name) {
        waited = 0;
        why.clear();
#if YR_GPUTEST_LOCK_SUPPORTED
#ifdef _WIN32
        if(file) { return Result::ACQUIRED; }
#else
        if(fd >= 0) { return Result::ACQUIRED; }
#endif
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::seconds(timeoutSeconds);
        const bool exclusive = mode == Mode::EXCLUSIVE;
        const std::string path = lockPath(name);
        const LockFile main = openLock(path, why);
        if(main == NO_FILE) { return Result::FAILED; }
        const LockFile gate = openLock(lockPath((std::string(name) + "_gate").c_str()), why);
        if(gate == NO_FILE) { closeLock(main); return Result::FAILED; }
        bool gateHeld = false;   // 배타만 문을 쥔 채 기다림
        bool told = false;
        Result r = Result::ACQUIRED;
        for(;;) {
            int got = 0;
            if(exclusive) {
                if(!gateHeld) {
                    const int g = tryLock(gate, true, why);
                    if(g < 0) { r = Result::FAILED; break; }
                    gateHeld = g == 1;
                }
                if(gateHeld) { got = tryLock(main, true, why); }
            }
            else {
                const int g = tryLock(gate, true, why);
                if(g < 0) { r = Result::FAILED; break; }
                if(g == 1) {
                    got = tryLock(main, false, why);
                    unlock(gate);
                }
            }
            if(got < 0) { r = Result::FAILED; break; }
            if(got == 1) { break; }
            if(!wait) {
                why = std::string("another GPU test holds ") + path + " (no wait, " + modeName(mode) + ")";
                r = Result::BUSY;
                break;
            }
            if(std::chrono::steady_clock::now() >= deadline) {
                why = std::string("another GPU test held ") + path + " for " + std::to_string(timeoutSeconds) + " s (" + modeName(mode) + ")";
                r = Result::TIMEOUT;
                break;
            }
            if(!told) {
                std::printf("[%s] another GPU test holds %s, waiting up to %d s (%s)\n", tag, path.c_str(), timeoutSeconds, modeName(mode));
                std::fflush(stdout);
                told = true;
            }
            // 두 OS 다 잠금 기다림에 시간 상한이 없어 짧게 자며 다시 봅니다.
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if(gateHeld) { unlock(gate); }
        closeLock(gate);
        waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        if(r != Result::ACQUIRED) {
            closeLock(main);
            return r;
        }
#ifdef _WIN32
        file = main;
#else
        fd = main;
#endif
        return Result::ACQUIRED;
#else
        (void)mode; (void)wait; (void)timeoutSeconds; (void)tag; (void)name;
        why = "no GPU test lock on this platform";
        return Result::UNSUPPORTED;
#endif
    }

    void GpuTestLock::release() {
#ifdef _WIN32
        if(file) {
            unlock(file);
            closeLock(file);   // 닫으면 남은 잠금도 풀립니다
            file = nullptr;
        }
#elif YR_GPUTEST_LOCK_SUPPORTED
        if(fd >= 0) { close(fd); fd = -1; }   // 닫으면 flock 이 풀립니다
#endif
    }
}
