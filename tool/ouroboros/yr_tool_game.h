#ifndef YR_TOOL_GAME_H_
#define YR_TOOL_GAME_H_

// 게임 코드 다루기(동적 꼴, spec-17 T5 — 축 6-1·6-2·11). Windows API(LoadLibrary·GetProcAddress·FreeLibrary·CreateProcess·파이프·
// 작업 개체·vswhere 실행)는 이 파일의 구현(yr_tool_game.cpp)에만 둡니다. 툴(ouroboros_<b>)과 호스트(yerm_host_<b>)가 함께 씁니다.
//
//   GameModule    게임 DLL 하나: 임시 이름으로 복사해 올리고(빌드가 원본·PDB 를 덮어쓸 수 있게 — P4) 들머리 yrGameEntry 를 찾아 엔진 판을
//                 견줌(다르면 올리지 않음). 내리기는 FreeLibrary 앞에 detail::forgetModuleCode 로 엔진이 쥔 그 모듈의 함수 포인터를 지움.
//                 임시 사본: %TEMP%\ouroboros\<pid>\<이름>.<n>.dll(n 은 프로세스 안에서 올릴 때마다 하나씩), 내릴 때 지움. 끝낼 때는 내리지
//                 않습니다(엔진의 Manager 마무리가 종료 콜백 뒤라 그 모듈의 코드를 아직 씀) — 남은 사본은 다음 시작의 sweepTemp(끝난 pid 의
//                 폴더)와, 띄운 게임 프로세스가 끝난 뒤 툴의 removeTemp(그 pid)가 지웁니다.
//   ChildProcess  자식 프로세스 하나(게임 빌드·게임 띄우기). 표준 출력·오류를 파이프 하나로 받아 읽는 스레드가 줄마다 모음(tick 스레드가
//                 drain). 작업 개체에 넣어 멈추기(stop)·툴 끝이 손자 프로세스까지 내림.
//   GameBuild     게임 빌드(P5): vswhere(또는 설정 "visualStudio")로 엔진과 같은 MSVC 판의 VS 를 찾고, 그 vcvars64·CMake·Ninja 로 프로젝트
//                 code/ 를 구성·빌드(-DYERM_ENGINE_DIR=<툴 exe 폴더>, YERM_BACKENDS=<툴 백엔드>, CMAKE_BUILD_TYPE=<툴 형태>). 한 스레드가
//                 VS 찾기와 두 단계를 차례로 돌리고 출력 줄은 drain 으로. 메인 스레드는 막지 않습니다.
//                 내보내기 판(spec-17 T8 P2 — Plan::exportCode 가 있으면): 엔진 리포(code = engineSource())를 정적·Release·백엔드 하나로
//                 구성하고(-DYERM_EXPORT_CODE=<프로젝트 code/> -DYERM_EXPORT_NAME=<exe 이름> -DYERM_ENGINE_DLL=OFF -DYERM_EXPORT_BACKEND=<b>) 대상 yerm_export_game
//                 하나만 짓습니다. 결과 파일 yerm_export_game.txt(첫 줄 exe, 둘째 줄 PDB) → detail()·symbols().

#include <atomic>
#include <cstdint>
#include <thread>
#include "../../src/core/yr_mpsc_queue.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    class StageRegistry;
}

namespace yr::tool {

    /// 게임 부품 등록 함수(yr::game::registerParts 꼴).
    using GameParts = void (*)(StageRegistry& registry);

    class GameModule {
    public:
        GameModule() = default;
        /// 내리지 않습니다(위 머리말 — 프로세스가 끝나며 풀림). 앞서 내리려면 unload.
        ~GameModule() = default;
        GameModule(const GameModule&) = delete;
        GameModule& operator=(const GameModule&) = delete;

        /// dll(UTF-8 경로)을 임시 이름으로 복사해 올립니다. 실패면 reason 에 까닭(알림 "Game DLL not loaded: <까닭>")과 false —
        /// 판이 다르면 abi() 에 그 판이 남습니다. 이미 올렸으면 먼저 내리십시오.
        bool load(const String& dll, String* reason);
        /// 엔진이 쥔 이 모듈의 함수 포인터를 지우고(detail::forgetModuleCode) FreeLibrary, 사본을 지웁니다. 이 모듈이 만든 엔티티·Manager 가
        /// 수거된 뒤(장 닫기 → 한 프레임)에 tick 스레드에서 부르십시오. 올린 것이 없으면 아무것도 하지 않습니다.
        void unload();

        bool loaded() const noexcept { return module_ != nullptr; }
        GameParts parts() const noexcept { return parts_; }
        /// 마지막으로 읽은 게임 DLL 의 엔진 판(없으면 0).
        uint32_t abi() const noexcept { return abi_; }
        /// 올린(또는 마지막으로 올리려 한) 원본 경로.
        const String& dll() const noexcept { return dll_; }

        /// pid(0 이면 이 프로세스)의 임시 폴더(%TEMP%\ouroboros\<pid>)를 지웁니다(그 프로세스가 올린 모듈이 없어야 다 지워짐).
        static void removeTemp(uint32_t pid = 0);
        /// %TEMP%\ouroboros 아래 끝난 프로세스의 폴더를 지웁니다(시작할 때).
        static void sweepTemp();

    private:
        void* module_ = nullptr;
        GameParts parts_ = nullptr;
        uint32_t abi_ = 0;
        String dll_, copy_;
    };

    class ChildProcess {
    public:
        ChildProcess() = default;
        ~ChildProcess();
        ChildProcess(const ChildProcess&) = delete;
        ChildProcess& operator=(const ChildProcess&) = delete;

