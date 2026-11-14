#ifndef YR_TOOL_REQUEST_H_
#define YR_TOOL_REQUEST_H_

// 툴 요청 바닥(spec-17 T7, 축 12-2·12-5·12-6). CLI(--batch·--attach)·파이프·MCP 가 모두 이 꼴 한 줄(JSON)을 보냅니다.
//
//   요청  {"id": 아무 JSON 값, "op": "종류.이름", "args": {…}}                 (선택 "from": "cli" | "mcp" — 파이프 클라이언트의 출처)
//   답    {"id": 같은 값, "ok": true, "result": …}
//         {"id": 같은 값, "ok": false, "error": {"code": "…", "message": "…"}}
//
//   질의(기록에 안 남음, 사람 편집 중에도 바로)
//     query.tree       장의 노드(번호·범위·열쇠·경로·부모 차례·부품·품은 경로·읽기만)
//     query.node       {"id", "scope"?} 또는 {"path"}: 부품·칸 값·칸 기술(형식·enum 이름·UI 힌트)
//     query.parts      등록 부품(빌트인 + 게임)과 칸 기술
//     query.selection  고른 노드(마지막이 primary)
//     query.history    되돌리기 기록(자리·저장 지점·경계, 칸마다 출처·명령 JSON)
//     query.log        {"lines"?: N(기본 50)} 로그 끝 N 줄
//     query.status     툴 상태(프로젝트·장·저장 뒤 바뀜·붙은 클라이언트·숨긴 창)
//   명령(사람 편집과 같은 되돌리기 기록 — 묶음 하나 = 한 칸, 중간 실패면 앞의 것도 되돌리고 오류)
//     command.apply    {"commands": [명령 JSON…]} (yr_tool_command.h 의 toJson 꼴, 전 값은 빼도 됨)
//   조작(기록에 안 남음)
//     op.open {"path", "discard"?}   op.new {"path"}   op.save   op.undo   op.redo
//     op.select {"nodes": [{"id", "scope"?} | {"path"}]}   op.pick {"x", "y", "ctrl"?, "shift"?, "alt"?}
//     op.capture {"path"? (프로젝트 안 .png), "base64"?: true}   op.camera {"position"?, "rotation"? (도: 요·피치), "pivot"?, "distance"?,
//     "flySpeed"?} 또는 {"frame": true}
//     op.reload {"paths"?: [팩 경로…]}(assets 기준 또는 프로젝트 안 절대, 비우면 붙인 팩 모두) — 고쳐 쓰기(spec-17 T4, 감시를 끈 때·MCP 용)
//   신호(파이프만): notify.changed {"stage", "nodes": [번호…], "settings"?, "assets"?: [팩 경로…]} — 따로 돈 CLI 가 저장한 뒤(P5).
//                   assets 는 고쳐 쓰기 길로(감시가 이미 잡았으면 다시 붙여도 바뀐 것이 없어 한 번만)
//
// 큐(12-6): 받는 쪽(파이프 스레드·배치·MCP)은 submit 으로 넣기만 하고, 메인 스레드가 프레임 맨 앞에서 pump 합니다. 질의는 바로 하고,
// 그 밖의 것은 온 차례대로 하나씩(비동기 조작 — 고르기·캡처·열기 — 이 끝날 때까지 다음 것은 기다림). 사람이 묶는 명령을 열고
// 있으면(끌기) 기록을 바꾸는 것(명령·되돌리기·다시 하기·열기·새 장·저장·바뀜 신호)은 닫힐 때까지 기다리고, humanWaitSeconds 를 넘으면
// human_editing 오류입니다.
// 경로(12-5): 요청의 파일 경로는 프로젝트 폴더 안만(ProjectPaths::inside — 정규화·심볼릭 링크·정션을 푼 뒤 견줌).

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "yr_tool_command.h"
#include "yr_tool_camera.h"
#include "yr_tool_selection.h"
#include "../../externals/nlohmann_json/json.hpp"

namespace yr::tool {

    class StageDoc;

