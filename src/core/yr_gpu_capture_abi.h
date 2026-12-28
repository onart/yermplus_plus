#ifndef YR_GPU_CAPTURE_ABI_H_
#define YR_GPU_CAPTURE_ABI_H_

// 프레임 캡처의 모듈 경계 꼴(spec-65 FC): 엔진과 캡처 모듈 yr_gpucapture 가 함께 보는 평범한 구조체·함수 표와 빌드 스위치만(엔진 헤더를
// 끌어오지 않음 — 모듈은 엔진에 링크하지 않음). 앱은 yr_gpu_capture.h 를 봅니다.

#include <cstdint>

// 빌드 스위치: CMake YERM_GPU_CAPTURE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_CAPTURE 1·0. AUTO 는 정의를 넣지 않고 여기서 NDEBUG 로
// 고릅니다(YR_GPU_PROFILE 과 같은 꼴). 끄면 고리가 모두 사라집니다.
#ifndef YR_GPU_CAPTURE
#   ifdef NDEBUG
#       define YR_GPU_CAPTURE 0
#   else
#       define YR_GPU_CAPTURE 1
#   endif
#endif

namespace yr {

    /// 모듈 경계 판. 꼴이 바뀌면 올립니다(엔진·모듈이 다르면 진입이 거절).
    inline constexpr uint32_t GPU_CAPTURE_ABI = 4;

    /// 캡처를 연 방법(JSON 의 "capture").
    enum class GpuCaptureScope : uint32_t {
        FRAME, RANGE, GRAPH, RESOURCE,
        RECENT              // 최근 몇 프레임을 돌려 두는 것(GpuCapture::keepRecent). save 로 끝냄
    };

    enum class GpuCaptureNodeKind : uint32_t { PASS, SUBPASS, PRESENT, COMPUTE, TRANSFER };

    /// 명령 종류. 글 이름은 모듈이 듭니다(끝의 COUNT 는 수).
    enum class GpuCaptureOp : uint32_t {
        // ---- 노드 안 ----
        TARGETS,            // 노드가 그리는 패스(노드 머리에 하나)
        SET_VIEWPORT, SET_SCISSOR, BIND_PIPELINE, BIND_SET, BIND_TABLE, PUSH, DRAW, DRAW_INDIRECT, DRAW_INDIRECT_COUNT,
        DISPATCH, DISPATCH_INDIRECT, MEMORY_BARRIER, COPY_MESH, BUILD, REFIT,
        COPY_COLOR, COPY_DEPTH, COPY_TEXTURE, COPY_BUFFER, GENERATE_MIPS,
        LOW_LEVEL,          // 명령 줄이 아니라 노드의 「저수준 접근 있었음」 표시가 됨
        // ---- 노드 밖 ----
        CREATE, UPDATE, UPDATE_RANGE, UPDATE_REGION, TABLE_ADD, TABLE_REPLACE, TABLE_REMOVE, RELEASE, READBACK,
        CAPTURE_RESOURCE, ATTACH,   // GpuCapture::captureResource·attach(내용이 이 명령에 달림)
        COUNT
    };

    enum class GpuCaptureResourceType : uint32_t {
        MESH, UNIFORM_BUFFER, STORAGE_BUFFER, SAMPLER, TEXTURE, COPY_TARGET, SHADER, PIPELINE, COMPUTE_PIPELINE, SET,
        ACCELERATION_STRUCTURE, TABLE, PASS, PASS_CHAIN, COUNT
    };

    /// 명령이 가리키는 자원. 글은 부르는 동안만 유효합니다(모듈이 복사).
    struct GpuCaptureResource {
        /// 객체마다 다른 번호(detail::GfxObject::captureSerial — 주소와 달리 다시 쓰이지 않음). 0 은 빈 핸들.
        uint32_t serial = 0;
        GpuCaptureResourceType type = GpuCaptureResourceType::MESH;
        const char* name = nullptr;
        /// 종류마다: 메시 = 정점 수·정점 간격·인덱스 수·인덱스 크기, 텍스처·복사 대상·패스 = 너비·높이. 모르면 0.
        uint32_t size[4] = {};
    };

