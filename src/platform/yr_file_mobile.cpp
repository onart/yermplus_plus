#include "yr_file_internal.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"

#include <android/asset_manager.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <cstdio>

// android 구현. APK 의 assets 를 AAssetManager 로 읽습니다.
// 팩(.yrpack)은 APK 에 압축 없이(noCompress) 들어가므로 AASSET_MODE_RANDOM 의 시크가 파일 안 자리로 바로 갑니다.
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
        if (!a) {
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return {};
        }
        const off64_t length = AAsset_getLength64(a);
        if (static_cast<uint64_t>(length) > SIZE_MAX) {
            AAsset_close(a);
            LOGWITH("Asset too large:", path);
            detail::setAssetReason(AssetReason::TOO_LARGE);
            return {};
        }
        std::vector<uint8_t> data(static_cast<size_t>(length));
        size_t done = 0;
        while (done < data.size()) {
            const int n = AAsset_read(a, data.data() + done, data.size() - done);
            if (n <= 0) { break; }
            done += static_cast<size_t>(n);
        }
        AAsset_close(a);
        if (done != data.size()) {
            LOGWITH("Failed to read asset:", path);
            detail::setAssetReason(AssetReason::IO);
            return {};
        }
        detail::setAssetReason(AssetReason::NONE);
        return data;
    }

    namespace detail {
        void* openAssetFile(const char* path) {
            return openAsset(path, AASSET_MODE_RANDOM);
        }

        size_t readAssetFile(void* file, void* dst, size_t n) {
            const int got = AAsset_read(static_cast<AAsset*>(file), dst, n);
            return got > 0 ? static_cast<size_t>(got) : 0;
        }

        bool seekAssetFile(void* file, int64_t offset) {
            return AAsset_seek64(static_cast<AAsset*>(file), offset, SEEK_SET) == offset;
        }

        int64_t assetFileSize(void* file) {
            return AAsset_getLength64(static_cast<AAsset*>(file));
        }

        void closeAssetFile(void* file) {
            AAsset_close(static_cast<AAsset*>(file));
        }
    }
}
