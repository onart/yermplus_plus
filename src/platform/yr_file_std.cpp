#include "yr_file.h"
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

        struct StdStream {
            mutable std::ifstream file;   // tellg 가 const 가 아님
            int64_t size = 0;
        };
    }

    std::vector<uint8_t> readAsset(const char* path) {
        std::ifstream f(assetPath(path), std::ios::binary | std::ios::ate);
        if (!f) {
            LOGWITH("Failed to open asset:", path);
            return {};
        }
        const std::streamoff size = f.tellg();
        std::vector<uint8_t> data(static_cast<size_t>(size));
        f.seekg(0);
        if (size > 0 && !f.read(reinterpret_cast<char*>(data.data()), size)) {
            LOGWITH("Failed to read asset:", path);
            return {};
        }
        return data;
    }

    AssetStream AssetStream::open(const char* path) {
        auto s = std::make_unique<StdStream>();
        s->file.open(assetPath(path), std::ios::binary | std::ios::ate);
        if (!s->file) {
            LOGWITH("Failed to open asset:", path);
            return {};
        }
        s->size = static_cast<int64_t>(s->file.tellg());
        s->file.seekg(0);
        return AssetStream(s.release());
    }

    size_t AssetStream::read(void* dst, size_t n) {
        if (!*this || n == 0) { return 0; }
        auto s = static_cast<StdStream*>(get());
        s->file.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
        const size_t got = static_cast<size_t>(s->file.gcount());
        if (s->file.eof()) { s->file.clear(); }   // 끝에 닿은 것은 오류가 아님. 이후 seek·tell 이 되도록
        return got;
    }

    bool AssetStream::seek(int64_t offset) {
        if (!*this) { return false; }
        auto s = static_cast<StdStream*>(get());
        if (offset < 0 || offset > s->size) { return false; }
        s->file.clear();
        s->file.seekg(static_cast<std::streamoff>(offset));
        return static_cast<bool>(s->file);
    }

    int64_t AssetStream::tell() const {
        if (!*this) { return 0; }
        return static_cast<int64_t>(static_cast<StdStream*>(get())->file.tellg());
    }

    int64_t AssetStream::size() const {
        return *this ? static_cast<StdStream*>(get())->size : 0;
    }

    void AssetStream::disposeValue() {
        delete static_cast<StdStream*>(get());
    }
}
