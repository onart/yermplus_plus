#include "yr_gpu_profile.h"
#include "yr_app.h"
#include "yr_log.h"
#include "yr_time.h"

#include <cstdlib>
#include <cstring>

#if YR_GPU_PROFILE && defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#elif YR_GPU_PROFILE && defined(__ANDROID__)
#   include <dlfcn.h>
#endif

#if YR_GPU_PROFILE && defined(__EMSCRIPTEN__)
// 웹은 측정 모듈을 앱에 정적 연결(spec-29 GT ②c — 백엔드 라이브러리가 yr_gpuprofile_<백엔드> 를 함께 링크)
extern "C" bool yrGpuProfileEntry(uint32_t abi, yr::GpuProfileHooks* hooks);
#endif

// GPU 측정의 엔진 쪽(spec-29 GT): 모듈 올리기·함수 표·질의. 재는 일은 모듈(src/gpuprofile)이 합니다.

namespace yr {

#if YR_GPU_PROFILE
    namespace {
        struct ModuleState {
            GpuProfileHooks hooks{};
            bool loaded = false;         // 진입이 성공해 hooks 가 채워짐
            bool enabled = false;
            GfxReason reason = GfxReason::GPU_PROFILE_MODULE;   // 올리기 전·실패
#   ifdef _WIN32
            HMODULE module = nullptr;
#   elif defined(__ANDROID__)
            void* module = nullptr;
#   endif
        } gState;

        GpuProfileHost gHost{};

        void hostLog(const char* line) { LOGRAW("[gpuprofile] ", line); }
        int64_t hostNow() { return (TimePoint::now() - Context::startTime).nanoseconds(); }
    }

    void detail::DebugName::set(StringView name) noexcept {
        size_t n = name.size();
        if(n > sizeof(text) - 1) {
            n = sizeof(text) - 1;
            while(n > 0 && (static_cast<unsigned char>(name[n]) & 0xC0) == 0x80) --n;   // UTF-8 이어지는 바이트 앞에서 자르지 않음
        }
        if(n) std::memcpy(text, name.data(), n);
        text[n] = 0;
    }

    namespace detail {
        const GpuProfileHooks* gpuProfileHooks() noexcept {
            return gState.loaded ? &gState.hooks : nullptr;
        }

        bool gpuProfileEnabled() noexcept { return gState.loaded && gState.enabled; }

        void loadGpuProfileModule() {
            if(gState.loaded) return;
#   ifdef _WIN32
            // 실행 파일 옆의 yr_gpuprofile.dll(빌드 출력 폴더가 같음)
            wchar_t path[MAX_PATH * 2];
            const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
            if(n == 0 || n >= MAX_PATH * 2) {
                LOGWITH("GPU profile: cannot get the executable path");
                return;
            }
            DWORD cut = n;
            while(cut > 0 && path[cut - 1] != L'\\' && path[cut - 1] != L'/') --cut;
            static const wchar_t NAME[] = L"yr_gpuprofile.dll";
            if(cut + (sizeof(NAME) / sizeof(wchar_t)) > MAX_PATH * 2) return;
            std::memcpy(path + cut, NAME, sizeof(NAME));
            gState.module = LoadLibraryW(path);
            if(!gState.module) {
                LOGWITH("GPU profile: yr_gpuprofile.dll not loaded, error", static_cast<unsigned>(GetLastError()));
                return;
            }
            auto entry = reinterpret_cast<GpuProfileEntryFn>(reinterpret_cast<void*>(GetProcAddress(gState.module, "yrGpuProfileEntry")));
            if(!entry || !entry(GPU_PROFILE_ABI, &gState.hooks)) {
                LOGWITH("GPU profile: yrGpuProfileEntry missing or ABI mismatch (engine ABI", GPU_PROFILE_ABI, ")");
                gState.hooks = GpuProfileHooks{};
                FreeLibrary(gState.module);
                gState.module = nullptr;
                return;
            }
#   elif defined(__ANDROID__)
            // APK 의 네이티브 라이브러리 폴더의 libyr_gpuprofile.so(앱 .so 와 함께 들어감 — 이름만 주면 링커가 그 폴더에서 찾음)
            gState.module = dlopen("libyr_gpuprofile.so", RTLD_NOW | RTLD_LOCAL);
            if(!gState.module) {
                const char* why = dlerror();
                LOGWITH("GPU profile: libyr_gpuprofile.so not loaded:", why ? why : "?");
                return;
            }
            auto entry = reinterpret_cast<GpuProfileEntryFn>(dlsym(gState.module, "yrGpuProfileEntry"));
            if(!entry || !entry(GPU_PROFILE_ABI, &gState.hooks)) {
                LOGWITH("GPU profile: yrGpuProfileEntry missing or ABI mismatch (engine ABI", GPU_PROFILE_ABI, ")");
                gState.hooks = GpuProfileHooks{};
                dlclose(gState.module);
                gState.module = nullptr;
                return;
            }
#   elif defined(__EMSCRIPTEN__)
            if(!yrGpuProfileEntry(GPU_PROFILE_ABI, &gState.hooks)) {
                LOGWITH("GPU profile: yrGpuProfileEntry ABI mismatch (engine ABI", GPU_PROFILE_ABI, ")");
                gState.hooks = GpuProfileHooks{};
                return;
            }
#   else
            LOGWITH("GPU profile: no module loader on this platform yet");
            return;
#   endif
            gState.loaded = true;
            gState.reason = GfxReason::NONE;
            gHost = GpuProfileHost{};
            gHost.log = hostLog;
            gHost.nowNs = hostNow;
            gHost.framesInFlight = Graphics::FRAMES_IN_FLIGHT;
            gHost.backend = backendName();
#   if defined(_MSC_VER)
#       pragma warning(push)
#       pragma warning(disable: 4996)   // getenv: 읽기만
#   endif
            const char* env = std::getenv("YR_GPU_PROFILE");
#   if defined(_MSC_VER)
#       pragma warning(pop)
#   endif
            gState.enabled = env && std::strcmp(env, "1") == 0;
            if(gState.hooks.setEnabled) gState.hooks.setEnabled(gState.enabled);
        }

