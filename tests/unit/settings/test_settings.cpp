// SETTINGS_STORE 노드(spec-55 ST2) CPU 시험: 앱 설정 키-값 저장소 Settings.
// 진짜 사용자 폴더를 건드리지 않게 YR_STORAGE_ROOT 를 시험 출력 폴더 아래로 두고, 끝에 만든 것을 다 지웁니다(build.bat 가 폴더째).
//   ① 왕복: 다섯 꼴(정수·실수·참거짓·글·글 목록)을 쓰고 새 저장소로 읽으면 같음. 같은 내용을 다른 차례로 넣은 두 파일은 바이트가 같음.
//   ② 기본값: 없는 키, 꼴 다른 키(글 → getInt, 실수 → getInt, 글 아닌 원소 섞인 목록) → 기본값/빈 목록. getDouble 은 정수도 받음.
//   ③ 바뀜 표시: 같은 값 set 은 dirty 아님, 바뀐 것 없는 save 는 파일을 쓰지 않음(쓰기 걸이가 불리지 않음), remove 는 dirty.
//   ④ 깨진 파일: JSON 이 아닌 파일 → hadBadFile·비운 채·.bad 에 원래 바이트·원래 파일 없음, 다음 save 는 새 파일. 배열 JSON 도 깨진 것.
//   ⑤ 원자: 바꿔 치기 전 멈춤 → save false·dirty 남음·옛 파일 그대로, 걸이 떼면 save true.
//   ⑥ 수명: storageLifecycleSave 가 바뀐 저장소를 씀, 소멸 때 바뀐 것을 씀, 소멸 뒤 수명 저장은 그것을 건드리지 않음.
//   ⑦ 여러 스레드: 넷이 제 키 set·get·save 를 400 번씩 섞어 부르고 하나는 수명 저장을 계속 부름 — 끝난 뒤 다시 열면 각자 마지막 값.
//   ⑧ 이름: 빈 이름·/ 든 이름 → settings.json.

#include "../../../src/platform/yr_settings.h"
#include "../../../src/platform/yr_storage.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace yr;

namespace {
    int failures = 0;
    void check(bool ok, const char* what) {
        if (!ok) {
            ++failures;
            std::printf("FAIL: %s\n", what);
        }
    }

    std::atomic<int> replaces{ 0 };
    bool countHook(const char*, const char*) { replaces.fetch_add(1); return true; }
    bool stopHook(const char*, const char*) { return false; }

    Array<uint8_t> bytesOf(const String& path) {
        Array<uint8_t> b;
        readFile(path.cStr(), &b);
        return b;
    }
    bool sameArray(const Array<uint8_t>& a, const Array<uint8_t>& b) {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }
    bool sameText(const Array<uint8_t>& a, const char* s) {
        const size_t n = std::strlen(s);
        return a.size() == n && std::memcmp(a.data(), s, n) == 0;
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_settings <scratch root>\n");
        return 2;
    }
    const String root = String(argv[1]) + "/root";
#if defined(_WIN32)
    _putenv_s("YR_STORAGE_ROOT", root.cStr());
#else
    setenv("YR_STORAGE_ROOT", root.cStr(), 1);
#endif
    const String& folder = storageFolder(StorageKind::SETTINGS);
    check(!folder.empty(), "settings folder");

    // ① 왕복
    {
        Array<String> list;
        list.pushBack(String("C:/a"));
        list.pushBack(String("\xED\x95\x9C/b"));   // "한/b"
        {
            Settings s("one");
            s.setInt("view.mode", -1234567890123LL);
            s.setDouble("zoom", 1.25);
            s.setBool("grid", true);
            s.setString("last", StringView("dir \"q\""));
            s.setStringList("favorites", list);
            check(s.dirty(), "dirty after set");
            check(s.save() && !s.dirty(), "save one");
        }
        Settings r("one");
        check(r.getInt("view.mode", 0) == -1234567890123LL, "int round trip");
        check(r.getDouble("zoom", 0) == 1.25, "double round trip");
        check(r.getBool("grid", false), "bool round trip");
        check(r.getString("last", "") == "dir \"q\"", "string round trip");
        const Array<String> got = r.getStringList("favorites");
        check(got.size() == 2 && got[0] == "C:/a" && got[1] == "\xED\x95\x9C/b", "list round trip");
        check(!r.dirty() && !r.hadBadFile(), "fresh open is clean");
        {
            Settings b("two");   // 같은 내용, 다른 차례
            b.setStringList("favorites", list);
            b.setString("last", StringView("dir \"q\""));
            b.setBool("grid", true);
            b.setDouble("zoom", 1.25);
            b.setInt("view.mode", -1234567890123LL);
            check(b.save(), "save two");
        }
        check(sameArray(bytesOf(folder + "one.json"), bytesOf(folder + "two.json")), "same content same bytes");
    }

