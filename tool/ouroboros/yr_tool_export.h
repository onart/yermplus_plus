#ifndef YR_TOOL_EXPORT_H_
#define YR_TOOL_EXPORT_H_

// 게임 내보내기(spec-17 T8 — §11 축 1~7, P1~P6). Windows 만 실구현, android·웹은 자리(도구 감지만).
//
//   ExportChain    사슬(P1) 한 번: 팩 꾸리기(pack) → 팩 단계(packSteps) → 정적 Release 빌드(build) → 임시 산출 폴더에 모으기(assemble) → 산출
//                  폴더와 바꿔 넣기(swap). 장 정리(consolidate — T6)는 장 문서를 쥔 메인 스레드가 start 앞에 합니다. 한 스레드가 단계를 차례로
//                  돌리고 로그 줄·단계 결과는 poll 로. 취소는 단계 사이와 빌드 프로세스 내리기(GameBuild::stop). 실패·취소면 임시 폴더를 지우고
//                  산출 폴더는 그대로(P1). 메인 스레드는 막지 않습니다.
//     산출(P3)    <export>/windows-<b>/ = <이름>.exe + assets/(프로젝트 assets/ 의 팩·낱개 같은 상대 경로, *.journal·*.yrpack.d 뺌) + game.json
//                  {"name","stage","backend"} + 표지 .yrexport. PDB 는 <export>/symbols/windows-<b>/(표지 함께). 다시 내보낼 때 표지가 없는
//                  비지 않은 폴더는 건드리지 않고 실패. 임시 자리는 <export>/.tmp-windows-<b>-<pid>/.
//     팩 단계(P4) copy(옮김 — 실구현), stripShaders(백엔드 블롭만 남기기 — spec-26, 공용 팩 + 곁 팩 <팩>.shaders.<b>.yrpack),
//                  amalgamate·stripUnused(자리 — 목록에 있으면 "Pack step not implemented yet: <이름>" 으로 실패).
//                  copy 가 없으면 assets/ 가 빈 채로 나가므로 실패. 기본 [copy, stripShaders]. 빌드는 YERM_SHADER_STRIP=ON(exe 도 그 백엔드 블롭만).
//     해석 단위(spec-51 JR5c) 팩 단계 뒤, 프로젝트 "units" 의 mode interpreted 단위마다 폴더 아래 .yrs(하위 폴더까지, 폴더 기준 '/' 상대
//                  경로·글자 차례)를 원본 묶음(ScriptBundle)으로 묶어 assets/scripts.yrpack(압축 없음)의 SCRIPT "scripts/<단위 — 소문자>.yrscript" 로.
//                  해석 단위가 없으면 아무것도 안 씀. assets/ 에 이미 scripts.yrpack 이 있거나 소문자로 겹치는 단위 이름이면 실패. 앱이
//                  readAsset(AssetType::SCRIPT, …) → ScriptUnit::addBundle 로 실음. 툴 설정 "scriptKey"(비밀 씨앗 파일 — yr_scripting --keygen)가
//                  있으면 묶음마다 Ed25519 서명(JR5d, 씨앗 파일이 32 바이트가 아니면 실패), 없으면 서명 없이. 프로젝트 파일에서 permissions.signed
//                  인 단위가 있으면 씨앗이 있어야 하고 그 공개 키가 scriptSigners 에 있어야 함(아니면 실패 — 내보낸 게임이 못 싣는 팩을 막음). 쓴 단위 이름은 game.json 의
//                  "scripts"(프로젝트 차례, 없으면 칸 없음 — JR6d)로: 내보낸 게임(호스트)이 그 이름으로 ScriptRuntime::loadPackUnits.
//     오래됨(P5)  짝 ① source/a/b.* ↔ assets/a/b.*(확장자 뺀 같은 상대 경로) ② assets/x.yrpack ↔ x.yrpack.d(yr_pack --depfile)의 입력.
//                  원본이 새로우면 경고 줄 "stale baked asset: <구운 것> older than <원본>"(내보내기는 계속). 굽기는 돌리지 않음.
//   ExportTargets  자리 대상의 도구 감지(P6): android = SDK(ANDROID_HOME·ANDROID_SDK_ROOT·%LOCALAPPDATA%\Android\Sdk)·그 아래 NDK(ndk/<판>
//                  또는 ndk-bundle)·Android Studio(%ProgramFiles%\Android\Android Studio), 웹 = EMSDK(emsdk.bat 이 있는 폴더)·PATH 의 emcc.
//                  환경은 Probe 로 넘겨 시험이 흉내 냄.
//
// 파일 일은 std::filesystem(UTF-8 경로), 예외 없이(error_code). 로그는 줄로 돌려주고 출력은 부르는 쪽(툴)이 합니다.

