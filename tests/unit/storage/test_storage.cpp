// STORAGE 노드(spec-55 ST1) CPU 시험: 앱 쓰기 폴더 셋·원자 파일 쓰기·읽기·지우기.
// 진짜 사용자 폴더(%APPDATA% 등)를 건드리지 않게 YR_STORAGE_ROOT 를 시험 출력 폴더 아래로 두고 시작하며, 끝에 만든 것을 다 지웁니다.
//   ① 폴더 셋: 셋 다 비지 않고, 끝에 /, 서로 다르고, 바꾼 위치 아래이고, 폴더가 있음. 두 번 불러도 같은 글.
//   ② 왕복: 쓰고 읽으면 같은 바이트, 덮어쓰기, 빈 파일, 한글 파일 이름.
//   ③ 원자: 바꿔 치기 직전 걸이가 false(쓰다 죽음 흉내)면 false 이고 옛 파일 그대로, 임시 파일은 남음(죽은 꼴). 걸이를 떼면 다시 됨.
//   ④ 없는 파일: readFile false·빈 out, removeFile true. 있는 것 지우면 true 뒤 readFile false.
//   ⑤ 여러 스레드: 넷이 같은 파일과 제 파일을 번갈아 300 번씩 씀 — 같은 파일은 늘 어느 한 스레드의 온전한 내용(찢김 없음), 제 파일은 마지막
//      으로 성공한 것, 폴더에 임시 파일이 남지 않음. 실패 수는 세기만 함: 실시간 검사기(Defender)가 방금 바꾼 파일을 지우기 공유 없이 쥐면
//      엔진이 약 1 초 다시 해도 못 바꿀 때가 있고(이렇게 몰아 쓸 때만), 그때의 계약은 false + 옛 파일 그대로(사용자 2026-12-19).
//   ⑥ 준비: storageReady·flushStorage true, prepareStorage 는 그 자리에서 ready 를 부름.

#include "../../../src/platform/yr_storage.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#if defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#endif

using namespace yr;

namespace {
    int failures = 0;
    void check(bool ok, const char* what) {
        if (!ok) {
            ++failures;
            std::printf("FAIL: %s\n", what);
        }
    }

    bool sameBytes(const Array<uint8_t>& a, const char* s) {
        const size_t n = std::strlen(s);
        return a.size() == n && (n == 0 || std::memcmp(a.data(), s, n) == 0);
    }

    bool folderExists(const String& p) {
#if defined(_WIN32)
        const DWORD a = GetFileAttributesA(p.cStr());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
        return false;
#endif
    }

    /// 폴더 안 파일 중 이름에 ".tmp" 가 든 수.
    int countTmp(const String& folder) {
        int n = 0;
#if defined(_WIN32)
        WIN32_FIND_DATAA d;
        HANDLE h = FindFirstFileA((folder + "*").cStr(), &d);
        if (h == INVALID_HANDLE_VALUE) { return 0; }
        do { if (std::strstr(d.cFileName, ".tmp")) { ++n; } } while (FindNextFileA(h, &d));
        FindClose(h);
#endif
        return n;
    }

    /// 폴더 안 파일을 다 지우고 폴더도 지움(시험이 만든 것만 있는 자리).
    void clearFolder(const String& folder) {
#if defined(_WIN32)
        WIN32_FIND_DATAA d;
        HANDLE h = FindFirstFileA((folder + "*").cStr(), &d);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { continue; }
                DeleteFileA((folder + d.cFileName).cStr());
            } while (FindNextFileA(h, &d));
            FindClose(h);
        }
        RemoveDirectoryA(folder.cStr());
#endif
    }

    bool hookStop(const char*, const char*) { return false; }
    bool readyCalled = false;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_storage <scratch root>\n");
        return 2;
    }
    const String root = String(argv[1]) + "/root";
#if defined(_WIN32)
    _putenv_s("YR_STORAGE_ROOT", root.cStr());
#else
    setenv("YR_STORAGE_ROOT", root.cStr(), 1);
