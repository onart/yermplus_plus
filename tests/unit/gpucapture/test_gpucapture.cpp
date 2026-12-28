// 캡처 모듈(src/gpucapture/yr_gpucapture.cpp, spec-65 FC1·FC2) 단위 시험. 엔진 쪽은 이 파일이 흉내 냅니다 — 모듈은 진입(yrGpuCaptureEntry)이
// 채운 함수 표로만 부릅니다.
//   진입 거절(판 다름), 노드 차례(병렬 노드가 뒤섞여 끝나도 연 차례), 기록 스레드 넷이 저마다 적기, 직렬·병렬 결과가 같음("unstable" 만 다름),
//   자원 번호(처음 나온 차례, 뒤에 붙은 이름, 빈 핸들), 실행 번호, 건너뜀·저수준 표시, 노드 밖 갈래(노드 사이·기록 도중), 인자 종류, 닫는 중 기다림,
//   버리기, 쓰기 실패. 최근 목록: 남는 프레임 수, 빈 프레임, 기록 중에 밀려난 노드, 도중에 다른 캡처 열기, 이어지는 프레임의 번호. 그리기 제한: 노드마다 따로 셈(기록 스레드 넷), 걸린 것은 세지 않음. 내용(.bin): 자리와 바이트, 늦게 온 읽기, 같은 바이트 합치기, 상한, 까닭, 버린 캡처의 번호, 파일 지우기·쓰기 실패.

#include "../../../src/core/yr_gpu_capture_abi.h"
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_json.h"
#include "../../../src/core/yr_string.h"

#include <cstdio>
#include <cstring>
#include <thread>

extern "C" bool yrGpuCaptureEntry(uint32_t abi, const yr::GpuCaptureHost* host, yr::GpuCaptureHooks* hooks);

using namespace yr;

namespace {
    int fails = 0, checks = 0;
    void check(bool ok, const char* what, int line) {
        ++checks;
        if(!ok) {
            ++fails;
            std::printf("FAIL line %d: %s\n", line, what);
        }
    }
#define CHECK(x) check((x), #x, __LINE__)

    void moduleLog(const char* line) { std::printf("  [module] %s\n", line); }

    GpuCaptureHooks hooks{};
    String folder;

    String pathOf(const char* name) { return folder + "/" + name; }

    void beginCapture(const String& path, uint64_t frame = 1, uint64_t maxBytes = 1u << 20) {
        const GpuCaptureBegin info{ path.cStr(), GpuCaptureScope::RANGE, frame, maxBytes, 0 };
        hooks.begin(&info);
    }

    void* openNode(const char* name, bool parallel = false, uint32_t run = 7, GpuCaptureNodeKind kind = GpuCaptureNodeKind::PASS) {
        const GpuCaptureNode info{ kind, name, run, true, false, parallel, GPU_CAPTURE_NO_DRAW_LIMIT };
        return hooks.nodeOpen(&info);
    }

    void uintArg(GpuCaptureToken t, const char* key, uint64_t v) {
        GpuCaptureArg a{ key, GpuCaptureArgKind::UINT, 1, {} };
        a.u = v;
        hooks.commandArg(t, &a);
    }

    void pointerArg(GpuCaptureToken t, const char* key, GpuCaptureArgKind kind, uint32_t count, const void* p) {
        GpuCaptureArg a{ key, kind, count, {} };
        a.pointer = p;
        hooks.commandArg(t, &a);
    }

    void resourceArg(GpuCaptureToken t, const char* key, uint32_t serial, const char* name, GpuCaptureArgKind kind = GpuCaptureArgKind::RESOURCE) {
        GpuCaptureResource r;
        r.serial = serial;
        r.type = GpuCaptureResourceType::MESH;
        r.name = name;
        r.size[0] = serial;
        pointerArg(t, key, kind, 1, &r);
    }

    Json readJson(const String& path) {
        Array<char> text;
        if(std::FILE* f = std::fopen(path.cStr(), "rb")) {
            char buffer[4096];
            for(size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) text.insert(text.end(), buffer, buffer + n);
            std::fclose(f);
        }
        return Json::parse(text.data(), text.size());
    }

