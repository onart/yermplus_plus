#include "yr_file_internal.h"
#include "../core/yr_log.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

// PC 와 web 공통. 둘 다 표준 파일 입출력으로 읽고, assets 의 뿌리만 다릅니다.
#if !(defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX) || defined(YR_PLATFORM_WEB))
#   error "yr_file_std.cpp 은 PC 와 web 전용입니다. src/platform/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#elif defined(YR_PLATFORM_LINUX)
#   include <unistd.h>
#endif

namespace yr {

    namespace {
        /// assets 의 뿌리. PC 는 실행 파일 옆(작업 디렉터리와 무관하게), web 은 --preload-file 이 실은 /assets.
        /// 실행 파일 위치는 표준으로 얻을 방법이 없어 OS 함수를 씁니다.
        const std::filesystem::path& assetRoot() {
            static const std::filesystem::path root = [] {
#if defined(YR_PLATFORM_WEB)
                return std::filesystem::path("/assets");
#elif defined(YR_PLATFORM_WINDOWS)
                std::wstring buf(MAX_PATH, L'\0');
                for (;;) {
                    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
                    if (n == 0) { return std::filesystem::path("assets"); }
                    if (n < buf.size()) { buf.resize(n); break; }
                    buf.resize(buf.size() * 2);
                }
                return std::filesystem::path(buf).parent_path() / "assets";
#else
                std::error_code ec;
                auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
                if (ec) { return std::filesystem::path("assets"); }
                return exe.parent_path() / "assets";
#endif
            }();
            return root;
        }

        std::filesystem::path assetPath(const char* path) {
            return assetRoot() / std::filesystem::u8path(path);
        }

        struct StdFile {
            std::ifstream file;
            int64_t size = 0;
        };
    }

    std::vector<uint8_t> readAsset(const char* path) {
        std::ifstream f(assetPath(path), std::ios::binary | std::ios::ate);
        if (!f) {
            LOGWITH("Failed to open asset:", path);
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return {};
        }
        const std::streamoff size = f.tellg();
        if (static_cast<uint64_t>(size) > SIZE_MAX) {
            LOGWITH("Asset too large:", path);
            detail::setAssetReason(AssetReason::TOO_LARGE);
            return {};
        }
        std::vector<uint8_t> data(static_cast<size_t>(size));
        f.seekg(0);
        if (size > 0 && !f.read(reinterpret_cast<char*>(data.data()), size)) {
            LOGWITH("Failed to read asset:", path);
            detail::setAssetReason(AssetReason::IO);
            return {};
        }
        detail::setAssetReason(AssetReason::NONE);
        return data;
    }

    namespace detail {
        void* openAssetFile(const char* path) {
            auto s = std::make_unique<StdFile>();
            s->file.open(assetPath(path), std::ios::binary | std::ios::ate);
            if (!s->file) {
                LOGWITH("Failed to open asset:", path);
                return nullptr;
            }
            s->size = static_cast<int64_t>(s->file.tellg());
            s->file.seekg(0);
            return s.release();
        }

        size_t readAssetFile(void* file, void* dst, size_t n) {
            auto s = static_cast<StdFile*>(file);
            s->file.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
            const size_t got = static_cast<size_t>(s->file.gcount());
            if (s->file.eof()) { s->file.clear(); }   // 끝에 닿은 것은 오류가 아님. 이후 seek 가 되도록
            return got;
        }

        bool seekAssetFile(void* file, int64_t offset) {
            auto s = static_cast<StdFile*>(file);
            s->file.clear();
            s->file.seekg(static_cast<std::streamoff>(offset));
            return static_cast<bool>(s->file);
        }

        int64_t assetFileSize(void* file) {
            return static_cast<StdFile*>(file)->size;
        }

        void closeAssetFile(void* file) {
            delete static_cast<StdFile*>(file);
        }
    }
}
