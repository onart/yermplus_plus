#include "yr_tool_game.h"

#include "../../src/core/yr_engine_dll.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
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
        std::wstring wide(const String& s) {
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

    bool GameModule::load(const String& dll, String* reason) {
        if (module_) {
            *reason = "already loaded";
            return false;
        }
        dll_ = dll.clone();
        abi_ = 0;
        std::error_code ec;
        const fs::path source = fs::u8path(dll.cStr());
        if (!fs::is_regular_file(source, ec)) {
            *reason = "not found " + dll;
            return false;
        }
        const fs::path folder = tempFolder();
        fs::create_directories(folder, ec);
        const fs::path copy = folder / (source.stem().wstring() + L"." + std::to_wstring(++gCopies) + L".dll");
        if (!fs::copy_file(source, copy, fs::copy_options::overwrite_existing, ec)) {
            *reason = "copy failed " + String(copy.u8string().c_str()) + " (" + ec.message().c_str() + ")";
            return false;
        }
        HMODULE m = LoadLibraryW(copy.c_str());
        if (!m) {
            *reason = "LoadLibrary failed " + String::number(GetLastError());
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
            *reason = "engine version " + String::number(e->abi) + " differs from the tool's " + String::number(YR_ENGINE_ABI) + " (rebuild the game)";
            FreeLibrary(m);
            fs::remove(copy, ec);
            return false;
        }
        if (e->modules != YR_ENGINE_MODULES) {
            *reason = "engine modules " + String::number(e->modules) + " differ from the tool's " + String::number(uint32_t(YR_ENGINE_MODULES)) + " (rebuild the game)";
            FreeLibrary(m);
            fs::remove(copy, ec);
            return false;
        }
        module_ = m;
        parts_ = e->registerParts;
        copy_ = String(copy.u8string().c_str());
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
        fs::remove(fs::u8path(copy_.cStr()), ec);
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
        Array<fs::path> dead;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (name.empty() || name.find_first_not_of(L"0123456789") != std::wstring::npos || name.size() > 10) { continue; }
            const DWORD pid = DWORD(std::wcstoul(name.c_str(), nullptr, 10));
            HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
            const bool alive = h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
            if (h) { CloseHandle(h); }
            if (!alive) { dead.pushBack(it->path()); }
        }
        for (const fs::path& p : dead) { fs::remove_all(p, ec); }
        fs::remove(root, ec);
    }

    // ------------------------------------------------------------------ ChildProcess

    ChildProcess::~ChildProcess() { stop(); }

    bool ChildProcess::start(const String& commandLine, const String& workDir, String* reason) {
        if (process_) {
            *reason = "already running";
            return false;
        }
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
            *reason = "CreatePipe failed " + String::number(GetLastError());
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
            *reason = "CreateProcess failed " + String::number(error);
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
            Array<String> dropped;   // 앞 실행이 남긴 것(읽는 스레드는 reset 에서 이미 거둠)
            lines_.drain(&dropped);
        }
        reader_ = std::thread([this] {
            char buffer[4096];
            String partial;   // 아직 줄바꿈이 오지 않은 끝 — 이 스레드만
            for (;;) {
                DWORD got = 0;
                if (!ReadFile(static_cast<HANDLE>(read_), buffer, sizeof(buffer), &got, nullptr) || got == 0) { break; }
                for (DWORD i = 0; i < got; ++i) {
                    const char c = buffer[i];
                    if (c == '\n') {
                        if (!partial.empty() && partial.back() == '\r') { partial.popBack(); }
                        lines_.push(std::move(partial));
                        partial.clear();
                    }
                    else { partial.pushBack(c); }
                }
            }
            if (!partial.empty()) {
                if (partial.back() == '\r') { partial.popBack(); }
                lines_.push(std::move(partial));
                partial.clear();
            }
            eof_ = true;
        });
        return true;
    }

    void ChildProcess::drain(Array<String>* out) { lines_.drain(out); }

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

    String GameBuild::engineMsvc() {
        return "14." + String::number(_MSC_VER - 1900);
    }

    String GameBuild::exeFolder() {
        std::wstring buffer(MAX_PATH, L'\0');
        for (;;) {
            const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
            if (n == 0) { return String(); }
            if (n < buffer.size()) {
                buffer.resize(n);
                break;
            }
            buffer.resize(buffer.size() * 2);
        }
        return String(fs::path(buffer).parent_path().u8string().c_str());
    }

    String GameBuild::engineSource() {
#ifdef YR_ENGINE_SOURCE_ROOT
        return String(YR_ENGINE_SOURCE_ROOT);
#else
        return String();
#endif
    }

    bool GameBuild::start(const Plan& plan) {
        if (result_ == Result::RUNNING) { return false; }
        if (thread_.joinable()) { thread_.join(); }
        stopping_ = false;
        {
            Array<String> dropped;   // 앞 빌드가 남긴 줄(작업 스레드는 위에서 거둠)
            lines_.drain(&dropped);
        }
        pendingDetail_.clear();
        pendingSymbols_.clear();
        detail_.clear();
        symbols_.clear();
        result_ = Result::RUNNING;
        thread_ = std::thread([this, plan] { run(plan); });
        return true;
    }

    GameBuild::Result GameBuild::poll(Array<String>* out) {
        const Result r = result_;   // 먼저 읽음 — 끝났으면 그 앞에 넣은 줄이 아래에서 다 나옴
        lines_.drain(out);
        if (r != Result::RUNNING) {
            if (thread_.joinable()) { thread_.join(); }
            detail_ = pendingDetail_.clone();
            symbols_ = pendingSymbols_.clone();
        }
        return r;
    }

    void GameBuild::stop() {
        stopping_ = true;
        if (thread_.joinable()) { thread_.join(); }
    }

    void GameBuild::run(Plan plan) {
        auto say = [this](String line) { lines_.push(std::move(line)); };
        auto finish = [this](Result r, String detail, String symbols = String()) {
            pendingDetail_ = std::move(detail);   // result_ 보다 먼저(poll 은 끝난 result_ 를 본 뒤 join 하고 읽음)
            pendingSymbols_ = std::move(symbols);
            result_ = r;
        };
        // 자식 하나를 끝까지 돌리며 줄을 넘김. 멈추면 false.
        auto runChild = [this, &say](const String& command, const String& dir, Array<String>* keep, int* code) {
            String reason;
            if (!child_.start(command, dir, &reason)) {
                say("[build] " + reason);
                *code = -1;
                return true;
            }
            Array<String> got;
            for (;;) {
                if (stopping_) {
                    child_.stop();
                    return false;
                }
                const bool done = child_.finished(code);
                got.clear();
                child_.drain(&got);
                for (String& l : got) {
                    if (keep) { keep->pushBack(std::move(l)); }
                    else { say(std::move(l)); }
                }
                if (done) { return true; }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        };

        // ---- VS 찾기: 설정의 폴더, 아니면 vswhere 의 설치 중 엔진과 같은 MSVC 판 ----
        const String want = engineMsvc();
        auto msvcOf = [](const fs::path& vs) {
            std::ifstream f(vs / "VC" / "Auxiliary" / "Build" / "Microsoft.VCToolsVersion.default.txt");
            std::string line;
            std::getline(f, line);
            String v(line.data(), line.size());
            while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) { v.popBack(); }
            return v;
        };
        auto sameMsvc = [&want](const String& v) { return v.size() >= want.size() && v.startsWith(want) && (v.size() == want.size() || v[want.size()] == '.'); };
        std::error_code ec;
        fs::path vs;
        if (!plan.visualStudio.empty()) {
            vs = fs::u8path(plan.visualStudio.cStr());
            const String v = msvcOf(vs);
            if (v.empty()) { finish(Result::NO_VS, "no MSVC in " + plan.visualStudio); return; }
            if (!sameMsvc(v)) { finish(Result::VS_VERSION, "MSVC " + v + " in " + plan.visualStudio); return; }
        }
        else {
            wchar_t pf[MAX_PATH];
            const DWORD n = GetEnvironmentVariableW(L"ProgramFiles(x86)", pf, MAX_PATH);
            const fs::path vswhere = fs::path(n && n < MAX_PATH ? std::wstring(pf, n) : std::wstring(L"C:\\Program Files (x86)")) / L"Microsoft Visual Studio" / L"Installer" / L"vswhere.exe";
            if (!fs::is_regular_file(vswhere, ec)) { finish(Result::NO_VS, "no vswhere"); return; }
            Array<String> installs;
            int code = 0;
            if (!runChild("\"" + String(vswhere.u8string().c_str()) + "\" -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath -utf8",
                          String(), &installs, &code)) {
                finish(Result::FAILED, "stopped");
                return;
            }
            String seen;
            for (const String& i : installs) {
                if (i.empty()) { continue; }
                const String v = msvcOf(fs::u8path(i.cStr()));
                if (v.empty()) { continue; }
                if (sameMsvc(v)) {
                    vs = fs::u8path(i.cStr());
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
            finish(Result::NO_VS, "no vcvars64, CMake or Ninja in " + String(vs.u8string().c_str()));
            return;
        }
        say("[build] Visual Studio " + String(vs.u8string().c_str()) + " (MSVC " + msvcOf(vs) + ")");

        // ---- 구성·빌드: vcvars64 환경에서 VS 의 CMake·Ninja ----
        auto slash = [](String s) {
            for (char& c : s) { if (c == '\\') { c = '/'; } }
            return s;
        };
        const String q = "\"";
        const bool exporting = !plan.exportCode.empty();
        // 내보내기 판(T8 P2): 엔진 리포를 정적 꼴로 구성하고 게임 exe 대상 하나만. 셰이더 배열은 그 백엔드 블롭만(spec-26 YERM_SHADER_STRIP)
        const String extra = exporting
            ? " " + q + "-DYERM_EXPORT_CODE=" + slash(plan.exportCode.clone()) + q + " " + q + "-DYERM_EXPORT_NAME=" + plan.exportName + q + " -DYERM_ENGINE_DLL=OFF -DYERM_EXPORT_BACKEND=" + plan.backend
              + " -DYERM_SHADER_STRIP=ON " + q + "-DYERM_MODULES=" + (plan.exportModules.empty() ? String("ALL") : plan.exportModules.clone()) + q
            : " " + q + "-DYERM_ENGINE_DIR=" + slash(plan.engineDir.clone()) + q;
        const String command = "cmd.exe /d /s /c \"" + q + String(vcvars.u8string().c_str()) + q + " >nul && set \"VSLANG=1033\" && "
            + q + String(cmake.u8string().c_str()) + q + " -S " + q + slash(plan.code.clone()) + q + " -B " + q + slash(plan.build.clone()) + q + " -G Ninja"
            + " " + q + "-DCMAKE_MAKE_PROGRAM=" + slash(String(ninja.u8string().c_str())) + q + " -DCMAKE_BUILD_TYPE=" + plan.config
            + extra + " -DYERM_BACKENDS=" + plan.backend
            + (plan.project.empty() ? String() : " " + q + "-DYERM_PROJECT_FILE=" + slash(plan.project.clone()) + q)
            + " && " + q + String(cmake.u8string().c_str()) + q + " --build " + q + slash(plan.build.clone()) + q + (exporting ? " --target yerm_export_game" : "") + "\"";
        int code = 0;
        if (!runChild(command, plan.code, nullptr, &code)) {
            finish(Result::FAILED, "stopped");
            return;
        }
        if (code != 0) {
            finish(Result::FAILED, "exit code " + String::number(code));
            return;
        }
        if (exporting) {
            // 결과 파일: 첫 줄 exe, 둘째 줄 PDB(ouroboros.cmake 의 yr_add_game_exe 가 씀)
            std::ifstream f(fs::u8path(plan.build.cStr()) / "yerm_export_game.txt");
            String got[2];
            for (String& g : got) {
                std::string l;
                std::getline(f, l);
                g = String(l.data(), l.size());
                while (!g.empty() && (g.back() == '\r' || g.back() == ' ')) { g.popBack(); }
            }
            if (got[0].empty() || !fs::is_regular_file(fs::u8path(got[0].cStr()), ec)) {
                finish(Result::FAILED, "no game exe (yerm_export_game.txt)");
                return;
            }
            if (!got[1].empty() && !fs::is_regular_file(fs::u8path(got[1].cStr()), ec)) { got[1].clear(); }
            finish(Result::OK, std::move(got[0]), std::move(got[1]));
            return;
        }
        std::ifstream f(fs::u8path(plan.build.cStr()) / fs::u8path(("yerm_game_" + plan.backend + ".txt").cStr()));
        std::string line;
        std::getline(f, line);
        String dll(line.data(), line.size());
        while (!dll.empty() && (dll.back() == '\r' || dll.back() == ' ')) { dll.popBack(); }
        if (dll.empty() || !fs::is_regular_file(fs::u8path(dll.cStr()), ec)) {
            finish(Result::FAILED, "no game dll (yr_add_game_dll in code/CMakeLists.txt?)");
            return;
        }
        finish(Result::OK, std::move(dll));
    }
}
