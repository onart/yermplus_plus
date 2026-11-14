#include "yr_tool_game.h"

#include "../../src/core/yr_engine_dll.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <utility>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

namespace yr::tool {

    namespace fs = std::filesystem;

    namespace {
        std::wstring wide(const std::string& s) {
            if (s.empty()) { return std::wstring(); }
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
            std::wstring w(size_t(n > 0 ? n : 0), L'\0');
            if (n > 0) { MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n); }
            return w;
        }

        fs::path tempFolder() {
            wchar_t buffer[MAX_PATH + 1];
            const DWORD n = GetTempPathW(MAX_PATH + 1, buffer);
            fs::path base = n ? fs::path(std::wstring(buffer, n)) : fs::temp_directory_path();
            return base / L"ouroboros" / std::to_wstring(GetCurrentProcessId());
        }

        std::atomic<uint32_t> gCopies{ 0 };
    }

    // ------------------------------------------------------------------ GameModule

    bool GameModule::load(const std::string& dll, std::string* reason) {
        if (module_) {
            *reason = "already loaded";
            return false;
        }
        dll_ = dll;
        abi_ = 0;
        std::error_code ec;
        const fs::path source = fs::u8path(dll);
        if (!fs::is_regular_file(source, ec)) {
            *reason = "not found " + dll;
            return false;
        }
        const fs::path folder = tempFolder();
        fs::create_directories(folder, ec);
        const fs::path copy = folder / (source.stem().wstring() + L"." + std::to_wstring(++gCopies) + L".dll");
        if (!fs::copy_file(source, copy, fs::copy_options::overwrite_existing, ec)) {
            *reason = "copy failed " + copy.u8string() + " (" + ec.message() + ")";
            return false;
        }
        HMODULE m = LoadLibraryW(copy.c_str());
        if (!m) {
            *reason = "LoadLibrary failed " + std::to_string(GetLastError());
            fs::remove(copy, ec);
            return false;
        }
        using Entry = const GameEntry* (*)();
        const Entry entry = reinterpret_cast<Entry>(reinterpret_cast<void*>(GetProcAddress(m, "yrGameEntry")));
        const GameEntry* e = entry ? entry() : nullptr;
        if (!e || !e->registerParts) {
            *reason = "no yrGameEntry (build it with yr_add_game_dll)";
            FreeLibrary(m);
            fs::remove(copy, ec);
            return false;
        }
        abi_ = e->abi;
        if (e->abi != YR_ENGINE_ABI) {
            *reason = "engine version " + std::to_string(e->abi) + " differs from the tool's " + std::to_string(YR_ENGINE_ABI) + " (rebuild the game)";
            FreeLibrary(m);
            fs::remove(copy, ec);
            return false;
        }
        module_ = m;
        parts_ = e->registerParts;
        copy_ = copy.u8string();
        return true;
    }

    void GameModule::unload() {
        if (!module_) { return; }
        HMODULE m = static_cast<HMODULE>(module_);
#if defined(YR_ENGINE_DLL)
        MODULEINFO info{};
        if (GetModuleInformation(GetCurrentProcess(), m, &info, sizeof(info))) {
            detail::forgetModuleCode(info.lpBaseOfDll, size_t(info.SizeOfImage));
        }
#endif
        FreeLibrary(m);
        module_ = nullptr;
        parts_ = nullptr;
        std::error_code ec;
        fs::remove(fs::u8path(copy_), ec);
        copy_.clear();
    }

    void GameModule::removeTemp(uint32_t pid) {
        std::error_code ec;
        fs::path folder = tempFolder();
        if (pid) { folder = folder.parent_path() / std::to_wstring(pid); }
        fs::remove_all(folder, ec);
        // 부모(%TEMP%\ouroboros)는 비었을 때만
        fs::remove(folder.parent_path(), ec);
    }

    void GameModule::sweepTemp() {
        std::error_code ec;
        const fs::path root = tempFolder().parent_path();
        if (!fs::is_directory(root, ec)) { return; }
        std::vector<fs::path> dead;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (name.empty() || name.find_first_not_of(L"0123456789") != std::wstring::npos || name.size() > 10) { continue; }
            const DWORD pid = DWORD(std::wcstoul(name.c_str(), nullptr, 10));
            HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
            const bool alive = h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
            if (h) { CloseHandle(h); }
            if (!alive) { dead.push_back(it->path()); }
        }
        for (const fs::path& p : dead) { fs::remove_all(p, ec); }
        fs::remove(root, ec);
    }

    // ------------------------------------------------------------------ ChildProcess

    ChildProcess::~ChildProcess() { stop(); }

    bool ChildProcess::start(const std::string& commandLine, const std::string& workDir, std::string* reason) {
        if (process_) {
            *reason = "already running";
            return false;
        }
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
            *reason = "CreatePipe failed " + std::to_string(GetLastError());
            return false;
        }
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = writeEnd;
        si.hStdError = writeEnd;
        PROCESS_INFORMATION pi{};
        std::wstring line = wide(commandLine);
        const std::wstring dir = wide(workDir);
        const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                                       nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi);
        const DWORD error = GetLastError();
        CloseHandle(writeEnd);
        if (nul != INVALID_HANDLE_VALUE) { CloseHandle(nul); }
        if (!ok) {
            CloseHandle(readEnd);
            *reason = "CreateProcess failed " + std::to_string(error);
            return false;
        }
        // 작업 개체: 멈추기·툴 끝(핸들 닫힘)이 손자까지 내림. 띄운 뒤 넣기 전에 손자가 생기지 않게 멈춘 채로 띄움.
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
            limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
            AssignProcessToJobObject(job, pi.hProcess);
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        pid_ = uint32_t(pi.dwProcessId);
        job_ = job;
        read_ = readEnd;
        eof_ = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lines_.clear();
            partial_.clear();
        }
        reader_ = std::thread([this] {
            char buffer[4096];
            for (;;) {
                DWORD got = 0;
                if (!ReadFile(static_cast<HANDLE>(read_), buffer, sizeof(buffer), &got, nullptr) || got == 0) { break; }
                std::lock_guard<std::mutex> lock(mutex_);
                for (DWORD i = 0; i < got; ++i) {
                    const char c = buffer[i];
                    if (c == '\n') {
                        if (!partial_.empty() && partial_.back() == '\r') { partial_.pop_back(); }
                        lines_.push_back(std::move(partial_));
                        partial_.clear();
                    }
                    else { partial_.push_back(c); }
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            if (!partial_.empty()) {
                if (partial_.back() == '\r') { partial_.pop_back(); }
                lines_.push_back(std::move(partial_));
                partial_.clear();
            }
            eof_ = true;
        });
        return true;
    }

    void ChildProcess::drain(std::vector<std::string>* out) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::string& l : lines_) { out->push_back(std::move(l)); }
        lines_.clear();
    }

    bool ChildProcess::running() const {
        return process_ && WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_TIMEOUT;
    }

    bool ChildProcess::finished(int* exitCode) {
        if (!process_ || WaitForSingleObject(static_cast<HANDLE>(process_), 0) != WAIT_OBJECT_0) { return false; }
        // 손자가 파이프를 쥐고 있으면 작업 개체째 내림(빌드의 cmd 가 끝났는데 mspdbsrv 등이 남은 경우)
        if (!eof_ && job_) { TerminateJobObject(static_cast<HANDLE>(job_), 1); }
        if (!eof_) { return false; }
        DWORD code = 0;
        GetExitCodeProcess(static_cast<HANDLE>(process_), &code);
        *exitCode = int(code);
        reset();
        return true;
    }

    void ChildProcess::stop() {
        if (!process_) { return; }
        if (job_) { TerminateJobObject(static_cast<HANDLE>(job_), 1); }
        else { TerminateProcess(static_cast<HANDLE>(process_), 1); }
        WaitForSingleObject(static_cast<HANDLE>(process_), 5000);   // 끝내기는 비동기 — 돌아온 뒤에는 끝난 것
        reset();
    }

    void ChildProcess::reset() {
        if (reader_.joinable()) { reader_.join(); }
        if (read_) { CloseHandle(static_cast<HANDLE>(read_)); read_ = nullptr; }
        if (job_) { CloseHandle(static_cast<HANDLE>(job_)); job_ = nullptr; }
        if (process_) { CloseHandle(static_cast<HANDLE>(process_)); process_ = nullptr; }
    }

    // ------------------------------------------------------------------ GameBuild

    GameBuild::~GameBuild() { stop(); }

    std::string GameBuild::engineMsvc() {
        return "14." + std::to_string(_MSC_VER - 1900);
    }

    std::string GameBuild::exeFolder() {
        std::wstring buffer(MAX_PATH, L'\0');
        for (;;) {
            const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
            if (n == 0) { return std::string(); }
            if (n < buffer.size()) {
                buffer.resize(n);
                break;
            }
            buffer.resize(buffer.size() * 2);
        }
        return fs::path(buffer).parent_path().u8string();
    }

    bool GameBuild::start(const Plan& plan) {
        if (result_ == Result::RUNNING) { return false; }
        if (thread_.joinable()) { thread_.join(); }
        stopping_ = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lines_.clear();
            pendingDetail_.clear();
        }
        detail_.clear();
        result_ = Result::RUNNING;
        thread_ = std::thread([this, plan] { run(plan); });
        return true;
    }

    GameBuild::Result GameBuild::poll(std::vector<std::string>* out) {
        const Result r = result_;
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::string& l : lines_) { out->push_back(std::move(l)); }
        lines_.clear();
        if (r != Result::RUNNING) {
            if (thread_.joinable()) { thread_.join(); }
            detail_ = pendingDetail_;
        }
        return r;
    }

    void GameBuild::stop() {
        stopping_ = true;
        if (thread_.joinable()) { thread_.join(); }
    }

    void GameBuild::run(Plan plan) {
        auto say = [this](std::string line) {
            std::lock_guard<std::mutex> lock(mutex_);
            lines_.push_back(std::move(line));
        };
        auto finish = [this](Result r, std::string detail) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pendingDetail_ = std::move(detail);
            }
            result_ = r;
        };
        // 자식 하나를 끝까지 돌리며 줄을 넘김. 멈추면 false.
        auto runChild = [this, &say](const std::string& command, const std::string& dir, std::vector<std::string>* keep, int* code) {
            std::string reason;
            if (!child_.start(command, dir, &reason)) {
                say("[build] " + reason);
                *code = -1;
                return true;
            }
            std::vector<std::string> got;
            for (;;) {
                if (stopping_) {
                    child_.stop();
                    return false;
                }
                const bool done = child_.finished(code);
                got.clear();
                child_.drain(&got);
                for (std::string& l : got) {
                    if (keep) { keep->push_back(l); }
                    else { say(std::move(l)); }
                }
                if (done) { return true; }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        };

        // ---- VS 찾기: 설정의 폴더, 아니면 vswhere 의 설치 중 엔진과 같은 MSVC 판 ----
        const std::string want = engineMsvc();
        auto msvcOf = [](const fs::path& vs) {
            std::ifstream f(vs / "VC" / "Auxiliary" / "Build" / "Microsoft.VCToolsVersion.default.txt");
            std::string v;
            std::getline(f, v);
            while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) { v.pop_back(); }
            return v;
        };
        auto sameMsvc = [&want](const std::string& v) { return v.size() >= want.size() && v.compare(0, want.size(), want) == 0 && (v.size() == want.size() || v[want.size()] == '.'); };
        std::error_code ec;
        fs::path vs;
        if (!plan.visualStudio.empty()) {
            vs = fs::u8path(plan.visualStudio);
            const std::string v = msvcOf(vs);
            if (v.empty()) { finish(Result::NO_VS, "no MSVC in " + plan.visualStudio); return; }
            if (!sameMsvc(v)) { finish(Result::VS_VERSION, "MSVC " + v + " in " + plan.visualStudio); return; }
        }
        else {
            wchar_t pf[MAX_PATH];
            const DWORD n = GetEnvironmentVariableW(L"ProgramFiles(x86)", pf, MAX_PATH);
            const fs::path vswhere = fs::path(n && n < MAX_PATH ? std::wstring(pf, n) : std::wstring(L"C:\\Program Files (x86)")) / L"Microsoft Visual Studio" / L"Installer" / L"vswhere.exe";
            if (!fs::is_regular_file(vswhere, ec)) { finish(Result::NO_VS, "no vswhere"); return; }
            std::vector<std::string> installs;
            int code = 0;
            if (!runChild("\"" + vswhere.u8string() + "\" -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath -utf8",
                          std::string(), &installs, &code)) {
                finish(Result::FAILED, "stopped");
                return;
            }
            std::string seen;
            for (const std::string& i : installs) {
                if (i.empty()) { continue; }
                const std::string v = msvcOf(fs::u8path(i));
                if (v.empty()) { continue; }
                if (sameMsvc(v)) {
                    vs = fs::u8path(i);
                    break;
                }
                seen += (seen.empty() ? "" : ", ") + v;
            }
            if (vs.empty()) {
                if (seen.empty()) { finish(Result::NO_VS, "no Visual Studio with C++ tools"); }
                else { finish(Result::VS_VERSION, "MSVC " + seen); }
                return;
            }
        }
        const fs::path vcvars = vs / "VC" / "Auxiliary" / "Build" / "vcvars64.bat";
        const fs::path cmakeDir = vs / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake";
        const fs::path cmake = cmakeDir / "CMake" / "bin" / "cmake.exe", ninja = cmakeDir / "Ninja" / "ninja.exe";
        if (!fs::is_regular_file(vcvars, ec) || !fs::is_regular_file(cmake, ec) || !fs::is_regular_file(ninja, ec)) {
            finish(Result::NO_VS, "no vcvars64, CMake or Ninja in " + vs.u8string());
            return;
        }
        say("[build] Visual Studio " + vs.u8string() + " (MSVC " + msvcOf(vs) + ")");

        // ---- 구성·빌드: vcvars64 환경에서 VS 의 CMake·Ninja ----
        auto slash = [](std::string s) {
            for (char& c : s) { if (c == '\\') { c = '/'; } }
            return s;
        };
        const std::string q = "\"";
        const std::string command = "cmd.exe /d /s /c \"" + q + vcvars.u8string() + q + " >nul && set \"VSLANG=1033\" && "
            + q + cmake.u8string() + q + " -S " + q + slash(plan.code) + q + " -B " + q + slash(plan.build) + q + " -G Ninja"
            + " " + q + "-DCMAKE_MAKE_PROGRAM=" + slash(ninja.u8string()) + q + " -DCMAKE_BUILD_TYPE=" + plan.config
            + " " + q + "-DYERM_ENGINE_DIR=" + slash(plan.engineDir) + q + " -DYERM_BACKENDS=" + plan.backend
            + " && " + q + cmake.u8string() + q + " --build " + q + slash(plan.build) + q + "\"";
        int code = 0;
        if (!runChild(command, plan.code, nullptr, &code)) {
            finish(Result::FAILED, "stopped");
            return;
        }
        if (code != 0) {
            finish(Result::FAILED, "exit code " + std::to_string(code));
            return;
        }
        std::ifstream f(fs::u8path(plan.build) / ("yerm_game_" + plan.backend + ".txt"));
        std::string dll;
        std::getline(f, dll);
        while (!dll.empty() && (dll.back() == '\r' || dll.back() == ' ')) { dll.pop_back(); }
        if (dll.empty() || !fs::is_regular_file(fs::u8path(dll), ec)) {
            finish(Result::FAILED, "no game dll (yr_add_game_dll in code/CMakeLists.txt?)");
            return;
        }
        finish(Result::OK, dll);
    }
}
