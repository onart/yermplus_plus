// 캡처 모듈(src/gpucapture/yr_gpucapture.cpp, spec-65 FC1) 단위 시험. 엔진 쪽은 이 파일이 흉내 냅니다 — 모듈은 진입(yrGpuCaptureEntry)이
// 채운 함수 표로만 부릅니다.
//   진입 거절(판 다름), 노드 차례(병렬 노드가 뒤섞여 끝나도 연 차례), 기록 스레드 넷이 저마다 적기, 직렬·병렬 결과가 같음("unstable" 만 다름),
//   자원 번호(처음 나온 차례, 뒤에 붙은 이름, 빈 핸들), 실행 번호, 건너뜀·저수준 표시, 노드 밖 갈래(노드 사이·기록 도중), 인자 종류, 닫는 중 기다림,
//   버리기, 쓰기 실패.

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

    void beginCapture(const String& path, uint64_t frame = 1) {
        const GpuCaptureBegin info{ path.cStr(), GpuCaptureScope::RANGE, frame };
        hooks.begin(&info);
    }

    void* openNode(const char* name, bool parallel = false, uint32_t run = 7, GpuCaptureNodeKind kind = GpuCaptureNodeKind::PASS) {
        const GpuCaptureNode info{ kind, name, run, true, false, parallel };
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
        CHECK(j.value("format", 0) == 1 && textIs(j["backend"], "fake") && textIs(j["capture"], "range"));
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
    testDropAndFail();
    static const char* const FILES[] = { "serial.json", "parallel.json", "arguments.json", "empty.json" };
    for(const char* f : FILES) std::remove(pathOf(f).cStr());
    std::printf("gpucapture: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