    // ② 기본값
    {
        Settings s("defaults");
        s.setString("text", StringView("x"));
        s.setDouble("real", 2.5);
        s.setInt("whole", 7);
        check(s.getInt("missing", 42) == 42 && s.getString("missing", "d") == "d" && !s.getBool("missing", false), "missing key default");
        check(s.getInt("text", 5) == 5 && s.getBool("text", true) && s.getDouble("text", 0.5) == 0.5, "wrong kind default");
        check(s.getInt("real", 9) == 9, "double is not int");
        check(s.getDouble("whole", 0) == 7.0, "int read as double");
        check(s.getStringList("text").empty(), "string is not a list");
        s.save();
        const String p = folder + "mixed.json";
        const char* mixed = "{\"list\": [\"a\", 1], \"big\": 18446744073709551615}";
        check(writeFileAtomic(p.cStr(), mixed, std::strlen(mixed)), "write mixed");
        Settings m("mixed");
        check(m.getStringList("list").empty(), "list with non-string is empty");
        check(m.getInt("big", -1) == -1, "u64 over int64 gives default");
    }

    // ③ 바뀜 표시
    {
        Settings s("dirty");
        s.setInt("a", 1);
        s.setString("b", StringView("x"));
        check(s.save(), "save dirty");
        detail::storageBeforeReplace = countHook;
        replaces = 0;
        s.setInt("a", 1);
        s.setString("b", StringView("x"));
        check(!s.dirty(), "same value is not dirty");
        check(s.save() && replaces.load() == 0, "clean save writes nothing");
        s.setDouble("a", 1.0);
        check(s.dirty(), "int to double is a change");
        check(s.remove("b") && s.dirty() && !s.remove("b"), "remove");
        check(s.save() && replaces.load() == 1, "dirty save writes once");
        detail::storageBeforeReplace = nullptr;
    }

    // ④ 깨진 파일
    {
        const String p = folder + "broken.json";
        const char* junk = "{\"a\": 1,, nope";
        check(writeFileAtomic(p.cStr(), junk, std::strlen(junk)), "write junk");
        {
            Settings s("broken");
            check(s.hadBadFile() && !s.has("a"), "broken file starts empty");
            check(sameText(bytesOf(p + ".bad"), junk), ".bad keeps the original bytes");
            Array<uint8_t> none;
            check(!readFile(p.cStr(), &none), "broken file moved away");
            s.setInt("a", 2);
            check(s.save(), "save after broken");
        }
        Settings r("broken");
        check(!r.hadBadFile() && r.getInt("a", 0) == 2, "new file after broken");
        const String q = folder + "array.json";
        check(writeFileAtomic(q.cStr(), "[1,2]", 5), "write array");
        Settings a("array");
        check(a.hadBadFile(), "array json is broken");
    }

    // ⑤ 원자
    {
        Settings s("atomic");
        s.setString("v", StringView("old"));
        check(s.save(), "save old");
        const Array<uint8_t> before = bytesOf(folder + "atomic.json");
        s.setString("v", StringView("new"));
        detail::storageBeforeReplace = stopHook;
        check(!s.save() && s.dirty(), "stopped save is false and stays dirty");
        detail::storageBeforeReplace = nullptr;
        check(sameArray(bytesOf(folder + "atomic.json"), before), "old file intact");
        check(s.save() && !s.dirty(), "save after hook removed");
        Settings r("atomic");
        check(r.getString("v", "") == "new", "new value after retry");
    }

    // ⑥ 수명
    {
        Settings* s = new Settings("life");
        s->setInt("n", 1);
        detail::storageLifecycleSave();
        check(!s->dirty(), "lifecycle save cleans");
        {
            Settings r("life");
            check(r.getInt("n", 0) == 1, "lifecycle save wrote");
        }
        s->setInt("n", 2);
        delete s;   // 소멸 때 씀, 목록에서 빠짐
        detail::storageLifecycleSave();   // 지운 것을 건드리지 않아야(ASan)
        Settings r("life");
        check(r.getInt("n", 0) == 2, "destructor saved");
    }

    // ⑦ 여러 스레드
    {
        {
            Settings s("threads");
            std::atomic<bool> stop{ false };
            std::thread life([&] { while (!stop.load()) { detail::storageLifecycleSave(); } });
            std::thread t[4];
            for (int i = 0; i < 4; ++i) {
                t[i] = std::thread([&, i] {
                    char key[16];
                    std::snprintf(key, sizeof(key), "k%d", i);
                    for (int n = 0; n < 400; ++n) {
                        s.setInt(key, n);
                        if (s.getInt(key, -1) != n) { check(false, "get sees own set"); }
                        if (n % 7 == 0) { s.save(); }
                    }
                });
            }
            for (std::thread& x : t) { x.join(); }
            stop = true;
            life.join();
        }
        Settings r("threads");
        bool all = true;
        for (int i = 0; i < 4; ++i) {
            char key[16];
            std::snprintf(key, sizeof(key), "k%d", i);
            all = all && r.getInt(key, -1) == 399;
        }
        check(all, "last values survive threads");
    }

    // ⑧ 이름
    {
        Settings a("");
        Settings b("x/y");
        check(a.path() == folder + "settings.json" && b.path() == folder + "settings.json", "bad names use settings");
    }

    std::printf(failures ? "settings: %d FAILED\n" : "settings: all passed\n", failures);
    return failures ? 1 : 0;
}
