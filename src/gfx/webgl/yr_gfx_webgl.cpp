#include "../gles_common/yr_gfx_gles_common.h"
#include "../../core/yr_app.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <webgl/webgl2.h>   // glGetBufferSubData

// WebGL 2 의 플랫폼 몫(yr_gfx_gles_common.h). 리소스·기록·화면 패스는 gles_common 이 합니다.
// 컨텍스트는 플랫폼이 캔버스와 함께 만들어 둡니다(yr_gui_web.cpp). 표시는 암묵입니다(rAF 콜백이 끝나면 브라우저가 합성).
//
// 잃음(spec-62): 컨텍스트 객체는 그대로이고, webglcontextlost 를 받을 때 preventDefault 로 부탁해 두면 브라우저가 나중에 같은 객체를 되살려
// webglcontextrestored 를 보냅니다. 두 사건은 tick 사이에 오므로 상태만 바꾸고 tick 을 깨웁니다.

EM_JS_DEPS(yr_gfx_webgl, "$GL");

namespace {
    enum class Loss : uint8_t {
        NONE,
        RESTORING,   // 잃었고 브라우저에 되살려 달라고 했음
        GONE,        // 잃었고 부탁하지 않았음(정책이 NOTIFY) — 돌아오지 않음
    };
    Loss loss = Loss::NONE;

    /// 되살아난 컨텍스트는 확장이 모두 꺼져 있습니다. emscripten 이 만들 때 하는 켜기를 다시 시킵니다.
    EM_JS(void, yrWebglEnableExtensions, (), {
        GL.currentContext.initExtensionsDone = false;
        GL.initExtensions(GL.currentContext);
    });
    /// 지금 사건을 뒤의 처리기에 넘기지 않습니다. emscripten 기본 페이지의 처리기는 「다시 불러오라」는 alert 을 띄워,
    /// 엔진이 스스로 되살리는데도 닫을 때까지 페이지를 멈춥니다.
    EM_JS(void, yrWebglStopEvent, (), { if(window.event) window.event.stopImmediatePropagation(); });
#ifndef NDEBUG
    EM_JS(int, yrWebglLose, (), {
        GLctx.yrLose = GLctx.getExtension('WEBGL_lose_context');
        if(!GLctx.yrLose) return 0;
        GLctx.yrLose.loseContext();
        return 1;
    });
    /// 일부러 잃은 것은 브라우저가 스스로 되살리지 않습니다. 사건 처리가 끝난 뒤에야 부를 수 있어 미룹니다.
    EM_JS(void, yrWebglRestoreSoon, (), {
        var lose = GLctx.yrLose;
        GLctx.yrLose = null;
        if(lose) setTimeout(function() { lose.restoreContext(); }, 0);
    });
#endif

    EM_BOOL onContextLost(int, const void*, void*) {
        const bool ask = yr::detail::keepsForRestore();
        loss = ask ? Loss::RESTORING : Loss::GONE;
        if(yr::Graphics::isDeviceReady()) yr::detail::reportDeviceLost("webglcontextlost", 0);   // 되살리기를 기다리는 중에 또 잃은 것은 이미 알린 것
        if(ask) yrWebglStopEvent();
#ifndef NDEBUG
        if(ask) yrWebglRestoreSoon();
#endif
        return ask ? EM_TRUE : EM_FALSE;   // EM_TRUE = preventDefault
    }

    EM_BOOL onContextRestored(int, const void*, void*) {
        loss = Loss::NONE;
        yr::detail::wakeNextTick(yr::WakeReason::ENGINE);
        yr::detail::signalWindowEvents();
        return EM_TRUE;
    }

    // OES_draw_buffers_indexed 는 emscripten 이 C 함수로 내주지 않아(지원 확장 목록에 없음) WebGL 객체를 직접 부릅니다.
    // 확장을 켜는 것도 여기서 합니다(켜야 함수가 생김). GLctx 는 지금 컨텍스트, 텍스처 등 GL 이름은 쓰지 않으므로 그대로 넘깁니다.
    EM_JS(int, yrWebglEnableIndexedBlend, (), {
        if(!GLctx) return 0;
        GLctx.yrIndexedBlend = GLctx.getExtension('OES_draw_buffers_indexed');
        return GLctx.yrIndexedBlend ? 1 : 0;
    });
    EM_JS(void, yrWebglEnablei, (unsigned cap, unsigned index), { GLctx.yrIndexedBlend.enableiOES(cap, index); });
    EM_JS(void, yrWebglDisablei, (unsigned cap, unsigned index), { GLctx.yrIndexedBlend.disableiOES(cap, index); });
    EM_JS(void, yrWebglBlendFuncSeparatei, (unsigned buf, unsigned srcRGB, unsigned dstRGB, unsigned srcAlpha, unsigned dstAlpha), {
        GLctx.yrIndexedBlend.blendFuncSeparateiOES(buf, srcRGB, dstRGB, srcAlpha, dstAlpha);
    });
    EM_JS(void, yrWebglBlendEquationSeparatei, (unsigned buf, unsigned modeRGB, unsigned modeAlpha), {
        GLctx.yrIndexedBlend.blendEquationSeparateiOES(buf, modeRGB, modeAlpha);
    });
    EM_JS(void, yrWebglColorMaski, (GLuint buf, GLboolean r, GLboolean g, GLboolean b, GLboolean a), {
        GLctx.yrIndexedBlend.colorMaskiOES(buf, !!r, !!g, !!b, !!a);
    });
}

