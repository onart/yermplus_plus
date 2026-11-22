// gpuprofile 블록(spec-29 GT ①·②a·②b·②c): GPU 측정을 켜고 이름 준 노드·구간이 결과 줄로 오는지(그림 대조 없음 — suite noref).
//   노드: 서브패스 사슬 둘(gp_sub0 → gp_sub1, 빈 서브패스 — 사슬 1 차 명령 버퍼의 앞뒤 자국) → 대상 패스(gp_target, 구간 inner·outer/겹침).
//   측정을 켠 뒤 몇 프레임이 지나 결과가 들어올 때까지 돌고(늦게 읽기 — busy), 들어오면:
//     잴 수 있는 백엔드(win 넷): reason NONE, 줄 gp_sub0·gp_sub1·gp_target·gp_target/outer·gp_target/inner 가 있고, 값 ≥ 0, 노드 줄 평균의 합
//     ≤ 프레임 간격(느슨 — 블록이 돈 시간 ÷ 대상 패스를 기록한 횟수). 통계(②a): 노드 줄은 statsReason NONE(빈 패스라 개수는 0 일 수 있음),
//     GLES·WebGL·WebGPU(통계 질의가 없음)는 PIPELINE_STATISTICS, 구간 줄은 GPU_PROFILE_SCOPE_STATS. 타일 표시(②b)는 android 만 켜짐.
//     웹(②c): 패스 안 시각이 없어 구간 줄이 없어야 함(모듈이 GPU_PROFILE_SCOPE_IN_PASS 로 한 번 알림 — 노드 줄만).
//   디버그 이름(③): 사슬·샘플러·유니폼 버퍼에 setDebugName, Context::gpuDebugNames 가 단 백엔드(③a vulkan, ③b d3d11·d3d12·gl3, ③c gles3·webgpu)는 NONE,
//     WebGL 은 GPU_DEBUG_NAMES.
//   Debug Parameter 표(④a): GpuProfileParams 를 한 번 update 하면 묶음에 "상태"(켬…)·"노드/gp_target"("… ms (last …)") 글이 있고,
//     버리면 칸이 내려감(Debug Parameter 스위치가 켜진 판만). 이름을 단 채 검증 오류가 없어야 함(로그의 "Vulkan error"·"D3D1x ERROR"·GL 디버그 메시지를 셈).
//     아직 못 재는 백엔드: 「없음」 — reason NOT_IMPLEMENTED 줄을 남기고 notImplemented("gpu_profile").
//   비교 판: 위 결과를 얻은 뒤 FRAME 을 켜 "frame" 줄(값 ≥ 0)과 클럭(win NVIDIA 는 > 0, 그 밖은 GPU_PROFILE_CLOCK)을, 이어 NODES 로도 "frame"
//     줄이 오는지 봄(win 넷 — 그 밖의 백엔드는 비교 판을 무시하므로 건너뜀). 끝나면 끔.
//   검증 레이어 알림은 틀이 셈(alerts 0 이어야 함).
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include <cstdint>
#include <cstring>
#include <utility>

namespace yr {
    namespace {
        /// 그리지 않고 구간만 여닫는 기록(겹침 하나).
        struct ScopeRecorder final : PassRecorder {
            bool nested = false;
            uint32_t records = 0;   // 대상 패스를 기록한 횟수 = GPU 프레임 수
            void record(RenderPass& pass) override {
                ++records;
                if(!nested) return;
                GpuScope outer(pass, "outer");
                pass.beginGpuScope("inner");
                pass.endGpuScope();
            }
        };

        class GpuProfileBlock final : public GpuTestBlock {
        public:
            ~GpuProfileBlock() override {
                Context::setGpuProfileCompare(GpuProfileCompare::OFF);
                Context::setGpuProfile(false);
            }

