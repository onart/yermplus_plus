#include "../gles_common/yr_gfx_gles_common.h"
#include "../../core/yr_log.h"
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <webgl/webgl2.h>   // glGetBufferSubData

// WebGL 2 의 플랫폼 몫(yr_gfx_gles_common.h). 리소스·기록·화면 패스는 gles_common 이 합니다.
// 컨텍스트는 플랫폼이 캔버스와 함께 만들어 둡니다(yr_gui_web.cpp). 표시는 암묵입니다(rAF 콜백이 끝나면 브라우저가 합성).

namespace {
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

        // 탭이 숨으면 rAF 자체가 멈추므로 execute 가 불리지 않습니다. 컨텍스트 소실은 감지만 하고 복구하지 않습니다(설계 03 §3.4).
        bool GLPlatform::surfaceUsable(Window& w, const detail::NativeHandle& h) {
            if(!h.canvas) return false;
            w.setMainThread();
            return !emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context());
        }

        // vsync 는 바꿀 수 없어 무시합니다.
        SurfaceStatus GLPlatform::present(Window&, const detail::NativeHandle&, uint32_t*, int*) { return SurfaceStatus::READY; }

        // WebGL 2 의 getBufferSubData(emscripten 이 glGetBufferSubData 로 내줌, GLES3 헤더에는 없음). 펜스 뒤라 기다리지 않습니다.
        void* GLPlatform::procAddress(const char*) { return nullptr; }   // 웹 측정 모듈은 정적 연결이라 GL 을 바로 부름(spec-29 GT ②c)

        bool GLPlatform::recreateContext() { return false; }   // 브라우저가 되살림(webglcontextrestored) — spec-62 4단계

        bool GLPlatform::readBuffer(GLsizeiptr size, void* out) {
            glGetBufferSubData(GL_COPY_READ_BUFFER, 0, size, out);
            return glGetError() == GL_NO_ERROR;
        }
    }
}
