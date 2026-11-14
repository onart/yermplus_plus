#include "yr_tool_pipe.h"

#include "../../src/core/yr_log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <io.h>

#include <cstdio>
#include <filesystem>

namespace yr::tool {

    namespace {
        namespace fs = std::filesystem;

        /// 파이프 보안(지금 사용자만 — 12-5). 수명은 PipeServer 와 같음.
        struct Security {
            std::vector<uint8_t> user;
            std::vector<uint8_t> acl;
            SECURITY_DESCRIPTOR sd{};
            SECURITY_ATTRIBUTES sa{};
        };

        HANDLE gOut = nullptr;
        std::mutex gOutMutex;
        std::string gInBuffer;
    }

    struct PipeServer::Client {
        uint64_t id = 0;
        HANDLE pipe = INVALID_HANDLE_VALUE;
        HANDLE outEvent = nullptr;
        std::mutex outMutex;
        std::vector<std::string> outbox;
        std::atomic<bool> alive{ true };
        std::thread thread;
    };

    // ---------------------------------------------------------------- PipeServer

    std::string PipeServer::nameFor(const std::string& projectFolder) {
        std::error_code ec;
        fs::path p = fs::weakly_canonical(fs::absolute(fs::u8path(projectFolder), ec), ec);
        std::string s = p.generic_u8string();
        for (char& c : s) { c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); }
        while (s.size() > 1 && s.back() == '/') { s.pop_back(); }
        uint64_t h = 14695981039346656037ull;
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ull;
        }
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
        return std::string("\\\\.\\pipe\\ouroboros-") + hex;
    }

    PipeServer::~PipeServer() { stop(); }

    bool PipeServer::start(const std::string& name, RequestQueue* queue) {
        stop();
        // UTF-8 → UTF-16, 지금 사용자 SID(TOKEN_USER 버퍼째)
        auto wide = [](const std::string& t) {
            const int n = t.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, t.data(), int(t.size()), nullptr, 0);
            std::wstring w(size_t(n > 0 ? n : 0), L'\0');
            if (n > 0) { MultiByteToWideChar(CP_UTF8, 0, t.data(), int(t.size()), w.data(), n); }
            return w;
        };
        auto currentUser = [] {
            std::vector<uint8_t> buf;
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) { return buf; }
            DWORD len = 0;
            GetTokenInformation(token, TokenUser, nullptr, 0, &len);
            if (len) {
                buf.resize(len);
                if (!GetTokenInformation(token, TokenUser, buf.data(), len, &len)) { buf.clear(); }
            }
            CloseHandle(token);
            return buf;
        };
        auto* sec = new Security();
        sec->user = currentUser();
        if (sec->user.empty()) {
            LOGERROR("[tool] pipe: cannot read the user SID", GetLastError());
            delete sec;
            return false;
        }
        PSID sid = reinterpret_cast<TOKEN_USER*>(sec->user.data())->User.Sid;
        sec->acl.resize(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(sid));
        PACL acl = reinterpret_cast<PACL>(sec->acl.data());
        if (!InitializeAcl(acl, DWORD(sec->acl.size()), ACL_REVISION) || !AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, sid)
            || !InitializeSecurityDescriptor(&sec->sd, SECURITY_DESCRIPTOR_REVISION) || !SetSecurityDescriptorDacl(&sec->sd, TRUE, acl, FALSE)) {
            LOGERROR("[tool] pipe: cannot build the security descriptor", GetLastError());
            delete sec;
            return false;
        }
        sec->sa.nLength = sizeof(sec->sa);
        sec->sa.lpSecurityDescriptor = &sec->sd;
        sec->sa.bInheritHandle = FALSE;
        const std::wstring w = wide(name);
        // 첫 인스턴스(이미 있으면 같은 프로젝트의 다른 툴 — 열지 않음)
        HANDLE first = CreateNamedPipeW(w.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                                        1 << 16, 1 << 16, 0, &sec->sa);
        if (first == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            if (e == ERROR_ACCESS_DENIED || e == ERROR_PIPE_BUSY) { LOGWARN("[tool] pipe: another tool already serves this project:", name); }
            else { LOGERROR("[tool] pipe: cannot create", name, e); }
            delete sec;
            return false;
        }
        name_ = name;
        queue_ = queue;
        security_ = sec;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        thread_ = std::thread([this, first, wname = w] {
            HANDLE stop = HANDLE(stopEvent_);
            HANDLE instance = first;
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            while (instance != INVALID_HANDLE_VALUE) {
                ResetEvent(ov.hEvent);
                bool connected = ConnectNamedPipe(instance, &ov) != FALSE;
                if (!connected) {
                    const DWORD e = GetLastError();
                    if (e == ERROR_PIPE_CONNECTED) { connected = true; }
                    else if (e == ERROR_IO_PENDING) {
                        HANDLE waits[2] = { ov.hEvent, stop };
                        if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
                            CancelIoEx(instance, &ov);
                            DWORD n = 0;
                            GetOverlappedResult(instance, &ov, &n, TRUE);
                            CloseHandle(instance);
                            break;
                        }
                        DWORD n = 0;
                        connected = GetOverlappedResult(instance, &ov, &n, FALSE) != FALSE;
                    }
                }
                if (!connected) {
                    DisconnectNamedPipe(instance);
                    continue;
                }
                // 붙은 클라이언트: 자기 스레드(읽기 → 큐, 답 쓰기)
                auto c = std::make_shared<Client>();
                c->pipe = instance;
                c->outEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    c->id = nextId_++;
                    // 끝난 클라이언트를 거둠
                    for (size_t i = clients_.size(); i-- > 0;) {
                        if (!clients_[i]->alive) {
                            if (clients_[i]->thread.joinable()) { clients_[i]->thread.join(); }
                            CloseHandle(clients_[i]->outEvent);
                            clients_.erase(clients_.begin() + ptrdiff_t(i));
                        }
                    }
                    clients_.push_back(c);
                }
                Client* cp = c.get();
                c->thread = std::thread([this, cp, stop] {
                    OVERLAPPED rov{}, wov{};
                    rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    std::vector<char> buf(1 << 16);
                    std::string message;
                    bool reading = false, open = true;
                    while (open) {
                        if (!reading) {
                            ResetEvent(rov.hEvent);
                            const BOOL r = ReadFile(cp->pipe, buf.data(), DWORD(buf.size()), nullptr, &rov);
                            const DWORD e = r ? ERROR_SUCCESS : GetLastError();
                            if (!r && e != ERROR_IO_PENDING && e != ERROR_MORE_DATA) { break; }
                            reading = true;
                        }
                        HANDLE waits[3] = { rov.hEvent, cp->outEvent, stop };
                        const DWORD w = WaitForMultipleObjects(3, waits, FALSE, INFINITE);
                        if (w == WAIT_OBJECT_0) {
                            DWORD n = 0;
                            const BOOL r = GetOverlappedResult(cp->pipe, &rov, &n, FALSE);
                            reading = false;
                            if (r || GetLastError() == ERROR_MORE_DATA) {
                                message.append(buf.data(), n);
                                if (r) {
                                    queue_->push(cp->id, std::move(message), CommandSource::CLI);
                                    message.clear();
                                }
                            }
                            else { open = false; }
                        }
                        else if (w == WAIT_OBJECT_0 + 1) {
                            std::vector<std::string> out;
                            {
                                std::lock_guard<std::mutex> lock(cp->outMutex);
                                out.swap(cp->outbox);
                            }
                            for (const std::string& line : out) {
                                ResetEvent(wov.hEvent);
                                DWORD n = 0;
                                BOOL r = WriteFile(cp->pipe, line.data(), DWORD(line.size()), nullptr, &wov);
                                if (!r && GetLastError() == ERROR_IO_PENDING) {
                                    HANDLE ws[2] = { wov.hEvent, stop };
                                    if (WaitForMultipleObjects(2, ws, FALSE, INFINITE) != WAIT_OBJECT_0) {
                                        CancelIoEx(cp->pipe, &wov);
                                        GetOverlappedResult(cp->pipe, &wov, &n, TRUE);
                                        open = false;
                                        break;
                                    }
                                    r = TRUE;
                                }
                                if (!r || !GetOverlappedResult(cp->pipe, &wov, &n, TRUE)) {
                                    open = false;
                                    break;
                                }
                            }
                        }
                        else { open = false; }
                    }
                    if (reading) {
                        CancelIoEx(cp->pipe, &rov);
                        DWORD n = 0;
                        GetOverlappedResult(cp->pipe, &rov, &n, TRUE);
                    }
                    FlushFileBuffers(cp->pipe);
                    DisconnectNamedPipe(cp->pipe);
                    CloseHandle(cp->pipe);
                    CloseHandle(rov.hEvent);
                    CloseHandle(wov.hEvent);
                    cp->alive = false;
                });
                // 다음 인스턴스
                instance = CreateNamedPipeW(wname.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                                            1 << 16, 1 << 16, 0, &static_cast<Security*>(security_)->sa);
                if (instance == INVALID_HANDLE_VALUE) { LOGERROR("[tool] pipe: cannot create the next instance", GetLastError()); }
            }
            CloseHandle(ov.hEvent);
        });
        LOGWITH("[tool] pipe open", name);
        return true;
    }

    void PipeServer::stop() {
        if (!thread_.joinable()) { return; }
        SetEvent(HANDLE(stopEvent_));
        thread_.join();
        std::vector<std::shared_ptr<Client>> all;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            all.swap(clients_);
        }
        for (const std::shared_ptr<Client>& c : all) {
            if (c->thread.joinable()) { c->thread.join(); }
            CloseHandle(c->outEvent);
        }
        CloseHandle(HANDLE(stopEvent_));
        stopEvent_ = nullptr;
        delete static_cast<Security*>(security_);
        security_ = nullptr;
        LOGWITH("[tool] pipe closed", name_);
        name_.clear();
    }

    void PipeServer::send(uint64_t client, std::string line) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const std::shared_ptr<Client>& c : clients_) {
            if (c->id != client || !c->alive) { continue; }
            {
                std::lock_guard<std::mutex> l(c->outMutex);
                c->outbox.push_back(std::move(line));
            }
            SetEvent(c->outEvent);
            return;
        }
    }

    std::vector<uint64_t> PipeServer::clients() const {
        std::vector<uint64_t> out;
        std::lock_guard<std::mutex> lock(mutex_);
        for (const std::shared_ptr<Client>& c : clients_) {
            if (c->alive) { out.push_back(c->id); }
        }
        return out;
    }

    // ---------------------------------------------------------------- PipeClient

    PipeClient::~PipeClient() { close(); }

    bool PipeClient::connect(const std::string& name, uint32_t waitMs) {
        close();
        // UTF-8 → UTF-16, 지금 사용자 SID(PipeServer::start 와 같음)
        auto wide = [](const std::string& t) {
            const int n = t.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, t.data(), int(t.size()), nullptr, 0);
            std::wstring w(size_t(n > 0 ? n : 0), L'\0');
            if (n > 0) { MultiByteToWideChar(CP_UTF8, 0, t.data(), int(t.size()), w.data(), n); }
            return w;
        };
        auto currentUser = [] {
            std::vector<uint8_t> buf;
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) { return buf; }
            DWORD len = 0;
            GetTokenInformation(token, TokenUser, nullptr, 0, &len);
            if (len) {
                buf.resize(len);
                if (!GetTokenInformation(token, TokenUser, buf.data(), len, &len)) { buf.clear(); }
            }
            CloseHandle(token);
            return buf;
        };
        const std::wstring w = wide(name);
        HANDLE h = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 3 && h == INVALID_HANDLE_VALUE; ++attempt) {
            h = CreateFileW(w.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (h != INVALID_HANDLE_VALUE) { break; }
            if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(w.c_str(), waitMs)) { return false; }
        }
        if (h == INVALID_HANDLE_VALUE) { return false; }
        // 서버가 같은 사용자인지(다른 사용자가 먼저 만든 이름에 붙지 않게)
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        const std::vector<uint8_t> user = currentUser();
        const bool same = GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) == ERROR_SUCCESS && owner
                          && !user.empty() && EqualSid(owner, reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid);
        if (sd) { LocalFree(sd); }
        if (!same) {
            LOGERROR("[tool] pipe: the server of", name, "is not this user - not connecting");
            CloseHandle(h);
            return false;
        }
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (!SetNamedPipeHandleState(h, &mode, nullptr, nullptr)) {
            CloseHandle(h);
            return false;
        }
        pipe_ = h;
        return true;
    }

    bool PipeClient::call(const std::string& request, std::string* reply) {
        reply->clear();
        if (!pipe_) { return false; }
        DWORD n = 0;
        if (!WriteFile(HANDLE(pipe_), request.data(), DWORD(request.size()), &n, nullptr) || n != request.size()) {
            close();
            return false;
        }
        std::vector<char> buf(1 << 16);
        for (;;) {
            n = 0;
            const BOOL r = ReadFile(HANDLE(pipe_), buf.data(), DWORD(buf.size()), &n, nullptr);
            if (r) {
                reply->append(buf.data(), n);
                return true;
            }
            if (GetLastError() != ERROR_MORE_DATA) {
                close();
                return false;
            }
            reply->append(buf.data(), n);
        }
    }

    void PipeClient::close() {
        if (pipe_) { CloseHandle(HANDLE(pipe_)); }
        pipe_ = nullptr;
    }

    // ---------------------------------------------------------------- ResultOut

    void ResultOut::redirect() {
        std::lock_guard<std::mutex> lock(gOutMutex);
        if (gOut) { return; }
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE) {
            // 창 앱(YERM_TOOL_CONSOLE OFF)을 사람이 cmd 에서 바로 친 경우: 표준 출력이 없으니 부모 콘솔에 붙어 결과·로그를 거기에 씀
            // (cmd 는 창 앱을 기다리지 않으므로 프롬프트가 먼저 돌아옴). 리다이렉트·파이프된 실행은 핸들이 있어 여기 오지 않음.
            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
                FILE* f = nullptr;
                if (_fileno(stdout) < 0) { freopen_s(&f, "CONOUT$", "w", stdout); }
                if (_fileno(stderr) < 0) { freopen_s(&f, "CONOUT$", "w", stderr); }
                const HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (con != INVALID_HANDLE_VALUE) {
                    SetStdHandle(STD_OUTPUT_HANDLE, con);
                    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
                    if (!err || err == INVALID_HANDLE_VALUE) { SetStdHandle(STD_ERROR_HANDLE, con); }
                    out = con;
                }
            }
        }
        if (out && out != INVALID_HANDLE_VALUE) { DuplicateHandle(GetCurrentProcess(), out, GetCurrentProcess(), &gOut, 0, FALSE, DUPLICATE_SAME_ACCESS); }
        std::fflush(stdout);
        if (_fileno(stdout) >= 0 && _fileno(stderr) >= 0) { _dup2(_fileno(stderr), _fileno(stdout)); }
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        if (err && err != INVALID_HANDLE_VALUE) { SetStdHandle(STD_OUTPUT_HANDLE, err); }
    }

    bool ResultOut::write(const std::string& line) {
        std::lock_guard<std::mutex> lock(gOutMutex);
        HANDLE out = gOut ? gOut : GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE) { return false; }
        const std::string all = line + "\n";
        size_t done = 0;
        while (done < all.size()) {
            DWORD n = 0;
            if (!WriteFile(out, all.data() + done, DWORD(all.size() - done), &n, nullptr) || n == 0) { return false; }
            done += n;
        }
        return true;
    }

    bool ResultOut::readLine(std::string* line) {
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        for (;;) {
            const size_t nl = gInBuffer.find('\n');
            if (nl != std::string::npos) {
                *line = gInBuffer.substr(0, nl);
                gInBuffer.erase(0, nl + 1);
                if (!line->empty() && line->back() == '\r') { line->pop_back(); }
                return true;
            }
            char buf[4096];
            DWORD n = 0;
            if (!in || in == INVALID_HANDLE_VALUE || !ReadFile(in, buf, sizeof(buf), &n, nullptr) || n == 0) {
                if (gInBuffer.empty()) { return false; }
                *line = std::move(gInBuffer);
                gInBuffer.clear();
                if (!line->empty() && line->back() == '\r') { line->pop_back(); }
                return true;
            }
            gInBuffer.append(buf, n);
        }
    }
}
