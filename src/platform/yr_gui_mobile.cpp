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
        bool minimized = false; // =sleeping
        bool WSItrigger = false; // 이후 graphics 객체를 알고 있는 WSI 객체(내 플래그)로 대체 예정
        bool closed = false;
        GUIConfig config{};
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

    static void windowMinimizedCallback(int minimized){
        if(minimized != gui.minimized){
            gui.WSItrigger = true;
            gui.minimized = (bool)minimized;
        }
        LOGWITH(minimized);
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
    }

    static void onAppCmd(android_app* p, int32_t cmd){
        switch(cmd){
            case APP_CMD_INIT_WINDOW:
                if(p->window){
                    windowSizeCallback(ANativeWindow_getWidth(p->window),
                                          ANativeWindow_getHeight(p->window));
                    windowMinimizedCallback(0);
                }
                break;
            case APP_CMD_TERM_WINDOW:
                // 표면이 사라진 상태. PC 의 최소화와 같은 자리로 둡니다.
                windowMinimizedCallback(1);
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
            gui.width = ANativeWindow_getWidth(gui.app->window);
            gui.height = ANativeWindow_getHeight(gui.app->window);
        }
        else{
            gui.width = 0;
            gui.height = 0;
            gui.minimized = true;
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
        h.window = gui.app->window;   // TERM_WINDOW 뒤로는 glue 가 nullptr 로 만듭니다
        return h;
    }
}