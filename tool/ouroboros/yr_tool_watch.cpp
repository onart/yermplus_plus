#include "yr_tool_watch.h"

#include "../../src/core/yr_log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <filesystem>

namespace yr::tool {

    AssetWatcher::~AssetWatcher() { stop(); }

    bool AssetWatcher::start(const String& folder) {
        stop();
        const std::wstring w = std::filesystem::u8path(folder.cStr()).wstring();
        HANDLE dir = CreateFileW(w.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir == INVALID_HANDLE_VALUE) {
            LOGERROR("[tool] watch: cannot open", folder, GetLastError());
            return false;
        }
        folder_ = folder.clone();
        dir_ = dir;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        // 첫 읽기는 여기서 걸어 둠(돌아온 뒤의 바뀜을 놓치지 않게 — 스레드가 뜨기 전이라도)
        auto* ov = new OVERLAPPED{};
        ov->hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        auto* buf = new Array<DWORD>(64 * 1024 / sizeof(DWORD));   // DWORD 정렬
        const DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
        const bool first = ReadDirectoryChangesW(dir, buf->data(), DWORD(buf->size() * sizeof(DWORD)), TRUE, filter, nullptr, ov, nullptr) != FALSE;
        if (!first) { LOGERROR("[tool] watch: ReadDirectoryChangesW failed", GetLastError()); }
        thread_ = std::thread([this, dir, ov, buf, filter, first] {
            HANDLE stop = HANDLE(stopEvent_);
            Batch pending;
            bool any = false;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
            const std::filesystem::path base = std::filesystem::u8path(folder_.cStr());
            bool reading = first, alive = first;
            while (alive) {
                if (!reading) {
                    ResetEvent(ov->hEvent);
                    if (!ReadDirectoryChangesW(dir, buf->data(), DWORD(buf->size() * sizeof(DWORD)), TRUE, filter, nullptr, ov, nullptr)) {
                        LOGERROR("[tool] watch: ReadDirectoryChangesW failed", GetLastError());
                        break;
                    }
                    reading = true;
                }
                // 모은 것이 있으면 조용한 동안만 기다림
                DWORD timeout = INFINITE;
                if (any) {
                    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - last).count();
                    timeout = since >= QUIET_MS ? 0 : DWORD(QUIET_MS - since);
                }
                HANDLE waits[2] = { ov->hEvent, stop };
                const DWORD got = WaitForMultipleObjects(2, waits, FALSE, timeout);
                if (got == WAIT_OBJECT_0 + 1) { break; }
                if (got == WAIT_TIMEOUT) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ready_.pushBack(std::move(pending));
                    pending = Batch();
                    any = false;
                    continue;
                }
                DWORD bytes = 0;
                reading = false;
                if (!GetOverlappedResult(dir, ov, &bytes, FALSE)) {
                    if (GetLastError() == ERROR_NOTIFY_ENUM_DIR) { bytes = 0; }
                    else {
                        LOGERROR("[tool] watch: GetOverlappedResult failed", GetLastError());
                        break;
                    }
                }
                if (bytes == 0) {
                    pending.overflow = true;   // 버퍼가 넘쳐 무엇이 바뀌었는지 모름
                    last = std::chrono::steady_clock::now();
                    any = true;
                    continue;
                }
                const uint8_t* p = reinterpret_cast<const uint8_t*>(buf->data());
                for (;;) {
                    const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(p);
                    const DWORD action = info->Action;
                    if (action == FILE_ACTION_ADDED || action == FILE_ACTION_MODIFIED || action == FILE_ACTION_RENAMED_NEW_NAME) {
                        const std::filesystem::path rel(std::wstring(info->FileName, info->FileNameLength / sizeof(WCHAR)));
                        std::wstring ext = rel.extension().wstring();
                        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return wchar_t(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c); });
                        if (ext == L".yrpack") {
                            String full((base / rel).u8string().c_str());
                            if (std::find(pending.packs.begin(), pending.packs.end(), full) == pending.packs.end()) { pending.packs.pushBack(std::move(full)); }
                            last = std::chrono::steady_clock::now();   // 볼 것만 조용한 창을 늘림(다른 파일은 묶음을 만들지 않음)
                            any = true;
                        }
                        else if (ext == L".yrstage" || ext == L".yrsh" || ext == L".yrpipe") {
                            String r(rel.generic_u8string().c_str());
                            if (std::find(pending.later.begin(), pending.later.end(), r) == pending.later.end()) { pending.later.pushBack(std::move(r)); }
                            last = std::chrono::steady_clock::now();
                            any = true;
                        }
                    }
                    if (info->NextEntryOffset == 0) { break; }
                    p += info->NextEntryOffset;
                }
            }
            if (reading) {
                CancelIoEx(dir, ov);
                DWORD n = 0;
                GetOverlappedResult(dir, ov, &n, TRUE);
            }
            CloseHandle(ov->hEvent);
            delete ov;
            delete buf;
        });
        LOGWITH("[tool] watching", folder);
        return true;
    }

    void AssetWatcher::stop() {
        if (!thread_.joinable()) { return; }
        SetEvent(HANDLE(stopEvent_));
        thread_.join();
        CloseHandle(HANDLE(stopEvent_));
        CloseHandle(HANDLE(dir_));
        stopEvent_ = nullptr;
        dir_ = nullptr;
        std::lock_guard<std::mutex> lock(mutex_);
        ready_.clear();
    }

    bool AssetWatcher::drain(Batch* out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (ready_.empty()) { return false; }
        *out = Batch();
        // 여러 묶음이 쌓였으면 하나로
        for (Batch& b : ready_) {
            for (String& s : b.packs) {
                if (std::find(out->packs.begin(), out->packs.end(), s) == out->packs.end()) { out->packs.pushBack(std::move(s)); }
            }
            for (String& s : b.later) {
                if (std::find(out->later.begin(), out->later.end(), s) == out->later.end()) { out->later.pushBack(std::move(s)); }
            }
            out->overflow = out->overflow || b.overflow;
        }
        ready_.clear();
        return true;
    }
}
