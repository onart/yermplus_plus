#include "yr_gpuprofile.h"

#include <cstring>

// 백엔드 고르기(spec-29 GT): 엔진이 넘긴 backendName() 으로. 이 모듈에 든 백엔드만(win: vulkan·d3d11·d3d12·opengl3,
// android: vulkan·opengles3).

namespace yr::gpuprofile {
    extern const Backend VULKAN_BACKEND;
#if defined(_WIN32)
    extern const Backend D3D11_BACKEND;
    extern const Backend D3D12_BACKEND;
    extern const Backend GL_BACKEND;
#elif defined(__ANDROID__)
    extern const Backend GLES_BACKEND;
#endif

    namespace backend {
        const Backend* select(const char* name) {
            if(!name) return nullptr;
            if(std::strcmp(name, "vulkan") == 0) return &VULKAN_BACKEND;
#if defined(_WIN32)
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
