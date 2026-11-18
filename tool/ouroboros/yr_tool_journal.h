#ifndef YR_TOOL_JOURNAL_H_
#define YR_TOOL_JOURNAL_H_

// 장 저널(spec-17 T6 — 축 3 [확정 방향] 저널·P1~P7). 바탕 장 파일 <장>.yrstage 옆 <장>.yrstage.journal 하나.
//
//   머리 줄  {"journal":1,"base":"<바탕 장 파일 내용의 FNV-1a 64 비트, 16진 16 자>"}
//   명령 줄  명령 toJson 한 줄(yr_tool_command.h — 전·후 값을 다 적어 prepare 없이 그대로 다시 함)에 "from":"human|cli|mcp".
//            되돌리기 기록 한 칸(묶음·합친 끌기 포함) = 한 줄. 저장 지점 뒤로 되돌린 뒤 저장하면 되돌린 칸의 거꾸로 줄을 적습니다(P2).
//
// 저장 = 이어 붙이기(P2): 붙일 때만 배타로 열고(P7 — 사용자 2026-11-18 "붙일 때만 잠금"), 크기가 내가 아는 크기와 다르면(남이 붙였거나
// 정리했으면) 붙이지 않습니다. 깨진 꼬리(쓰다 꺼짐 — P4)는 읽을 때 버리고, 다음 붙이기가 잘라 냅니다.
// 열기 = 바탕 + 다시 하기(P3), 정리 = 바탕을 다시 쓰고 저널 지움(P5) — 둘 다 StageDoc(yr_tool_stage.h).
// 게임 런타임·yr_pack 은 바탕만 읽습니다(P6 — yr_pack 은 옆에 저널이 있으면 경고만).
// Windows 만(축 11): 배타 열기·FlushFileBuffers·지우기 표시는 Win32.

#include <cstdint>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class StageJournal {
    public:
        static constexpr uint32_t VERSION = 1;

        /// 바탕 장 파일 경로 옆 저널 경로.
        static String pathFor(const String& stageFile) { return stageFile + ".journal"; }
        /// 바탕 해시(FNV-1a 64 비트).
        static uint64_t hash(const char* data, size_t size);
        /// 머리 줄(줄바꿈 포함).
        static String header(uint64_t base);

        /// 읽은 저널.
        struct Contents {
            bool exists = false;
            /// 머리가 틀림(판·꼴 — 온전한 머리 줄이 있는데 읽을 수 없음).
            bool badHeader = false;
            uint64_t base = 0;
            /// 명령 줄(머리 뺌, 줄바꿈 뺌). fromBytes 뒤의 것만.
            Array<String> lines;
            /// 온전한 줄 끝까지의 바이트(머리 포함). 머리 줄도 온전하지 않으면 0.
            uint64_t goodBytes = 0;
            /// 파일 크기(깨진 꼬리 포함).
            uint64_t fileBytes = 0;
            /// 마지막 줄이 줄바꿈 없이 끝나거나 JSON 이 깨짐(버림 — P4).
            bool brokenTail = false;
        };
        /// 읽습니다. fromBytes 가 0 이면 머리부터, 아니면 그 바이트(앞서 읽은 goodBytes) 뒤의 줄만. 파일이 없으면 exists 가 거짓인 채
        /// true, 읽지 못하면(다른 프로세스가 붙이는 중 등) false.
        static bool read(const String& path, uint64_t fromBytes, Contents* out);

        enum class Result : uint8_t { OK, BUSY, CHANGED, IO_ERROR };
        /// 붙입니다: 배타로 열어(막히면 잠깐 다시 — 그래도 막히면 BUSY) 크기가 expectBytes(파일이 없어야 하면 0)인지 보고(다르면
        /// CHANGED), goodBytes 뒤(깨진 꼬리)를 잘라 text 를 한 번에 쓰고 FlushFileBuffers. 성공이면 newBytes 에 새 크기.
        static Result append(const String& path, uint64_t expectBytes, uint64_t goodBytes, const String& text, uint64_t* newBytes);
        /// 지웁니다(정리 — P5): 배타로 열어 크기가 expectBytes 인지 본 뒤 지움 표시. 파일이 없으면 OK.
        static Result remove(const String& path, uint64_t expectBytes);
    };
}

#endif // YR_TOOL_JOURNAL_H_
