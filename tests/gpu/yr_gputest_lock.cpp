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

    GpuTestLock::~GpuTestLock() {
        release();
#ifdef _WIN32
        if(handle) { CloseHandle(handle); handle = nullptr; }
#endif
    }

    GpuTestLock::Result GpuTestLock::acquire(bool wait, int timeoutSeconds, const char* tag) {
        waited = 0;
        abandoned = false;
        why.clear();
        const auto start = std::chrono::steady_clock::now();
#ifdef _WIN32
        if(owned) { return Result::ACQUIRED; }
        if(!handle) {
            const std::string name = std::string("Local\\") + NAME;
            handle = CreateMutexA(nullptr, FALSE, name.c_str());
            if(!handle) {
                why = "CreateMutex " + name + " failed, error " + std::to_string(GetLastError());
                return Result::FAILED;
            }
        }
        DWORD r = WaitForSingleObject(handle, 0);
        if(r == WAIT_TIMEOUT) {
            if(!wait) {
                why = std::string("another GPU test holds ") + NAME + " (no wait)";
                return Result::BUSY;
            }
            std::printf("[%s] another GPU test holds %s, waiting up to %d s\n", tag, NAME, timeoutSeconds);
            std::fflush(stdout);
            r = WaitForSingleObject(handle, DWORD(timeoutSeconds) * 1000u);
        }
        waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        if(r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) {
            owned = true;
            abandoned = r == WAIT_ABANDONED;
            return Result::ACQUIRED;
        }
        if(r == WAIT_TIMEOUT) {
            why = std::string("another GPU test held ") + NAME + " for " + std::to_string(timeoutSeconds) + " s";
            return Result::TIMEOUT;
        }
        why = "WaitForSingleObject failed, error " + std::to_string(GetLastError());
        return Result::FAILED;
#elif YR_GPUTEST_LOCK_SUPPORTED
        if(fd >= 0) { return Result::ACQUIRED; }
        const char* dir = std::getenv("XDG_RUNTIME_DIR");
        const std::string path = std::string(dir && *dir ? dir : "/tmp") + "/" + NAME + ".lock";
        const int f = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if(f < 0) {
            why = "open " + path + " failed: " + std::strerror(errno);
            return Result::FAILED;
        }
        bool told = false;
        const auto deadline = start + std::chrono::seconds(timeoutSeconds);
        while(flock(f, LOCK_EX | LOCK_NB) != 0) {
            if(errno == EINTR) { continue; }
            if(errno != EWOULDBLOCK) {
                why = "flock " + path + " failed: " + std::strerror(errno);
                close(f);
                return Result::FAILED;
            }
            if(!wait) {
                why = std::string("another GPU test holds ") + path + " (no wait)";
                close(f);
                return Result::BUSY;
            }
            if(std::chrono::steady_clock::now() >= deadline) {
                waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
                why = std::string("another GPU test held ") + path + " for " + std::to_string(timeoutSeconds) + " s";
                close(f);
                return Result::TIMEOUT;
            }
            if(!told) {
                std::printf("[%s] another GPU test holds %s, waiting up to %d s\n", tag, path.c_str(), timeoutSeconds);
                std::fflush(stdout);
                told = true;
            }
            // flock 에는 시간 상한이 없어 짧게 자며 다시 봅니다.
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        fd = f;
        waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        return Result::ACQUIRED;
#else
        (void)wait; (void)timeoutSeconds; (void)tag; (void)start;
        why = "no GPU test lock on this platform";
        return Result::UNSUPPORTED;
#endif
    }

    void GpuTestLock::release() {
#ifdef _WIN32
        if(owned) { ReleaseMutex(handle); owned = false; }
#elif YR_GPUTEST_LOCK_SUPPORTED
        if(fd >= 0) { close(fd); fd = -1; }   // 닫으면 flock 이 풀립니다
#endif
    }
}
