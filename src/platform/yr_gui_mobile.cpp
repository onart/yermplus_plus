#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"
#include <game-activity/native_app_glue/android_native_app_glue.h>

// Mobile (android) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_ANDROID))
#   error "yr_gui_mobile.cpp 은 Mobile (android) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {

    static struct {
        android_app* app{};
        int width, height;
        bool active = false; // =true
        bool minimized = false; // =sleeping. PAUSE/RESUME 처리(TODO)가 생기기 전까지는 쓰이지 않음
        bool WSItrigger = false; // 이후 graphics 객체를 알고 있는 WSI 객체(내 플래그)로 대체 예정
        bool closed = false;
        // 표면(ANativeWindow)이 없는 상태. TERM_WINDOW ~ INIT_WINDOW.
        // 최소화가 아니라 **표면 파괴**입니다. 프로세스와 android_main 은 살아 있고,
        // 나중에 INIT_WINDOW 로 다른 ANativeWindow 가 옵니다. 종료(APP_CMD_DESTROY)와도 별개.
        bool surfaceLost = true;
        uint32_t surfaceGeneration = 0; // 표면이 붙을 때마다 +1 (yr_gui_internal.h 참고)
        GUIConfig config{};
        detail::WindowGfx gfx{};
        Window* instance{};
    }gui{};

    void Window::configure(const GUIConfig& cfg){
        if(gui.instance){
            LOGWITH("GUI config can be set only when there are no windows");
            return;
        }
        gui.config = cfg;
    }

    void Window::close(){
        if(!isValid()){
            LOGWITH("Invalid access");
            return;
        }
        gui.closed = true;
    }

    void Window::destroy(){
        LOGWITH("Invalid access"); // we only have main window; no destroy manually
    }

    Window::~Window(){
        if(!isValid()){
            return;
        }
        
        gui.app->onAppCmd = nullptr;
        Window* inst = gui.instance;
        gui.instance = nullptr;
        delete inst;
        auto cfg = gui.config;
        gui = decltype(gui){};
        gui.config = cfg;
    }

    Window& Window::getMainWindow(){
        static_assert(sizeof(Window) == sizeof(void*));
        return *gui.instance;
    }

    bool Window::isValid() const {
        return gui.instance && p == (void*)gui.instance;
    }

    static void windowSizeCallback(int w, int h){
        gui.width = w;
        gui.height = h;
        gui.WSItrigger = true;
    }

    static void keyCallback(const GameActivityKeyEvent* e){
        LOGWITH(e->keyCode, e->scanCode, e->action, e->metaState);
    }

    static void motionCallback(const GameActivityMotionEvent* e){
        const int action = e->action & AMOTION_EVENT_ACTION_MASK;
        const int index = (e->action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                          >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
        LOGWITH(action, index, e->pointerCount);
        // TODO 포인터별 좌표 분해. e->pointers[i].rawX / rawY, e->pointers[i].id
    }

    static void windowCloseCallback(){
        gui.closed = true;
    }

    /// 새 표면이 붙음. 이전 표면과 주소가 같을 수 있으므로 세대로 구분합니다.
    static void surfaceAttachedCallback(ANativeWindow* w){
        gui.surfaceLost = false;
        ++gui.surfaceGeneration;
        gui.WSItrigger = true;
        windowSizeCallback(ANativeWindow_getWidth(w), ANativeWindow_getHeight(w));
        LOGWITH("surface attached, generation", gui.surfaceGeneration);
    }

    /// 표면이 사라짐. 그래픽스 쪽 정리는 여기서 하지 않습니다 - 지연 정리가 정상 경로입니다.
    /// 동기 정리(vkDeviceWaitIdle 등)는 이 콜백을 부르는 Java 메인 스레드를 잡아 ANR 위험이
    /// 있고, 표면 객체는 참조가 잡혀 있어 살아 있으며 이후 present 가 실패로 알려 줍니다.
    static void surfaceLostCallback(){
        gui.surfaceLost = true;
        gui.WSItrigger = true;
        LOGWITH("surface lost, generation", gui.surfaceGeneration);
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
    }

    static void onAppCmd(android_app* p, int32_t cmd){
        switch(cmd){
            case APP_CMD_INIT_WINDOW:
                if(p->window) surfaceAttachedCallback(p->window);
                break;
            case APP_CMD_TERM_WINDOW:
                // 이 콜백 안에서는 p->window 가 아직 살아 있고, 반환하면 glue 가 nullptr 로 만듭니다.
                surfaceLostCallback();
                break;
            case APP_CMD_WINDOW_RESIZED:
            case APP_CMD_CONFIG_CHANGED:
                if(p->window){
                    windowSizeCallback(ANativeWindow_getWidth(p->window),
                                          ANativeWindow_getHeight(p->window));
                }
                break;
            case APP_CMD_GAINED_FOCUS: windowFocusCallback(1); break;
            case APP_CMD_LOST_FOCUS:   windowFocusCallback(0); break;
            case APP_CMD_DESTROY:      windowCloseCallback();    break;
            // TODO APP_CMD_PAUSE / APP_CMD_RESUME / APP_CMD_SAVE_STATE
            //      슬립 진입/복귀 세부 처리
            default: break;
        }
    }

    pWindow::pWindow(void* p){
        handle.p = p;
    }

    pWindow Window::create(const WindowCreationOptions& options){
        if(!gui.app){
            LOGWITH("android_app not set");
            return pWindow(nullptr);
        }
        
        if(gui.instance) return pWindow(nullptr);
        gui.app->onAppCmd = onAppCmd;
        android_app_set_motion_event_filter(gui.app, nullptr); // 터치 외 입력 받음

        if(gui.app->window){
            // 창보다 표면이 먼저 와 있던 경우. INIT_WINDOW 는 이미 지나갔으므로 여기서 붙입니다.
            surfaceAttachedCallback(gui.app->window);
        }
        else{
            gui.width = 0;
            gui.height = 0;
            gui.surfaceLost = true;
        }

        gui.instance = new Window;
        gui.instance->p = gui.instance;
        return pWindow(gui.instance);
    }

    bool Window::pollEvents(){
        if(!isValid()) return true;
        if(gui.closed){
            return true;
        }

        int events;
        android_poll_source* source;
        while(ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0){
            if(source) source->process(gui.app, source);
            if(gui.app->destroyRequested) break;
        }

        if(android_input_buffer* ib = android_app_swap_input_buffers(gui.app)){
            for(uint64_t i = 0; i < ib->keyEventsCount; i++){
                keyCallback(&ib->keyEvents[i]);
            }
            if(ib->keyEventsCount) android_app_clear_key_events(ib);

            for(uint64_t i = 0; i < ib->motionEventsCount; i++){
                motionCallback(&ib->motionEvents[i]);
            }
            if(ib->motionEventsCount) android_app_clear_motion_events(ib);
        }

        if(gui.app->destroyRequested) gui.closed = true;
        if(gui.closed){
            return true;
        }
        return false;
    }

    void setAndroidApp(void* app){
        if(!gui.app) gui.app = (android_app*)app;
    }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        if(!w.isValid() || !gui.app) return h;
        // TERM_WINDOW 뒤로는 glue 가 app->window 를 nullptr 로 만들지만, 명시적 상태를 따릅니다.
        h.window = gui.surfaceLost ? nullptr : gui.app->window;
        h.surfaceGeneration = gui.surfaceGeneration;
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        return w.isValid() ? &gui.gfx : nullptr;
    }
}