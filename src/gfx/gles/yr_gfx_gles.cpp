#include "../gles_common/yr_gfx_gles_common.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include <EGL/egl.h>
#include <android/native_window.h>

#include <cstring>
#include "../../core/yr_string.h"

// android GLES 3.0 의 플랫폼 몫(yr_gfx_gles_common.h). 리소스·기록·화면 패스는 gles_common 이 합니다.
// EGL 디스플레이·컨텍스트·표면은 플랫폼이 창과 함께 만들어 둡니다(yr_gui_mobile.cpp). 표면이 없는 동안(TERM_WINDOW ~ INIT_WINDOW)
// 컨텍스트는 표면 없이 붙어 있어 리소스는 그대로 살아 있습니다.

namespace yr {
    const char* backendName() noexcept { return "opengles3"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::ESSL)) | (1u << uint32_t(ShaderTarget::ESSL_FETCH)); }

    namespace gles_common {
        bool GLPlatform::contextReady() { return eglGetCurrentContext() != EGL_NO_CONTEXT; }

        // 타깃별 블렌드: ES 3.2 코어 함수, 없으면 OES_draw_buffers_indexed 의 OES 함수. 둘 다 eglGetProcAddress 로 읽습니다
        // (NDK 의 GLES3/gl3.h 는 3.0 선언뿐). 표준 이름만 있고 확장이 목록에 없을 수 있어 버전·확장을 먼저 봅니다.
        void GLPlatform::queryCaps(PlatformCaps* caps) {
            GLint major = 0, minor = 0;
            glGetIntegerv(GL_MAJOR_VERSION, &major);
            glGetIntegerv(GL_MINOR_VERSION, &minor);
            const bool es31 = major > 3 || (major == 3 && minor >= 1);
            const bool es32 = major > 3 || (major == 3 && minor >= 2);
            bool indexedExt = false;
            GLint extensionCount = 0;
            glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
            for(GLint i = 0; i < extensionCount && !indexedExt; ++i) {
                const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
                indexedExt = e && std::strcmp(e, "GL_OES_draw_buffers_indexed") == 0;
            }
            const char* suffix = es32 ? "" : indexedExt ? "OES" : nullptr;
            if(suffix) {
                const String s(suffix);
                caps->enablei = reinterpret_cast<void (*)(GLenum, GLuint)>(eglGetProcAddress(("glEnablei" + s).cStr()));
                caps->disablei = reinterpret_cast<void (*)(GLenum, GLuint)>(eglGetProcAddress(("glDisablei" + s).cStr()));
                caps->blendFuncSeparatei = reinterpret_cast<void (*)(GLuint, GLenum, GLenum, GLenum, GLenum)>(eglGetProcAddress(("glBlendFuncSeparatei" + s).cStr()));
                caps->blendEquationSeparatei = reinterpret_cast<void (*)(GLuint, GLenum, GLenum)>(eglGetProcAddress(("glBlendEquationSeparatei" + s).cStr()));
                caps->colorMaski = reinterpret_cast<void (*)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean)>(eglGetProcAddress(("glColorMaski" + s).cStr()));
                if(!caps->enablei || !caps->disablei || !caps->blendFuncSeparatei || !caps->blendEquationSeparatei || !caps->colorMaski) {
                    caps->enablei = caps->disablei = nullptr;
                    caps->blendFuncSeparatei = nullptr;
                    caps->blendEquationSeparatei = nullptr;
                    caps->colorMaski = nullptr;
                }
            }
            // ES 3.1 부터 간격 상한을 물을 수 있고, 3.0 은 상한이 없어 넉넉한 값(2048 — ES 3.1 최소 보장)으로 둡니다
            if(es31) glGetIntegerv(0x82E5 /* GL_MAX_VERTEX_ATTRIB_STRIDE */, &caps->maxAttribStride);
            caps->webglRules = false;
        }

        bool GLPlatform::surfaceUsable(Window& w, const detail::NativeHandle& h) {
            if(!h.window) return false;
            w.setMainThread();   // 표면을 다시 만들었으면 여기서 새 표면을 붙임
            return true;
        }

        SurfaceStatus GLPlatform::present(Window& w, const detail::NativeHandle& h, uint32_t* surfaceGeneration, int* interval) {
            // 스왑 간격은 EGLSurface 에 붙으므로 표면이 바뀌면 다시 반영합니다.
            const int want = detail::windowGfx(w)->vsync ? 1 : 0;
            if(*surfaceGeneration != h.surfaceGeneration || *interval != want) {
                w.glRefreshInterval(want);   // 현재 표면(= 이 창) 기준
                *surfaceGeneration = h.surfaceGeneration;
                *interval = want;
            }
            return w.glPresent() ? SurfaceStatus::READY : SurfaceStatus::DEVICE_LOST;
        }

        void* GLPlatform::procAddress(const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); }

        detail::DeviceRecreate GLPlatform::recreateContext() {
            return detail::recreateGLContext() ? detail::DeviceRecreate::DONE : detail::DeviceRecreate::FAILED;
        }

#ifndef NDEBUG
        bool GLPlatform::loseContext() { return false; }
#endif

        bool GLPlatform::readBuffer(GLsizeiptr size, void* out) {
            const void* p = glMapBufferRange(GL_COPY_READ_BUFFER, 0, size, GL_MAP_READ_BIT);
            if(!p) return false;
            std::memcpy(out, p, size_t(size));
            return glUnmapBuffer(GL_COPY_READ_BUFFER) == GL_TRUE;
        }
    }
}
