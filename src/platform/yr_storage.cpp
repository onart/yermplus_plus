#include "yr_storage.h"
#include "../core/yr_log.h"
#include "../core/yr_mutex.h"
#include "../core/yr_text_convert.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// 앱 쓰기 폴더·원자 쓰기(spec-55 ST1). 플랫폼마다 다른 것은 폴더 자리(storageFolder 의 바탕)·바꿔 치기·폴더 만들기·web IDBFS 뿐이라
// 파일 하나에서 가릅니다(나머지는 stdio 공통).

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#   include <shlobj.h>
#   include <io.h>
#elif defined(YR_PLATFORM_ANDROID)
#   include <game-activity/native_app_glue/android_native_app_glue.h>
#   include <jni.h>
#   include <sys/stat.h>
#   include <unistd.h>
#else
#   include <sys/stat.h>
#   include <unistd.h>
#   if defined(YR_PLATFORM_WEB)
#       include <emscripten.h>
#   endif
#endif

namespace yr {

    namespace detail {
        bool (*storageBeforeReplace)(const char* tmpPath, const char* path) = nullptr;
    }

    namespace {
        Mutex folderLock;
        bool foldersSet = false;
        String folders[3];
        std::atomic<uint32_t> tmpCounter{ 0 };
        std::atomic<void*> androidAppHandle{ nullptr };
        struct Saver {
            void* who;
            void (*save)(void*);
        };
        Mutex saverLock;
        Array<Saver> savers;
#if defined(YR_PLATFORM_WEB)
        std::atomic<bool> webReady{ false };
        void (*webReadyCallback)() = nullptr;
#endif