    enum class RequestError : uint8_t {
        NONE,
        /// 요청이 JSON 객체가 아니거나 op 가 없음.
        BAD_REQUEST,
        UNKNOWN_OP,
        /// 인자가 없거나 틀림(명령 JSON 해석 실패 포함).
        BAD_ARGS,
        /// 노드·칸·되돌릴 것이 없음.
        NOT_FOUND,
        /// 열린 장이 없음.
        NO_STAGE,
        /// 명령(묶음)을 하다 실패(앞의 것도 되돌림).
        COMMAND_FAILED,
        /// 경로가 프로젝트 폴더 밖.
        OUTSIDE_PROJECT,
        /// 사람이 묶는 명령이 기다림 상한 넘게 열려 있음.
        HUMAN_EDITING,
        /// 파일 읽기·쓰기·캡처 실패.
        IO_ERROR,
    };

    struct Reply {
        nlohmann::ordered_json id;
        bool ok = true;
        nlohmann::ordered_json result;
        RequestError error = RequestError::NONE;
        std::string message;

        static Reply success(nlohmann::ordered_json id, nlohmann::ordered_json result);
        static Reply failure(nlohmann::ordered_json id, RequestError error, std::string message);
        /// 답 한 줄(끝 줄바꿈 없음).
        std::string toJson() const;
        static const char* codeName(RequestError e);
    };

    struct Request {
        nlohmann::ordered_json id;
        std::string op;
        nlohmann::ordered_json args;
        CommandSource source = CommandSource::CLI;

        /// 한 줄을 읽습니다. 틀리면 false 와 error(답할 id 는 읽은 만큼).
        static bool parse(std::string_view line, CommandSource source, Request* out, Reply* error);
        /// 질의(query.*)인가.
        bool isQuery() const { return op.compare(0, 6, "query.") == 0; }
        /// 사람 편집이 열려 있으면 기다리는 것인가(기록·장을 바꿈).
        bool waitsForHuman() const;
    };

    /// 요청의 파일 경로를 프로젝트 폴더 안으로 묶습니다(12-5).
    class ProjectPaths {
    public:
        void setRoot(const std::string& folder);
        const std::string& root() const noexcept { return root_; }
        /// path(상대면 base 기준, base 가 비면 프로젝트 폴더 기준)를 정규화하고 심볼릭 링크·정션을 푼 절대 경로가 프로젝트 폴더 안이면
        /// true 와 out(u8). 루트가 없거나 밖이면 false.
        bool inside(const std::string& path, const std::string& base, std::string* out) const;

    private:
        std::string root_;
    };

    /// 받는 쪽 스레드 → 메인 스레드 큐(12-6).
    class RequestQueue {
    public:
        struct Item {
            uint64_t client = 0;
            std::string line;
            CommandSource source = CommandSource::CLI;
            std::chrono::steady_clock::time_point arrived;
        };
        void push(uint64_t client, std::string line, CommandSource source);
        void drain(std::vector<Item>* out);
        bool empty() const;

    private:
        mutable std::mutex mutex_;
        std::vector<Item> items_;
    };

