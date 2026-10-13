#include "yr_file.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"

#include <android/asset_manager.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <cstdio>

// android 구현. APK 의 assets 를 AAssetManager 로 읽습니다.
#if !(defined(YR_PLATFORM_ANDROID))
#   error "yr_file_mobile.cpp 은 Mobile (android) 전용입니다. src/platform/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {

    namespace {
        AAssetManager* assetManager() {
            auto app = static_cast<android_app*>(detail::androidApp());
            return app && app->activity ? app->activity->assetManager : nullptr;
        }

        AAsset* openAsset(const char* path, int mode) {
            AAssetManager* m = assetManager();
            AAsset* a = m ? AAssetManager_open(m, path, mode) : nullptr;
            if (!a) { LOGWITH("Failed to open asset:", path); }
            return a;
        }
    }

    std::vector<uint8_t> readAsset(const char* path) {
        AAsset* a = openAsset(path, AASSET_MODE_BUFFER);
        if (!a) { return {}; }
        std::vector<uint8_t> data(static_cast<size_t>(AAsset_getLength64(a)));
        size_t done = 0;
        while (done < data.size()) {
            const int n = AAsset_read(a, data.data() + done, data.size() - done);
            if (n <= 0) { break; }
            done += static_cast<size_t>(n);
        }
        AAsset_close(a);
        if (done != data.size()) {
            LOGWITH("Failed to read asset:", path);
            return {};
        }
        return data;
    }

    AssetStream AssetStream::open(const char* path) {
        AAsset* a = openAsset(path, AASSET_MODE_RANDOM);
        return a ? AssetStream(a) : AssetStream();
    }

    size_t AssetStream::read(void* dst, size_t n) {
        if (!*this || n == 0) { return 0; }
        const int got = AAsset_read(static_cast<AAsset*>(get()), dst, n);
        return got > 0 ? static_cast<size_t>(got) : 0;
    }

    bool AssetStream::seek(int64_t offset) {
        if (!*this || offset < 0 || offset > size()) { return false; }
        return AAsset_seek64(static_cast<AAsset*>(get()), offset, SEEK_SET) == offset;
    }

    int64_t AssetStream::tell() const {
        if (!*this) { return 0; }
        auto a = static_cast<AAsset*>(get());
        return AAsset_getLength64(a) - AAsset_getRemainingLength64(a);
    }

    int64_t AssetStream::size() const {
        return *this ? AAsset_getLength64(static_cast<AAsset*>(get())) : 0;
    }

    void AssetStream::disposeValue() {
        AAsset_close(static_cast<AAsset*>(get()));
    }
}
