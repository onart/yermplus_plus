#ifndef YR_TOOL_WATCH_H_
#define YR_TOOL_WATCH_H_

// 애셋 폴더 감시(spec-17 T4, 축 7 — Windows 만, 축 11). 전용 스레드 하나가 프로젝트 assets/ 를 하위까지 ReadDirectoryChangesW 로 보고,
// 바뀐 경로를 모아 마지막 알림 뒤 QUIET_MS 동안 조용하면 한 묶음으로 내놓습니다. 메인 스레드가 프레임 맨 앞에서 drain 으로 꺼냅니다.
//   packs     나타났거나 바뀐 *.yrpack(절대 경로, 겹침 없음). yr_pack 의 tmp → rename 은 rename 끝(새 이름이 나타남)이 바뀜입니다.
//   later     이번 판에서 고쳐 쓰지 않는 낱개 파일(.yrstage·.yrsh·.yrpipe — assets 기준 상대 경로): 알림만.
//   scripts   나타났거나 바뀐 *.yrs(절대 경로, 겹침 없음) — 해석 단위 폴더를 보는 감시(spec-51 「JR 남은 것」 2: 툴이 ScriptRuntime::reload).
//   overflow  알림 버퍼가 넘침(ERROR_NOTIFY_ENUM_DIR·0 바이트) — 무엇이 바뀌었는지 모르므로 모든 팩을 바뀐 것으로 봅니다.

#include <atomic>
#include <cstdint>
#include <thread>
#include "../../src/core/yr_mpsc_queue.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class AssetWatcher {
    public:
        static constexpr uint32_t QUIET_MS = 100;

        struct Batch {
            Array<String> packs;
            Array<String> later;
            Array<String> scripts;
            bool overflow = false;
        };

        AssetWatcher() = default;
        ~AssetWatcher();
        AssetWatcher(const AssetWatcher&) = delete;
        AssetWatcher& operator=(const AssetWatcher&) = delete;

        /// folder 를 보기 시작합니다(보던 것은 멈춤). 열 수 없으면 false.
        bool start(const String& folder);
        void stop();
        bool running() const noexcept { return thread_.joinable(); }
        const String& folder() const noexcept { return folder_; }
        /// 조용해진 묶음이 있으면 꺼내 true.
        bool drain(Batch* out);

    private:
        String folder_;
        void* dir_ = nullptr;
        void* stopEvent_ = nullptr;
        std::thread thread_;
        MpscQueue<Batch> ready_;   // 감시 스레드가 넣고 툴 메인 스레드가 꺼냄
    };
}

#endif // YR_TOOL_WATCH_H_
