#ifndef YR_TOOL_MCP_H_
#define YR_TOOL_MCP_H_

// MCP 다리(spec-17 T7, 축 12-4). 같은 툴 exe 의 --mcp --project <경로> 를 에이전트가 .mcp.json 대로 띄우고 stdio(줄마다 JSON-RPC 2.0)로
// 말합니다. SDK 없이 최소만: 판 둘을 받습니다(사용자 2026-11-13 "둘 다").
//   2025-11-25 이하   initialize(판 맞춤 — 2025-11-25·2025-06-18·2025-03-26, 모르면 2025-11-25) → notifications/initialized → tools/list·
//                     tools/call·ping.
//   2026-07-28        핸드셰이크 없음: 요청마다 params._meta["io.modelcontextprotocol/protocolVersion"]. server/discover, 결과에 resultType·
//                     목록에 ttlMs·cacheScope, _meta 에 serverInfo. 모르는 판이면 -32022(data: supported·requested).
// 도구 넷(12-2 와 맞춤 — 칸 기술·등록 부품은 질의로 얻으므로 게임마다 도구 정의는 그대로):
//   stage_query {op: query.*, args}   stage_command {commands: [...]}   stage_operate {op: op.*, args}   viewport_capture {}
// 각 도구는 요청 봉투(yr_tool_request.h)로 바꿔 call 에 넘기고(툴이 떠 있으면 파이프, 없으면 숨긴 창의 자기 큐), 답을 도구 결과로
// 바꿉니다(ok 아니면 isError). 캡처는 PNG 이미지 내용입니다.

#include <cstdint>
#include "../../src/core/yr_function.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class McpBridge {
    public:
        /// 요청 봉투 한 줄 → 답 한 줄. 못 보내면 false.
        using Call = Function<bool(const String& request, String* reply)>;
        explicit McpBridge(Call call) : call_(std::move(call)) {}

        /// JSON-RPC 메시지 한 줄 → 답 한 줄(알림·답이 없으면 빈 글자).
        String handle(const String& line);
        /// stdin 이 끝날 때까지 줄마다 handle → stdout(ResultOut). 종료 코드.
        int runStdio();

        static constexpr const char* LATEST_HANDSHAKE = "2025-11-25";
        static constexpr const char* STATELESS = "2026-07-28";

    private:
        Call call_;
        uint64_t next_ = 1;
    };
}

#endif // YR_TOOL_MCP_H_