    enum class GpuCaptureArgKind : uint32_t {
        UINT, INT, REAL,
        TEXT,               // pointer = 널 끝 글
        BYTES,              // pointer·count(바이트)
        UINTS, REALS,       // pointer = uint32_t·float, count 개
        RESOURCE,           // pointer = GpuCaptureResource
        RESOURCES           // RESOURCE 와 같고, 같은 key 로 거듭 부르면 배열로 이어짐
    };

    /// 명령의 인자 하나. key 는 끝까지 사는 글 상수여야 합니다(모듈이 포인터로 듦). pointer 의 내용은 모듈이 복사합니다.
    struct GpuCaptureArg {
        const char* key;
        GpuCaptureArgKind kind;
        uint32_t count;
        union {
            uint64_t u;
            int64_t i;
            double real;
            const void* pointer;
        };
    };

    /// GpuCaptureNode::drawLimit: 제한 없음.
    inline constexpr uint32_t GPU_CAPTURE_NO_DRAW_LIMIT = 0xFFFFFFFFu;

    struct GpuCaptureNode {
        GpuCaptureNodeKind kind;
        const char* name;
        /// 몇 번째 싱크 실행에서 돌았나(엔진이 단조로 줌 — 모듈이 처음 나온 차례로 다시 매김).
        uint32_t run;
        /// 그 실행이 이번 프레임 번호로 돈 것인가(아니면 프레임 트리 밖).
        bool inFrame;
        /// 이 노드가 그 실행의 싱크인가.
        bool sink;
        /// 작업 스레드에서 기록하는가(비교에 안 드는 칸으로 감).
        bool parallel;
        /// 이 노드에서 실제로 그릴 그리기 수(GpuCaptureOptions::drawNode). 넘는 것은 commandDraw 가 거짓.
        uint32_t drawLimit;
    };

    struct GpuCaptureBegin {
        const char* file;       // UTF-8 경로
        GpuCaptureScope scope;
        uint64_t frame;         // Context::frameSN(비교에 안 드는 칸)
        uint64_t maxBytes;      // 담는 내용의 상한(넘는 것은 뺀 까닭을 적음)
        uint32_t recentFrames;  // RECENT: 돌려 둘 프레임 수. 그 밖은 0
    };

    /// 엔진이 모듈에 넘기는 것.
    struct GpuCaptureHost {
        void (*log)(const char* line);
        const char* backend;
    };

    /// 열린 명령 하나. node 가 nullptr 이면 잡지 않음.
    struct GpuCaptureToken {
        void* node = nullptr;
        uint32_t index = 0;
    };

    /// GpuCaptureToken::index 가 이것이면 명령이 아니라 노드에 달린 내용.
    inline constexpr uint32_t GPU_CAPTURE_NODE_LEVEL = 0xFFFFFFFFu;

    /// 담는 내용의 종류(FC2). 글 이름은 모듈이 듭니다.
    enum class GpuCaptureContentKind : uint32_t {
        COLOR, DEPTH,           // 노드 끝의 타깃(slot = 색 번호)
        TEXTURE,                // 고른 텍스처의 (layer, mip) 하나. 3D 는 z 칸이 layer
        VERTICES, INDICES,      // 고른 메시
        BUFFER,                 // 고른 저장 버퍼
        INDIRECT,               // 간접 인자가 읽은 범위(노드 끝의 값)
        UNIFORM,                // 묶은 유니폼 칸(묶을 때의 바이트). slot = 세트 안 차례(정적 먼저, 이어서 동적), element = 칸 번호
        ATTACHMENT              // 앱이 붙인 바이트
    };

