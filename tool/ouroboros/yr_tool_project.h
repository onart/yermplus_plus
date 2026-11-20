#ifndef YR_TOOL_PROJECT_H_
#define YR_TOOL_PROJECT_H_

// 프로젝트(spec-17 축 9, T1). 프로젝트 = 폴더 + 그 안의 프로젝트 파일 project.yrproject(JSON).
//
//   {
//     "version": 1,
//     "name": "MyGame",
//     "assets": "assets",     구운 애셋(배포, 장은 assets/stages/). 폴더 기준 상대 경로 또는 절대 경로
//     "source": "source",     원본(배포 안 함)
//     "code": "code",         게임 코드·CMake
//     "build": "static",      static(엔진 + 게임 exe 하나, 게임마다 툴 exe) | dynamic(엔진 DLL + 게임 DLL, PC 개발만 — T5)
//     "gameExe": "bin/game.exe",  (선택) 정적 꼴에서 툴 막대 "Run" 이 띄울 게임 exe(사용자가 빌드한 것, spec-17 T5 P6). 비면 쓰지 않음
//     "firstStage": "stages/demo.yrstage",   (선택) 내보낸 게임이 처음 여는 장(assets 기준, spec-17 T8 P3). 비면 내보낼 때 툴에 열린 장
//     "export": {                 (선택) 게임 내보내기(spec-17 T8) — 빠진 칸은 기본
//       "folder": "export",       산출 자리(폴더 기준). 그 아래 windows-<백엔드>/·symbols/windows-<백엔드>/
//       "backend": "vulkan",      내보낼 백엔드(비면 툴의 백엔드 — 축 3)
//       "packSteps": ["copy", "stripShaders"]   팩 단계 목록(순서대로, P4): copy(옮김)·stripShaders(백엔드 블롭만 — spec-26)·amalgamate·stripUnused(자리 — 고르면 내보내기 실패)
//     }
//   }
//
// 빠진 칸은 기본 꼴(name 은 폴더 이름)이고, 모르는 칸·틀린 형식·빈 경로·모르는 build 값·JSON 이 깨진 파일은 열기 실패입니다(이유를 돌려줌).
// 경로 글은 UTF-8 입니다. 파일 읽기·쓰기는 표준 라이브러리(std::filesystem)로 합니다. 예외는 쓰지 않습니다.

#include <cstdint>
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class Project {
    public:
        /// 프로젝트 파일 이름(폴더 안).
        static constexpr const char* FILE_NAME = "project.yrproject";
        static constexpr int VERSION = 1;

        enum class Build : uint8_t { STATIC, DYNAMIC };
        enum class Result : uint8_t {
            OK,
            /// 폴더나 프로젝트 파일이 없음.
            NOT_FOUND,
            /// 파일을 읽거나 쓸 수 없음.
            IO_ERROR,
            /// JSON 이 아님(깨짐·맨 위가 객체가 아님).
            BAD_JSON,
            /// 모르는 칸.
            UNKNOWN_FIELD,
            /// 칸의 형식·값이 틀림(빈 경로·모르는 build·숫자가 아닌 version 등).
            BAD_FIELD,
            /// version 이 이 툴보다 새로움.
            NEWER_VERSION,
        };

        /// 프로젝트 폴더(절대 경로, UTF-8). 열거나 만든 뒤 채워집니다.
        String folder;
        String name;
        String assets = "assets", source = "source", code = "code";
        Build build = Build::STATIC;
        /// 정적 꼴의 게임 exe(빈 글이면 없음 — 저장할 때도 씀 칸을 넣지 않음).
        String gameExe;
        /// 내보낸 게임의 첫 장(assets 기준, 빈 글이면 없음 — T8).
        String firstStage;
        /// 내보내기(T8): 산출 자리(폴더 기준)·백엔드(빈 글이면 툴의 것)·팩 단계 목록(PACK_STEPS 의 이름만, 쉼표로 이음 — 빈 글 = 빈 목록).
        String exportFolder = "export", exportBackend, packSteps = "copy,stripShaders";
        /// 팩 단계 이름(P4): copy·stripShaders(spec-26) 실구현, 나머지는 자리.
        static constexpr const char* PACK_STEPS[4] = { "copy", "stripShaders", "amalgamate", "stripUnused" };

        /// path 는 폴더이거나 프로젝트 파일입니다. 실패하면 out 은 그대로이고, detail 에 사람이 읽을 이유(칸 이름 등)를 씁니다.
        static Result open(const String& path, Project* out, String* detail);
        /// folder 에 기본 꼴 프로젝트를 만듭니다: 폴더·프로젝트 파일(없을 때만)과 빈 assets/·source/·code/(없을 때만). 있는 파일은 덮지 않고,
        /// 프로젝트 파일이 이미 있으면 그것을 엽니다(open 과 같은 결과).
        static Result create(const String& folder, Project* out, String* detail);
        /// folder 의 프로젝트 파일로 씁니다(칸 순서는 위 꼴 그대로).
        Result save(String* detail) const;
        /// JSON 글(파일 내용)로 / 에서. parse 는 folder 를 건드리지 않습니다.
        String write() const;
        static Result parse(StringView text, StringView folderName, Project* out, String* detail);

        /// 칸의 경로를 폴더 기준으로 푼 절대 경로(UTF-8).
        String assetsPath() const;
        String sourcePath() const;
        String codePath() const;
        /// gameExe 를 푼 절대 경로(비었으면 빈 글).
        String gameExePath() const;
        /// 산출 자리(exportFolder 를 푼 절대 경로).
        String exportPath() const;

        static const char* resultName(Result r);
        /// Windows 폴더 고르기 대화상자(IFileOpenDialog, FOS_PICKFOLDERS)를 띄워 고른 폴더(절대 경로, UTF-8)를 folder 에 씁니다. 대화상자가
        /// 닫힐 때까지 부른 스레드가 멈춥니다(툴의 New·Open 이 경로 칸이 빈 채로 눌렸을 때). 취소·실패면 false(folder 그대로).
        static bool pickFolder(const char* title, String* folder);
    };
}

#endif // YR_TOOL_PROJECT_H_