        /// path(끝에 / 있어도 됨)까지 폴더를 차례로 만듭니다. 이미 있으면 그대로. 끝 폴더가 있게 되면 true.
        bool makeFolders(const String& path) {
            for (size_t i = 1; i <= path.size(); ++i) {
                if (i != path.size() && path[i] != '/') { continue; }
                const String part = path.substr(0, i);
                if (part.empty() || part[part.size() - 1] == ':') { continue; }   // "C:" 는 건너뜀
#if defined(YR_PLATFORM_WINDOWS)
                const WideString w = utf8ToWide(part);
                if (!CreateDirectoryW(w.cStr(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) { return false; }
#else
                if (mkdir(part.cStr(), 0770) != 0) {
                    struct stat st;
                    if (stat(part.cStr(), &st) != 0 || !S_ISDIR(st.st_mode)) { return false; }
                }
#endif
            }
            return true;
        }

        String slashes(String s) {
            for (size_t i = 0; i < s.size(); ++i) { if (s[i] == '\\') { s[i] = '/'; } }
            while (!s.empty() && s[s.size() - 1] == '/') { s = s.substr(0, s.size() - 1); }
            return s;
        }

#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
        /// 실행 파일 이름(확장자 뺌) 또는 YR_APP_ID. PC 만 씀.
        String appId() {
#if defined(YR_APP_ID)
            return String(YR_APP_ID);
#elif defined(YR_PLATFORM_WINDOWS)
            wchar_t buf[MAX_PATH];
            const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
            if (n == 0 || n >= MAX_PATH) { return String("yerm"); }
            String p = slashes(wideToUtf8(buf, n));
            const size_t slash = p.rfind('/');
            if (slash != String::NPOS) { p = p.substr(slash + 1); }
            const size_t dot = p.rfind('.');
            if (dot != String::NPOS && dot > 0) { p = p.substr(0, dot); }
            if (p.empty()) { return String("yerm"); }
            return p;
#elif defined(YR_PLATFORM_LINUX)
            char buf[4096];
            const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
            if (n <= 0) { return String("yerm"); }
            String p(StringView(buf, size_t(n)));
            const size_t slash = p.rfind('/');
            if (slash != String::NPOS) { p = p.substr(slash + 1); }
            if (p.empty()) { return String("yerm"); }
            return p;
#endif
        }
#endif

#if defined(YR_PLATFORM_LINUX)
        String xdg(const char* var, const char* homeTail) {
            const char* v = std::getenv(var);
            if (v && v[0] == '/') { return slashes(String(v)); }
            const char* home = std::getenv("HOME");
            return home ? slashes(String(home)) + homeTail : String();
        }
#endif

#if defined(YR_PLATFORM_ANDROID)
        /// Context.getCacheDir().getAbsolutePath()(JNI). 붙지 않은 스레드면 붙였다가 뗍니다.
        String androidCacheDir() {
            auto app = static_cast<android_app*>(androidAppHandle.load(std::memory_order_acquire));
            if (!app || !app->activity || !app->activity->vm) { return String(); }
            JavaVM* vm = app->activity->vm;
            JNIEnv* env = nullptr;
            bool attached = false;
            if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
                if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) { return String(); }
                attached = true;
            }
            String out;
            jobject act = app->activity->javaGameActivity;
            jclass cls = env->GetObjectClass(act);
            jmethodID getCacheDir = env->GetMethodID(cls, "getCacheDir", "()Ljava/io/File;");
            jobject file = getCacheDir ? env->CallObjectMethod(act, getCacheDir) : nullptr;
            if (file && !env->ExceptionCheck()) {
                jclass fc = env->GetObjectClass(file);
                jmethodID abs = env->GetMethodID(fc, "getAbsolutePath", "()Ljava/lang/String;");
                jstring s = abs ? static_cast<jstring>(env->CallObjectMethod(file, abs)) : nullptr;
                if (s && !env->ExceptionCheck()) {
                    const char* c = env->GetStringUTFChars(s, nullptr);
                    if (c) {
                        out = slashes(String(c));
                        env->ReleaseStringUTFChars(s, c);
                    }
                    env->DeleteLocalRef(s);
                }
                env->DeleteLocalRef(fc);
            }
            if (env->ExceptionCheck()) { env->ExceptionClear(); }
            if (file) { env->DeleteLocalRef(file); }
            env->DeleteLocalRef(cls);
            if (attached) { vm->DetachCurrentThread(); }
            return out;
        }
#endif
    }

#if defined(YR_PLATFORM_WEB)
    // IDBFS 붙이기·첫 읽기·내리기(JS). 내리기는 겹치면 끝난 뒤 한 번 더(syncfs 를 겹쳐 부르지 않음).
    EM_JS(void, yr_storage_mount_js, (), {
        try { FS.mkdir('/yr_data'); } catch (e) {}
        try { FS.mkdir('/yr_cache'); } catch (e) {}
        try { FS.mount(IDBFS, {}, '/yr_data'); FS.mount(IDBFS, {}, '/yr_cache'); }
        catch (e) { err('[storage] IDBFS mount: ' + e); _yr_storage_mounted(0); return; }
        Module.yrStorageSync = { busy: false, again: false };
        // 수명 이벤트 자동 저장(spec-55 ST2): 탭 숨김·pagehide. pagehide 뒤 비동기 내리기가 끝난다는 보장은 없음(그래서 save() 도 바로 내림).
        document.addEventListener('visibilitychange', function() { if (document.visibilityState === 'hidden') { _yr_storage_lifecycle(); } });
        window.addEventListener('pagehide', function() { _yr_storage_lifecycle(); });
        FS.syncfs(true, function(e) {
            if (e) { err('[storage] IDBFS first read: ' + e); }
            _yr_storage_mounted(e ? 0 : 1);
        });
    });
    EM_JS(void, yr_storage_flush_js, (), {
        var s = Module.yrStorageSync;
        if (!s) { return; }
        if (s.busy) { s.again = true; return; }
        s.busy = true;
        var run = function() {
            FS.syncfs(false, function(e) {
                if (e) { err('[storage] IDBFS flush: ' + e); }
                if (s.again) { s.again = false; run(); }
                else { s.busy = false; }
            });
        };
        run();
    });
#endif

