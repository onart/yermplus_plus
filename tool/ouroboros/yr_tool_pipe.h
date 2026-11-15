#ifndef YR_TOOL_PIPE_H_
#define YR_TOOL_PIPE_H_

// 툴 파이프(spec-17 T7, 축 12-3a·12-5 — Windows 만, 축 11). 열린 툴이 프로젝트마다 로컬 named pipe 를 열고, --attach CLI·MCP 다리·
// 따로 돈 CLI 의 바뀜 신호가 그리로 요청 한 줄(yr_tool_request.h 의 봉투)을 보냅니다.
//
//   이름    \\.\pipe\ouroboros-<프로젝트 폴더(절대·정규화·소문자·'/' 구분)의 FNV-1a 64 비트, 16진 16 자> (nameFor).
//   꼴      메시지 모드, 메시지 하나 = 요청 하나·답 하나. 클라이언트 여럿(각자 스레드), 원격 클라이언트 거절.
//   보안    DACL 에 지금 사용자 SID 만(읽기·쓰기). 같은 이름이 이미 있으면(같은 프로젝트의 다른 툴) 열지 않습니다(첫 인스턴스 표식).
//   스레드  받는 스레드는 RequestQueue 에 넣기만 하고(12-6), 메인 스레드가 처리 뒤 send(클라이언트, 답) — 쓰기는 그 클라이언트 스레드가.
//
// ResultOut: CLI 결과 줄·MCP 메시지를 stdout 에 씁니다(출력 규칙의 예외, 사용자 2026-11-13 — 그 밖의 출력은 yr_log). 엔진 로그는
// stdout 으로 나가므로 CLI·MCP 꼴에서는 redirect 가 C 런타임 stdout(fd 1)과 표준 출력 핸들을 stderr 로 돌리고 원래 stdout 을 따로
// 들고 씁니다.

#include <atomic>
#include <cstdint>
#include "../../src/core/yr_shared_ptr.h"
#include <thread>
#include "../../src/core/yr_mutex.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

#include "yr_tool_request.h"

namespace yr::tool {
    /// 파이프 서버의 클라이언트 하나(정의는 cpp).
    struct PipeServerClient;
}

namespace yr {
    /// 불완전 타입이라 포인터 든 블록 판으로(SharedPtr 가 정의를 몰라도 됨).
    template<> struct SharedPtrBlockLayout<tool::PipeServerClient> : std::true_type {};
}

namespace yr::tool {

    class PipeServer {
    public:
        PipeServer() = default;
        ~PipeServer();
        PipeServer(const PipeServer&) = delete;
        PipeServer& operator=(const PipeServer&) = delete;

        static String nameFor(const String& projectFolder);

        /// 파이프를 엽니다(받은 요청은 queue 에, 클라이언트 번호와 함께 — 출처 CLI, 요청의 "from" 이 바꿈). 같은 이름이 이미 있거나
        /// 만들 수 없으면 false.
        bool start(const String& name, RequestQueue* queue);
        void stop();
        bool running() const noexcept { return thread_.joinable(); }
        /// 답 한 줄을 클라이언트에 보냅니다(끊겼으면 버림).
        void send(uint64_t client, String line);
        /// 붙어 있는 클라이언트 번호.
        Array<uint64_t> clients() const;

    private:
        using Client = PipeServerClient;
        String name_;
        RequestQueue* queue_ = nullptr;
        void* stopEvent_ = nullptr;
        void* security_ = nullptr;
        std::thread thread_;
        mutable Mutex mutex_;
        Array<SharedPtrMT<Client>> clients_;
        uint64_t nextId_ = 1;
    };

    class PipeClient {
    public:
        PipeClient() = default;
        ~PipeClient();
        PipeClient(const PipeClient&) = delete;
        PipeClient& operator=(const PipeClient&) = delete;
        /// 붙습니다(바쁘면 waitMs 까지 기다림). 파이프가 없으면 false.
        bool connect(const String& name, uint32_t waitMs = 2000);
        /// 요청 한 줄 → 답 한 줄. 끊기면 false.
        bool call(const String& request, String* reply);
        void close();
        bool connected() const noexcept { return pipe_ != nullptr; }

    private:
        void* pipe_ = nullptr;
    };

    class ResultOut {
    public:
        /// CLI·MCP 꼴: 원래 stdout 을 들고 C 런타임 stdout·표준 출력 핸들을 stderr 로 돌립니다(엔진 로그가 결과에 섞이지 않게).
        static void redirect();
        /// 한 줄(끝에 '\n' 을 붙임)을 원래 stdout 에 바로 씁니다(버퍼 없음). 스레드 안전.
        static bool write(const String& line);
        /// 표준 입력에서 한 줄('\n' 까지, '\r' 뺌). 끝이면 false.
        static bool readLine(String* line);
    };
}

#endif // YR_TOOL_PIPE_H_