    /// 툴 화면 쪽(ToolApp, 시험은 가짜): 요청이 부르는 툴 상태.
    class RequestHost {
    public:
        virtual ~RequestHost() = default;
        virtual StageDoc* stageDoc() = 0;
        /// 사람이 묶는 명령(끌기 합치기·기즈모 끌기)이 열려 있음.
        virtual bool humanEditing() const = 0;
        /// 장을 엽니다(create = 새 장, discard = 저장 안 한 변경 버림). 경로는 assets 기준이고 이미 프로젝트 안으로 확인됨.
        /// 끝나면 done(성공, 오류 글) — 같은 tick 이나 다음 tick.
        virtual void openStage(const std::string& path, bool create, bool discard, std::function<void(bool, const std::string&)> done) = 0;
        virtual Selection& selected() = 0;
        /// 장·선택이 바뀜(트리·인스펙터 다시).
        virtual void changed() = 0;
        /// 뷰포트 픽셀을 누른 것처럼 고름. done(고른 노드 (범위, 번호) — 없으면 (0, 0)). 뷰포트가 없으면 false.
        virtual bool pick(float x, float y, bool ctrl, bool shift, bool alt, std::function<void(Selection::Node)> done) = 0;
        /// 뷰포트 그림(겹그리기까지)을 PNG 로. done(성공, 너비, 높이, PNG 바이트). 뷰포트가 없으면 false.
        virtual bool captureView(std::function<void(bool, uint32_t, uint32_t, std::vector<uint8_t>)> done) = 0;
        /// 툴 카메라(장 카메라로 보는 중이면 nullptr).
        virtual ToolCamera* viewCamera() = 0;
        /// 선택(없으면 장 전체)에 카메라를 맞춤(다음 프레임).
        virtual void frameView() = 0;
        /// 로그 끝 n 줄(오래된 것부터) — {"level", "text"} 배열.
        virtual nlohmann::ordered_json logTail(size_t n) = 0;
        /// 툴 상태(프로젝트·붙은 클라이언트 등 — 장 부분은 Requests 가 더함).
        virtual nlohmann::ordered_json status() = 0;
        /// 프로젝트 설정을 다시 읽음(바뀜 신호).
        virtual void reloadProject() = 0;
        /// 사람에게 보이는 알림(알림 띠 — 덮지 않은 바뀜 등).
        virtual void notice(const std::string& text) = 0;
        /// 고쳐 쓰기(spec-17 T4): 팩들(절대 경로, 비우면 붙인 것 모두)을 다시 붙이고 바뀐 애셋을 다시 읽어 맞바꿈. 끝나면 done(결과 JSON
        /// {"packs", "swapped", "failed", "later"}) — 같은 tick 이나 뒤의 프레임 맨 앞.
        virtual void reloadAssets(const std::vector<std::string>& packs, std::function<void(nlohmann::ordered_json)> done) = 0;
    };

    /// 메인 스레드 처리기.
    class Requests {
    public:
        using Done = std::function<void(const Reply&)>;
        explicit Requests(RequestHost& host) : host_(host) {}

        /// 사람 편집 기다림 상한(툴 설정 external.humanWaitSeconds — P7).
        float humanWaitSeconds = 5.0f;
        ProjectPaths paths;

        /// 한 줄을 넣습니다(메인 스레드). arrived 는 기다림 상한의 시작.
        void submit(std::string line, CommandSource source, std::chrono::steady_clock::time_point arrived, Done done);
        /// 프레임 맨 앞: 할 수 있는 것을 합니다.
        void pump(std::chrono::steady_clock::time_point now);
        /// 기다리는 것·하는 중인 비동기 조작이 없음.
        bool idle() const { return waiting_.empty() && !busy_; }

        /// 저장한 장마다 그 저장까지 명령이 바꾼 노드(바뀜 신호의 범위 — P5). 장을 열면 그 장의 아직 저장 안 한 모음은 버립니다.
        const std::map<std::string, std::set<uint64_t>>& saved() const noexcept { return saved_; }
        /// 지금 장에서 명령·되돌리기·다시 하기가 바꾼(아직 저장 안 한) 노드.
        const std::set<uint64_t>& pending() const noexcept { return pending_; }

        /// 바뀜 신호(파이프로 온 notify.changed 와 같음): 열린 장이 stage 이면 nodes 를 파일에서 다시 읽습니다. 저장 안 한 사람 변경과
        /// 겹치는 갈래는 덮지 않고 알림. 기록에 경계. 결과는 {"reloaded": […], "kept": […]}.
        nlohmann::ordered_json reload(const std::string& stage, const std::vector<uint64_t>& nodes);

        static const char* sourceName(CommandSource s);

    private:
        struct Waiting {
            Request request;
            bool parsed = false;
            Reply parseError;
            std::chrono::steady_clock::time_point arrived;
            Done done;
        };
        RequestHost& host_;
        std::vector<Waiting> waiting_;
        bool busy_ = false;
        std::set<uint64_t> pending_;
        std::map<std::string, std::set<uint64_t>> saved_;
        /// 비동기 조작이 끝났는지(지운 처리기의 콜백이 부르지 않게 — 처리기보다 오래 살 수 있음).
        std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    public:
        ~Requests() { *alive_ = false; }
    };
}

#endif // YR_TOOL_REQUEST_H_
