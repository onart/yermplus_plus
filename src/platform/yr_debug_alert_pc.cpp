// YR_DEBUG_ALERT 의 Windows 오류창(yr_gui.h 의 showDebugAlertDialog). 플랫폼 층에서 Windows 만 — 다른 플랫폼은 빈 파일입니다.
// 엔진 다른 곳에 기대지 않아(Windows API·표준 라이브러리만) 단위 시험(tests/unit/debugalert)이 이 파일을 그대로 컴파일합니다.

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#   include <CommCtrl.h>
#   include <mutex>
#   include <string>
#   include "../core/yr_map.h"
#   include "../core/yr_string.h"

namespace yr {
    bool showDebugAlertDialog(const char* file, int line, const char* func, const char* text){
        // 창이 떠 있는 동안 이 스레드의 메시지 루프가 돌아 같은 스레드에서 알림이 또 나면(창 프로시저 안 등) 로그만 남기고 계속(잠금을 다시 잡지 않게).
        static thread_local bool inDialog = false;
        if(inDialog) return false;
        static std::mutex mutex;   // 여러 스레드의 창이 겹치지 않게 차례로
        static Set<String>* muted = new Set<String>;   // 다시 보지 않기(파일:줄). 끝까지 둠(정적 소멸 뒤의 알림도 받게)
        const String key = String(file) + ':' + String::number(line);
        std::lock_guard<std::mutex> lock(mutex);
        if(muted->contains(key)) return false;   // 기다리는 사이 다른 스레드가 같은 자리를 껐을 수도 있어 잠근 뒤 봄
        inDialog = true;

        const String body = key + "\n" + func + "\n\n" + text;
        std::wstring wbody;
        if(const int n = MultiByteToWideChar(CP_UTF8, 0, body.cStr(), -1, nullptr, 0); n > 1){
            wbody.resize(size_t(n - 1));
            MultiByteToWideChar(CP_UTF8, 0, body.cStr(), -1, wbody.data(), n);
        }

        // TaskDialogIndirect 는 comctl32 v6 이 있어야 하는데 exe 매니페스트에 없으므로, shell32 의 v6 매니페스트(자원 124)로 활성화 컨텍스트를 만들어
        // 그 안에서 comctl32 를 엽니다. 안 되면 MessageBox(체크 없음)로.
        using TaskDialogIndirectFn = HRESULT (WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
        static HANDLE actCtx = [](){
            wchar_t path[MAX_PATH + 16] = {};
            const UINT n = GetSystemDirectoryW(path, MAX_PATH);
            if(n == 0 || n >= MAX_PATH) return INVALID_HANDLE_VALUE;
            wcscat_s(path, L"\\shell32.dll");
            ACTCTXW ctx{};
            ctx.cbSize = sizeof(ctx);
            ctx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
            ctx.lpSource = path;
            ctx.lpResourceName = MAKEINTRESOURCEW(124);
            return CreateActCtxW(&ctx);
        }();
        ULONG_PTR cookie = 0;
        const bool activated = actCtx != INVALID_HANDLE_VALUE && ActivateActCtx(actCtx, &cookie);
        static TaskDialogIndirectFn taskDialog = [](){
            HMODULE cc = LoadLibraryW(L"comctl32.dll");   // 끝까지 둠
            return cc ? reinterpret_cast<TaskDialogIndirectFn>(reinterpret_cast<void*>(GetProcAddress(cc, "TaskDialogIndirect"))) : nullptr;
        }();

        constexpr int BREAK_ID = 100;
        constexpr int CONTINUE_ID = 101;
        bool breakHere = false;
        bool shown = false;
        if(taskDialog){
            const TASKDIALOG_BUTTON buttons[2] = { { BREAK_ID, L"중단" }, { CONTINUE_ID, L"계속" } };
            TASKDIALOGCONFIG c{};
            c.cbSize = sizeof(c);
            c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;   // Esc·닫기 = 계속
            c.pszWindowTitle = L"YR_DEBUG_ALERT";
            c.pszMainIcon = TD_ERROR_ICON;
            c.pszMainInstruction = L"디버그 알림";
            c.pszContent = wbody.c_str();
            c.cButtons = 2;
            c.pButtons = buttons;
            c.nDefaultButton = CONTINUE_ID;
            c.pszVerificationText = L"다시 보지 않기 (이 실행에서 이 자리 — 로그는 계속 남음)";
            int pressed = 0;
            BOOL mute = FALSE;
            if(SUCCEEDED(taskDialog(&c, &pressed, nullptr, &mute))){
                shown = true;
                breakHere = pressed == BREAK_ID;
                if(mute) muted->insert(key.clone());
            }
        }
        if(activated) DeactivateActCtx(0, cookie);
        if(!shown){
            const std::wstring msg = L"디버그 알림\n\n" + wbody + L"\n\n중단할까요? (예: 중단, 아니요: 계속)";
            breakHere = MessageBoxW(nullptr, msg.c_str(), L"YR_DEBUG_ALERT", MB_YESNO | MB_ICONERROR | MB_DEFBUTTON2 | MB_TASKMODAL | MB_SETFOREGROUND) == IDYES;
        }
        inDialog = false;
        return breakHere;
    }
}
#endif