        /// commandLine(UTF-8, CreateProcess 의 명령줄 그대로)을 workDir 에서 띄웁니다. 콘솔 창은 띄우지 않습니다(자식의 창은 뜸).
        /// 실패면 reason 과 false. 이미 돌고 있으면 false.
        bool start(const String& commandLine, const String& workDir, String* reason);
        /// 새로 온 줄(끝의 CR·LF 뺌)을 out 뒤에 붙입니다.
        void drain(Array<String>* out);
        /// 띄웠고 아직 끝나지 않았으면 true.
        bool running() const;
        /// 끝났고 출력도 다 읽었으면 true 와 종료 코드(한 번 true 를 돌려준 뒤에는 빈 상태로 돌아감).
        bool finished(int* exitCode);
        /// 작업 개체째 끝냅니다(손자까지). 읽는 스레드를 기다리고 빈 상태로 돌아갑니다.
        void stop();
        /// 띄운 프로세스 번호(없으면 0 — finished·stop 뒤에도 마지막 것을 남김).
        uint32_t pid() const noexcept { return pid_; }

    private:
        void reset();

        void* process_ = nullptr;
        void* job_ = nullptr;
        void* read_ = nullptr;
        uint32_t pid_ = 0;
        std::thread reader_;
        std::atomic<bool> eof_{ false };
        MpscQueue<String> lines_;   // 읽는 스레드가 다 자른 줄을 넣고 툴 메인 스레드가 꺼냄
    };

    class GameBuild {
    public:
        enum class Result : uint8_t {
            /// 빌드한 적 없음.
            NONE,
            RUNNING,
            OK,
            /// VS 를 못 찾음(vswhere 없음·설치 없음·설정의 경로가 틀림).
            NO_VS,
            /// 찾은 VS 의 MSVC 판이 엔진과 다름(detail 에 판).
            VS_VERSION,
            /// 구성·빌드 실패(로그에 줄), 또는 빌드 결과(yerm_game_<b>.txt)가 없음.
            FAILED,
        };
        struct Plan {
            /// 프로젝트 code/ 폴더(CMakeLists.txt 가 있는 곳).
            DeepCopyString code;
            /// 빌드 폴더.
            DeepCopyString build;
            /// 툴 exe 폴더(yerm_engine.cmake 가 있는 곳 — -DYERM_ENGINE_DIR).
            DeepCopyString engineDir;
            DeepCopyString backend;
            /// "Debug" 또는 "Release".
            DeepCopyString config;
            /// 설정 "visualStudio"(VS 설치 폴더). 비면 vswhere.
            DeepCopyString visualStudio;
            /// 내보내기 판(T8): 프로젝트 code/ 폴더와 exe 이름. exportCode 가 비면 게임 DLL 빌드(T5).
            DeepCopyString exportCode, exportName;
            /// 내보내기 판이 넣을 엔진 모듈(YERM_MODULES — 쉼표로 이음, 빈 글이면 모두).
            DeepCopyString exportModules;
            /// 프로젝트 파일(절대 경로 — -DYERM_PROJECT_FILE). 굽는 스크립트 생성기가 "parts" 표를 읽습니다(spec-37 JIa). 비면 넘기지 않음.
            DeepCopyString project;
        };

        GameBuild() = default;
        ~GameBuild();
        GameBuild(const GameBuild&) = delete;
        GameBuild& operator=(const GameBuild&) = delete;

        /// 빌드를 시작합니다(돌고 있으면 false).
        bool start(const Plan& plan);
        /// 새 출력 줄을 out 에 붙이고 지금 결과를 돌려줍니다(끝났으면 OK·NO_VS·VS_VERSION·FAILED — 다음 start 까지 그대로).
        Result poll(Array<String>* out);
        /// NO_VS·VS_VERSION·FAILED 의 세부(찾은 판·까닭), OK 면 지은 DLL 경로(내보내기 판은 exe 경로).
        const String& detail() const noexcept { return detail_; }
        /// 내보내기 판이 OK 면 PDB 경로(없으면 빈 글).
        const String& symbols() const noexcept { return symbols_; }
        /// 돌고 있으면 끝내고(작업 개체째) 스레드를 기다립니다.
        void stop();

        /// 이 툴을 지은 MSVC 판("14.<_MSC_VER - 1900>").
        static String engineMsvc();
        /// 이 exe 의 폴더(UTF-8 — yerm_engine.cmake·호스트 exe 가 있는 곳).
        static String exeFolder();
        /// 이 툴을 지은 엔진 리포 자리(빌드 때 새김 — YR_ENGINE_SOURCE_ROOT, 내보내기 판이 구성하는 곳). 없으면 빈 글.
        static String engineSource();

    private:
        void run(Plan plan);

        std::thread thread_;
        std::atomic<bool> stopping_{ false };
        std::atomic<Result> result_{ Result::NONE };
        MpscQueue<String> lines_;   // 작업 스레드가 넣고 poll 이 꺼냄
        // pending* 은 잠금 없음: 작업 스레드가 끝에 쓰고 나서 result_ 를 적고, poll 은 끝난 result_ 를 본 뒤 thread_ 를 join 하고서야 읽음.
        // start 는 앞 스레드를 join 한 뒤 비움. 원자 result_ 와 join 이 쓰기·읽기 차례를 정함.
        String detail_, pendingDetail_, symbols_, pendingSymbols_;
        ChildProcess child_;
    };
}

#endif // YR_TOOL_GAME_H_