    const String& storageFolder(StorageKind kind) {
        LockGuard g(folderLock);
        if (!foldersSet) {
            foldersSet = true;
            String settings, data, cache;
#if !defined(NDEBUG)
#   if defined(_MSC_VER)
#       pragma warning(push)
#       pragma warning(disable: 4996)   // getenv: 읽기만
#   endif
            const char* root = std::getenv("YR_STORAGE_ROOT");
#   if defined(_MSC_VER)
#       pragma warning(pop)
#   endif
            if (root && root[0]) {
                const String r = slashes(String(root));
                settings = r + "/settings";
                data = r + "/data";
                cache = r + "/cache";
                LOGWITH("[storage] YR_STORAGE_ROOT:", r.cStr());
            }
            else
#endif
            {
#if defined(YR_PLATFORM_WINDOWS)
                const String app = appId();
                PWSTR roaming = nullptr, local = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &roaming)) && roaming) {
                    const String base = slashes(wideToUtf8(roaming, wcslen(roaming))) + "/" + app;
                    settings = base + "/settings";
                    data = base + "/data";
                }
                if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local)) && local) {
                    cache = slashes(wideToUtf8(local, wcslen(local))) + "/" + app + "/cache";
                }
                CoTaskMemFree(roaming);
                CoTaskMemFree(local);
#elif defined(YR_PLATFORM_LINUX)
                const String app = appId();
                const String c = xdg("XDG_CONFIG_HOME", "/.config");
                const String d = xdg("XDG_DATA_HOME", "/.local/share");
                const String k = xdg("XDG_CACHE_HOME", "/.cache");
                if (!c.empty()) { settings = c + "/" + app; }
                if (!d.empty()) { data = d + "/" + app; }
                if (!k.empty()) { cache = k + "/" + app; }
#elif defined(YR_PLATFORM_ANDROID)
                auto app = static_cast<android_app*>(androidAppHandle.load(std::memory_order_acquire));
                if (app && app->activity && app->activity->internalDataPath) {
                    const String base = slashes(String(app->activity->internalDataPath));
                    settings = base + "/settings";
                    data = base + "/data";
                }
                cache = androidCacheDir();
#elif defined(YR_PLATFORM_WEB)
                settings = "/yr_data/settings";
                data = "/yr_data/data";
                cache = "/yr_cache";
