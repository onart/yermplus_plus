// 장 저널 파일(tool/ouroboros/yr_tool_journal.h — spec-17 T6) CPU 단위 시험. 파일은 %TEMP% 아래 이 시험의 폴더에 만들고 끝에 지웁니다.
//   해시(FNV-1a 64)·머리 줄, 읽기(없음·머리·줄·CRLF·fromBytes 뒤만·틀린 머리·깨진 꼬리 둘·가운데 깨진 줄은 넘김),
//   붙이기(새 파일·크기 어긋남 CHANGED·깨진 꼬리 잘라 냄·다른 핸들이 잡으면 BUSY), 지우기(크기 어긋남·없음·잡힘).

#include "yr_tool_journal.h"

#include <cstdio>
#include <cstring>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using yr::String;
using yr::tool::StageJournal;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string dir;

static String at(const char* name) { return String((dir + "\\" + name).c_str()); }

static void put(const String& path, const std::string& bytes) {
    FILE* f = std::fopen(path.cStr(), "wb");
    if (f) {
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    }
}

static std::string get(const String& path) {
    std::string out;
    FILE* f = std::fopen(path.cStr(), "rb");
    if (!f) { return out; }
    char b[4096];
    size_t n;
    while ((n = std::fread(b, 1, sizeof(b), f)) > 0) { out.append(b, n); }
    std::fclose(f);
    return out;
}

static bool exists(const String& path) { return GetFileAttributesA(path.cStr()) != INVALID_FILE_ATTRIBUTES; }