    bool exists(const String& path) {
        std::FILE* f = std::fopen(path.cStr(), "rb");
        if(f) std::fclose(f);
        return f != nullptr;
    }

    bool textIs(const Json& j, const char* want) { return j.isString() && std::strcmp(j.asString(), want) == 0; }

    void dropUnstable(Json* j) {
        j->erase("unstable");
        Json& nodes = (*j)["nodes"];
        for(size_t i = 0; i < nodes.size(); ++i) nodes.at(i).erase("unstable");
    }

    /// 노드 하나를 적음: 자원 둘을 노드마다 다른 차례로 만지고 그리기 100 개.
    void recordNode(void* node, uint32_t which) {
        for(uint32_t i = 0; i < 100; ++i) {
            const GpuCaptureToken t = hooks.commandBegin(node, GpuCaptureOp::DRAW);
            resourceArg(t, "mesh", 100 + (which + i) % 5, "shared");
            uintArg(t, "first", which * 1000 + i);
            if(i % 10 != 3) hooks.commandSent(t);
        }
        hooks.nodeClose(node);
    }

    void testEntry() {
        const GpuCaptureHost host{ moduleLog, "fake" };
        GpuCaptureHooks h{};
        CHECK(!yrGpuCaptureEntry(GPU_CAPTURE_ABI + 1, &host, &h));
        CHECK(h.begin == nullptr);
        CHECK(!yrGpuCaptureEntry(GPU_CAPTURE_ABI, nullptr, &h));
        CHECK(yrGpuCaptureEntry(GPU_CAPTURE_ABI, &host, &hooks));
        CHECK(hooks.poll() == GpuCapturePoll::IDLE);
    }

