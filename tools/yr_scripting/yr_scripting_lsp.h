#ifndef YR_SCRIPTING_LSP_H_
#define YR_SCRIPTING_LSP_H_

// yr_scripting --lsp: 굽는 스크립트(.yrs) 언어 서버(spec-37 JId). 표준 입출력 JSON-RPC(LSP) — 진단·완성·정의로 가기·의미 토큰.
//
//   yr_scripting --lsp [--stub-dir <빌드 스텁 폴더>] [--engine-src <엔진 src 폴더>]
//
// 열린 .yrs 의 위로 project.yrproject 를 찾아 그 "units" 의 모든 원본을 프런트엔드(recover)·검사로 통째 다시 읽습니다(바뀔 때마다).
// 스텁은 --stub-dir(빌드가 만든 <빌드>/yrs/<대상>/stubs)을 먼저 보고, 없거나 낡으면 <프로젝트>/.yrs/stubs 에 clang 으로 만듭니다
// (엔진 src 는 빌드 때 박은 YRSC_ENGINE_SRC, clang 은 YR_SCRIPTING_CLANG → vswhere). 자리는 UTF-16 대신 코드 포인트로 셉니다(BMP 안은 같음).

namespace yrs {

    /// 서버를 돌리고 끝 코드를 돌려줍니다(shutdown 뒤 exit 면 0).
    int runLsp(int argc, char** argv);
}

#endif // YR_SCRIPTING_LSP_H_