        void unloadGpuProfileModule() {
            if(!gState.loaded) return;
            gState.loaded = false;
            gState.hooks = GpuProfileHooks{};
            gState.reason = GfxReason::GPU_PROFILE_MODULE;
#   ifdef _WIN32
            if(gState.module) FreeLibrary(gState.module);
            gState.module = nullptr;
#   elif defined(__ANDROID__)
            if(gState.module) dlclose(gState.module);
            gState.module = nullptr;
#   endif
        }

        void gpuProfileDeviceCreated(GpuProfileHost& host) {
            if(!gState.loaded || !gState.hooks.deviceCreated) return;
            host.abi = GPU_PROFILE_ABI;
            host.log = gHost.log;
            host.nowNs = gHost.nowNs;
            host.framesInFlight = gHost.framesInFlight;
            host.backend = gHost.backend;
            gState.hooks.deviceCreated(&host);
        }

        void gpuProfileDeviceDestroying() {
            if(gState.loaded && gState.hooks.deviceDestroying) gState.hooks.deviceDestroying();
        }

        void gpuProfileFrameEnd() {
            if(gState.loaded && gState.hooks.frameEnd) gState.hooks.frameEnd();
        }
    }

    GpuProfile Context::gpuProfile() {
        GpuProfile r;
        if(!gState.loaded) {
            r.reason = gState.reason;
            return r;
        }
        if(!gState.enabled) {
            r.reason = GfxReason::GPU_PROFILE_DISABLED;
            return r;
        }
        if(!gState.hooks.query) {
            r.reason = GfxReason::NOT_IMPLEMENTED;
            return r;
        }
        static constexpr uint32_t CAPACITY = 256;
        GpuProfileEntry buf[CAPACITY];
        uint32_t reason = 0, tiled = 0;
        const uint32_t n = gState.hooks.query(buf, CAPACITY, &reason, &tiled);
        r.reason = static_cast<GfxReason>(reason);
        r.tiled = tiled != 0;
        r.entries.reserve(n);
        for(uint32_t i = 0; i < n && i < CAPACITY; ++i) r.entries.pushBack(buf[i]);
        return r;
    }

    void Context::setGpuProfile(bool on) {
        if(!gState.loaded) return;
        gState.enabled = on;
        if(gState.hooks.setEnabled) gState.hooks.setEnabled(on);
    }

    GfxReason Context::gpuDebugNames() {
        if(!gState.loaded) return gState.reason;
        if(!gState.hooks.debugNamesReason) return GfxReason::NOT_IMPLEMENTED;
        return static_cast<GfxReason>(gState.hooks.debugNamesReason());
    }
#else
    GpuProfile Context::gpuProfile() {
        GpuProfile r;
        r.reason = GfxReason::GPU_PROFILE_BUILD_OFF;
        return r;
    }

    void Context::setGpuProfile(bool) {}

    GfxReason Context::gpuDebugNames() { return GfxReason::GPU_PROFILE_BUILD_OFF; }
#endif
}