    void testParallel() {
        constexpr uint32_t NODES = 4;
        static const char* const NAMES[NODES] = { "n0", "n1", "n2", "n3" };
        const String serialPath = pathOf("serial.json"), parallelPath = pathOf("parallel.json");
        beginCapture(serialPath, 10);
        for(uint32_t i = 0; i < NODES; ++i) recordNode(openNode(NAMES[i]), i);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        CHECK(hooks.poll() == GpuCapturePoll::IDLE);

        beginCapture(parallelPath, 11);
        void* nodes[NODES];
        for(uint32_t i = 0; i < NODES; ++i) nodes[i] = openNode(NAMES[i], true, 42);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);   // 아무도 안 닫음
        recordNode(nodes[3], 3);                          // 연 차례의 거꾸로도 하나
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);
        std::thread threads[3] = { std::thread(recordNode, nodes[2], 2u), std::thread(recordNode, nodes[0], 0u), std::thread(recordNode, nodes[1], 1u) };
        for(std::thread& t : threads) t.join();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);

        Json a = readJson(serialPath), b = readJson(parallelPath);
        CHECK(a.isObject() && b.isObject());
        if(!a.isObject() || !b.isObject()) return;
        CHECK(a != b);                        // 프레임·병렬 칸은 다름
        CHECK(b["nodes"].at(0)["unstable"].value("parallel", false));
        dropUnstable(&a);
        dropUnstable(&b);
        CHECK(a == b);
        CHECK(a["nodes"].size() == NODES);
        for(uint32_t i = 0; i < NODES; ++i) {
            const Json& n = a["nodes"].at(i);
            CHECK(textIs(*n.find("name"), NAMES[i]));
            CHECK(n.value("index", -1) == int(i) && n.value("run", -1) == 0);
            const Json& list = *n.find("commands");
            CHECK(list.size() == 100);
            CHECK(list.at(3).value("skipped", false) && !list.at(4).contains("skipped"));
            CHECK(list.at(7).value("first", 0) == int(i * 1000 + 7));
        }
        // 번호는 처음 나온 차례: 노드 0 이 100, 101, … 을 만짐
        CHECK(a["resources"].size() == 5);
        for(int i = 0; i < 5; ++i) CHECK(a["resources"].at(size_t(i)).value("id", -1) == i && a["resources"].at(size_t(i)).value("vertices", 0) == 100 + i);
        CHECK(a["nodes"].at(1)["commands"].at(0).value("mesh", -1) == 1);
    }

    void testArguments() {
        const String path = pathOf("arguments.json");
        beginCapture(path);
        GpuCaptureToken t = hooks.commandBegin(GPU_CAPTURE_OUTSIDE, GpuCaptureOp::CREATE);   // 노드 앞
        resourceArg(t, "resource", 50, "");
        hooks.commandSent(t);
        void* node = openNode("걸음", false, 3, GpuCaptureNodeKind::COMPUTE);
        t = hooks.commandBegin(node, GpuCaptureOp::PUSH);
        const uint8_t bytes[4] = { 0x00, 0x7f, 0xAB, 0xff };
        const uint32_t uints[2] = { 5, 0xFFFFFFFFu };
        const float reals[2] = { 0.5f, -2.0f };
        GpuCaptureArg number{ "int", GpuCaptureArgKind::INT, 1, {} };
        number.i = -9;
        hooks.commandArg(t, &number);
        number.key = "real";
        number.kind = GpuCaptureArgKind::REAL;
        number.real = 0.25;
        hooks.commandArg(t, &number);
        uintArg(t, "big", 0xFFFFFFFFFFFFull);
        pointerArg(t, "text", GpuCaptureArgKind::TEXT, 1, "글 \"따옴\"");
        pointerArg(t, "bytes", GpuCaptureArgKind::BYTES, 4, bytes);
        pointerArg(t, "noBytes", GpuCaptureArgKind::BYTES, 0, nullptr);
        pointerArg(t, "uints", GpuCaptureArgKind::UINTS, 2, uints);
        pointerArg(t, "reals", GpuCaptureArgKind::REALS, 2, reals);
        resourceArg(t, "empty", 0, nullptr);
        resourceArg(t, "list", 51, "", GpuCaptureArgKind::RESOURCES);
        resourceArg(t, "list", 50, "late", GpuCaptureArgKind::RESOURCES);   // 만든 뒤에 붙은 이름
        hooks.commandSent(t);
        t = hooks.commandBegin(node, GpuCaptureOp::LOW_LEVEL);
        hooks.commandSent(t);
        t = hooks.commandBegin(GPU_CAPTURE_OUTSIDE, GpuCaptureOp::UPDATE);   // 기록 도중
        hooks.commandSent(t);
        hooks.commandBegin(node, GpuCaptureOp::DISPATCH);                    // 냄 표시 없음
        hooks.nodeClose(node);
        t = hooks.commandBegin(GPU_CAPTURE_OUTSIDE, GpuCaptureOp::RELEASE);  // 노드 뒤 — 도중 갈래와 섞이지 않음
        hooks.commandSent(t);
        hooks.nodeClose(openNode("second", false, 9));
        hooks.nodeClose(openNode("third", false, 3));
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);

        Json j = readJson(path);
        CHECK(j.isObject());
        if(!j.isObject()) return;
        CHECK(j.value("format", 0) == 2 && textIs(j["backend"], "fake") && textIs(j["capture"], "range"));
        Json& nodes = j["nodes"];
        CHECK(nodes.size() == 6);
        if(nodes.size() != 6) return;
        static const char* const KINDS[6] = { "outside", "compute", "outside", "outside", "pass", "pass" };
        for(size_t i = 0; i < 6; ++i) CHECK(textIs(nodes.at(i)["kind"], KINDS[i]));
        CHECK(!nodes.at(0).contains("during") && nodes.at(2).value("during", -1) == 1 && !nodes.at(3).contains("during"));
        CHECK(nodes.at(1).value("run", -1) == 0 && nodes.at(4).value("run", -1) == 1 && nodes.at(5).value("run", -1) == 0);
        CHECK(nodes.at(1).value("lowLevel", false) && !nodes.at(4).contains("lowLevel"));
        CHECK(textIs(nodes.at(1)["name"], "걸음"));
        Json& list = nodes.at(1)["commands"];
        CHECK(list.size() == 2);   // 저수준은 명령으로 세지 않음
        Json& c = list.at(0);
        CHECK(textIs(c["op"], "push") && !c.contains("skipped"));
        CHECK(c.value("int", 0) == -9 && c.value("real", 0.0) == 0.25 && c["big"].asUint64() == 0xFFFFFFFFFFFFull);
        CHECK(textIs(c["text"], "글 \"따옴\"") && textIs(c["bytes"], "007fabff") && textIs(c["noBytes"], ""));
        CHECK(c["uints"].size() == 2 && c["uints"].at(1).asUint64() == 0xFFFFFFFFu);
        CHECK(c["reals"].size() == 2 && c["reals"].at(1).asDouble() == -2.0);
        CHECK(c.contains("empty") && c["empty"].isNull());
        CHECK(c["list"].size() == 2 && c["list"].at(0).asInt64() == 1 && c["list"].at(1).asInt64() == 0);
        CHECK(textIs(list.at(1)["op"], "dispatch") && list.at(1).value("skipped", false));
        CHECK(j["resources"].size() == 2 && textIs(j["resources"].at(0)["name"], "late"));
    }

    Array<uint8_t> readBytes(const String& path) {
        Array<uint8_t> out;
        if(std::FILE* f = std::fopen(path.cStr(), "rb")) {
            uint8_t buffer[4096];
            for(size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) out.insert(out.end(), buffer, buffer + n);
            std::fclose(f);
        }
        return out;
    }

    uint32_t addContent(GpuCaptureToken at, uint64_t size, const void* data, const char* missing = nullptr,
                        GpuCaptureContentKind kind = GpuCaptureContentKind::BUFFER) {
        GpuCaptureContent c;
        c.kind = kind;
        c.size = size;
        c.missing = missing;
        return hooks.contentAdd(at, &c, data);
    }

    /// 내용 k 의 바이트가 want 인가(.bin 의 "at" 자리).
    bool bytesAre(const Json& list, size_t k, const Array<uint8_t>& bin, const void* want, size_t size) {
        if(k >= list.size() || !list.at(k).find("at") || size_t(list.at(k).value("size", 0)) != size) return false;
        const size_t at = size_t(list.at(k).value("at", 0));
        return at % 16 == 0 && at + size <= bin.size() && std::memcmp(bin.data() + at, want, size) == 0;
    }

    void testContents() {
        const String path = pathOf("contents.json"), binPath = pathOf("contents.bin");
        uint8_t a[20], b[20], late[48];
        for(uint32_t i = 0; i < 20; ++i) { a[i] = uint8_t(i + 1); b[i] = uint8_t(200 - i); }
        for(uint32_t i = 0; i < 48; ++i) late[i] = uint8_t(i * 5);
        beginCapture(path);
        void* node = openNode("contents");
        const GpuCaptureToken end{ node, GPU_CAPTURE_NODE_LEVEL };
        GpuCaptureToken t = hooks.commandBegin(node, GpuCaptureOp::LOW_LEVEL);   // 줄이 아니라 뒤 명령의 번호를 당김
        hooks.commandSent(t);
        t = hooks.commandBegin(node, GpuCaptureOp::BIND_SET);
        GpuCaptureResource r;
        r.serial = 70;
        r.type = GpuCaptureResourceType::UNIFORM_BUFFER;
        r.name = "묶은 것";
        GpuCaptureContent c;
        c.kind = GpuCaptureContentKind::UNIFORM;
        c.resource = &r;
        c.slot = 1;
        c.element = 3;
        c.size = 20;
        CHECK(hooks.contentAdd(t, &c, a) == 0);   // 바로 준 것은 채울 번호가 없음
        CHECK(addContent(t, 20, b) == 0);
        CHECK(addContent(t, 20, a) == 0);         // 첫째와 같은 바이트
        c = GpuCaptureContent();
        c.kind = GpuCaptureContentKind::COLOR;
        c.slot = 2;
        c.format = "RGBA8_UNORM";
        c.width = 4;
        c.height = 3;
        c.mip = 1;
        c.layer = 5;
        c.size = 48;
        const uint32_t first = hooks.contentAdd(end, &c, nullptr);
        const uint32_t second = addContent(end, 20, nullptr);
        const uint32_t wrongSize = addContent(end, 20, nullptr);
        const uint32_t broken = addContent(end, 20, nullptr);
        CHECK(first && second && wrongSize && broken && first != second);
        CHECK(addContent(end, 0, nullptr, "못 읽음") == 0);
        hooks.nodeClose(node);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);   // 읽어 오는 것을 기다림
        hooks.contentData(second, b, 20, nullptr);        // 거꾸로 옴
        hooks.contentData(wrongSize, b, 19, nullptr);
        hooks.contentData(broken, nullptr, 0, "gone");
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);
        hooks.contentData(first, late, 48, nullptr);
        hooks.contentData(first, a, 20, "twice");         // 이미 끝난 번호
        CHECK(hooks.poll() == GpuCapturePoll::DONE);

        Json j = readJson(path);
        const Array<uint8_t> bin = readBytes(binPath);
        CHECK(j.isObject());
        if(!j.isObject()) return;
        CHECK(textIs(j["data"]["file"], "contents.bin") && size_t(j["data"].value("bytes", 0)) == bin.size() && !j["data"].contains("dropped"));
        Json& list = j["nodes"].at(0)["contents"];
        CHECK(list.size() == 8);
        if(list.size() != 8) return;
        CHECK(bytesAre(list, 0, bin, a, 20) && bytesAre(list, 1, bin, b, 20) && bytesAre(list, 2, bin, a, 20));
        CHECK(list.at(0).value("at", -1) == list.at(2).value("at", -2) && list.at(0).value("at", 0) != list.at(1).value("at", 0));
        CHECK(textIs(list.at(0)["kind"], "uniform") && list.at(0).value("slot", 0) == 1 && list.at(0).value("element", 0) == 3);
        CHECK(list.at(0).value("command", -1) == 0 && list.at(0).value("resource", -1) == 0 && textIs(j["resources"].at(0)["name"], "묶은 것"));
        CHECK(bytesAre(list, 3, bin, late, 48) && bytesAre(list, 4, bin, b, 20));
        CHECK(textIs(list.at(3)["kind"], "color") && textIs(list.at(3)["format"], "RGBA8_UNORM") && !list.at(3).contains("command"));
        CHECK(list.at(3).value("width", 0) == 4 && list.at(3).value("height", 0) == 3 && list.at(3).value("mip", 0) == 1
              && list.at(3).value("layer", 0) == 5 && list.at(3).value("slot", 0) == 2);
        CHECK(textIs(list.at(5)["missing"], "unexpected size") && !list.at(5).contains("at"));
        CHECK(textIs(list.at(6)["missing"], "gone") && textIs(list.at(7)["missing"], "못 읽음"));
    }

    void testContentLimit() {
        const String path = pathOf("limit.json");
        uint8_t a[40] = { 1 }, b[40] = { 2 }, small[8] = { 3 };
        beginCapture(path, 1, 64);
        void* node = openNode("limit");
        const GpuCaptureToken end{ node, GPU_CAPTURE_NODE_LEVEL };
        CHECK(addContent(end, 40, a) == 0);
        CHECK(addContent(end, 40, b) == 0);        // 넘음
        CHECK(addContent(end, 40, nullptr) == 0);  // 넘음(기다릴 것도 없음)
        CHECK(addContent(end, 40, a) == 0);        // 이미 쓴 바이트는 상한을 쓰지 않음
        CHECK(addContent(end, 8, small) == 0);     // 남은 자리에 드는 것은 담음
        CHECK(addContent(end, UINT64_MAX, nullptr) == 0);
        hooks.nodeClose(node);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        Json j = readJson(path);
        const Array<uint8_t> bin = readBytes(pathOf("limit.bin"));
        CHECK(j.isObject());
        if(!j.isObject()) return;
        Json& list = j["nodes"].at(0)["contents"];
        CHECK(list.size() == 6 && j["data"].value("dropped", 0) == 3 && j["data"].value("maxBytes", 0) == 64);
        if(list.size() != 6) return;
        CHECK(bytesAre(list, 0, bin, a, 40) && bytesAre(list, 3, bin, a, 40) && bytesAre(list, 4, bin, small, 8));
        for(size_t k : { size_t(1), size_t(2), size_t(5) }) CHECK(textIs(list.at(k)["missing"], "over the size limit") && !list.at(k).contains("at"));
    }

    void testContentDrop() {
        const String path = pathOf("gone.json"), binPath = pathOf("gone.bin");
        const uint8_t a[16] = { 7 }, stale[16] = { 9 };
        beginCapture(path);
        void* node = openNode("gone");
        addContent({ node, GPU_CAPTURE_NODE_LEVEL }, 16, a);
        const uint32_t old = addContent({ node, GPU_CAPTURE_NODE_LEVEL }, 16, nullptr);
        CHECK(exists(binPath));
        hooks.nodeClose(node);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);
        hooks.abort();
        CHECK(hooks.poll() == GpuCapturePoll::IDLE);
        CHECK(!exists(path) && !exists(binPath));
        hooks.contentData(old, stale, 16, nullptr);   // 버린 캡처의 늦은 읽기
        CHECK(!exists(binPath));

        beginCapture(path);   // 다음 캡처를 옛 번호가 채우지 않음
        node = openNode("next");
        const uint32_t fresh = addContent({ node, GPU_CAPTURE_NODE_LEVEL }, 16, nullptr);
        CHECK(fresh && fresh != old);
        hooks.nodeClose(node);
        hooks.end();
        hooks.contentData(old, stale, 16, nullptr);
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);
        hooks.contentData(fresh, a, 16, nullptr);
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        Json j = readJson(path);
        CHECK(j.isObject() && bytesAre(j["nodes"].at(0)["contents"], 0, readBytes(binPath), a, 16));

        beginCapture(pathOf("no_such_folder/y.json"));   // .bin 을 못 엶
        node = openNode("lost");
        addContent({ node, GPU_CAPTURE_NODE_LEVEL }, 16, a);
        hooks.nodeClose(node);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::WRITE_FAILED);

        const String other = pathOf("name.capture");   // .json 이 아닌 이름은 뒤에 붙임, 내용이 없으면 .bin 도 없음
        beginCapture(other);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE && !exists(pathOf("name.capture.bin")));
        beginCapture(other);
        node = openNode("x");
        addContent({ node, GPU_CAPTURE_NODE_LEVEL }, 16, a);
        hooks.nodeClose(node);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE && exists(pathOf("name.capture.bin")));
    }

    void beginRecent(uint32_t frames, GpuCaptureScope scope = GpuCaptureScope::RECENT) {
        const GpuCaptureBegin info{ "", scope, 1, 0, frames };
        hooks.begin(&info);
    }

    void outsideCommand() { hooks.commandSent(hooks.commandBegin(GPU_CAPTURE_OUTSIDE, GpuCaptureOp::UPDATE)); }

    void testRecent() {
        static const char* const NAMES[7] = { "f0", "f1", "f2", "f3", "f4", "f5", "f6" };
        const String path = pathOf("recent.json");
        beginRecent(3);
        for(uint32_t i = 0; i < 6; ++i) {
            outsideCommand();
            recordNode(openNode(NAMES[i], false, i), i);
            hooks.frame(10 + i);
            if(i == 4) hooks.frame(100);                  // 사이의 빈 프레임
        }
        for(uint32_t i = 0; i < 10; ++i) hooks.frame(20 + i);   // 빈 프레임은 앞 것을 밀어내지 않음
        outsideCommand();                                 // 끝나지 않은 프레임
        hooks.save(path.cStr());
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        Json j = readJson(path);
        CHECK(j.isObject());
        if(!j.isObject()) return;
        CHECK(textIs(j["capture"], "recent") && j.value("frames", 0) == 4);
        Json& nodes = j["nodes"];
        CHECK(nodes.size() == 7);                         // (갱신 + 노드) 셋 + 끝나지 않은 갱신
        if(nodes.size() != 7) return;
        for(size_t i = 0; i < 7; ++i) {
            CHECK(nodes.at(i).value("frame", -1) == int(i / 2) && nodes.at(i).value("index", -1) == int(i));
            if(i % 2) CHECK(textIs(nodes.at(i)["name"], NAMES[3 + i / 2]) && nodes.at(i).value("run", -1) == int(i / 2));
            else CHECK(textIs(nodes.at(i)["kind"], "outside") && nodes.at(i)["commands"].size() == 1);   // 프레임을 넘어 합쳐지지 않음
        }

        // 기록 중인 병렬 노드가 밀려남 → 닫힐 때까지 살아 있고 파일에는 없음. 그 사이 다른 캡처를 열어도 됨
        beginRecent(1);
        void* late[3];
        for(void*& n : late) n = openNode("late", true);
        hooks.frame(1);
        hooks.nodeClose(openNode("a"));
        hooks.frame(2);                                   // late 셋이 밀려남
        std::thread first(recordNode, late[0], 0u);
        first.join();
        hooks.nodeClose(openNode("b"));
        hooks.frame(3);
        void* kept = openNode("kept", true);
        hooks.save(path.cStr());
        CHECK(hooks.poll() == GpuCapturePoll::CLOSING);
        std::thread threads[3] = { std::thread(recordNode, late[1], 1u), std::thread(recordNode, kept, 2u), std::thread(recordNode, late[2], 0u) };
        for(std::thread& t : threads) t.join();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        j = readJson(path);
        CHECK(j.isObject() && j["nodes"].size() == 2);
        if(j.isObject() && j["nodes"].size() == 2) {
            CHECK(textIs(j["nodes"].at(0)["name"], "b") && textIs(j["nodes"].at(1)["name"], "kept") && j["nodes"].at(1)["commands"].size() == 100);
        }

        beginRecent(2);
        void* dropped = openNode("dropped", true);
        void* serial = openNode("serial");                // 직렬 노드 도중에 다른 캡처를 엶
        beginCapture(path);
        void* fresh = openNode("fresh");
        hooks.nodeClose(serial);
        outsideCommand();                                 // 새 노드의 도중이어야 함
        hooks.nodeClose(fresh);
        std::thread t(recordNode, dropped, 1u);
        t.join();
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        j = readJson(path);
        CHECK(j.isObject() && j["nodes"].size() == 2 && !j.contains("frames"));
        if(j.isObject() && j["nodes"].size() == 2) CHECK(textIs(j["nodes"].at(0)["name"], "fresh") && j["nodes"].at(1).value("during", -1) == 0);

        const GpuCaptureBegin two{ path.cStr(), GpuCaptureScope::FRAME, 5, 0, 0 };   // 이어지는 프레임: 밀려나지 않고 번호만
        hooks.begin(&two);
        for(uint32_t i = 0; i < 3; ++i) {
            hooks.nodeClose(openNode(NAMES[i]));
            if(i < 2) hooks.frame(6 + i);
        }
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        j = readJson(path);
        CHECK(j.isObject() && j.value("frames", 0) == 3 && j["nodes"].size() == 3);
        if(j.isObject() && j["nodes"].size() == 3) for(int i = 0; i < 3; ++i) CHECK(j["nodes"].at(size_t(i)).value("frame", -1) == i);

        beginRecent(2);                                   // 빈 채로 저장
        hooks.save(path.cStr());
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        j = readJson(path);
        CHECK(j.isObject() && j["nodes"].size() == 0);
    }

    void* openLimited(const char* name, uint32_t limit, bool parallel) {
        const GpuCaptureNode info{ GpuCaptureNodeKind::PASS, name, 1, true, false, parallel, limit };
        return hooks.nodeOpen(&info);
    }

    /// 그리기 draws 개(셋째마다 앞에 검사에 걸린 것 하나). 낸 수를 돌려줌.
    void recordDraws(void* node, uint32_t draws, uint32_t* sent) {
        *sent = 0;
        for(uint32_t i = 0; i < draws; ++i) {
            if(i % 3 == 0) hooks.commandBegin(node, GpuCaptureOp::DRAW);
            const GpuCaptureToken t = hooks.commandBegin(node, i % 2 ? GpuCaptureOp::DRAW_INDIRECT : GpuCaptureOp::DRAW);
            uintArg(t, "i", i);
            *sent += hooks.commandDraw(t);
        }
        hooks.nodeClose(node);
    }

    void testDrawLimit() {
        static constexpr uint32_t LIMITS[4] = { 0, 7, 1000, GPU_CAPTURE_NO_DRAW_LIMIT };
        constexpr uint32_t DRAWS = 200;
        const String path = pathOf("draws.json");
        for(bool parallel : { false, true }) {
            beginCapture(path);
            uint32_t sent[4];
            if(parallel) {
                void* nodes[4];
                for(uint32_t i = 0; i < 4; ++i) nodes[i] = openLimited("same", LIMITS[i], true);
                std::thread threads[4];
                for(uint32_t i = 0; i < 4; ++i) threads[i] = std::thread(recordDraws, nodes[i], DRAWS, &sent[i]);
                for(std::thread& t : threads) t.join();
            }
            else for(uint32_t i = 0; i < 4; ++i) recordDraws(openLimited("same", LIMITS[i], false), DRAWS, &sent[i]);
            hooks.end();
            CHECK(hooks.poll() == GpuCapturePoll::DONE);
            Json j = readJson(path);
            CHECK(j.isObject() && j["nodes"].size() == 4);
            if(!j.isObject() || j["nodes"].size() != 4) return;
            for(uint32_t i = 0; i < 4; ++i) {
                const uint32_t want = LIMITS[i] < DRAWS ? LIMITS[i] : DRAWS;
                CHECK(sent[i] == want);
                const Json& n = j["nodes"].at(i);
                const bool marked = LIMITS[i] != GPU_CAPTURE_NO_DRAW_LIMIT;
                CHECK(n.contains("drawLimit") == marked && n.contains("draws") == marked);
                if(marked) CHECK(uint32_t(n.value("drawLimit", -1)) == LIMITS[i] && uint32_t(n.value("draws", 0)) == DRAWS);
                const Json& list = *n.find("commands");
                CHECK(list.size() == DRAWS + (DRAWS + 2) / 3);
                uint32_t wrong = 0;
                for(size_t k = 0; k < list.size(); ++k) {
                    const Json& c = list.at(k);
                    const bool refused = !c.contains("i");
                    wrong += c.value("skipped", false) != refused || c.value("limited", false) != (!refused && uint32_t(c.value("i", 0)) >= want);
                }
                CHECK(wrong == 0);
            }
        }
    }

    void testDropAndFail() {
        const String dropped = pathOf("dropped.json");
        beginCapture(dropped);
        recordNode(openNode("gone"), 0);
        hooks.abort();
        CHECK(hooks.poll() == GpuCapturePoll::IDLE);
        CHECK(!exists(dropped));

        beginCapture(pathOf("no_such_folder/x.json"));
        recordNode(openNode("lost"), 0);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::WRITE_FAILED);
        CHECK(hooks.poll() == GpuCapturePoll::IDLE);

        const String empty = pathOf("empty.json");   // 실패 뒤에도 다시 열리고, 빈 캡처도 바른 JSON
        beginCapture(empty);
        hooks.end();
        CHECK(hooks.poll() == GpuCapturePoll::DONE);
        const Json j = readJson(empty);
        CHECK(j.isObject() && j.find("nodes") && j.find("nodes")->size() == 0 && j.find("resources") && j.find("resources")->size() == 0);
    }
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : ".";
    testEntry();
    testParallel();
    testArguments();
    testContents();
    testContentLimit();
    testContentDrop();
    testDropAndFail();
    testRecent();
    testDrawLimit();
    static const char* const FILES[] = { "serial.json", "parallel.json", "arguments.json", "empty.json", "contents.json", "contents.bin",
                                         "limit.json", "limit.bin", "gone.json", "gone.bin", "name.capture", "name.capture.bin", "recent.json", "draws.json" };
    for(const char* f : FILES) std::remove(pathOf(f).cStr());
    std::printf("gpucapture: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
