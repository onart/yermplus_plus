#include "yr_gputest.h"
#include "yr_gputest_image.h"
#include "yr_gputest_lock.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_file.h"

#include <stb_image_write.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_string.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// 웹 배관(spec-04n G8d): 결과 파일은 시험 서버(scripts/gputest_server.py)로 비동기 fetch POST, 끝에 종료 코드.
// 인자는 URL 쿼리 ?yr_args=... 하나(공백으로 자름).
EM_JS_DEPS(yr_gputest, "$UTF8ToString,$stringToNewUTF8");
EM_JS(void, yr_gputest_post, (const char* name, const void* data, int size), {
    if (!Module.yrGputest) { Module.yrGputest = { pending: 0, failed: 0 }; }
    const st = Module.yrGputest;
    const body = HEAPU8.slice(data, data + size);
    st.pending++;
    fetch('/gputest/file/' + encodeURIComponent(UTF8ToString(name)), { method: 'POST', body: body })
        .then((r) => { if (!r.ok) { st.failed++; } })
        .catch(() => { st.failed++; })
        .finally(() => { st.pending--; });
});
EM_JS(int, yr_gputest_pending, (), { return Module.yrGputest ? Module.yrGputest.pending : 0; });
EM_JS(int, yr_gputest_failed, (), { return Module.yrGputest ? Module.yrGputest.failed : 0; });
EM_JS(void, yr_gputest_exit, (int code, const char* summary), {
    fetch('/gputest/exit?code=' + code, { method: 'POST', body: UTF8ToString(summary) }).catch(() => {});
});
EM_JS(char*, yr_gputest_query_args, (), {
    const v = new URLSearchParams(location.search).get('yr_args');
    return v === null ? 0 : stringToNewUTF8(v);
});
#endif

namespace yr {

    RenderPassCreationOptions GpuTestBlock::passOptions() const {
        RenderPassCreationOptions o;
        o.color[0].format = TextureFormat::RGBA8_UNORM;
        o.color[0].clear[3] = 1.0f;
        return o;
    }

    namespace {
        int gExit = 1;
        GpuTestLock gLock;        // windowOptions 가 잡고, 프로세스 끝(정적 소멸, Graphics::free 뒤)에 놓음
        String gLockNote;    // 요약 줄에 붙임(lock=shared|exclusive lock_wait_ms=N · lock=parent, 잠금 없는 플랫폼은 빔)
        String gSkipped;     // GpuTest::skipped 의 기능들(쉼표) — 요약 줄 skip=
        String gNotImpl;     // GpuTest::notImplemented 의 것들(쉼표) — 요약 줄 notimpl=

        void addName(String& list, const char* name) {
            const String n(name);
            for (size_t i = 0; i < list.size();) {
                size_t e = list.find(',', i);
                if (e == String::NPOS) { e = list.size(); }
                if (list.view().substr(i, e - i) == n.view()) { return; }
                i = e + 1;
            }
            if (!list.empty()) { list += ','; }
            list += n.view();
        }

        /// 틀 본체. 렌더 트리거(PRIORITY_RENDER) 뒤에 돌며, 화면 노드 대신 자기 노드를 싱크로 당깁니다.
        class GpuTestRunner final : public Updatee {
        public:
            struct Args {
                String block;
                uint32_t width = 640, height = 360;
                Array<uint32_t> frames{ 10 };
                String out = ".";
                String stagePack;   // --stage-pack: 블록보다 먼저 붙이는 파일 팩(장·머티리얼을 다시 빌드 없이 — spec-23 TR)
                uint32_t gpuCapture = 0;   // --gpu-capture: 명령 목록을 잡을 프레임(0 = 안 잡음, spec-65 FC)
                uint32_t gpuCaptureRecent = 0;   // --gpu-capture-recent: 돌려 둘 프레임 수(0 = 안 함)
                bool list = false;
                String error;   // 비어 있지 않으면 인자 오류
            };