#include <atomic>
#include <cstdint>
#include <thread>
#include "yr_tool_game.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_mpsc_queue.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class ExportChain {
    public:
        enum class Step : uint8_t { CONSOLIDATE, PACK, PACK_STEPS, BUILD, ASSEMBLE, SWAP, DONE };
        enum class Result : uint8_t { NONE, RUNNING, OK, FAILED, CANCELLED };
        /// 단계 하나가 끝남(CLI 의 줄 {"op":"export","step","result","detail"} — DONE 이 마지막).
        struct Event {
            Step step = Step::DONE;
            Result result = Result::OK;
            String detail;
        };
        struct Plan {
            /// 프로젝트 assets/·source/·code/ 와 산출 자리(<export>) — 절대 경로.
            DeepCopyString assets, source, code, exportDir;
            /// 게임 이름(game.json)·exe 이름(sanitize 된 것)·첫 장(assets 기준)·백엔드.
            DeepCopyString name, exeName, stage, backend;
            /// 빌드 폴더(<프로젝트>/build/export-<b>)·엔진 리포·설정 "visualStudio".
            DeepCopyString build, engineSource, visualStudio;
            /// 팩 단계 이름(쉼표로 이음 — 스레드로 넘기는 깊은 사본).
            DeepCopyString packSteps;
            /// 게임에 넣을 엔진 모듈(Project::exportModules — 빈 글이면 모두).
            DeepCopyString modules;
            /// 프로젝트 파일(절대 경로 — 굽는 스크립트의 "parts" 표, GameBuild::Plan::project).
            DeepCopyString project;
            /// 해석 단위 원본 묶음 서명 씨앗 파일(툴 설정 "scriptKey", 비면 서명 안 함).
            DeepCopyString scriptKey;
        };

        ExportChain() = default;
        ~ExportChain();
        ExportChain(const ExportChain&) = delete;
        ExportChain& operator=(const ExportChain&) = delete;

        /// 사슬을 시작합니다(돌고 있으면 false).
        bool start(const Plan& plan);
        /// 새 로그 줄·단계 결과를 붙이고 지금 결과를 돌려줍니다(끝났으면 OK·FAILED·CANCELLED — 다음 start 까지 그대로).
        Result poll(Array<String>* lines, Array<Event>* events);
        /// 취소: 다음 단계 사이에서 멈추고, 빌드 중이면 그 프로세스를 내립니다. 돌고 있지 않으면 아무것도 하지 않음.
        void cancel();
        /// 지금 단계(돌고 있을 때 — 상태 표시줄 "Export: <단계>").
        Step step() const noexcept { return step_; }
        bool running() const noexcept { return result_ == Result::RUNNING; }

        static const char* stepName(Step s);
        static const char* resultName(Result r);
        /// 프로젝트 이름 → exe 이름(파일 이름에 못 쓰는 글자·제어 글자는 '_', 끝의 점·공백 뺌, 비면 "game").
        static String exeName(const String& projectName);
        /// 팩 파일의 머리·표가 맞는지(마법 수·판·파일 크기·영역과 항목이 파일 안). 틀리면 error 에 까닭.
        static bool checkPack(const String& path, String* error);
        /// 오래된 구운 것(P5) 경고 줄을 warnings 에 붙입니다.
        static void staleCheck(const String& assets, const String& source, Array<String>* warnings);
        /// 팩 단계(P4)를 차례로: copy 는 from 의 파일을 to 아래 같은 상대 경로로(*.journal·*.yrpack.d 뺌, .yrpack 은 checkPack).
        /// stripShaders(spec-26)는 to 아래 팩마다 packTool(tools/yr_pack)의 --split --backends <backend> 를 돌려 공용 팩(제자리)과 곁 팩
        /// <팩>.shaders.<backend>.yrpack 으로 나눕니다(copy 뒤에만, 셰이더 없는 팩은 그대로). 도구의 줄은 log 에(nullptr 이면 버림).
        /// 자리 단계·copy 없음·복사 실패·나누기 실패면 false 와 error.
        static bool runPackSteps(const String& steps, const String& from, const String& to, const String& backend, const String& packTool,
                                 Array<String>* log, String* error);
        /// 해석 단위 팩(위 「해석 단위」): project 의 해석 단위를 assets(산출 assets/ 자리) 아래 SCRIPT_PACK 으로. 쓴 단위 이름은 log 에.
        /// scriptKey(비밀 씨앗 파일)가 있으면 묶음마다 서명. 프로젝트를 못 열거나·폴더·원본·씨앗을 못 읽거나·겹치면 false 와 error.
        /// units 가 있으면 팩에 쓴 단위 이름을 프로젝트 차례로 더함(game.json "scripts" — 내보낸 게임이 loadPackUnits 에 넘김, JR6d).
        static bool writeScriptPack(const String& project, const String& assets, const String& scriptKey, Array<String>* log, String* error,
                                    Array<String>* units = nullptr);
        /// 해석 단위 팩 이름(assets/ 기준).
        static constexpr const char* SCRIPT_PACK = "scripts.yrpack";
        /// 표지 파일 이름.
        static constexpr const char* MARKER = ".yrexport";

    private:
        void run(Plan plan);

        std::thread thread_;
        std::atomic<bool> cancel_{ false };
        std::atomic<Result> result_{ Result::NONE };
        std::atomic<Step> step_{ Step::PACK };
        // 작업 스레드가 넣고 poll(툴 메인 스레드)이 꺼냄. 작업 스레드는 줄·결과 사건을 다 넣은 뒤 result_ 를 적고,
        // poll 은 result_ 를 먼저 읽고 꺼내므로 끝난 것을 본 poll 이 마지막 줄까지 받음(두 큐 사이 순서에는 기대지 않음).
        MpscQueue<String> lines_;
        MpscQueue<Event> events_;
        GameBuild build_;
    };

    class ExportTargets {
    public:
        /// 감지에 쓰는 환경(시험은 흉내 낸 값으로).
        struct Probe {
            String androidHome, androidSdkRoot, localAppData, programFiles, emsdk, path;
            /// 이 프로세스의 환경 변수(ANDROID_HOME·ANDROID_SDK_ROOT·LOCALAPPDATA·ProgramFiles·EMSDK·PATH).
            static Probe environment();
        };
        /// 감지 결과: found = 대상의 도구가 다 있음. detail 은 찾은 것·없는 것(사람이 읽음).
        struct Found {
            bool found = false;
            String detail;
        };
        static Found android(const Probe& p);
        static Found web(const Probe& p);
        /// 공식 내려받기 쪽(P6 「Official page」).
        static constexpr const char* ANDROID_PAGE = "https://developer.android.com/studio";
        static constexpr const char* WEB_PAGE = "https://emscripten.org/docs/getting_started/downloads.html";
        /// url 을 기본 브라우저로 엽니다(ShellExecute). 실패면 false.
        static bool openPage(const char* url);
    };
}

#endif // YR_TOOL_EXPORT_H_
