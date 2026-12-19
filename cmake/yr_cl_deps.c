/* cl 앞에 끼우는 컴파일러 런처(백로그 ND, cmake/YrMsvcDeps.cmake 가 configure 때 짓고 CMAKE_<LANG>_COMPILER_LAUNCHER 로 겁니다).
 *
 * 한국어 cl 은 /showIncludes 줄의 접두어(「참고: 포함 파일: 」)를 콘솔 코드 페이지로 찍고, 콘솔이 없으면 ANSI 코드 페이지(949)로 찍습니다.
 * ninja 는 rules.ninja 의 msvc_deps_prefix 와 바이트로 맞추는데 YrMsvcDeps 가 그 값을 UTF-8 로 적으므로, 65001 이 아닌 콘솔에서
 * 지으면(vcvars 뒤 cmake --build 를 바로 부를 때 등) 접두어가 하나도 맞지 않아 헤더 의존이 0 개로 적힙니다.
 * 이 런처는 cl 의 표준 출력을 받아 접두어로 시작하는 줄의 접두어만 UTF-8 로 바꿔 넘깁니다. 나머지 바이트(경로·오류 메시지)는 그대로
 * 두어 그 콘솔에서 읽히게 합니다. 콘솔이 이미 65001 이면 출력을 거치지 않고 cl 만 부릅니다.
 *
 * 쓰는 꼴: yr_cl_deps.exe <cl 경로> <cl 인자...>  — 자기 이름 뒤의 명령줄을 그대로 cl 에 넘기고 cl 의 종료 코드를 돌려줍니다.
 * YR_CL_DEPS_PREFIX(UTF-8 바이트)는 configure 가 빌드 폴더에 쓰는 yr_cl_deps_prefix.h 에 있습니다. */
#include <windows.h>
#include <string.h>
#include "yr_cl_deps_prefix.h"

int main(void)
{
    /* 자기 이름(첫 토큰)을 CreateProcess 와 같은 규칙으로 건너뜀: 따옴표로 시작하면 다음 따옴표까지, 아니면 공백까지. */
    const wchar_t* rest = GetCommandLineW();
    if (*rest == L'"') {
        ++rest;
        while (*rest && *rest != L'"') ++rest;
        if (*rest == L'"') ++rest;
    }
    else {
        while (*rest && *rest != L' ' && *rest != L'\t') ++rest;
    }
    while (*rest == L' ' || *rest == L'\t') ++rest;
    if (*rest == 0) {
        static const char usage[] = "yr_cl_deps: usage: yr_cl_deps.exe <cl> <args...>\r\n";
        DWORD n;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), usage, sizeof(usage) - 1, &n, NULL);
        return 1;
    }
    /* CreateProcessW 는 명령줄 버퍼를 고칠 수 있어 복사본을 넘김. */
    size_t restLen = lstrlenW(rest);
    wchar_t* cmd = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (restLen + 1) * sizeof(wchar_t));
    if (!cmd) return 1;
    CopyMemory(cmd, rest, (restLen + 1) * sizeof(wchar_t));

    /* cl 이 쓸 코드 페이지: 콘솔이 있으면 그 출력 코드 페이지, 없으면 ANSI. cl 은 이 콘솔을 물려받으므로 같은 값을 봅니다. */
    UINT cp = GetConsoleOutputCP();
    if (cp == 0) cp = GetACP();

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    if (cp == CP_UTF8) {
        if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return 1;
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return (int)code;
    }

    /* 접두어를 cl 의 코드 페이지 바이트로: UTF-8 → UTF-16 → cp. */
    static const char to[] = YR_CL_DEPS_PREFIX;
    const int toLen = (int)sizeof(to) - 1;
    wchar_t wide[128];
    char from[512];
    int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, to, toLen, wide, 128);
    int fromLen = wideLen > 0 ? WideCharToMultiByte(cp, 0, wide, wideLen, from, (int)sizeof(from), NULL, NULL) : 0;

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return 1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = wr;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(rd);
        CloseHandle(wr);
        return 1;
    }
    CloseHandle(wr);

    /* 출력을 다 받아 둔 뒤 줄마다 접두어를 바꿔 한 번에 씀(한 번역 단위의 출력은 작음). */
    HANDLE heap = GetProcessHeap();
    DWORD cap = 1 << 16, len = 0;
    char* buf = (char*)HeapAlloc(heap, 0, cap);
    for (;;) {
        if (!buf) break;
        if (cap - len < 4096) {
            char* grown = (char*)HeapReAlloc(heap, 0, buf, cap * 2);
            if (!grown) break;
            buf = grown;
            cap *= 2;
        }
        DWORD got = 0;
        if (!ReadFile(rd, buf + len, cap - len, &got, NULL) || got == 0) break;
        len += got;
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!buf) return 1;

    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    /* 바꾼 줄마다 많아야 toLen 바이트가 늚(바꾸는 줄은 fromLen 바이트 이상). */
    char* outBuf = fromLen > 0 ? (char*)HeapAlloc(heap, 0, len + (len / fromLen + 1) * toLen) : NULL;
    DWORD outLen = 0;
    if (outBuf && fromLen > 0) {
        DWORD i = 0;
        while (i < len) {
            DWORD end = i;
            while (end < len && buf[end] != '\n') ++end;
            if (end < len) ++end;   /* '\n' 까지 한 줄 */
            if (end - i >= (DWORD)fromLen && memcmp(buf + i, from, fromLen) == 0) {
                CopyMemory(outBuf + outLen, to, toLen);
                outLen += toLen;
                CopyMemory(outBuf + outLen, buf + i + fromLen, end - i - fromLen);
                outLen += end - i - fromLen;
            }
            else {
                CopyMemory(outBuf + outLen, buf + i, end - i);
                outLen += end - i;
            }
            i = end;
        }
    }
    else {
        outBuf = buf;   /* 접두어를 바꾸지 못하면 그대로 넘김 — ninja 가 의존을 못 잡을 뿐 빌드는 그대로 */
        outLen = len;
    }
    for (DWORD done = 0; done < outLen;) {
        DWORD n = 0;
        if (!WriteFile(out, outBuf + done, outLen - done, &n, NULL) || n == 0) break;
        done += n;
    }
    return (int)code;
}
