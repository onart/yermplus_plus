#include "yr_tool_journal.h"

#include "../../src/core/yr_json.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace yr::tool {

    namespace {
        /// UTF-8 경로 → Win32 넓은 글자.
        class WidePath {
        public:
            explicit WidePath(const String& path) {
                const int n = MultiByteToWideChar(CP_UTF8, 0, path.cStr(), int(path.size()), nullptr, 0);
                text.resize(size_t(n) + 1);
                MultiByteToWideChar(CP_UTF8, 0, path.cStr(), int(path.size()), text.data(), n);
                text[size_t(n)] = 0;
            }
            const wchar_t* get() const { return text.data(); }
        private:
            Array<wchar_t> text;
        };

        /// 배타로 연 저널(공유 없음 — 붙이는 동안 남이 열지 못함, P7). 막히면 잠깐(최대 약 0.5 초) 다시 엽니다.
        class ExclusiveFile {
        public:
            ExclusiveFile(const String& path, DWORD access, DWORD disposition) {
                const WidePath w(path);
                for (int i = 0; i < 20; ++i) {
                    handle = CreateFileW(w.get(), access, 0, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (handle != INVALID_HANDLE_VALUE) { return; }
                    error = GetLastError();
                    if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION && error != ERROR_ACCESS_DENIED) { return; }
                    Sleep(25);
                }
            }
            ~ExclusiveFile() {
                if (handle != INVALID_HANDLE_VALUE) { CloseHandle(handle); }
            }
            ExclusiveFile(const ExclusiveFile&) = delete;
            ExclusiveFile& operator=(const ExclusiveFile&) = delete;
            bool busy() const { return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED; }

            HANDLE handle = INVALID_HANDLE_VALUE;
            DWORD error = 0;
        };
    }

    uint64_t StageJournal::hash(const char* data, size_t size) {
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < size; ++i) {
            h ^= uint8_t(data[i]);
            h *= 0x100000001b3ull;
        }
        return h;
    }

    String StageJournal::header(uint64_t base) {
        char b[80];
        std::snprintf(b, sizeof(b), "{\"journal\":%u,\"base\":\"%016llx\"}\n", unsigned(VERSION), static_cast<unsigned long long>(base));
        return String(b);
    }

    bool StageJournal::read(const String& path, uint64_t fromBytes, Contents* out) {
        *out = Contents{};
        const WidePath w(path);
        const DWORD attributes = GetFileAttributesW(w.get());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const DWORD e = GetLastError();
            return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;   // 없음
        }
        std::ifstream f(w.get(), std::ios::binary);
        if (!f) { return false; }
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        out->exists = true;
        out->fileBytes = text.size();
        size_t pos = size_t(fromBytes > text.size() ? text.size() : fromBytes);
        out->goodBytes = pos;
        if (pos == 0) {
            // 머리 줄
            const size_t nl = text.find('\n');
            if (nl == std::string::npos) {
                out->brokenTail = !text.empty();   // 머리를 쓰다 꺼짐: 빈 저널과 같음
                return true;
            }
            const Json h = Json::parse(text.data(), nl);
            const char* base = h.isObject() ? h.value("base", "") : "";
            uint64_t v = 0;
            bool good = h.isObject() && h["journal"].isNumber() && h["journal"].asUint64() == VERSION && std::strlen(base) == 16;
            for (const char* c = base; good && *c; ++c) {
                const int d = *c >= '0' && *c <= '9' ? *c - '0' : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : *c >= 'A' && *c <= 'F' ? *c - 'A' + 10 : -1;
                if (d < 0) { good = false; }
                v = (v << 4) | uint64_t(d < 0 ? 0 : d);
            }
            if (!good) {
                out->badHeader = true;
                return true;
            }
            out->base = v;
            pos = nl + 1;
            out->goodBytes = pos;
        }
        while (pos < text.size()) {
            const size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) {
                out->brokenTail = true;   // 줄바꿈 없이 끝남(쓰다 꺼짐)
                break;
            }
            size_t end = nl;
            if (end > pos && text[end - 1] == '\r') { --end; }
            if (end > pos) {
                // 마지막 줄의 JSON 이 깨졌으면 꼬리(쓰다 꺼짐)로 봄. 가운데 줄은 그대로 넘겨 다시 하기가 그 줄에서 멈추게 함(P3)
                if (nl + 1 >= text.size() && Json::parse(text.data() + pos, end - pos).isDiscarded()) {
                    out->brokenTail = true;
                    break;
                }
                out->lines.pushBack(String(StringView(text.data() + pos, end - pos)));
            }
            pos = nl + 1;
            out->goodBytes = pos;
        }
        return true;
    }

    StageJournal::Result StageJournal::append(const String& path, uint64_t expectBytes, uint64_t goodBytes, const String& text, uint64_t* newBytes) {
        ExclusiveFile f(path, GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS);
        if (f.handle == INVALID_HANDLE_VALUE) { return f.busy() ? Result::BUSY : Result::IO_ERROR; }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(f.handle, &size)) { return Result::IO_ERROR; }
        if (uint64_t(size.QuadPart) != expectBytes) { return Result::CHANGED; }
        LARGE_INTEGER at{};
        at.QuadPart = LONGLONG(goodBytes);
        if (!SetFilePointerEx(f.handle, at, nullptr, FILE_BEGIN) || !SetEndOfFile(f.handle)) { return Result::IO_ERROR; }
        DWORD written = 0;
        if (!text.empty() && (!WriteFile(f.handle, text.data(), DWORD(text.size()), &written, nullptr) || written != DWORD(text.size()))) {
            return Result::IO_ERROR;
        }
        if (!FlushFileBuffers(f.handle)) { return Result::IO_ERROR; }
        *newBytes = goodBytes + text.size();
        return Result::OK;
    }

    StageJournal::Result StageJournal::remove(const String& path, uint64_t expectBytes) {
        ExclusiveFile f(path, GENERIC_READ | DELETE, OPEN_EXISTING);
        if (f.handle == INVALID_HANDLE_VALUE) {
            if (f.error == ERROR_FILE_NOT_FOUND || f.error == ERROR_PATH_NOT_FOUND) { return expectBytes == 0 ? Result::OK : Result::CHANGED; }
            return f.busy() ? Result::BUSY : Result::IO_ERROR;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(f.handle, &size)) { return Result::IO_ERROR; }
        if (uint64_t(size.QuadPart) != expectBytes) { return Result::CHANGED; }
        FILE_DISPOSITION_INFO d{};
        d.DeleteFile = TRUE;
        if (!SetFileInformationByHandle(f.handle, FileDispositionInfo, &d, sizeof(d))) { return Result::IO_ERROR; }
        return Result::OK;
    }
}