            explicit GpuTestRunner(Args a) : Updatee(Duration::zero(), PRIORITY_RENDER + 1), args(std::move(a)),
                startTime(TimePoint::now()) {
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
            TimePoint startTime;
            const GpuTest::Entry* entry = nullptr;
            UniquePtr<GpuTestBlock> block;
            UniquePtr<PassGraph> node;
            CopyTarget colorTarget, depthTarget;
            Array<UniquePtr<Request>> requests;
            uint32_t frame = 0;          // 0 = 아직 setup 전
            uint32_t pending = 0;        // 콜백을 기다리는 읽기 수
            uint32_t written = 0;        // 쓴 이미지 수
            bool deviceWaiting = false;  // 장치 준비를 기다리는 중(WebGPU 는 어댑터·장치가 비동기로 옴)
            TimePoint deviceWaitStart;   // 장치를 기다리기 시작한 시각
            bool captureArmed = false;   // --gpu-capture 를 걸었고 결과를 아직 안 봄
            bool harnessFailed = false;  // 종료 코드 1
            bool checkFailed = false;    // 종료 코드 2(검증 계층 오류 gfxValidationErrorCount 가 하나라도 났어도 2)
            bool finished = false;       // 블록·노드를 놓음(웹은 보내기를 기다리는 중일 수 있음)
            bool closed = false;         // 창을 닫음
            TimePoint waitStart;   // 마지막 찍은 프레임 뒤 기다리기 시작한 시각
            // 대기 꼴(spec-49 EL): 틀이 일하는 동안(장치 기다림·찍기·읽기·끝내기) 루프가 돌게 쥡니다. 찍기와 읽기가 끝나 블록만 일할 때(busy)는
            // 놓아 블록이 잠·깨움을 잴 수 있게 합니다(블록은 끝나면 Context::wake). 늘 도는 꼴에서는 아무 일도 하지 않습니다.
            UniquePtr<FrameHold> hold = makeUnique<FrameHold>();
            TimePoint finishTime;
            static constexpr int DEVICE_WAIT_S = 15;   // 장치 준비 한도(초)

            void fail(const char* what) {
                std::printf("[gputest] FAIL %s\n", what);
                std::fflush(stdout);
                harnessFailed = true;
            }

            // ---- --gpu-capture(spec-65 FC): 프레임 N 의 tick 전체(update 와 노드 실행)를 captureFrame 으로 잡음 ----
            String capturePath() const { return args.out + "/" + captureName(); }
            String captureName() const { return args.block + "_" + backendName() + "_f" + String::number(args.gpuCapture) + ".gpucapture.json"; }

            /// 프레임 N 의 앞 tick 끝에서 겁니다(다음 tick 시작에 열림).
            void armCapture(uint32_t nextFrame) {
                if(!args.gpuCapture || nextFrame != args.gpuCapture) return;
                const GfxReason r = GpuCapture::captureFrame(capturePath());
                if(r != GfxReason::NONE) { fail(("--gpu-capture (reason " + String::number(uint32_t(r)) + ")").cStr()); }
                else { captureArmed = true; }
            }

            /// 웹: 가상 파일의 캡처를 시험 서버로 보냄. 다른 데서는 할 일이 없음.
            bool emitCapture(const String& file, const String& fileName) {
#ifdef __EMSCRIPTEN__
                // 목록(.json)과 내용(.bin, 담은 것이 없으면 없음)
                for(int k = 0; k < 2; ++k) {
                    String path(file.view()), name(fileName.view());
                    if(k) {
                        path = String(path.cStr(), path.size() - 5) + ".bin";
                        name = String(name.cStr(), name.size() - 5) + ".bin";
                    }
                    FILE* fp = std::fopen(path.cStr(), "rb");
                    if(!fp && k) break;
                    Array<uint8_t> bytes;
                    bool ok = fp != nullptr;
                    if(fp) {
                        std::fseek(fp, 0, SEEK_END);
                        bytes.resize(size_t(std::ftell(fp)));
                        std::fseek(fp, 0, SEEK_SET);
                        ok = std::fread(bytes.data(), 1, bytes.size(), fp) == bytes.size();
                        std::fclose(fp);
                    }
                    if(!ok || !emitFile(name, bytes)) { return false; }
                }
#else
                (void)file;
                (void)fileName;
#endif
                return true;
            }

            /// 잡던 것이 다 끝났는가(끝났으면 결과를 한 번 봄). 웹은 가상 파일을 시험 서버로 보냄.
            bool captureSettled() {
                if(!captureArmed) return true;
                GfxReason r = GfxReason::NONE;
                if(!GpuCapture::isDone(&r)) return false;
                captureArmed = false;
                if(r != GfxReason::NONE) { fail(("--gpu-capture result (reason " + String::number(uint32_t(r)) + ")").cStr()); return true; }
                if(!emitCapture(capturePath(), captureName())) { fail("--gpu-capture: cannot read the file back"); }
                return true;
            }

            void release() {
                hold.reset();
                block.reset();
                node.reset();
                colorTarget = {};
                depthTarget = {};
            }

            /// GPU 측정 결과 줄(spec-29 GT ④b — testrec 이 perf 시험에서 읽어 <시험>.<플랫폼>.gpu.tsv 로): 측정이 켜져 있으면 머리
            /// "[gpu] reason <N> tiled <0|1>" 뒤 노드·구간마다 "[gpu] <이름>\t<avg>\t<last>\t<samples>\t<statsReason>\t<통계 다섯>". 꺼졌으면 없음.
            static void printGpuProfile() {
                const GpuProfile p = Context::gpuProfile();
                if(p.reason == GfxReason::GPU_PROFILE_DISABLED) return;
                std::printf("[gpu] reason %u tiled %d\n", unsigned(p.reason), p.tiled ? 1 : 0);
                for(const GpuProfileEntry& e : p.entries) {
                    std::printf("[gpu] %s\t%.6f\t%.6f\t%u\t%u\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\n", e.name, double(e.averageMs), double(e.lastMs), e.samples,
                                e.statsReason, e.vertexInvocations, e.fragmentInvocations, e.computeInvocations, e.clippingInputPrimitives,
                                e.clippingOutputPrimitives);
                }
                std::fflush(stdout);
            }

            void finish() {
                finished = true;
                if(block && !block->passed()) { checkFailed = true; }
                if(args.gpuCaptureRecent && (harnessFailed || checkFailed || gfxValidationErrorCount() != 0)) {   // 실패했으면 돌려 둔 목록을 남김
                    const String name = args.block + "_" + backendName() + ".recent.gpucapture.json", path = args.out + "/" + name;
                    const GfxReason r = GpuCapture::saveRecent(path);   // 병렬 기록이 남았으면 그래픽스를 내릴 때 마저 씀
                    if(r != GfxReason::NONE || !emitCapture(path, name)) { std::printf("[gputest] recent commands not saved (reason %u)\n", unsigned(r)); }
                }
                printGpuProfile();   // 블록을 놓기 전(블록이 소멸자에서 측정을 끌 수 있음)
                // GPU 자원은 창을 닫기 전(Graphics::free 전)에 놓습니다.
                release();
                finishTime = TimePoint::now();
#ifdef __EMSCRIPTEN__
                // 보낸 파일이 다 갈 때까지 창을 닫지 않습니다(update 의 finished 가지).
#else
                close();
#endif
            }

            /// 종료 코드를 정하고 요약을 남긴 뒤 창을 닫습니다. 웹은 서버에 종료 코드를, android 는 gputest_exit.txt 를 남깁니다.
            void close() {
                gExit = harnessFailed ? 1 : (checkFailed || gfxValidationErrorCount() != 0) ? 2 : 0;
                const auto ms = (finishTime - startTime).milliseconds();
                char summary[512] = {};
                if(!args.list && args.error.empty()) {
                    std::snprintf(summary, sizeof(summary), "[gputest] block=%s backend=%s size=%ux%u frames=%u images=%u exit=%d time_ms=%lld alerts=%u validation=%u%s%s%s%s%s%s",
                        args.block.cStr(), backendName(), args.width, args.height, uint32_t(args.frames.size()), written, gExit, static_cast<long long>(ms), debugAlertCount(), gfxValidationErrorCount(),
                        gSkipped.empty() ? "" : " skip=", gSkipped.cStr(), gNotImpl.empty() ? "" : " notimpl=", gNotImpl.cStr(),
                        gLockNote.empty() ? "" : " ", gLockNote.cStr());
                    std::printf("%s\n", summary);
                }
                else if(!args.error.empty()) {   // 인자 오류: 요약 자리에 오류를(android 스크립트가 gputest_exit.txt 둘째 줄을 찍음)
                    std::snprintf(summary, sizeof(summary), "[gputest] bad arguments: %s exit=%d", args.error.cStr(), gExit);
                }
                std::fflush(stdout);
#ifdef __EMSCRIPTEN__
                yr_gputest_exit(gExit, summary);
#elif defined(YR_PLATFORM_ANDROID)
                // 앱은 종료 코드를 돌려줄 수 없으므로 스크립트(gputest_android)가 이 파일을 기다립니다.
                if(FILE* fp = std::fopen((args.out + "/gputest_exit.txt").cStr(), "w")) {
                    std::fprintf(fp, "%d\n%s\n", gExit, summary);
                    std::fclose(fp);
                }
#endif
                closed = true;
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
                Array<uint8_t> u8;
                Array<float> f32;
                const uint8_t* src = static_cast<const uint8_t*>(r.data);
                switch(r.format) {
                    case TextureFormat::RGBA8_UNORM:
                    case TextureFormat::RGBA8_SRGB:
                        h.channels = 4; u8.assign(src, texels * 4); break;
                    case TextureFormat::BGRA8_UNORM:
                    case TextureFormat::BGRA8_SRGB:
                        h.channels = 4; u8.assign(src, texels * 4);
                        for(size_t i = 0; i < texels; ++i) { std::swap(u8[i * 4], u8[i * 4 + 2]); }
                        break;
                    case TextureFormat::R8_UNORM: h.channels = 1; u8.assign(src, texels); break;
                    case TextureFormat::RG8_UNORM: h.channels = 2; u8.assign(src, texels * 2); break;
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
                const String base = args.block + "_" + backendName() + "_f" + String::number(f) + (depth ? "_depth" : "");
                std::snprintf(h.label, sizeof(h.label), "%s %s f%u %s", args.block.cStr(), backendName(), f, depth ? "depth" : "color");

                Array<uint8_t> file(sizeof(h));
                std::memcpy(file.data(), &h, sizeof(h));
                if(h.type == GpuTestImageHeader::TYPE_UNORM8) { file.insert(file.end(), u8.begin(), u8.end()); }
                else {
                    const uint8_t* fb = reinterpret_cast<const uint8_t*>(f32.data());
                    file.insert(file.end(), fb, fb + f32.size() * 4);
                }
                if(!emitFile(base + ".yrimg", file)) { return false; }

                // 눈으로 볼 PNG. float 는 유한값의 최소~최대를 0~255 로 펼칩니다(깊이), RGBA16F 는 0~1 을 자릅니다.
                if(h.type == GpuTestImageHeader::TYPE_FLOAT32) {
                    u8.resize(f32.size());
                    float lo = INFINITY, hi = -INFINITY;
                    if(h.channels == 1) {
                        for(float v : f32) { if(std::isfinite(v)) { lo = yr::min(lo, v); hi = yr::max(hi, v); } }
                    }
                    for(size_t i = 0; i < f32.size(); ++i) {
                        float v = f32[i];
                        if(h.channels == 1) { v = hi > lo ? (v - lo) / (hi - lo) : 0.0f; }
                        v = std::isfinite(v) ? yr::min(yr::max(v, 0.0f), 1.0f) : 0.0f;
                        u8[i] = uint8_t(std::lround(v * 255.0f));
                    }
                }
                Array<uint8_t> png;
                auto sink = [](void* ctx, void* data, int size) {
                    auto* v = static_cast<Array<uint8_t>*>(ctx);
                    v->insert(v->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
                };
                if(!stbi_write_png_to_func(sink, &png, int(h.width), int(h.height), int(h.channels), u8.data(), int(h.width * h.channels))) {
                    std::printf("[gputest] png encode failed %s.png\n", base.cStr());
                    return false;
                }
                if(!emitFile(base + ".png", png)) { return false; }
                ++written;
                return true;
            }

            /// 결과 파일 하나. PC·android 는 --out 디렉터리에 쓰고, 웹은 시험 서버로 보냅니다(비동기, finish 가 다 갈 때까지 기다림).
            bool emitFile(const String& name, const Array<uint8_t>& bytes) {
#ifdef __EMSCRIPTEN__
                yr_gputest_post(name.cStr(), bytes.data(), int(bytes.size()));
                return true;
#else
                const String path = args.out + "/" + name;
                FILE* fp = std::fopen(path.cStr(), "wb");
                if(!fp) { std::printf("[gputest] cannot open %s\n", path.cStr()); return false; }
                bool ok = std::fwrite(bytes.data(), 1, bytes.size(), fp) == bytes.size();
                ok = std::fclose(fp) == 0 && ok;
                if(!ok) { std::printf("[gputest] write failed %s\n", path.cStr()); }
                return ok;
#endif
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
                requests.pushBack(UniquePtr<Request>(new Request{ this, f, depth }));
                ++pending;
                Graphics::readback(t, onReadback, requests.back().get());
            }

            bool setup() {
                for(const GpuTest::Entry* e = GpuTest::blocks; e->name; ++e) {
                    if(args.block == e->name) { entry = e; break; }
                }
                if(!entry) { fail(("unknown block: " + args.block + " (--list)").cStr()); return false; }
                // 팩은 붙인 순서로 찾으므로 블록이 붙이는 내장 팩(yr_gputest_stages 등)보다 앞에 섬
                if(!args.stagePack.empty() && !attachAssetPack(args.stagePack.cStr())) {
                    fail(("--stage-pack " + args.stagePack + " (reason " + String::number(uint32_t(lastAssetReason())) + ")").cStr());
                    return false;
                }
                if(args.gpuCapture) { (void)GpuCapture::prepare(); }   // 블록과 틀의 패스보다 먼저(타깃 내용까지 담음). 안 되면 armCapture 가 알림
                if(args.gpuCaptureRecent) {
                    const GfxReason r = GpuCapture::keepRecent(args.gpuCaptureRecent);
                    if(r != GfxReason::NONE) { fail(("--gpu-capture-recent (reason " + String::number(uint32_t(r)) + ")").cStr()); return false; }
                }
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

            void update(Duration) override {
                if(closed) { return; }
                const bool blockOnly = !finished && block && frame > args.frames.back() && pending == 0 && block->busy();
                if(blockOnly) { hold.reset(); }
                else if(!hold) { hold = makeUnique<FrameHold>(); }
                if(finished) {
#ifdef __EMSCRIPTEN__
                    if(yr_gputest_pending() > 0 && TimePoint::now() - finishTime < Duration::s(30)) { return; }
                    if(yr_gputest_pending() > 0 || yr_gputest_failed() > 0) {
                        std::printf("[gputest] FAIL upload: %d pending, %d failed\n", yr_gputest_pending(), yr_gputest_failed());
                        harnessFailed = true;
                    }
#endif
                    close();
                    return;
                }
                if(args.list) {
                    for(const GpuTest::Entry* e = GpuTest::blocks; e->name; ++e) { std::printf("%-12s %s\n", e->name, e->description); }
                    finish();
                    return;
                }
                if(!args.error.empty()) { fail(args.error.cStr()); finish(); return; }
                if(frame == 0) {
                    // 장치가 올 때까지 기다립니다(WebGPU 는 브라우저가 느리게 뜨면 수 초 걸림). 한도는 tick 이 아니라 시각입니다.
                    if(!Graphics::isDeviceReady()) {
                        const auto now = TimePoint::now();
                        if(!deviceWaiting) { deviceWaiting = true; deviceWaitStart = now; }
                        if(now - deviceWaitStart > Duration::s(DEVICE_WAIT_S)) {
                            fail(("device not ready after " + String::number(uint32_t(DEVICE_WAIT_S)) + " s (backend " + backendName()
                                + "; adapter/device request failed or lost — see log above)").cStr());
                            finish();
                        }
                        return;
                    }
                    if(!setup()) { finish(); return; }
                    frame = 1;
                    armCapture(1);
                    return;
                }
                const uint32_t last = args.frames.back();
                if(frame <= last) {
                    block->update(frame);
                    const auto at = yr::lowerBound(args.frames.begin(), args.frames.end(), frame);
                    const bool capture = at != args.frames.end() && *at == frame;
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
                    armCapture(frame);
                    return;
                }
                if(pending == 0 && !block->busy() && captureSettled()) { finish(); return; }
                // 화면 노드가 없어 vsync 도 없으므로 기다리는 tick 은 아주 빨리 돕니다. 한도는 프레임 수가 아니라 시각으로 둡니다.
                const auto now = TimePoint::now();
                if(frame == last + 1) { waitStart = now; }
                if(now - waitStart > Duration::s(20)) { fail("timeout waiting for readbacks"); finish(); return; }
                // 기다리는 동안에도 노드는 돌리지 않습니다(마지막 찍은 프레임 뒤로 장면을 바꾸지 않음). 블록 자기 일은 update 로 받습니다.
                block->update(frame);
                ++frame;
            }
        };

        GpuTestRunner::Args parseArgs(int argc, char** argv) {
            GpuTestRunner::Args a;
            auto need = [&](int& i, const char* opt) -> const char* {
                if(i + 1 >= argc) { a.error = String(opt) + " needs a value"; return nullptr; }
                return argv[++i];
            };
            for(int i = 1; i < argc && a.error.empty(); ++i) {
                const String s = argv[i];
                if(s == "--list") { a.list = true; }
                else if(s == "--show") {}   // 창 옵션(windowOptions 가 창을 만들기 전에 봄)
                else if(s == "--no-wait" || s == "--lock-shared") {}   // 잠금 옵션(windowOptions 가 봄, android·웹은 무시)
                else if(s == "--lock-timeout") {
                    const char* v = need(i, "--lock-timeout");
                    char* end = nullptr;
                    const long n = v ? std::strtol(v, &end, 10) : 0;
                    if(v && (end == v || *end || n < 0 || n > 86400)) { a.error = String("bad --lock-timeout ") + v; }
                }
                else if(s == "--env") {
                    // 블록이 읽는 환경 변수를 둡니다(android·웹은 환경 변수를 줄 길이 없음). 블록을 만들기 전입니다.
                    const char* v = need(i, "--env");
                    const char* eq = v ? std::strchr(v, '=') : nullptr;
                    if(v && (!eq || eq == v)) { a.error = String("bad --env ") + v + " (NAME=VALUE)"; }
                    else if(v) {
                        const String name(v, size_t(eq - v));
#ifdef _WIN32
                        const bool set = _putenv_s(name.cStr(), eq + 1) == 0;
#else
                        const bool set = setenv(name.cStr(), eq + 1, 1) == 0;
#endif
                        if(!set) { a.error = String("cannot set --env ") + v; }
                    }
                }
                else if(s == "--block") { if(const char* v = need(i, "--block")) { a.block = v; } }
                else if(s == "--out") { if(const char* v = need(i, "--out")) { a.out = v; } }
                else if(s == "--stage-pack") { if(const char* v = need(i, "--stage-pack")) { a.stagePack = v; } }
                else if(s == "--gpu-capture") {
                    const char* v = need(i, "--gpu-capture");
                    char* end = nullptr;
                    const unsigned long n = v ? std::strtoul(v, &end, 10) : 0;
                    if(v && (end == v || *end || n == 0 || n > 100000)) { a.error = String("bad --gpu-capture ") + v; }
                    else if(v) { a.gpuCapture = uint32_t(n); }
                }
                else if(s == "--gpu-capture-recent") {
                    const char* v = need(i, "--gpu-capture-recent");
                    char* end = nullptr;
                    const unsigned long n = v ? std::strtoul(v, &end, 10) : 0;
                    if(v && (end == v || *end || n == 0 || n > 1000)) { a.error = String("bad --gpu-capture-recent ") + v; }
                    else if(v) { a.gpuCaptureRecent = uint32_t(n); }
                }
                else if(s == "--size") {
                    const char* v = need(i, "--size");
                    unsigned w = 0, h = 0;
                    char tail = 0;
                    if(v && (std::sscanf(v, "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192)) { a.error = String("bad --size ") + v; }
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
                        if(end == p || n == 0 || n > 100000) { a.error = String("bad --frames ") + v; break; }
                        a.frames.pushBack(uint32_t(n));
                        p = end;
                        if(*p == ',') { ++p; }
                        else if(*p) { a.error = String("bad --frames ") + v; }
                    }
                    yr::sort(a.frames.begin(), a.frames.end());
                    a.frames.erase(yr::unique(a.frames.begin(), a.frames.end()), a.frames.end());
                    if(a.frames.empty() && a.error.empty()) { a.error = "empty --frames"; }
                }
                else { a.error = "unknown argument: " + s; }
            }
            if(a.error.empty() && !a.list && a.block.empty()) { a.error = "--block <name> or --list is required"; }
            if(a.error.empty() && !a.frames.empty() && a.gpuCapture > a.frames.back()) { a.error = "--gpu-capture is after the last --frames"; }
            // 오류에서 멈췄어도 --out 은 마저 찾습니다: android 는 종료 코드를 out 의 gputest_exit.txt 로만 알리는데, entry_mobile 이 --out 을
            // 인자 끝에 붙이므로 앞 인자가 틀리면 out 이 기본값(.)으로 남아 스크립트가 타임아웃까지 기다렸습니다.
            if(!a.error.empty()) {
                for(int i = 1; i + 1 < argc; ++i) {
                    if(std::strcmp(argv[i], "--out") == 0) { a.out = argv[i + 1]; }
                }
            }
            return a;
        }
    }

    WindowCreationOptions GpuTest::windowOptions(int argc, char** argv) {
        WindowCreationOptions options{};
        options.hidden = true;
        bool lockWait = true;
        GpuTestLock::Mode lockMode = GpuTestLock::Mode::EXCLUSIVE;   // 손으로 돌려도 안전하게 기본은 배타(성능 측정과 같음)
        int lockTimeout = GpuTestLock::DEFAULT_TIMEOUT_SECONDS;
        const char* badLockArg = nullptr;
        for(int i = 1; i < argc; ++i) {
            if(std::strcmp(argv[i], "--show") == 0) { options.hidden = false; }
            else if(std::strcmp(argv[i], "--no-wait") == 0) { lockWait = false; }
            else if(std::strcmp(argv[i], "--lock-shared") == 0) { lockMode = GpuTestLock::Mode::SHARED; }
            else if(std::strcmp(argv[i], "--env") == 0 && i + 1 < argc) {
                // 그래픽스 초기화가 읽는 환경 변수(예 YR_CHAIN_UNMERGED)도 보이게 창·그래픽스보다 먼저 둡니다. 형식 검사·오류는 parseArgs 몫
                // (거기서 다시 둠). 웹은 인자가 URL 쿼리라 여기서는 못 보고 start 뒤에만 둡니다.
                const char* v = argv[++i];
                const char* eq = std::strchr(v, '=');
                if(eq && eq != v) {
                    const String name(v, size_t(eq - v));
#ifdef _WIN32
                    _putenv_s(name.cStr(), eq + 1);
#else
                    setenv(name.cStr(), eq + 1, 1);
#endif
                }
            }
            else if(std::strcmp(argv[i], "--lock-timeout") == 0) {
                char* end = nullptr;
                const long v = i + 1 < argc ? std::strtol(argv[i + 1], &end, 10) : -1;
                if(i + 1 >= argc || end == argv[i + 1] || *end || v < 0 || v > 86400) { badLockArg = i + 1 < argc ? argv[i + 1] : "(none)"; }
                else { lockTimeout = int(v); }
                ++i;
            }
        }
        // GPU 시험 상호 배제(spec-04p G8f): 창·그래픽스를 만들기 전에 잡고 프로세스 끝(gLock 소멸)에 놓습니다.
        // 못 잡으면 아무것도 만들기 전에 틀 실패(1)로 끝냅니다. android·웹은 잠금이 없습니다(호스트 스크립트가 yr_gpulock 으로 잡음).
#if YR_GPUTEST_LOCK_SUPPORTED
        if(badLockArg) {
            std::printf("[gputest] FAIL bad --lock-timeout %s (0..86400 seconds) exit=1\n", badLockArg);
            std::fflush(stdout);
            std::exit(1);
        }
        const char* held = std::getenv(GpuTestLock::HELD_ENV);
        if(held && std::strcmp(held, "1") == 0) { gLockNote = "lock=parent"; }
        else {
            const GpuTestLock::Result r = gLock.acquire(lockMode, lockWait, lockTimeout, "gputest");
            if(r != GpuTestLock::Result::ACQUIRED) {
                std::printf("[gputest] FAIL lock: %s exit=1\n", gLock.reason().c_str());
                std::fflush(stdout);
                std::exit(1);
            }
            if(gLock.waitedMs() >= 100) {
                std::printf("[gputest] lock acquired after %lld ms (%s)\n", static_cast<long long>(gLock.waitedMs()), GpuTestLock::modeName(lockMode));
                std::fflush(stdout);
            }
            gLockNote = String("lock=") + GpuTestLock::modeName(lockMode) + " lock_wait_ms=" + String::number(gLock.waitedMs());
        }
#else
        (void)lockWait; (void)lockMode; (void)lockTimeout; (void)badLockArg;
#endif
        return options;
    }

    void GpuTest::start(int argc, char** argv) {
        gExit = 1;
#ifdef __EMSCRIPTEN__
        // 웹: 명령줄이 없으므로 URL 쿼리 yr_args 를 공백으로 잘라 씁니다.
        Array<String> words{ "yerm_gputest" };
        if(char* q = yr_gputest_query_args()) {
            const String s = q;
            std::free(q);
            size_t i = 0;
            while(i < s.size()) {
                while(i < s.size() && s[i] == ' ') { ++i; }
                size_t j = i;
                while(j < s.size() && s[j] != ' ') { ++j; }
                if(j > i) { words.pushBack(s.substr(i, j - i)); }
                i = j;
            }
        }
        Array<char*> av;
        for(String& w : words) { av.pushBack(&w[0]); }
        argc = int(av.size());
        argv = av.data();
#endif
        new GpuTestRunner(parseArgs(argc, argv));   // Updator 가 끝날 때 지움(GPU 자원은 finish 가 먼저 놓음)
    }

    int GpuTest::exitCode() {
        return gExit;
    }

    void GpuTest::skipped(const char* feature) {
        addName(gSkipped, feature);
        std::printf("[gputest] skip %s\n", feature);
    }

    void GpuTest::notImplemented(const char* what) {
        addName(gNotImpl, what);
        std::printf("[gputest] notimpl %s\n", what);
    }
}
