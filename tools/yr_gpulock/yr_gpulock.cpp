// yr_gpulock — GPU 시험 잠금을 잡은 채 명령 하나를 돌리는 호스트 도구(spec-04p G8f).
//
//   yr_gpulock [--lock-timeout <초>] [--no-wait] [--lock-shared] [--lock-name <이름>] -- <명령> [인자...]
//
// 시험 앱(yerm_gputest_<b>)과 같은 잠금(tests/gpu/yr_gputest_lock.h, 이름 yerm_gpu_test)을 잡고 명령을 돌린 뒤 놓습니다.
// 기본은 배타(성능 측정·손으로 돌림), --lock-shared 면 공유(동작 시험). --lock-name 은 다른 잠금(예: android 기기
// yerm_gpu_android_<시리얼>, 늘 배타로 씀)을 잡습니다.
// scripts/gputest_android·gputest_web 이 자기를 이것으로 감쌉니다(기기·브라우저 쪽 앱은 잠금을 모르므로).
// 명령의 환경에 YR_GPULOCK_HELD=1 을 둡니다. 그 안의 시험 앱·yr_gpulock 은 다시 잡지 않습니다.
// 환경에 이미 YR_GPULOCK_HELD=1 이 있으면(부모 yr_gpulock 이 둔 표지) 잡지 않고 명령만 돌립니다.
//
// 명령 실행:
//   Windows  -- 뒤의 명령줄을 글자 그대로 "%ComSpec% /d /s /c "<명령줄>"" 로 돌립니다(배치 파일도 됨).
//   linux    -- 뒤의 인자를 execvp 로 돌립니다.
// 종료 코드: 명령의 종료 코드. 잠금을 못 잡았거나(상한·기다리지 않기) 인자가 틀렸거나 명령을 못 띄우면 1(이유를 출력).
// Ctrl+C 는 명령이 받습니다. 이 도구는 명령이 끝날 때까지 기다린 뒤 놓습니다.

#include "yr_gputest_lock.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

int main(int argc, char** argv) {
    bool wait = true;
    yr::GpuTestLock::Mode mode = yr::GpuTestLock::Mode::EXCLUSIVE;
    const char* name = yr::GpuTestLock::NAME;
    int timeout = yr::GpuTestLock::DEFAULT_TIMEOUT_SECONDS;
    int cmd = -1;   // -- 다음 인자의 번호
    for(int i = 1; i < argc; ++i) {
        if(std::strcmp(argv[i], "--") == 0) { cmd = i + 1; break; }
        else if(std::strcmp(argv[i], "--no-wait") == 0) { wait = false; }
        else if(std::strcmp(argv[i], "--lock-shared") == 0) { mode = yr::GpuTestLock::Mode::SHARED; }
        else if(std::strcmp(argv[i], "--lock-name") == 0) {
            if(i + 1 >= argc || !*argv[i + 1]) {
                std::printf("[yr_gpulock] FAIL --lock-name needs a name\n");
                return 1;
            }
            name = argv[++i];
        }
        else if(std::strcmp(argv[i], "--lock-timeout") == 0) {
            char* end = nullptr;
            const long v = i + 1 < argc ? std::strtol(argv[i + 1], &end, 10) : -1;
            if(i + 1 >= argc || end == argv[i + 1] || *end || v < 0 || v > 86400) {
                std::printf("[yr_gpulock] FAIL bad --lock-timeout %s (0..86400 seconds)\n", i + 1 < argc ? argv[i + 1] : "(none)");
                return 1;
            }
            timeout = int(v);
            ++i;
        }
        else {
            std::printf("[yr_gpulock] FAIL unknown argument: %s\n", argv[i]);
            cmd = -1;
            break;
        }
    }
    if(cmd < 0 || cmd >= argc) {
        std::printf("usage: yr_gpulock [--lock-timeout <seconds>] [--no-wait] [--lock-shared] [--lock-name <name>] -- <command> [args...]\n");
        return 1;
    }

    yr::GpuTestLock lock;
    const char* held = std::getenv(yr::GpuTestLock::HELD_ENV);
    if(!(held && std::strcmp(held, "1") == 0)) {
        const yr::GpuTestLock::Result r = lock.acquire(mode, wait, timeout, "yr_gpulock", name);
        if(r != yr::GpuTestLock::Result::ACQUIRED) {
            std::printf("[yr_gpulock] FAIL lock: %s\n", lock.reason().c_str());
            return 1;
        }
        if(lock.waitedMs() >= 100) {
            std::printf("[yr_gpulock] lock %s acquired after %lld ms (%s)\n", name, static_cast<long long>(lock.waitedMs()),
                yr::GpuTestLock::modeName(mode));
        }
    }
    std::fflush(stdout);

#ifdef _WIN32
    // 명령줄 원문에서 -- 뒤를 그대로 씁니다(배치의 %* 처럼 따옴표가 이미 붙어 있음). 토큰 경계는 따옴표만 보고 셉니다.
    const wchar_t* line = GetCommandLineW();
    const wchar_t* rest = nullptr;
    {
        const wchar_t* p = line;
        bool first = true;
        while(*p) {
            while(*p == L' ' || *p == L'\t') { ++p; }
            if(!*p) { break; }
            const wchar_t* tokenStart = p;
            bool quoted = false;
            while(*p && (quoted || (*p != L' ' && *p != L'\t'))) {
                if(*p == L'"') { quoted = !quoted; }
                ++p;
            }
            if(!first && p - tokenStart == 2 && tokenStart[0] == L'-' && tokenStart[1] == L'-') {
                while(*p == L' ' || *p == L'\t') { ++p; }
                rest = p;
                break;
            }
            first = false;
        }
    }
    if(!rest || !*rest) {
        std::printf("[yr_gpulock] FAIL no command after --\n");
        return 1;
    }
    const wchar_t* comspec = _wgetenv(L"ComSpec");
    std::wstring child = L"\"";
    child += comspec && *comspec ? comspec : L"cmd.exe";
    child += L"\" /d /s /c \"";
    child += rest;
    child += L"\"";

    SetEnvironmentVariableW(L"YR_GPULOCK_HELD", L"1");
    SetConsoleCtrlHandler(nullptr, TRUE);   // Ctrl+C 는 명령이 받고, 이 도구는 명령이 끝날 때까지 남아 잠금을 쥡니다
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(nullptr, &child[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::printf("[yr_gpulock] FAIL cannot start command, error %lu\n", GetLastError());
        return 1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    lock.release();
    return int(code);
#else
    setenv(yr::GpuTestLock::HELD_ENV, "1", 1);
    std::signal(SIGINT, SIG_IGN);   // Ctrl+C 는 명령이 받고, 이 도구는 명령이 끝날 때까지 남아 잠금을 쥡니다
    const pid_t pid = fork();
    if(pid < 0) {
        std::printf("[yr_gpulock] FAIL fork failed\n");
        return 1;
    }
    if(pid == 0) {
        std::signal(SIGINT, SIG_DFL);
        execvp(argv[cmd], argv + cmd);
        std::printf("[yr_gpulock] FAIL cannot start %s\n", argv[cmd]);
        std::fflush(stdout);
        _exit(127);
    }
    int status = 0;
    while(waitpid(pid, &status, 0) < 0) {
        if(errno != EINTR) { std::printf("[yr_gpulock] FAIL waitpid failed\n"); return 1; }
    }
    lock.release();
    if(WIFEXITED(status)) { return WEXITSTATUS(status); }
    if(WIFSIGNALED(status)) { return 128 + WTERMSIG(status); }
    return 1;
#endif
}
