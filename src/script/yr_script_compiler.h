#ifndef YR_SCRIPT_COMPILER_H_
#define YR_SCRIPT_COMPILER_H_

// 해석 단위 컴파일러(spec-51 JR3). Yrs 원본 글 → ScriptModule(바이트코드). 프런트엔드(읽기·이름 풀기·몸체 검사)는 굽기 도구와 같은
// 코드(src/script/yr_script_front.h)이고, 그 뒤 해석 부분집합 검사와 바이트코드 내기를 여기서 합니다.
//
//   ScriptCompiler c;
//   c.addSource("game/rules.yrs", text);
//   ScriptModule m;
//   if (!c.compile(&m)) { for (const String& d : c.diagnostics()) { … } }     // "path(line,column): error YRS: …"
//   uint32_t f = m.findFunction("lerp");                                     // 자유 함수는 이름, 메서드는 "Range::width"
//
// 해석 부분집합(JR3 — 순수 스크립트)
// - 됨: 자유 함수, struct·부품 메서드(self 는 숨은 첫 인자 — 포인터), enum, bool·int32_t·uint32_t·float·vec2~4·quat·String, struct 값,
//   람다(잡은 값은 클로저 — 람다마다 숨은 함수), if·while·for·break·continue·return, clone, 기본 타입 만들기·변환.
// - 엔진(JR4 — setApi 로 구운 표를 준 때): use 한 모듈의 C++ 값(지역·인자·struct 칸 — 크기·복사·파괴는 표), 엔진 함수·메서드·static
//   메서드(연결 함수로 부름), 공개 칸(포인터 칸은 따라감 — null 이면 그 부름 중단), Entity(isAlive·destroy·==), 빌트인 부품 핸들
//   (getComponent<T> — 부품 종류 + Entity, 쓸 때마다 다시 찾고 떨어졌으면 그 부름 중단), if (t)·!t.
//   권한 표(ScriptPermissions)가 연 모듈만 보이고, 뺀 심볼·바깥 꼬리표(YR_SCRIPT_OUTSIDE — outside 가 false 면)는 없는 것과 같음.
// - 컴파일 오류: 모르는 C++ 값(표에 없는 타입·시그니처를 못 읽는 함수), 애셋, 스크립트 부품 핸들·addComponent·removeComponent(JR5),
//   포인터 칸에 대입, 쓰기 참조를 돌려주는 엔진 부르기가 받는 쪽에 든 식에서 인자에 또 엔진 부르기(지역에 먼저 담으십시오).
// - 부품 수명 훅(update·onReady·onDestroy)은 "Part::update" 이름의 함수로 짓고(엔진 표가 있을 때), 부품마다 장 칸·초깃값 함수
//   ("Part::$init")·훅 번호를 ScriptModule::partInfo 에 적습니다(spec-51 JR5 — 엔진이 부르는 길은 yr_script_runtime.h).
//
// 인자 꼴(굽기 C++ 와 같음): 싼 타입은 값(칸 복사), 비싼 타입 읽기 빌림(T x)·쓰기 빌림(T& x)은 포인터 칸 하나.
// 반환값은 칸 0 부터(ScriptVm::call 의 result). struct 는 C++ 와 같은 배치(자연 정렬)라 호스트가 같은 C++ struct 로 읽을 수 있습니다.
//
// 굽기와 다를 수 있는 자리(Yrs 가 정함 — 굽기 쪽 C++ 는 컴파일러마다 다름)
// - 인자·피연산자는 왼쪽부터 셈(C++ 는 정해지지 않음 — MSVC 는 흔히 오른쪽부터).
// - 값을 돌려주지 않고 끝에 닿은 값 반환 함수는 기본값(0·빈 글)을 돌려줌(C++ 는 UB).
// - 비싼 값(String·String 든 struct)의 임시는 이동 한 번이 더 붙을 수 있음(C++ 의 복사 생략 대신) — 값은 같고 메모리 셈만 잠깐 다름.

#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "yr_script_api.h"
#include "yr_script_vm.h"

namespace yr {

    class ScriptCompiler {
    public:
        /// 원본 하나를 더합니다(path 는 진단·보고에 쓰는 이름 그대로). 글은 복사해 둡니다.
        void addSource(StringView path, StringView text);
        /// 엔진 API(spec-51 JR4)와 단위 권한. 주지 않으면 엔진 모듈(use)·C++ 값을 못 씀. api 는 compile 동안, 지은 모듈은 api 의 표
        /// (정적 — 연결 함수·칸 주소)와 등록표(부품 찾기)가 사는 동안 씀.
        void setApi(const ScriptApi* api, const ScriptPermissions& permissions);
        /// 더한 원본을 모두 읽고 검사해 out 에 짓습니다. 실패하면 false 이고 out 은 비운 채(valid() false), 까닭은 diagnostics().
        /// 원본 해시(out->sourceHash())는 경로·글을 더한 차례대로 FNV-1a 64 로 셉니다.
        bool compile(ScriptModule* out);
        const Array<String>& diagnostics() const { return diags_; }
        /// 함수마다 바이트코드 최적화(spec-57 JO2 — ScriptModuleBuilder::optimize). 기본 켬, 끄면 지은 꼴 그대로(디버깅·맞대기용).
        void setOptimize(bool on) { optimize_ = on; }

        /// 원본 해시만(캐시가 원본이 그대로인지 맞댈 때 — compile 이 적는 값과 같음).
        uint64_t sourceHash() const;

    private:
        struct Source {
            String path;
            String text;
        };
        Array<Source> sources_;
        Array<String> diags_;
        const ScriptApi* api_ = nullptr;
        ScriptPermissions permissions_;
        bool optimize_ = true;
    };
}

#endif // YR_SCRIPT_COMPILER_H_
