#ifndef YR_GFX_GLES_COMMON_H_
#define YR_GFX_GLES_COMMON_H_

// GLES 3.0(android)·WebGL 2 공용 백엔드(spec-04f). 리소스·기록·화면 패스는 yr_gfx_gles_common.cpp 가 맡고,
// 플랫폼 차이(컨텍스트 확인, 확장 함수, 표시)는 이 헤더의 GLPlatform 을 gles/·webgl/ 의 번역 단위가 정의합니다.
// 빌드당 둘 중 하나만 링크됩니다.

#include "../../core/yr_gfx.h"
#include "../../platform/yr_gui_internal.h"
#include <GLES3/gl3.h>

#include <cstdint>

namespace yr::gles_common {

    /// 플랫폼이 init 때 채우는 차이.
    struct PlatformCaps {
        /// 타깃별 블렌드·색 쓰기 마스크(ES 3.2 코어 또는 OES_draw_buffers_indexed). 없으면 nullptr 이고, 타깃마다 다른 블렌드·마스크는 UNSUPPORTED 입니다.
        void (*enablei)(GLenum cap, GLuint index) = nullptr;
        void (*disablei)(GLenum cap, GLuint index) = nullptr;
        void (*blendFuncSeparatei)(GLuint buf, GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha) = nullptr;
        void (*blendEquationSeparatei)(GLuint buf, GLenum modeRGB, GLenum modeAlpha) = nullptr;
        void (*colorMaski)(GLuint buf, GLboolean r, GLboolean g, GLboolean b, GLboolean a) = nullptr;
        /// 정점 속성 간격 상한(ES 3.1+ 는 GL_MAX_VERTEX_ATTRIB_STRIDE, WebGL 은 255).
        GLint maxAttribStride = 2048;
        /// WebGL 의 추가 제약(WebGL 2 사양 §5·WebGL 1 §6): 정점 속성 오프셋·간격이 성분 크기의 배수, 스텐실 앞·뒷면 기준값·마스크가 같음,
        /// 색 인자에 CONSTANT_COLOR 계열과 CONSTANT_ALPHA 계열을 함께 쓰지 않음. 어기면 그리기가 INVALID_OPERATION 이라 만들 때 거릅니다.
        bool webglRules = false;
        /// ETC2·EAC 압축이 코어인가(GLES 3.0 은 코어, WebGL 2 는 WEBGL_compressed_texture_etc 확장).
        bool etc2Core = true;
    };

    /// 플랫폼별 정의(gles/yr_gfx_gles.cpp, webgl/yr_gfx_webgl.cpp). 모두 tick 스레드에서 부릅니다.
    class GLPlatform {
    public:
        /// 메인 창 컨텍스트가 지금 스레드에 붙어 GL 을 부를 수 있는가(Graphics::init 이 setMainThread 뒤에 봄).
        static bool contextReady();
        /// 확장 함수·플랫폼 제약을 채웁니다. 컨텍스트가 붙은 뒤.
        static void queryCaps(PlatformCaps* caps);
        /// 창에 그릴 표면이 있는가(android 는 TERM_WINDOW ~ INIT_WINDOW 동안 없음, 웹은 컨텍스트 소실). 있으면 그 창 컨텍스트를 붙여 둡니다.
        static bool surfaceUsable(Window& w, const detail::NativeHandle& h);
        /// 화면 패스를 그린 뒤 표시합니다. 스왑 간격은 표면에 붙으므로 표면 세대·간격이 바뀌었을 때만 넣고 두 값을 고칩니다.
        static SurfaceStatus present(Window& w, const detail::NativeHandle& h, uint32_t* surfaceGeneration, int* interval);
        /// GL_COPY_READ_BUFFER 에 묶인 버퍼의 앞 size 바이트를 out 으로 옮깁니다(읽기, spec-04n). 펜스가 지난 뒤에 부릅니다.
        /// GLES 는 glMapBufferRange(READ), WebGL 2 는 getBufferSubData(읽기 매핑이 없음)입니다. 실패하면 false.
        static bool readBuffer(GLsizeiptr size, void* out);
        /// GL 함수 주소 얻기(GPU 측정 모듈이 씀 — spec-29 GT ②b). android 는 eglGetProcAddress, 웹은 널(모듈이 정적 연결이라 GL 을 바로 부름).
        static void* procAddress(const char* name);
        /// 잃은 컨텍스트를 버리고 새로 만들어 이 스레드에 붙입니다(spec-62). 앞 컨텍스트의 GL 이름은 모두 뜻을 잃습니다. 웹은 브라우저가 되살리므로
        /// 그때까지 PENDING 이고, 되살려 달라고 하지 않았으면(잃을 때 정책이 NOTIFY) FAILED 입니다.
        static detail::DeviceRecreate recreateContext();
#ifndef NDEBUG
        /// 시험: 컨텍스트를 진짜로 잃게 합니다. 그런 호출이 없으면 false.
        static bool loseContext();
#endif
    };
}

#endif
