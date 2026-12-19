#ifndef YR_TOOL_SETTINGS_H_
#define YR_TOOL_SETTINGS_H_

// 툴 설정(spec-17 축 8·9, T1). 장 파일이 아니라 툴 사람마다의 것: 창 크기·패널 배치·최근 프로젝트·로그 거르기·테마.
// 자리는 %APPDATA%/yerm/ouroboros.json(명령줄 --settings 로 바꿈).
//
//   {
//     "version": 1,
//     "window": { "width": 1600, "height": 900, "x": 100, "y": 80,     x·y 는 둘 다 있거나 둘 다 없음(없으면 OS 자리)
//                 "maximized": false, "fullscreen": false },          있으면 참거짓(없으면 false)
//     "layout": { "split": "row", "ratio": 0.22,
//                 "first": { "tabs": ["tree"], "selected": 0 },
//                 "second": { "split": "column", "ratio": 0.7, "first": ..., "second": ... } },
//     "recent": ["C:/.../MyGame"],          최대 MAX_RECENT, 연 차례(앞이 최근)
//     "lastStages": [ { "project": "C:/.../MyGame", "stage": "stages/a.yrstage" } ],   프로젝트마다 마지막에 연 장(최대 MAX_LAST_STAGES,
//                                           앞이 최근) — 켤 때 recent 의 첫 프로젝트와 그 장을 다시 엶
//     "log": { "show": ["info", "warning", "failure"] },
//     "theme": "light",                     light(기본) | dark
//     "palette": {},                        테마 팔레트 자리(객체). 지금은 읽어서 그대로 들고 다시 쓸 뿐 적용하지 않습니다.
//     "cameras": [ { "stage": "stages/demo.yrstage", "position": [0, 3, 6], "rotation": [180, 26.57],   T3: 장 경로별 툴 카메라(최근
//                    "pivot": [0, 0, 0], "distance": 6.7, "flySpeed": 5 } ],                               MAX_CAMERAS, 앞이 최근, 회전은 요·피치 도)
//     "snap": { "move": 0.5, "rotate": 15, "scale": 0.1 },   기즈모 스냅(Ctrl 을 누른 채 — 모두 > 0)
//     "gizmo": { "space": "world", "pivot": "last" },        world | local, last | center
//     "overlay": { "grid": true, "icons": true }
//   }
//
// 패널 이름: tree inspector viewport log. 배치의 갈래는 split(split·ratio·first·second) 또는 tabs(tabs·selected)입니다.
// 읽기는 칸마다 따로 받아들입니다: 틀린 칸은 그 칸만 기본값으로 두고 이유를 모읍니다(배치는 통째로 — 모르는 패널·겹친 패널·빈 tabs·틀린 ratio
// 면 기본 배치). 배치에 빠진 패널은 첫 tabs 의 끝에 더합니다. JSON 이 깨졌으면 모두 기본값입니다. 예외는 쓰지 않습니다.

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

#include "yr_tool_camera.h"
#include "yr_tool_gizmo.h"

namespace yr::tool {

    /// 배치의 갈래 하나.
    struct DockNode {
        enum class Kind : uint8_t { SPLIT, TABS };
        Kind kind = Kind::TABS;
        // ---- SPLIT ----
        bool column = false;
        float ratio = 0.5f;
        UniquePtr<DockNode> first, second;
        // ---- TABS ----
        Array<String> panels;
        uint32_t selected = 0;
    };

    class Settings {
    public:
        static constexpr int VERSION = 1;
        static constexpr size_t MAX_RECENT = 10;
        /// 패널 이름(배치에 꼭 하나씩).
        static constexpr const char* PANELS[6] = { "tree", "inspector", "viewport", "log", "game", "export" };

