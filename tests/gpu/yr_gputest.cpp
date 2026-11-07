#include "yr_gputest.h"
#include "yr_gputest_image.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"

#include <stb_image_write.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {

    RenderPassCreationOptions GpuTestBlock::passOptions() const {
        RenderPassCreationOptions o;
        o.color[0].format = TextureFormat::RGBA8_UNORM;
        o.color[0].clear[3] = 1.0f;
        return o;
    }

    namespace {
        int gExit = 1;

        /// 틀 본체. 렌더 트리거(PRIORITY_RENDER) 뒤에 돌며, 화면 노드 대신 자기 노드를 싱크로 당깁니다.
        class GpuTestRunner final : public Updatee {
        public:
            struct Args {
                std::string block;
                uint32_t width = 640, height = 360;
                std::vector<uint32_t> frames{ 10 };
                std::string out = ".";
                bool list = false;
                std::string error;   // 비어 있지 않으면 인자 오류
            };

            explicit GpuTestRunner(Args a) : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_RENDER + 1), args(std::move(a)),
                startTime(std::chrono::steady_clock::now()) {
                // 끝낼 때(창을 닫은 다음 tick, Graphics::free 전) 블록·노드를 놓고 스스로 지웁니다. 창이 밖에서 닫혀 읽기가 남았으면
                // 그 콜백이 Graphics::free 에서 이 객체를 부르므로 지우지 않습니다(Updator 가 끝에 알리고 지움).
                Context::callOnTerminate([this] {
                    release();
                    if(pending == 0) { delete this; }
                });
            }

        private:
            /// 읽기 요청 하나(콜백의 user).
            struct Request {
                GpuTestRunner* runner;
                uint32_t frame;
                bool depth;
            };

            Args args;
            std::chrono::steady_clock::time_point startTime;
            const GpuTest::Entry* entry = nullptr;
            std::unique_ptr<GpuTestBlock> block;
            std::unique_ptr<PassGraph> node;
            CopyTarget colorTarget, depthTarget;
            std::vector<std::unique_ptr<Request>> requests;
            uint32_t frame = 0;          // 0 = 아직 setup 전
            uint32_t pending = 0;        // 콜백을 기다리는 읽기 수
            uint32_t written = 0;        // 쓴 이미지 수
            int startDelay = 0;          // WebGPU 디바이스가 비동기로 오는 동안 기다릴 tick 수
            bool harnessFailed = false;  // 종료 코드 1
            bool checkFailed = false;    // 종료 코드 2
            bool finished = false;
            std::chrono::steady_clock::time_point waitStart;   // 마지막 찍은 프레임 뒤 기다리기 시작한 시각

            void fail(const char* what) {
                std::printf("[gputest] FAIL %s\n", what);
                std::fflush(stdout);
                harnessFailed = true;
            }

            void release() {
                block.reset();
                node.reset();
                colorTarget = {};
                depthTarget = {};
            }

            void finish() {
                finished = true;
                if(block && !block->passed()) { checkFailed = true; }
                // GPU 자원은 창을 닫기 전(Graphics::free 전)에 놓습니다.
                release();
                gExit = harnessFailed ? 1 : checkFailed ? 2 : 0;
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
                if(!args.list && args.error.empty()) {
                    std::printf("[gputest] block=%s backend=%s size=%ux%u frames=%u images=%u exit=%d time_ms=%lld\n", args.block.c_str(), backendName(),
                        args.width, args.height, uint32_t(args.frames.size()), written, gExit, static_cast<long long>(ms));
                }
                std::fflush(stdout);
                Window::getMainWindow().close();
            }

            static float halfToFloat(uint16_t h) {
                const uint32_t s = (h >> 15) & 1u, e = (h >> 10) & 31u, m = h & 1023u;
                float v;
                if(e == 0) { v = std::ldexp(float(m), -24); }
                else if(e == 31) { v = m ? NAN : INFINITY; }
                else { v = std::ldexp(float(m | 1024u), int(e) - 25); }
                return s ? -v : v;
            }

            /// 읽기 결과를 .yrimg·.png 로 씁니다.
            bool writeImage(const ReadbackResult& r, uint32_t f, bool depth) {
                GpuTestImageHeader h;
                h.width = r.width;
                h.height = r.height;
                h.engineFormat = uint32_t(r.format);
                const size_t texels = size_t(r.width) * r.height;
                std::vector<uint8_t> u8;
                std::vector<float> f32;
                const uint8_t* src = static_cast<const uint8_t*>(r.data);
                switch(r.format) {
                    case TextureFormat::RGBA8_UNORM:
                    case TextureFormat::RGBA8_SRGB:
                        h.channels = 4; u8.assign(src, src + texels * 4); break;
                    case TextureFormat::BGRA8_UNORM:
                    case TextureFormat::BGRA8_SRGB:
                        h.channels = 4; u8.assign(src, src + texels * 4);
                        for(size_t i = 0; i < texels; ++i) { std::swap(u8[i * 4], u8[i * 4 + 2]); }
                        break;
                    case TextureFormat::R8_UNORM: h.channels = 1; u8.assign(src, src + texels); break;
                    case TextureFormat::RG8_UNORM: h.channels = 2; u8.assign(src, src + texels * 2); break;
                    case TextureFormat::R32_FLOAT:
                    case TextureFormat::D32_FLOAT:
                        h.channels = 1; h.type = GpuTestImageHeader::TYPE_FLOAT32; f32.resize(texels); std::memcpy(f32.data(), src, texels * 4); break;
                    case TextureFormat::RGBA16_FLOAT:
                        h.channels = 4; h.type = GpuTestImageHeader::TYPE_FLOAT32; f32.resize(texels * 4);
                        for(size_t i = 0; i < texels * 4; ++i) { uint16_t v; std::memcpy(&v, src + i * 2, 2); f32[i] = halfToFloat(v); }
                        break;
                    case TextureFormat::NONE:
                    case TextureFormat::D24_UNORM_S8_UINT:
                    case TextureFormat::BC4_UNORM:
                    case TextureFormat::BC7_UNORM:
                    case TextureFormat::BC7_SRGB:
                    case TextureFormat::EAC_R11_UNORM:
                    case TextureFormat::ETC2_RGBA8_UNORM:
                    case TextureFormat::ETC2_RGBA8_SRGB:
                    case TextureFormat::ASTC_4X4_UNORM:
                    case TextureFormat::ASTC_4X4_SRGB:
                        std::printf("[gputest] unexpected readback format %u\n", unsigned(r.format));
                        return false;
                }
                const std::string base = args.out + "/" + args.block + "_" + backendName() + "_f" + std::to_string(f) + (depth ? "_depth" : "");
                std::snprintf(h.label, sizeof(h.label), "%s %s f%u %s", args.block.c_str(), backendName(), f, depth ? "depth" : "color");

                FILE* fp = std::fopen((base + ".yrimg").c_str(), "wb");
                if(!fp) { std::printf("[gputest] cannot open %s.yrimg\n", base.c_str()); return false; }
                bool ok = std::fwrite(&h, sizeof(h), 1, fp) == 1;
                if(h.type == GpuTestImageHeader::TYPE_UNORM8) { ok = ok && std::fwrite(u8.data(), 1, u8.size(), fp) == u8.size(); }
                else { ok = ok && std::fwrite(f32.data(), 4, f32.size(), fp) == f32.size(); }
                ok = std::fclose(fp) == 0 && ok;
                if(!ok) { std::printf("[gputest] write failed %s.yrimg\n", base.c_str()); return false; }

                // 눈으로 볼 PNG. float 는 유한값의 최소~최대를 0~255 로 펼칩니다(깊이), RGBA16F 는 0~1 을 자릅니다.
                if(h.type == GpuTestImageHeader::TYPE_FLOAT32) {
                    u8.resize(f32.size());
                    float lo = INFINITY, hi = -INFINITY;
                    if(h.channels == 1) {
                        for(float v : f32) { if(std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); } }
                    }
                    for(size_t i = 0; i < f32.size(); ++i) {
                        float v = f32[i];
                        if(h.channels == 1) { v = hi > lo ? (v - lo) / (hi - lo) : 0.0f; }
                        v = std::isfinite(v) ? std::min(std::max(v, 0.0f), 1.0f) : 0.0f;
                        u8[i] = uint8_t(std::lround(v * 255.0f));
                    }
                }
                if(!stbi_write_png((base + ".png").c_str(), int(h.width), int(h.height), int(h.channels), u8.data(), int(h.width * h.channels))) {
                    std::printf("[gputest] png write failed %s.png\n", base.c_str());
                    return false;
                }
                ++written;
                return true;
            }

            static void onReadback(const ReadbackResult& r, void* user) {
                Request* q = static_cast<Request*>(user);
                GpuTestRunner* self = q->runner;
                --self->pending;
                if(r.result != GfxResult::OK || !r.data) {
                    std::printf("[gputest] readback failed frame %u %s result %u\n", q->frame, q->depth ? "depth" : "color", unsigned(r.result));
                    std::fflush(stdout);
                    self->harnessFailed = true;
                    return;
                }
                if(!self->writeImage(r, q->frame, q->depth)) { self->harnessFailed = true; }
                if(self->block) {
                    const bool ok = q->depth ? self->block->checkDepth(q->frame, r) : self->block->check(q->frame, r);
                    if(!ok) {
                        std::printf("[gputest] block check failed frame %u %s\n", q->frame, q->depth ? "depth" : "color");
                        self->checkFailed = true;
                    }
                }
                std::fflush(stdout);
            }

            void request(const CopyTarget& t, uint32_t f, bool depth) {
                requests.push_back(std::unique_ptr<Request>(new Request{ this, f, depth }));
                ++pending;
                Graphics::readback(t, onReadback, requests.back().get());
            }

            bool setup() {
                for(const GpuTest::Entry* e = GpuTest::blocks; e->name; ++e) {
                    if(args.block == e->name) { entry = e; break; }
                }
                if(!entry) { fail(("unknown block: " + args.block + " (--list)").c_str()); return false; }
                block.reset(entry->create());
                if(!block) { fail("block create"); return false; }
                RenderPassCreationOptions o = block->passOptions();
                o.width = args.width;
                o.height = args.height;
                o.color[0].copySource = true;
                RenderPass pass = Graphics::createRenderPass(o);
                if(!pass) { fail("createRenderPass"); return false; }
                node.reset(new PassGraph(pass));
                if(!block->setup(*node)) { fail("block setup"); return false; }
                colorTarget = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                if(!colorTarget) { fail("createColorCopyTarget"); return false; }
                if(o.depth.format != TextureFormat::NONE && o.depth.copySource) {
                    depthTarget = Graphics::createDepthCopyTarget(pass, CopyTargetKind::BUFFER);
                    if(!depthTarget) { fail("createDepthCopyTarget"); return false; }
                }
                std::printf("[gputest] block=%s backend=%s size=%ux%u\n", entry->name, backendName(), args.width, args.height);
                std::fflush(stdout);
                return true;
            }

            void update(std::chrono::nanoseconds) override {
                if(finished) { return; }
                if(args.list) {
                    for(const GpuTest::Entry* e = GpuTest::blocks; e->name; ++e) { std::printf("%-12s %s\n", e->name, e->description); }
                    finish();
                    return;
                }
                if(!args.error.empty()) { fail(args.error.c_str()); finish(); return; }
                if(frame == 0) {
                    if(startDelay == 0 && std::strcmp(backendName(), "webgpu") == 0) { startDelay = 60; }
                    if(startDelay > 1) { --startDelay; return; }
                    if(!setup()) { finish(); return; }
                    frame = 1;
                    return;
                }
                const uint32_t last = args.frames.back();
                if(frame <= last) {
                    block->update(frame);
                    const bool capture = std::binary_search(args.frames.begin(), args.frames.end(), frame);
                    if(capture) {
                        node->copyColorAfter(0, colorTarget);
                        if(depthTarget) { node->copyDepthAfter(depthTarget); }
                    }
                    node->run(uint64_t(Context::frameSN));
                    // 읽기는 요청한 순간까지 낸 GPU 일을 봅니다. 노드가 방금 제출했으므로 같은 tick 에 요청합니다.
                    if(capture) {
                        request(colorTarget, frame, false);
                        if(depthTarget) { request(depthTarget, frame, true); }
                    }
                    ++frame;
                    return;
                }
                if(pending == 0 && !block->busy()) { finish(); return; }
                // 화면 노드가 없어 vsync 도 없으므로 기다리는 tick 은 아주 빨리 돕니다. 한도는 프레임 수가 아니라 시각으로 둡니다.
                const auto now = std::chrono::steady_clock::now();
                if(frame == last + 1) { waitStart = now; }
                if(now - waitStart > std::chrono::seconds(20)) { fail("timeout waiting for readbacks"); finish(); return; }
                // 기다리는 동안에도 노드는 돌리지 않습니다(마지막 찍은 프레임 뒤로 장면을 바꾸지 않음). 블록 자기 일은 update 로 받습니다.
                block->update(frame);
                ++frame;
            }
        };

        GpuTestRunner::Args parseArgs(int argc, char** argv) {
            GpuTestRunner::Args a;
            auto need = [&](int& i, const char* opt) -> const char* {
                if(i + 1 >= argc) { a.error = std::string(opt) + " needs a value"; return nullptr; }
                return argv[++i];
            };
            for(int i = 1; i < argc && a.error.empty(); ++i) {
                const std::string s = argv[i];
                if(s == "--list") { a.list = true; }
                else if(s == "--block") { if(const char* v = need(i, "--block")) { a.block = v; } }
                else if(s == "--out") { if(const char* v = need(i, "--out")) { a.out = v; } }
                else if(s == "--size") {
                    const char* v = need(i, "--size");
                    unsigned w = 0, h = 0;
                    char tail = 0;
                    if(v && (std::sscanf(v, "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192)) { a.error = std::string("bad --size ") + v; }
                    else if(v) { a.width = w; a.height = h; }
                }
                else if(s == "--frames") {
                    const char* v = need(i, "--frames");
                    if(!v) { break; }
                    a.frames.clear();
                    const char* p = v;
                    while(*p && a.error.empty()) {
                        char* end = nullptr;
                        const unsigned long n = std::strtoul(p, &end, 10);
                        if(end == p || n == 0 || n > 100000) { a.error = std::string("bad --frames ") + v; break; }
                        a.frames.push_back(uint32_t(n));
                        p = end;
                        if(*p == ',') { ++p; }
                        else if(*p) { a.error = std::string("bad --frames ") + v; }
                    }
                    std::sort(a.frames.begin(), a.frames.end());
                    a.frames.erase(std::unique(a.frames.begin(), a.frames.end()), a.frames.end());
                    if(a.frames.empty() && a.error.empty()) { a.error = "empty --frames"; }
                }
                else { a.error = "unknown argument: " + s; }
            }
            if(a.error.empty() && !a.list && a.block.empty()) { a.error = "--block <name> or --list is required"; }
            return a;
        }
    }

    void GpuTest::start(int argc, char** argv) {
        gExit = 1;
        new GpuTestRunner(parseArgs(argc, argv));   // Updator 가 끝날 때 지움(GPU 자원은 finish 가 먼저 놓음)
    }

    int GpuTest::exitCode() {
        return gExit;
    }
}
