#ifndef YR_CONFIG_H_
#define YR_CONFIG_H_

// 그래픽스 백엔드 매크로(YR_USE_*)는 CMake의 yr_gfx_<backend> 타겟이 PUBLIC 정의로
// 전파합니다. 백엔드 라이브러리 자신과 이것을 링크하는 실행 파일이 항상 같은 값을
// 보게 되므로, 라이브러리와 실행 파일의 구성이 어긋날 수 없습니다.
#if (defined(YR_USE_VULKAN) + defined(YR_USE_D3D11) + defined(YR_USE_D3D12) \
   + defined(YR_USE_GL3)    + defined(YR_USE_GLES3) \
   + defined(YR_USE_WEBGL)  + defined(YR_USE_WEBGPU)) != 1
#error "그래픽스 백엔드가 정확히 하나 선택되어야 합니다."
#endif

#if defined(YR_PLATFORM_WINDOWS)
#   define YR_PLATFORM_NAME "windows"
#define WINDOWS_ONLY(x) x
#define LINUX_ONLY(x)
#define ANDROID_ONLY(x)
#define WEB_ONLY(x)
#elif defined(YR_PLATFORM_LINUX)
#   define YR_PLATFORM_NAME "linux"
#define WINDOWS_ONLY(x)
#define LINUX_ONLY(x) x
#define ANDROID_ONLY(x)
#define WEB_ONLY(x)
#elif defined(YR_PLATFORM_ANDROID)
#   define YR_PLATFORM_NAME "android"
#define WINDOWS_ONLY(x)
#define LINUX_ONLY(x)
#define ANDROID_ONLY(x) x
#define WEB_ONLY(x)
#elif defined(YR_PLATFORM_WEB)
#   define YR_PLATFORM_NAME "web"
#define WINDOWS_ONLY(x)
#define LINUX_ONLY(x)
#define ANDROID_ONLY(x)
#define WEB_ONLY(x) x
#else
#   error "플랫폼 매크로가 정의되지 않았습니다. yr_common 타겟을 링크했는지 확인하십시오."
#endif

#endif
