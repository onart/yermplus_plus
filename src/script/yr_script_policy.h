#ifndef YR_SCRIPT_POLICY_H_
#define YR_SCRIPT_POLICY_H_

// 게임의 해석 단위 권한 정책(spec-51 「JR 남은 것」 1·3). 프로젝트 파일(project.yrproject)과 같은 꼴의 JSON 에서 단위마다 권한 표와
// 원본 묶음 서명 공개 키를 읽습니다.
//
//   {
//     "units": {
//       "mods":  { "permissions": { "base": "modded", "steps": 2000000, "memory": 16777216 } },
//       "event": { "permissions": { "base": "delivered", "signed": true } }
//     },
//     "scriptSigners": [ "<공개 키 hex 64자>", … ]
//   }
//
// - permissions 의 칸(모두 선택, 적은 칸만 base 표를 덮어씀): base "delivered"·"modded"(기본 modded — ScriptPermissions 의 기본 표),
//   modules(연 모듈 이름 배열 — 적으면 그 모듈만 엶), removed(뺀 심볼 배열), outside(바깥 꼬리표도 엶), steps·depth·timeMs·memory·strikes
//   (상한 — 0 은 끔, timeMs 는 밀리초), signed(true 면 scriptSigners 를 그 단위의 signers 로 — 서명 맞는 묶음만 실림).
// - permissions 가 없는 단위·정책에 없는 단위는 modded 표(서명 없음).
// - 그 밖의 칸(프로젝트 파일의 다른 칸·단위의 folder·mode·refs)은 보지 않습니다. permissions 안의 모르는 칸·틀린 형식, signed 단위가 있는데
//   scriptSigners 가 비었거나 키가 hex 64자가 아니면 parse 실패.
//
// 자리: 내보낸 게임은 CMake 가 프로젝트 파일에서 이 두 칸만 뽑아 exe 에 구운 글(yr::game::scriptPolicy() — cmake/YrScripting.cmake)을,
// 편집기·툴 실행은 프로젝트 파일을 그대로 읽습니다. 개발 자리(로컬 원본 addSource 로 실음)는 받은 표의 signers 를 비웁니다.

#include "yr_script_api.h"

namespace yr {

    class ScriptPolicy {
    public:
        /// text 를 읽어 out 에(실패면 out 은 그대로, 까닭은 error — nullptr 이면 안 적음).
        static bool parse(StringView text, ScriptPolicy* out, String* error = nullptr);

        /// 단위 이름의 권한 표(없으면 ScriptPermissions::modded()).
        ScriptPermissions permissionsFor(StringView unit) const;
        /// scriptSigners(파일 차례).
        const Array<ScriptKey>& signers() const { return signers_; }

    private:
        struct Entry {
            String unit;
            ScriptPermissions permissions;
        };
        Array<Entry> units_;
        Array<ScriptKey> signers_;
    };
}

#endif // YR_SCRIPT_POLICY_H_
