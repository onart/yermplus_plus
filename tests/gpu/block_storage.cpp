// storage 블록(spec-55 ST3, 앱 요청 E11): 앱 쓰기 폴더·설정 저장소가 그 플랫폼의 자리에서 되고, 앱을 다시 띄워도 남는지 봅니다. 그림은
// 지우기만(검사 없음). 시험 길이 앱을 두 번 띄우므로(android am start -S, web 같은 프로필로 다시 열기 = 새로 고침, win run1·run2) 두 번째 번이
// 앞 번의 값을 봅니다.
//   ① 준비: setup 때 storageReady(web 은 IDBFS 첫 읽기가 끝난 뒤에 앱 start 가 불림 — 첫 동기화 전에 읽지 않음).
//   ② 폴더 셋: 비지 않고 / 로 끝나고 서로 다름. android 는 설정·데이터가 앱 files 아래(.../files/settings/·/data/), 캐시는 .../cache/.
//      web 은 /yr_data/settings/·/yr_data/data/·/yr_cache/. win·linux 는 YR_STORAGE_ROOT(없으면 블록이 실행 파일 옆 gputest_storage 로 둠 —
//      진짜 %APPDATA% 를 더럽히지 않게) 아래.
//   ③ 갈래마다 낱개 파일 원자 쓰기 → 읽기 같음 → 지우기.
//   ④ Settings("gputest_storage"): runs·token 을 읽고, runs > 0 이면 앞 번의 pending 이 앞 번의 token 과 같아야 함(앞 번이 save 하지 않고
//      남긴 pending 을 엔진 끝 자동 저장이 썼음 — android·win). web 은 끝에 시작한 비동기 내리기가 창 닫기 전에 끝난다는 보장이 없어 로그만.
//      그 뒤 runs+1·새 token 을 save(바로 내림)하고, pending = 새 token 은 save 없이 둠. 저장소는 일부러 지우지 않음(소멸 때의 save 가 자동
//      저장을 가리지 않게 — 엔진 끝 자동 저장만이 pending 을 씀).
//   YR_STORAGE_EXPECT_PREVIOUS=1 이면 앞 번 값이 없을 때 실패(web 은 블록 로그가 서버로 안 오므로 종료 코드로 판정).
//   web 은 save 의 내리기가 끝날 때까지 busy. 환경 변수 YR_STORAGE_HOLD_MS=N 이면 N ms 더 머무름(android onPause 손 확인: 머무는 동안 HOME →
//   onPause 자동 저장이 pending 을 씀 → am force-stop(엔진 끝 없음) → 다시 띄워 「matches」).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_text_convert.h"
#include "../../src/core/yr_time.h"
#include "../../src/platform/yr_settings.h"
#include "../../src/platform/yr_storage.h"

#include <cstdlib>
#include <cstring>

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#elif defined(YR_PLATFORM_LINUX)
#   include <unistd.h>
#endif

namespace yr {
    namespace {
        bool endsWith(const String& s, const char* tail) {
            const size_t n = std::strlen(tail);
            return s.size() >= n && std::memcmp(s.data() + s.size() - n, tail, n) == 0;
        }