            bool setup(PassGraph& target) override {
                RenderPassChainCreationOptions co;
                co.width = 64;
                co.height = 64;
                co.color[0].format = TextureFormat::RGBA8_UNORM;
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                chain = Graphics::createRenderPassChain(co);
                if(!chain) { YR_LOG("[gpuprofile] chain (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                sub0 = makeUnique<SubpassGraph>(chain, 0, &empty);
                sub1 = makeUnique<SubpassGraph>(chain, 1, &empty);
                sub1->setPredecessor(0, sub0.get());
                sub0->setDebugName("gp_sub0");
                sub1->setDebugName("gp_sub1");
                // 디버그 이름(③): 자원 몇 종류에 이름
                chain.setDebugName("gp_chain");
                sampler = Graphics::createSampler(SamplerCreationOptions{});
                sampler.setDebugName("gp_sampler");
                UniformBufferCreationOptions uo;
                uo.size = 64;
                uniform = Graphics::createUniformBuffer(uo);
                uniform.setDebugName("gp_uniform");
                scopes.nested = true;
                target.setRecorder(&scopes);
                target.setPredecessor(0, sub1.get());
                target.setDebugName("gp_target");
                Context::setGpuProfile(true);
                started = TimePoint::now();
                return true;
            }

            void update(uint32_t frame) override {
                ++ticks;
                if(compareStage) { updateCompare(frame); return; }
                if(done || frame < 4) return;
                GpuProfile p = Context::gpuProfile();
                if(p.reason != GfxReason::NONE) {
                    reason = p.reason;
                    done = true;   // 「없음」은 바로 정해짐
                    return;
                }
                if(find(p, "gp_target") && (noScopes() || find(p, "gp_target/inner")) && find(p, "gp_sub1")) {
                    result = std::move(p);
                    reason = GfxReason::NONE;
                    done = true;
                    finished = TimePoint::now();
                    recordsAtDone = scopes.records;
                    if(compareBackend()) {   // 비교 판으로 이어감
                        compareStage = 1;
                        done = false;
                        compareFrom = frame;
                        Context::setGpuProfileCompare(GpuProfileCompare::FRAME);
                    }
                }
            }

            static bool compareBackend() {
                const char* const B[] = { "vulkan", "d3d11", "d3d12", "opengl3" };
                for(const char* b : B) if(std::strcmp(backendName(), b) == 0) return true;
                return false;
            }

            /// 비교 판: 단계 1(FRAME)·2(NODES) — 켠 뒤 몇 프레임 지나 "frame" 줄이 오면 다음.
            void updateCompare(uint32_t frame) {
                if(frame < compareFrom + 4) return;
                GpuProfile p = Context::gpuProfile();
                const GpuProfileEntry* f = find(p, "frame");
                if(!f) return;
                if(compareStage == 1) {
                    compareFrame = *f;
                    compareClock = p.gpuClockMHz;
                    compareMemClock = p.memoryClockMHz;
                    compareClockReason = p.clockReason;
                    compareStage = 2;
                    compareFrom = frame;
                    Context::setGpuProfileCompare(GpuProfileCompare::NODES);
                    return;
                }
                compareNodes = *f;
                Context::setGpuProfileCompare(GpuProfileCompare::OFF);
                compareStage = 3;
                done = true;
            }

            bool busy() const override { return !done && ticks < 240; }

            /// 웹(spec-29 GT ②c): 패스 안에서 시각을 못 찍어 구간을 재지 않는 백엔드.
            static bool noScopes() { return std::strcmp(backendName(), "webgl") == 0 || std::strcmp(backendName(), "webgpu") == 0; }   // 늦게 읽기 — 결과가 올 때까지(상한 240 프레임)

            bool passed() const override {
                if(!done) { YR_LOG("[gpuprofile] no result after %u frames (compare stage %u)\n", ticks, compareStage); return false; }
                if(reason == GfxReason::NOT_IMPLEMENTED) {
                    YR_LOG("[gpuprofile] %s: no GPU profile, reason %u\n", backendName(), unsigned(reason));
                    GpuTest::notImplemented("gpu_profile");
                    return true;
                }
                if(reason != GfxReason::NONE) { YR_LOG("[gpuprofile] %s: reason %u\n", backendName(), unsigned(reason)); return false; }
                {   // 디버그 이름(③): 단 백엔드는 NONE, 아직 안 단 백엔드는 GPU_DEBUG_NAMES
                    const GfxReason names = Context::gpuDebugNames();
                    const char* const NAMED[] = { "vulkan", "d3d11", "d3d12", "opengl3", "opengles3", "webgpu" };   // ③a·③b·③c(WebGL 은 이름 API 가 없음)
                    bool want = false;
                    for(const char* b : NAMED) want = want || std::strcmp(backendName(), b) == 0;
                    YR_LOG("[gpuprofile] %s: debug names reason %u, chain name %s\n", backendName(), unsigned(names), chain.debugName());
                    if(want ? names != GfxReason::NONE : names != GfxReason::GPU_DEBUG_NAMES) {
                        YR_LOG("[gpuprofile] debug names reason %u (want %u)\n", unsigned(names), unsigned(want ? GfxReason::NONE : GfxReason::GPU_DEBUG_NAMES));
                        return false;
                    }
                    if(std::strcmp(chain.debugName(), "gp_chain") != 0 || std::strcmp(uniform.debugName(), "gp_uniform") != 0) {
                        YR_LOG("[gpuprofile] debugName not kept\n");
                        return false;
                    }
                }
                static const char* const WANT[] = { "gp_sub0", "gp_sub1", "gp_target", "gp_target/outer", "gp_target/inner" };
                static const char* const SCOPES[] = { "gp_target/outer", "gp_target/inner" };
                bool ok = true;
                if(noScopes()) {
                    for(const char* w : SCOPES) if(find(result, w)) { YR_LOG("[gpuprofile] %s: scope row %s should not exist\n", backendName(), w); ok = false; }
                }
#if defined(__ANDROID__)
                const bool wantTiled = true;
#else
                const bool wantTiled = false;
#endif
                if(result.tiled != wantTiled) { YR_LOG("[gpuprofile] tiled %d (want %d)\n", int(result.tiled), int(wantTiled)); ok = false; }
                const uint32_t nodeStats = std::strcmp(backendName(), "opengles3") == 0 || noScopes() ? uint32_t(GfxReason::PIPELINE_STATISTICS) : 0u;
                for(const char* w : WANT) {
                    if(noScopes() && std::strchr(w, '/')) continue;
                    const GpuProfileEntry* e = find(result, w);
                    if(!e) { YR_LOG("[gpuprofile] missing %s\n", w); ok = false; continue; }
                    if(!(e->averageMs >= 0) || !(e->lastMs >= 0) || e->samples == 0) { YR_LOG("[gpuprofile] %s bad value\n", w); ok = false; }
                    const uint32_t wantStats = e->scope ? uint32_t(GfxReason::GPU_PROFILE_SCOPE_STATS) : nodeStats;
                    if(e->statsReason != wantStats) { YR_LOG("[gpuprofile] %s stats reason %u (want %u)\n", w, e->statsReason, wantStats); ok = false; }
                    if(!(e->vertexInvocations >= 0) || !(e->fragmentInvocations >= 0) || !(e->clippingOutputPrimitives >= 0)) {
                        YR_LOG("[gpuprofile] %s bad stats\n", w);
                        ok = false;
                    }
                }
                if(compareBackend()) {   // 비교 판
                    YR_LOG("[gpuprofile] %s compare: FRAME frame %.4f ms stats %u, NODES frame %.4f ms, clock %.0f / %.0f MHz (reason %u)\n", backendName(),
                           compareFrame.averageMs, compareFrame.statsReason, compareNodes.averageMs, compareClock, compareMemClock, unsigned(compareClockReason));
                    if(!(compareFrame.averageMs >= 0) || !(compareNodes.averageMs >= 0) || compareFrame.samples == 0) { YR_LOG("[gpuprofile] compare frame bad\n"); ok = false; }
                    const bool clockOk = compareClockReason == GfxReason::NONE ? compareClock > 0 && compareMemClock > 0
                                                                               : compareClockReason == GfxReason::GPU_PROFILE_CLOCK && compareClock == 0;
                    if(!clockOk) { YR_LOG("[gpuprofile] compare clock wrong\n"); ok = false; }
                }
                float nodeSum = 0;
                for(const GpuProfileEntry& e : result.entries) {
                    YR_LOG("[gpuprofile] %-24s avg %.4f ms last %.4f ms n %u%s stats %u: vs %.0f fs %.0f cs %.0f clip %.0f/%.0f\n", e.name, e.averageMs,
                           e.lastMs, e.samples, e.scope ? " (scope)" : "", e.statsReason, e.vertexInvocations, e.fragmentInvocations, e.computeInvocations,
                           e.clippingInputPrimitives, e.clippingOutputPrimitives);
                    if(!e.scope && std::strcmp(e.name, "frame") != 0) nodeSum += e.averageMs;
                }
                // 프레임 간격: 블록이 돈 시간 ÷ 대상 패스를 기록한 횟수(gputest 는 화면 표시가 없어 tick 이 GPU 프레임보다 잦음 —
                // FrameStats·update 횟수는 프레임 간격이 아님)
                const float intervalMs = recordsAtDone ? float((finished - started).nanoseconds() / 1.0e6) / float(recordsAtDone) : 0;
                YR_LOG("[gpuprofile] node sum %.4f ms, frame interval %.4f ms\n", nodeSum, intervalMs);
                if(intervalMs > 0 && nodeSum > intervalMs) { YR_LOG("[gpuprofile] node sum is longer than a frame\n"); ok = false; }
#if YR_DEBUG_PARAM
                {   // Debug Parameter 표(④a)
                    {
                        GpuProfileParams table("gp_table");
                        table.update();
                        const String state = DebugParam::get<String, UiText>("gp_table/상태", String("absent"));
                        const String node = DebugParam::get<String, UiText>("gp_table/노드/gp_target", String("absent"));
                        YR_LOG("[gpuprofile] table: 상태 \"%s\", 노드/gp_target \"%s\"\n", state.cStr(), node.cStr());
                        if(std::strncmp(state.cStr(), "켬", std::strlen("켬")) != 0 || !std::strstr(node.cStr(), " ms (last ")) {
                            YR_LOG("[gpuprofile] table rows wrong\n");
                            ok = false;
                        }
                    }
                    const String gone = DebugParam::get<String, UiText>("gp_table/노드/gp_target", String("absent"));
                    if(gone.view() != StringView("absent")) { YR_LOG("[gpuprofile] table row not dropped (%s)\n", gone.cStr()); ok = false; }
                    DebugParam::drop("gp_table/노드/gp_target");
                }
#endif
                return ok;
            }

        private:
            struct Empty final : PassRecorder {
                void record(RenderPass&) override {}
            } empty;
            ScopeRecorder scopes;
            RenderPassChain chain;
            Sampler sampler;
            UniformBuffer uniform;
            UniquePtr<SubpassGraph> sub0, sub1;
            uint32_t ticks = 0;
            TimePoint started, finished;
            uint32_t recordsAtDone = 0;
            bool done = false;
            uint32_t compareStage = 0, compareFrom = 0;   // 비교 판: 0 아직, 1 FRAME, 2 NODES, 3 끝
            GpuProfileEntry compareFrame{}, compareNodes{};
            float compareClock = 0, compareMemClock = 0;
            GfxReason compareClockReason = GfxReason::NONE;
            GfxReason reason = GfxReason::GPU_PROFILE_MODULE;
            GpuProfile result;

            static const GpuProfileEntry* find(const GpuProfile& p, const char* name) {
                for(const GpuProfileEntry& e : p.entries) if(std::strcmp(e.name, name) == 0) return &e;
                return nullptr;
            }
        };
    }

    GpuTestBlock* createGpuProfileBlock() { return new GpuProfileBlock; }
}