#endif
            }
            String* outs[3] = { &settings, &data, &cache };
            for (int i = 0; i < 3; ++i) {
                if (outs[i]->empty()) { LOGWITH("[storage] no folder for kind", i); continue; }
                if (!makeFolders(*outs[i])) { LOGWITH("[storage] cannot create", outs[i]->cStr()); continue; }
                folders[i] = *outs[i] + "/";
            }
        }
        return folders[uint32_t(kind) < 3 ? uint32_t(kind) : 0];
    }

    bool writeFileAtomic(const char* path, const void* data, size_t size) {
        if (!path || !path[0] || (size && !data)) { return false; }
        const String target(path);
        const String tmp = target + ".tmp" + String::number(size_t(tmpCounter.fetch_add(1, std::memory_order_relaxed)));
#if defined(YR_PLATFORM_WINDOWS)
        const WideString wtmp = utf8ToWide(tmp);
        FILE* f = nullptr;
        if (_wfopen_s(&f, wtmp.cStr(), L"wb") != 0) { f = nullptr; }
#else
        FILE* f = std::fopen(tmp.cStr(), "wb");
#endif
        if (!f) { LOGWITH("[storage] cannot open", tmp.cStr()); return false; }
        bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
        ok = std::fflush(f) == 0 && ok;
#if defined(YR_PLATFORM_WINDOWS)
        ok = _commit(_fileno(f)) == 0 && ok;
#else
        ok = fsync(fileno(f)) == 0 && ok;
#endif
        ok = std::fclose(f) == 0 && ok;
        if (ok && detail::storageBeforeReplace && !detail::storageBeforeReplace(tmp.cStr(), path)) { return false; }
        if (ok) {
#if defined(YR_PLATFORM_WINDOWS)
            // 대상이 열려 있으면(다른 스레드가 읽는 중 등) MoveFileExW 의 바꿔 치기는 지우기 공유로 열렸어도 ACCESS_DENIED 입니다. 그래서
            // POSIX 의미의 이름 바꾸기(Windows 10 1607+ NTFS — 열린 대상도 바로 바뀌고 연 쪽은 옛 내용을 끝까지 읽음)를 먼저 쓰고, 그 길을
            // 받지 않는 파일 시스템(FAT 등 — INVALID_PARAMETER·NOT_SUPPORTED)에서만 MoveFileExW 로 갑니다.
            // 바깥 프로세스(실시간 검사·색인기)가 방금 쓴 임시 파일이나 대상을 지우기 공유 없이 잠깐 열면 ACCESS_DENIED·SHARING_VIOLATION 이
            // 납니다(시험에서 수백 번에 몇 번, 엔진 안의 핸들은 모두 지우기 공유). 그 두 오류만 짧게 기다려 다시 합니다(합쳐 약 1 초까지 — 쓰기가 몰리면 검사가 밀려 잠금이 길어짐).
            const WideString wpath = utf8ToWide(target);
            ok = false;
            for (int attempt = 0; attempt < 24 && !ok; ++attempt) {
            if (attempt > 0) { Sleep(DWORD(attempt < 4 ? 1 : 50)); }
            bool fallback = true;
            bool transient = false;
            HANDLE h = CreateFileW(wtmp.cStr(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                const size_t nameBytes = wpath.size() * sizeof(wchar_t);
                Array<uint8_t> buf(sizeof(FILE_RENAME_INFO) + nameBytes);
                auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buf.data());
                info->Flags = 0x1 /* FILE_RENAME_FLAG_REPLACE_IF_EXISTS */ | 0x2 /* FILE_RENAME_FLAG_POSIX_SEMANTICS */;
                info->RootDirectory = nullptr;
                info->FileNameLength = DWORD(nameBytes);
                std::memcpy(info->FileName, wpath.cStr(), nameBytes + sizeof(wchar_t));
                ok = SetFileInformationByHandle(h, FILE_INFO_BY_HANDLE_CLASS(22) /* FileRenameInfoEx */, info, DWORD(buf.size())) != 0;
                if (!ok) {
                    const DWORD e = GetLastError();
                    fallback = e == ERROR_INVALID_PARAMETER || e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_FUNCTION;
                    transient = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION;
                    if (!fallback && !transient) { LOGWITH("[storage] rename error", unsigned(e)); }
                }
                CloseHandle(h);
            }
            else {
                const DWORD e = GetLastError();
                transient = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION;
                fallback = !transient;
            }
            if (!ok && fallback) {
                ok = MoveFileExW(wtmp.cStr(), wpath.cStr(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
                const DWORD e = ok ? 0 : GetLastError();
                transient = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION;
            }
            if (!ok && !transient) { break; }
#if !defined(NDEBUG) || defined(YR_STORAGE_TRACE)
            if (!ok) { LOGWITH("[storage] transient lock, retry", attempt + 1); }
#endif
            }
#else
            ok = std::rename(tmp.cStr(), path) == 0;
#endif
            if (!ok) { LOGWITH("[storage] cannot replace", path); }
        }
        if (!ok) {
#if defined(YR_PLATFORM_WINDOWS)
            _wremove(wtmp.cStr());
#else
            std::remove(tmp.cStr());
#endif
        }
        return ok;
    }

    bool readFile(const char* path, Array<uint8_t>* out) {
        out->clear();
        if (!path || !path[0]) { return false; }
#if defined(YR_PLATFORM_WINDOWS)
        // 지우기 공유까지 열어 읽는 동안에도 다른 스레드의 바꿔 치기(MoveFileExW)가 막히지 않게 합니다.
        const WideString w = utf8ToWide(StringView(path));
        HANDLE h = CreateFileW(w.cStr(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { return false; }
        LARGE_INTEGER size;
        bool ok = GetFileSizeEx(h, &size) != 0 && size.QuadPart >= 0 && uint64_t(size.QuadPart) <= SIZE_MAX;
        if (ok && size.QuadPart > 0) {
            out->resize(size_t(size.QuadPart));
            size_t done = 0;
            while (ok && done < out->size()) {
                const DWORD want = DWORD(out->size() - done > 0x40000000u ? 0x40000000u : out->size() - done);
                DWORD got = 0;
                ok = ReadFile(h, out->data() + done, want, &got, nullptr) != 0 && got == want;
                done += got;
            }
        }
        CloseHandle(h);
        if (!ok) { out->clear(); }
        return ok;
#else
        FILE* f = std::fopen(path, "rb");
        if (!f) { return false; }
        bool ok = std::fseek(f, 0, SEEK_END) == 0;
        const long n = ok ? std::ftell(f) : -1;
        ok = ok && n >= 0 && std::fseek(f, 0, SEEK_SET) == 0;
        if (ok && n > 0) {
            out->resize(size_t(n));
            ok = std::fread(out->data(), 1, size_t(n), f) == size_t(n);
        }
        std::fclose(f);
        if (!ok) { out->clear(); }
        return ok;
#endif
    }

    bool removeFile(const char* path) {
        if (!path || !path[0]) { return false; }
#if defined(YR_PLATFORM_WINDOWS)
        const WideString w = utf8ToWide(StringView(path));
        return DeleteFileW(w.cStr()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND;
#else
        return std::remove(path) == 0 || access(path, F_OK) != 0;
#endif
    }

    bool storageReady() {
#if defined(YR_PLATFORM_WEB)
        return webReady.load(std::memory_order_acquire);
#else
        return true;
#endif
    }

    bool flushStorage() {
#if defined(YR_PLATFORM_WEB)
        if (!webReady.load(std::memory_order_acquire)) { return false; }
        yr_storage_flush_js();
#endif
        return true;
    }

    void detail::addStorageSaver(void* who, void (*save)(void* who)) {
        LockGuard g(saverLock);
        savers.pushBack(Saver{ who, save });
    }

    void detail::removeStorageSaver(void* who) {
        LockGuard g(saverLock);
        for (size_t i = 0; i < savers.size(); ++i) {
            if (savers[i].who != who) { continue; }
            savers[i] = savers[savers.size() - 1];
            savers.popBack();
            return;
        }
    }

    void detail::storageLifecycleSave() {
        {
            LockGuard g(saverLock);   // 쥔 채 부름 — 저장소 소멸(빠지기)이 이 동안 기다림
            for (const Saver& s : savers) { s.save(s.who); }
        }
        flushStorage();
    }

    void detail::setStorageAndroidApp(void* app) { androidAppHandle.store(app, std::memory_order_release); }

#if defined(YR_PLATFORM_WEB)
    EM_JS(int, yr_storage_flush_busy_js, (), {
        var s = Module.yrStorageSync;
        return s && s.busy ? 1 : 0;
    });
#endif

    bool detail::storageFlushBusy() {
#if defined(YR_PLATFORM_WEB)
        return yr_storage_flush_busy_js() != 0;
#else
        return false;
#endif
    }

    void detail::prepareStorage(void (*ready)()) {
#if defined(YR_PLATFORM_WEB)
        webReadyCallback = ready;
        yr_storage_mount_js();
#else
        ready();
#endif
    }
}

#if defined(YR_PLATFORM_WEB)
// IDBFS 첫 읽기가 끝나면 JS 가 부름(ok 0 이면 붙이기·읽기 실패 — 그래도 앱은 시작, 남지 않는 MEMFS 로 돎).
extern "C" EMSCRIPTEN_KEEPALIVE void yr_storage_lifecycle() { yr::detail::storageLifecycleSave(); }

extern "C" EMSCRIPTEN_KEEPALIVE void yr_storage_mounted(int ok) {
    if (!ok) { LOGWITH("[storage] IDBFS not available — writes will not survive a reload"); }
    yr::webReady.store(true, std::memory_order_release);
    void (*cb)() = yr::webReadyCallback;
    yr::webReadyCallback = nullptr;
    if (cb) { cb(); }
}
#endif