#endif

    // ① 폴더 셋
    const String& s = storageFolder(StorageKind::SETTINGS);
    const String& d = storageFolder(StorageKind::DATA);
    const String& c = storageFolder(StorageKind::CACHE);
    String want = root.clone();
    for (size_t i = 0; i < want.size(); ++i) { if (want[i] == '\\') { want[i] = '/'; } }
    check(s == want + "/settings/" && d == want + "/data/" && c == want + "/cache/", "folders under YR_STORAGE_ROOT");
    check(s != d && d != c && s != c, "three folders differ");
    check(folderExists(s) && folderExists(d) && folderExists(c), "folders created");
    check(&storageFolder(StorageKind::SETTINGS) == &s && storageFolder(StorageKind::CACHE) == c, "folders stable");
    std::printf("folders: %s | %s | %s\n", s.cStr(), d.cStr(), c.cStr());

    // ② 왕복
    const String a = s + "a.json";
    Array<uint8_t> got;
    check(writeFileAtomic(a.cStr(), "{\"x\":1}", 7), "write a");
    check(readFile(a.cStr(), &got) && sameBytes(got, "{\"x\":1}"), "read a");
    check(writeFileAtomic(a.cStr(), "{\"x\":22,\"y\":3}", 14), "overwrite a");
    check(readFile(a.cStr(), &got) && sameBytes(got, "{\"x\":22,\"y\":3}"), "read overwritten a");
    check(writeFileAtomic(a.cStr(), nullptr, 0) && readFile(a.cStr(), &got) && got.empty(), "empty file");
    const String k = d + "\xED\x95\x9C\xEA\xB8\x80 \xEC\x9D\xB4\xEB\xA6\x84.txt";   // "한글 이름.txt"
    check(writeFileAtomic(k.cStr(), "hangul", 6) && readFile(k.cStr(), &got) && sameBytes(got, "hangul"), "hangul name round trip");

    // ③ 원자
    check(writeFileAtomic(a.cStr(), "old", 3), "write old");
    detail::storageBeforeReplace = hookStop;
    check(!writeFileAtomic(a.cStr(), "new-but-dies", 12), "stopped write returns false");
    detail::storageBeforeReplace = nullptr;
    check(readFile(a.cStr(), &got) && sameBytes(got, "old"), "old file intact after stopped write");
    check(countTmp(s) == 1, "stopped write leaves its temp file");
    {
#if defined(_WIN32)
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((s + "*.tmp*").cStr(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do { DeleteFileA((s + fd.cFileName).cStr()); } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
#endif
    }
    check(writeFileAtomic(a.cStr(), "new", 3) && readFile(a.cStr(), &got) && sameBytes(got, "new"), "write after hook removed");

    // ④ 없는 파일
    const String none = c + "none.bin";
    got.pushBack(1);
    check(!readFile(none.cStr(), &got) && got.empty(), "missing read");
    check(removeFile(none.cStr()), "remove missing");
    check(removeFile(a.cStr()) && !readFile(a.cStr(), &got), "remove existing");

    // ⑤ 여러 스레드
    {
        static const char* const BODY[4] = { "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB",
                                             "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC", "DDDDDDDDDDDDDDDD" };
        const String shared = d + "shared.bin";
        std::atomic<int> writeFails{ 0 };
        std::atomic<int> torn{ 0 };
        int lastOk[4] = { -1, -1, -1, -1 };
        std::thread t[4];
        for (int i = 0; i < 4; ++i) {
            t[i] = std::thread([&, i] {
                const String own = d + "own" + String::number(i) + ".bin";
                Array<uint8_t> r;
                for (int n = 0; n < 300; ++n) {
                    if (!writeFileAtomic(shared.cStr(), BODY[i], std::strlen(BODY[i]))) { writeFails.fetch_add(1); }
                    const String mine = String(BODY[i]) + String::number(n);
                    if (writeFileAtomic(own.cStr(), mine.cStr(), mine.size())) { lastOk[i] = n; }
                    else { writeFails.fetch_add(1); }
                    if (readFile(shared.cStr(), &r)) {
                        bool whole = false;
                        for (int j = 0; j < 4; ++j) { whole = whole || sameBytes(r, BODY[j]); }
                        if (!whole) { torn.fetch_add(1); }
                    }
                }
            });
        }
        for (std::thread& x : t) { x.join(); }
        std::printf("threads: write failures %d (outside lock), torn reads %d\n", writeFails.load(), torn.load());
        check(torn.load() == 0, "no torn reads");
        for (int i = 0; i < 4; ++i) {
            const String own = d + "own" + String::number(i) + ".bin";
            check(lastOk[i] >= 0 && readFile(own.cStr(), &got) && sameBytes(got, (String(BODY[i]) + String::number(lastOk[i])).cStr()),
                  "own file is the last successful write");
        }
        check(readFile(shared.cStr(), &got), "shared readable");
        check(countTmp(d) == 0, "no temp files left");
    }

    // ⑥ 준비
    check(storageReady() && flushStorage(), "ready and flush");
    detail::prepareStorage([] { readyCalled = true; });
    check(readyCalled, "prepareStorage calls ready at once");

    clearFolder(s);
    clearFolder(d);
    clearFolder(c);
#if defined(_WIN32)
    RemoveDirectoryA(root.cStr());
    check(GetFileAttributesA(root.cStr()) == INVALID_FILE_ATTRIBUTES, "scratch root removed");
#endif
    std::printf(failures ? "storage: %d FAILED\n" : "storage: all passed\n", failures);
    return failures ? 1 : 0;
}
