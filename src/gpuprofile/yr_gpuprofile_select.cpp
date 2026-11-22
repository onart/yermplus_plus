#include "yr_gpuprofile.h"

#include <cstring>

// 백엔드 고르기(spec-29 GT): 엔진이 넘긴 backendName() 으로. 이 모듈에 든 백엔드만(win: vulkan·d3d11·d3d12·opengl3,
// android: vulkan·opengles3, 웹: 앱 백엔드 하나 — 웹은 백엔드마다 모듈 정적 라이브러리가 따로라 YR_GPUPROFILE_WEBGL·WEBGPU 로 고름).

namespace yr::gpuprofile {
#if !defined(__EMSCRIPTEN__)
    extern const Backend VULKAN_BACKEND;
#endif
#if defined(YR_GPUPROFILE_WEBGL)
    extern const Backend WEBGL_BACKEND;
#elif defined(YR_GPUPROFILE_WEBGPU)
    extern const Backend WEBGPU_BACKEND;
#elif defined(_WIN32)
    extern const Backend D3D11_BACKEND;
    extern const Backend D3D12_BACKEND;
    extern const Backend GL_BACKEND;
#elif defined(__ANDROID__)
    extern const Backend GLES_BACKEND;
#endif

    namespace backend {
        const Backend* select(const char* name) {
            if(!name) return nullptr;
#if !defined(__EMSCRIPTEN__)
            if(std::strcmp(name, "vulkan") == 0) return &VULKAN_BACKEND;
#endif
#if defined(YR_GPUPROFILE_WEBGL)
            if(std::strcmp(name, "webgl") == 0) return &WEBGL_BACKEND;
#elif defined(YR_GPUPROFILE_WEBGPU)
            if(std::strcmp(name, "webgpu") == 0) return &WEBGPU_BACKEND;
#elif defined(_WIN32)
            if(std::strcmp(name, "d3d11") == 0) return &D3D11_BACKEND;
            if(std::strcmp(name, "d3d12") == 0) return &D3D12_BACKEND;
            if(std::strcmp(name, "opengl3") == 0) return &GL_BACKEND;
#elif defined(__ANDROID__)
            if(std::strcmp(name, "opengles3") == 0) return &GLES_BACKEND;
#endif
            return nullptr;
        }
    }
}