    /// 내용 하나. missing 이 있으면 바이트 없이 까닭만 적습니다. 글은 부르는 동안만 유효합니다(모듈이 복사).
    struct GpuCaptureContent {
        GpuCaptureContentKind kind = GpuCaptureContentKind::BUFFER;
        const GpuCaptureResource* resource = nullptr;
        const char* name = nullptr;      // ATTACHMENT 의 이름
        const char* format = nullptr;    // 텍셀 포맷 이름(열거형 이름 그대로). 널이면 그냥 바이트
        uint32_t width = 0, height = 0;  // 그림이면. 행 사이 패딩은 없음
        uint32_t slot = 0, element = 0;
        uint32_t mip = 0, layer = 0;
        uint64_t offset = 0;             // 자원 안에서 읽은 자리(버퍼)
        uint64_t size = 0;
        const char* missing = nullptr;
    };

    /// 노드 밖 명령의 node 자리(commandBegin 이 지금의 「노드 밖」 갈래로 바꿈).
    inline void* const GPU_CAPTURE_OUTSIDE = reinterpret_cast<void*>(uintptr_t(1));

    enum class GpuCapturePoll : uint32_t {
        IDLE,           // 닫는 중인 캡처가 없음
        CLOSING,        // 기록 중인 병렬 노드나 GPU 에서 읽어 오는 내용을 기다림
        DONE,           // 방금 파일을 다 썼음
        WRITE_FAILED    // 방금 끝냈으나 파일을 못 씀
    };

    /// 모듈이 채우는 함수 표. nodeClose·command* 는 병렬 노드면 그 기록 스레드에서 불립니다(자기 노드에만 씀 — 잠금 없음). 나머지는 tick.
    struct GpuCaptureHooks {
        /// RECENT 가 열려 있으면 버리고 엶(기록 중인 노드는 닫힐 때까지 살려 둠).
        void (*begin)(const GpuCaptureBegin* info);
        /// 새 노드를 더 받지 않음. 이미 연 노드는 끝까지 적고, poll 이 마저 끝냄.
        void (*end)();
        GpuCapturePoll (*poll)();
        /// FRAME(이어지는 프레임이 남았을 때)·RECENT: 프레임 하나가 끝남. RECENT 는 넘친 앞 프레임을 버림(빈 프레임은 세지 않음).
        void (*frame)(uint64_t frame);
        /// RECENT 를 이 파일로 닫음(end 대신). 경로는 begin 이 아니라 여기서.
        void (*save)(const char* file);
        /// 파일 없이 버리고 쥔 것을 모두 놓음. 기록 중인 노드가 없을 때만.
        void (*abort)();
        /// 노드의 목록 자리를 잡음 — 도는 차례대로 tick 에서.
        void* (*nodeOpen)(const GpuCaptureNode* info);
        void (*nodeClose)(void* node);
        /// 명령 줄을 엶(처음엔 「건너뜀」). 검사를 지나 실제로 나가면 commandSent.
        GpuCaptureToken (*commandBegin)(void* node, GpuCaptureOp op);
        void (*commandArg)(GpuCaptureToken command, const GpuCaptureArg* arg);
        void (*commandSent)(GpuCaptureToken command);
        /// 그리기 명령: commandSent 대신, 실제 호출 바로 앞에서. 거짓이면 노드의 그리기 제한을 넘은 것이라 내지 말아야 함(「제한됨」으로 남음).
        bool (*commandDraw)(GpuCaptureToken command);
        /// 내용 하나의 자리를 잡음(tick). data 를 주면 그 자리에서 끝나고 0. 아니면 나중에 contentData 로 채울 번호 — 0 이면 채울 것이 없음
        /// (missing 이 있거나 상한을 넘음). 번호는 캡처를 넘어 다시 쓰이지 않습니다.
        uint32_t (*contentAdd)(GpuCaptureToken at, const GpuCaptureContent* info, const void* data);
        /// 읽어 온 바이트(size 는 contentAdd 의 것과 같음), 또는 missing 에 못 읽은 까닭. 버린 캡처의 번호면 아무것도 안 함.
        void (*contentData)(uint32_t id, const void* data, uint64_t size, const char* missing);
    };
    /// 모듈이 내보내는 진입(extern "C" yrGpuCaptureEntry). abi 가 다르면 false.
    using GpuCaptureEntryFn = bool (*)(uint32_t abi, const GpuCaptureHost* host, GpuCaptureHooks* hooks);

}

#endif // YR_GPU_CAPTURE_ABI_H_