        /// 창의 보통(최대화·전체 화면 창 아닌) 사각형. x·y 는 positioned 일 때만 뜻이 있음(없으면 자리는 OS 가 정함).
        int width = 1600, height = 900;
        bool positioned = false;
        int x = 0, y = 0;
        /// 끝낼 때 창이 최대화·전체 화면 창이었는지(전체 화면 창은 보통 사각형이 가장 많이 겹치는 모니터로 되살림).
        bool maximized = false, fullscreen = false;
        UniquePtr<DockNode> layout;
        Array<String> recent;
        static constexpr size_t MAX_LAST_STAGES = 8;
        struct LastStage {
            String project, stage;
        };
        Array<LastStage> lastStages;
        bool showInfo = true, showWarning = true, showFailure = true;
        enum class Theme : uint8_t { LIGHT, DARK };
        Theme theme = Theme::LIGHT;
        /// 팔레트 자리(JSON 객체 글, 기본 "{}"). 적용은 아직 없음.
        String palette = "{}";
        // ---- 뷰포트(T3) ----
        static constexpr size_t MAX_CAMERAS = 8;
        struct CameraEntry {
            String stage;
            ToolCamera::State state;
        };
        Array<CameraEntry> cameras;
        GizmoSnap snap;
        GizmoSpace gizmoSpace = GizmoSpace::WORLD;
        GizmoPivot gizmoPivot = GizmoPivot::LAST;
        bool showGrid = true, showIcons = true;
        /// 외부 연결(spec-17 T7, 12-5·P7): "external": {"accept": 켬이면 프로젝트마다 파이프를 엶, "humanWaitSeconds": 사람 편집 기다림 상한}.
        bool externalAccept = true;
        float humanWaitSeconds = 5.0f;
        /// 고쳐 쓰기(spec-17 T4): assets/ 를 보다가 다시 구운 팩을 다시 붙이고 바뀐 애셋을 고쳐 씀. "hotReload": true.
        bool hotReload = true;
        /// 저널(spec-17 T6 P8): 저널이 이 줄 수를 넘으면 정리를 권하는 띠(알리기만 — 0 이면 띠 없음). "journal": {"suggestLines": 500}.
        uint32_t journalSuggestLines = 500;
        /// 게임 빌드(spec-17 T5 P5·P7): VS 설치 폴더 덮어쓰기("visualStudio" — 비면 vswhere 로 엔진과 같은 MSVC 판을 찾음).
        String visualStudio;
        /// 해석 단위 원본 묶음 서명 씨앗 파일(spec-51 JR5d "scriptKey" — yr_scripting --keygen 이 만든 32 바이트, 비면 Export 가 서명 안 함).
        /// 저장소 밖에 둘 것.
        String scriptKey;
        /// 내보내기 자리 대상의 내려받기 명령줄(spec-17 T8 P6 "download":{"android","web"} — 사람이 「Run download」를 눌러야 cmd.exe /c 로 돎).
        String downloadAndroid = DEFAULT_DOWNLOAD_ANDROID, downloadWeb = DEFAULT_DOWNLOAD_WEB;
        static constexpr const char* DEFAULT_DOWNLOAD_ANDROID =
            "curl.exe -L -o \"%USERPROFILE%\\Downloads\\commandlinetools-win_latest.zip\" https://dl.google.com/android/repository/commandlinetools-win-13114758_latest.zip";
        static constexpr const char* DEFAULT_DOWNLOAD_WEB = "git clone https://github.com/emscripten-core/emsdk.git \"%USERPROFILE%\\emsdk\"";

        Settings();
        /// 기본 배치: 왼쪽 tree | (가운데 viewport 위·log 아래 — log 와 game 탭) | 오른쪽 inspector.
        static UniquePtr<DockNode> defaultLayout();
        /// JSON 글을 읽습니다. 틀린 칸은 기본값으로 두고 issues 에 칸 이름을 더합니다. 하나라도 받아들이지 못했으면 false.
        bool parse(StringView text, Array<String>* issues);
        String write() const;
        /// 파일에서(없으면 기본값 그대로 true 와 빈 issues). 읽을 수 없거나 parse 가 false 면 false.
        bool load(const String& path, Array<String>* issues);
        /// 파일로(폴더가 없으면 만듦).
        bool save(const String& path) const;
        /// 앞에 넣고 겹친 것은 빼고 MAX_RECENT 로 자릅니다.
        void addRecent(const String& path);
        /// 프로젝트 project(폴더)에서 마지막에 연 장. 없으면 빈 글.
        String lastStage(const String& project) const;
        /// project 의 마지막 장을 stage 로 두고 앞으로(겹친 것은 빼고 MAX_LAST_STAGES 로 자름). 둘 중 하나가 비면 아무 일 없음.
        void setLastStage(const String& project, const String& stage);
        /// 장 stage 의 툴 카메라를 앞에 둡니다(겹친 것은 빼고 MAX_CAMERAS 로 자름).
        void rememberCamera(const String& stage, const ToolCamera::State& state);
        /// 장 stage 의 툴 카메라. 없으면 nullptr.
        const ToolCamera::State* camera(const String& stage) const;
        /// %APPDATA%/yerm/ouroboros.json(UTF-8). APPDATA 가 없으면 빈 글.
        static String defaultPath();
    };
}

#endif // YR_TOOL_SETTINGS_H_
