#ifndef YR_SCRIPTING_PROJECT_H_
#define YR_SCRIPTING_PROJECT_H_

// yr_scripting 프로젝트 파일(project.yrproject) 읽기 — "units"(굽기 단위)·"parts"(부품 속성 표)와 단위 폴더의 .yrs 훑기.
// 생성기 main(yr_scripting.cpp)과 LSP 서버(yr_scripting_lsp.cpp, spec-37 JId)가 함께 씁니다.
// 오류는 error 에 "path: error YRS: …" 한 줄(끝 줄바꿈 없음)로 돌려줍니다 — main 은 stderr 로, 서버는 진단으로.

#include "yr_array.h"
#include "yr_string.h"
#include "yr_scripting_emit.h"

namespace yrs {

    class ProjectFile {
    public:
        /// "units" 의 단위 하나.
        struct UnitDesc {
            String name, folder;
            Array<String> refs;
            /// mode "interpreted"(해석 단위 — 굽지 않음, refs 는 engine 만, 남이 참조 못 함 — spec-51 JR5c).
            bool interpreted = false;
        };

        /// 파일 전체(바이트 그대로).
        static bool readFile(const String& path, String* out);
        /// "units"(툴의 Project::parse 와 같은 규칙에 더해 이름은 C++ 식별자 — 등록 함수 이름에 붙음). 표가 없으면 빈 채 true.
        static bool readUnits(const String& path, Array<UnitDesc>* units, String* error);
        /// "parts" 표(툴의 Project::parse 와 같은 규칙 — tool/ouroboros/yr_tool_project.cpp).
        static bool readMeta(const String& path, Array<PartMeta>* meta, String* error);
        /// 폴더 아래 .yrs(하위 폴더까지, 폴더 기준 '/' 상대 경로 — 글자 차례로 늘어놓음).
        static bool scanScripts(const String& folder, Array<String>* rels, String* error);
    };
}

#endif // YR_SCRIPTING_PROJECT_H_