namespace yr {
    const char* backendName() noexcept { return "webgl"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::ESSL)); }

    namespace gles_common {
        bool GLPlatform::contextReady() {
            const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE c = emscripten_webgl_get_current_context();
            return c > 0 && !emscripten_is_webgl_context_lost(c);
        }

        void GLPlatform::queryCaps(PlatformCaps* caps) {
            loss = Loss::NONE;
            // init 마다 다시 걺(널이 앞의 것을 뗌). 컨텍스트를 지울 때 emscripten 이 캔버스의 것을 모두 뗌
            const char* canvas = detail::nativeHandle(Window::getMainWindow()).canvas;
            emscripten_set_webglcontextlost_callback(canvas, nullptr, EM_TRUE, nullptr);
            emscripten_set_webglcontextrestored_callback(canvas, nullptr, EM_TRUE, nullptr);
            emscripten_set_webglcontextlost_callback(canvas, nullptr, EM_TRUE, onContextLost);
            emscripten_set_webglcontextrestored_callback(canvas, nullptr, EM_TRUE, onContextRestored);
            if(yrWebglEnableIndexedBlend()) {
                caps->enablei = yrWebglEnablei;   // GLenum·GLuint 는 unsigned 라 같은 시그니처
                caps->disablei = yrWebglDisablei;
                caps->blendFuncSeparatei = yrWebglBlendFuncSeparatei;
                caps->blendEquationSeparatei = yrWebglBlendEquationSeparatei;
                caps->colorMaski = yrWebglColorMaski;
            }
            caps->maxAttribStride = 255;   // WebGL 1 §6.6, WebGL 2 도 같음
            caps->webglRules = true;
            caps->etc2Core = false;   // WebGL 2 는 ETC2 를 코어에서 뺐음(WEBGL_compressed_texture_etc)
        }

        // 탭이 숨으면 rAF 자체가 멈추므로 execute 가 불리지 않습니다. 컨텍스트 소실의 보고는 onContextLost 가 합니다(여기는 그 사이의 그리기만 막음).
        bool GLPlatform::surfaceUsable(Window& w, const detail::NativeHandle& h) {
            if(!h.canvas) return false;
            w.setMainThread();
            return !emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context());
        }

        // vsync 는 바꿀 수 없어 무시합니다.
        SurfaceStatus GLPlatform::present(Window&, const detail::NativeHandle&, uint32_t*, int*) { return SurfaceStatus::READY; }

        // WebGL 2 의 getBufferSubData(emscripten 이 glGetBufferSubData 로 내줌, GLES3 헤더에는 없음). 펜스 뒤라 기다리지 않습니다.
        void* GLPlatform::procAddress(const char*) { return nullptr; }   // 웹 측정 모듈은 정적 연결이라 GL 을 바로 부름(spec-29 GT ②c)

        detail::DeviceRecreate GLPlatform::recreateContext() {
            switch(loss) {
                case Loss::NONE: break;
                case Loss::RESTORING: return detail::DeviceRecreate::PENDING;
                case Loss::GONE: return detail::DeviceRecreate::FAILED;
            }
            if(!contextReady()) return detail::DeviceRecreate::PENDING;   // 되살아나자마자 다시 잃음(사건은 곧 옴)
            yrWebglEnableExtensions();
            return detail::DeviceRecreate::DONE;
        }

#ifndef NDEBUG
        bool GLPlatform::loseContext() { return yrWebglLose() != 0; }
#endif

        bool GLPlatform::readBuffer(GLsizeiptr size, void* out) {
            glGetBufferSubData(GL_COPY_READ_BUFFER, 0, size, out);
            return glGetError() == GL_NO_ERROR;
        }
    }
}