        class StorageBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                (void)target;
#if (defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)) && !defined(NDEBUG)
                // 진짜 사용자 폴더 대신 실행 파일 옆(빌드 폴더) — 두 번 띄울 때 같은 자리. storageFolder 첫 부름 전이어야 함.
                if (!std::getenv("YR_STORAGE_ROOT")) {
#   if defined(YR_PLATFORM_WINDOWS)
                    wchar_t buf[MAX_PATH];
                    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
                    String exe = n > 0 && n < MAX_PATH ? wideToUtf8(buf, n) : String(".");
#   else
                    char buf[4096];
                    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
                    String exe = n > 0 ? String(buf, size_t(n)) : String(".");
#   endif
                    size_t cut = exe.size();
                    while (cut > 0 && exe[cut - 1] != '/' && exe[cut - 1] != '\\') { --cut; }
                    const String root = exe.substr(0, cut) + "gputest_storage";
#   if defined(YR_PLATFORM_WINDOWS)
                    _putenv_s("YR_STORAGE_ROOT", root.cStr());
#   else
                    setenv("YR_STORAGE_ROOT", root.cStr(), 1);
#   endif
                }
#endif
                // ① 준비
                if (!storageReady()) { fail("storage not ready at app start"); }
                // ② 폴더 셋
                const String& s = storageFolder(StorageKind::SETTINGS);
                const String& d = storageFolder(StorageKind::DATA);
                const String& c = storageFolder(StorageKind::CACHE);
                YR_LOG("[storage] settings %s\n[storage] data %s\n[storage] cache %s\n", s.cStr(), d.cStr(), c.cStr());
                if (s.empty() || d.empty() || c.empty() || s == d || d == c || s == c || !endsWith(s, "/") || !endsWith(d, "/") || !endsWith(c, "/")) {
                    fail("folders empty, equal or without /");
                }
#if defined(YR_PLATFORM_ANDROID)
                if (!endsWith(s, "/files/settings/") || !endsWith(d, "/files/data/") || !endsWith(c, "/cache/")) { fail("android folders not files/ and cache/"); }
#elif defined(YR_PLATFORM_WEB)
                if (s != "/yr_data/settings/" || d != "/yr_data/data/" || c != "/yr_cache/") { fail("web folders not /yr_data and /yr_cache"); }
#endif
                // ③ 낱개 파일
                const StorageKind kinds[3] = { StorageKind::SETTINGS, StorageKind::DATA, StorageKind::CACHE };
                for (StorageKind k : kinds) {
                    const String p = storageFolder(k) + "gputest_probe.bin";
                    const char body[] = "probe\x00\xff";
                    Array<uint8_t> got;
                    if (!writeFileAtomic(p.cStr(), body, sizeof(body)) || !readFile(p.cStr(), &got) || got.size() != sizeof(body) ||
                        std::memcmp(got.data(), body, sizeof(body)) != 0) {
                        YR_LOG("[storage] %s\n", p.cStr());
                        fail("probe write/read");
                    }
                    if (!removeFile(p.cStr()) || readFile(p.cStr(), &got)) { fail("probe remove"); }
                }
                // ④ 설정 저장소
                settings = new Settings("gputest_storage");   // 일부러 지우지 않음(머리말)
                if (settings->hadBadFile()) { YR_LOG("[storage] previous file was broken (moved to .bad)\n"); }
                const int64_t runs = settings->getInt("runs", 0);
                const String token = settings->getString("token", "");
                const String pending = settings->getString("pending", "");
                if (runs > 0) {
                    const bool seen = pending == token;
                    YR_LOG("[storage] run %lld: previous run seen (token %s), autosaved pending %s\n", (long long)(runs + 1), token.cStr(),
                           seen ? "matches" : "MISSING");
#if !defined(YR_PLATFORM_WEB)
                    if (!seen) { fail("previous run's autosave (engine end) missing"); }
#endif
                }
                else {
                    YR_LOG("[storage] run 1: no previous value (first run after install or clear)\n");
                    // 다시 띄운 번임을 시험 길이 알 때(web 처럼 로그가 안 오는 곳): 앞 번 값이 없으면 실패
                    const char* expect = std::getenv("YR_STORAGE_EXPECT_PREVIOUS");
                    if (expect && expect[0] == '1') { fail("expected the previous run's values"); }
                }
                const String fresh = String::number((unsigned long long)TimePoint::now().sinceEpoch().nanoseconds());
                settings->setInt("runs", runs + 1);
                settings->setString("token", fresh);
                if (!settings->save()) { fail("save"); }
                settings->setString("pending", fresh);   // save 없이 — 엔진 끝 자동 저장이 씀
                if (!settings->dirty()) { fail("pending not dirty"); }
                const char* hold = std::getenv("YR_STORAGE_HOLD_MS");
                holdUntil = TimePoint::now() + Duration::ms(hold ? std::atoi(hold) : 0);
                return true;
            }

            void update(uint32_t frame) override { frames = frame; }
            bool busy() const override { return frames < 3 || detail::storageFlushBusy() || TimePoint::now() < holdUntil; }
            bool passed() const override { return ok; }

        private:
            void fail(const char* what) {
                YR_LOG("[storage] FAIL: %s\n", what);
                ok = false;
            }

            Settings* settings = nullptr;
            uint32_t frames = 0;
            TimePoint holdUntil;
            bool ok = true;
        };
    }

    GpuTestBlock* createStorageBlock() { return new StorageBlock(); }
}