int main() {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    dir = std::string(tmp) + "yr_unit_journal_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);

    // ---- 해시·머리
    CHECK(StageJournal::hash("", 0) == 0xcbf29ce484222325ull);
    CHECK(StageJournal::hash("a", 1) == 0xaf63dc4c8601ec8cull);
    CHECK(StageJournal::header(0x0123456789abcdefull) == String("{\"journal\":1,\"base\":\"0123456789abcdef\"}\n"));
    CHECK(StageJournal::pathFor(String("C:/p/a.yrstage")) == String("C:/p/a.yrstage.journal"));

    // ---- 없음
    {
        StageJournal::Contents c;
        c.exists = true;
        CHECK(StageJournal::read(at("none.journal"), 0, &c));
        CHECK(!c.exists && c.lines.empty() && c.goodBytes == 0);
    }
    // ---- 머리 + 줄(CRLF 하나 섞음) + fromBytes
    {
        const String p = at("a.journal");
        const std::string h = StageJournal::header(0xfeedull).cStr();
        put(p, h + "{\"cmd\":\"setKey\",\"node\":\"1\",\"after\":\"x\"}\n{\"cmd\":\"setKey\",\"node\":\"2\",\"after\":\"y\"}\r\n");
        StageJournal::Contents c;
        CHECK(StageJournal::read(p, 0, &c));
        CHECK(c.exists && !c.badHeader && !c.brokenTail && c.base == 0xfeedull);
        CHECK(c.lines.size() == 2 && c.lines[1] == String("{\"cmd\":\"setKey\",\"node\":\"2\",\"after\":\"y\"}"));
        CHECK(c.goodBytes == c.fileBytes && c.fileBytes == get(p).size());
        StageJournal::Contents tail;
        const uint64_t mid = h.size() + std::strlen("{\"cmd\":\"setKey\",\"node\":\"1\",\"after\":\"x\"}\n");
        CHECK(StageJournal::read(p, mid, &tail));
        CHECK(tail.lines.size() == 1 && tail.base == 0 && tail.goodBytes == c.goodBytes);
        StageJournal::Contents end;
        CHECK(StageJournal::read(p, c.goodBytes, &end) && end.lines.empty() && end.goodBytes == c.goodBytes);
    }
    // ---- 틀린 머리(판·해시 자리)
    {
        const String p = at("bad.journal");
        put(p, "{\"journal\":2,\"base\":\"0000000000000001\"}\n{\"cmd\":\"x\"}\n");
        StageJournal::Contents c;
        CHECK(StageJournal::read(p, 0, &c) && c.badHeader);
        put(p, "{\"journal\":1,\"base\":\"00000000000000zz\"}\n");
        CHECK(StageJournal::read(p, 0, &c) && c.badHeader);
        put(p, "{\"journal\":1,\"base\":\"01\"}\n");
        CHECK(StageJournal::read(p, 0, &c) && c.badHeader);
    }
    // ---- 깨진 꼬리: 줄바꿈 없이 끝남 / 마지막 줄 JSON 깨짐 / 가운데 깨진 줄은 넘김(다시 하기가 거기서 멈춤)
    {
        const String p = at("tail.journal");
        const std::string h = StageJournal::header(7).cStr();
        const std::string one = "{\"cmd\":\"setKey\",\"node\":\"1\",\"after\":\"x\"}\n";
        put(p, h + one + "{\"cmd\":\"setK");
        StageJournal::Contents c;
        CHECK(StageJournal::read(p, 0, &c));
        CHECK(c.brokenTail && c.lines.size() == 1 && c.goodBytes == h.size() + one.size() && c.fileBytes > c.goodBytes);
        put(p, h + one + "{\"cmd\":\"setK\n");
        CHECK(StageJournal::read(p, 0, &c));
        CHECK(c.brokenTail && c.lines.size() == 1 && c.goodBytes == h.size() + one.size());
        put(p, h + "{broken\n" + one);
        CHECK(StageJournal::read(p, 0, &c));
        CHECK(!c.brokenTail && c.lines.size() == 2 && c.lines[0] == String("{broken"));
        put(p, h.substr(0, 10));   // 머리를 쓰다 꺼짐
        CHECK(StageJournal::read(p, 0, &c));
        CHECK(c.brokenTail && c.goodBytes == 0 && !c.badHeader && c.lines.empty());
        // 붙이기가 그 꼬리를 잘라 내고 머리부터 씀
        uint64_t bytes = 0;
        CHECK(StageJournal::append(p, c.fileBytes, 0, String((h + one).c_str()), &bytes) == StageJournal::Result::OK);
        CHECK(get(p) == h + one && bytes == h.size() + one.size());
    }
    // ---- 붙이기: 새 파일, 크기 어긋남, 이어 붙이기, 깨진 꼬리 자르기
    {
        const String p = at("app.journal");
        const std::string h = StageJournal::header(9).cStr();
        const std::string one = "{\"cmd\":\"setKey\",\"node\":\"1\",\"after\":\"x\"}\n";
        uint64_t bytes = 0;
        CHECK(StageJournal::append(p, 0, 0, String((h + one).c_str()), &bytes) == StageJournal::Result::OK);
        CHECK(get(p) == h + one && bytes == h.size() + one.size());
        uint64_t again = 0;
        CHECK(StageJournal::append(p, 0, 0, String("x\n"), &again) == StageJournal::Result::CHANGED);   // 남이 만든 파일
        CHECK(StageJournal::append(p, bytes + 1, bytes, String("x\n"), &again) == StageJournal::Result::CHANGED);
        CHECK(get(p) == h + one);
        CHECK(StageJournal::append(p, bytes, bytes, String(one.c_str()), &again) == StageJournal::Result::OK);
        CHECK(get(p) == h + one + one && again == bytes + one.size());
        put(p, h + one + one + "{\"cmd\"");   // 쓰다 꺼짐
        StageJournal::Contents c;
        CHECK(StageJournal::read(p, 0, &c) && c.brokenTail);
        uint64_t fixed = 0;
        CHECK(StageJournal::append(p, c.fileBytes, c.goodBytes, String(one.c_str()), &fixed) == StageJournal::Result::OK);
        CHECK(get(p) == h + one + one + one && fixed == c.goodBytes + one.size());
        CHECK(StageJournal::append(p, fixed, fixed, String(), &again) == StageJournal::Result::OK && get(p).size() == fixed);
    }
    // ---- 막힘(다른 핸들이 쓰기로 잡음 — 읽기는 됨) · 지우기
    {
        const String p = at("busy.journal");
        const std::string text = std::string(StageJournal::header(1).cStr());
        put(p, text);
        HANDLE h = CreateFileA(p.cStr(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        uint64_t bytes = 0;
        CHECK(StageJournal::append(p, text.size(), text.size(), String("x\n"), &bytes) == StageJournal::Result::BUSY);
        CHECK(StageJournal::remove(p, text.size()) == StageJournal::Result::BUSY);
        CloseHandle(h);
        // 다른 핸들이 다 공유해도(읽기·쓰기·지우기) 배타로 열므로 막힘 — 둘이 함께 붙이지 못함
        h = CreateFileA(p.cStr(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        CHECK(StageJournal::append(p, text.size(), text.size(), String("x\n"), &bytes) == StageJournal::Result::BUSY);
        CloseHandle(h);
        CHECK(get(p) == text);
        CHECK(StageJournal::remove(p, text.size() + 1) == StageJournal::Result::CHANGED && exists(p));
        CHECK(StageJournal::remove(p, text.size()) == StageJournal::Result::OK && !exists(p));
        CHECK(StageJournal::remove(p, 0) == StageJournal::Result::OK);
        CHECK(StageJournal::remove(p, 5) == StageJournal::Result::CHANGED);
    }

    // 정리
    for (const char* n : { "a.journal", "bad.journal", "tail.journal", "app.journal", "busy.journal" }) { DeleteFileA(at(n).cStr()); }
    RemoveDirectoryA(dir.c_str());
    std::printf("journal: %d/%d\n", checks - failures, checks);
    return failures ? 1 : 0;
}
