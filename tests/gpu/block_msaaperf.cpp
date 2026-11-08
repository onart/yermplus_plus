// msaaperf 블록(spec-04q G9a 측정): 표본 수 1·2·4·8(장치가 되는 것만)마다 같은 장면을 그려 resolve 하는 패스의 프레임 시간과 타깃 메모리를 잽니다.
// 통과 기준 없는 실측입니다(deferredperf 꼴). 해상도는 시험 틀 --size, Vulkan 지연 할당을 끄려면 --env YR_VK_NO_LAZY=1.
// 장면: 흰·회색 작은 삼각형 YR_MSAAPERF_TRIS(기본 20000)개(LCG 자리, 가장자리가 많음) + 뒤 사각형, D32F 깊이(역 Z, 패스 안에서만).
// 구성마다 PHASE 프레임(앞 WARM 프레임은 빼고 셈). 처리량 = 구성 끝 프레임의 1×1 자기 읽기 콜백 시각 − WARM 뒤 첫 update 시각, 을 프레임 수로
// 나눔(ms/프레임, GPU 몫 포함 — 읽기 한 번의 지연이 덤으로 붙음). 메모리는 타깃 크기로 셈한 바이트(결과 + MSAA 본체 + MSAA 깊이 — 지연 할당이면
// 본체·깊이는 실제로 잡히지 않을 수 있음; 장치에 그 메모리 형이 있는지는 Vulkan 초기화 로그가 아니라 이 셈과 실측 비교로 봄).
// 찍을 프레임은 구성 수 × PHASE 뒤(예 --frames 200). 결과는 끝(passed)에 YR_LOG 로 냅니다.
// G9b: YR_MSAAPERF_DEPTH=nearest·sample0·farthest 면 깊이를 STORE 로 두어 그 모드로 resolve 합니다(깊이 결과 D32F 한 장이 메모리에 더해짐).
//   Vulkan 은 YR_VK_SHADER_RESOLVE=1 로 고정 기능 대신 셰이더 resolve 를 잽니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "msaa_vert_yrsh.h"
#include "msaa_frag_yrsh.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 40;
        constexpr uint32_t WARM = 8;

        struct Vtx { float clip[4]; float color[4]; };

        class SceneRecorder final : public PassRecorder {
        public:
            Pipeline pipeline;
            Mesh mesh;
            void record(RenderPass& pass) override {
                pass.bindPipeline(pipeline);
                pass.draw(&mesh);
            }
        };

        class MsaaPerfBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                const char* t = std::getenv("YR_MSAAPERF_TRIS");
                const uint32_t tris = t && t[0] ? uint32_t(std::atoi(t)) : 20000u;
                const char* dm = std::getenv("YR_MSAAPERF_DEPTH");
                const bool depthResult = dm && dm[0];
                const DepthResolve depthMode = !depthResult ? DepthResolve::NEAREST : std::strcmp(dm, "sample0") == 0 ? DepthResolve::SAMPLE_ZERO
                    : std::strcmp(dm, "farthest") == 0 ? DepthResolve::FARTHEST : DepthResolve::NEAREST;
                if(depthResult) YR_LOG("[msaaperf] depth result STORE, resolve mode %u\n", unsigned(depthMode));
                ShaderModuleCreationOptions vso{ msaa_vert_yrsh, msaa_vert_yrsh_size }, fso{ msaa_frag_yrsh, msaa_frag_yrsh_size };
                vs = Graphics::createShaderModule(vso);
                fs = Graphics::createShaderModule(fso);
                if(!vs || !fs) { YR_LOG("[msaaperf] shader modules\n"); return false; }
                const uint32_t counts[4] = { 1, 2, 4, 8 };
                for(uint32_t n : counts) {
                    if(n > 1 && (!Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, n)
                        || !Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, n))) {
                        YR_LOG("[msaaperf] %u samples: not supported, skipped\n", n);
                        continue;
                    }
                    auto c = std::make_unique<Config>();
                    c->samples = n;
                    RenderPassCreationOptions o;
                    o.width = W; o.height = H;
                    o.sampleCount = n;
                    o.color[0].format = TextureFormat::RGBA8_UNORM;
                    o.color[0].clear[3] = 1.0f;
                    o.color[0].copySource = true;
                    o.depth.format = TextureFormat::D32_FLOAT;
                    o.depth.store = depthResult ? StoreOp::STORE : StoreOp::DISCARD;
                    o.depth.resolve = depthMode;
                    c->pass = Graphics::createRenderPass(o);
                    if(!c->pass) { YR_LOG("[msaaperf] %u-sample pass (%u, reason %u)\n", n, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 4, VertexType::F32, false } };
                    PipelineCreationOptions p;
                    p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                    p.vertexShader = &vs; p.fragmentShader = &fs;
                    p.cullMode = Culling::NONE;
                    p.depthStencil.depthTest = true;
                    p.depthStencil.depthWrite = true;
                    p.targets = c->pass.targetLayout();
                    c->rec.pipeline = Graphics::createPipeline(p);
                    c->rec.mesh = sceneMesh(c->pass.clipConvention(), tris);
                    c->tiny = Graphics::createColorCopyTarget(c->pass, 0, CopyTargetKind::BUFFER, 1, 1);
                    if(!c->rec.pipeline || !c->rec.mesh || !c->tiny) { YR_LOG("[msaaperf] %u-sample pipeline/mesh/copy\n", n); return false; }
                    c->node = std::make_unique<PassGraph>(c->pass, &c->rec);
                    // 결과(단일 표본 RGBA8) + 본체(n 표본 RGBA8) + 깊이(n 표본 D32F). 표본 1 은 색 + 깊이
                    const uint64_t px = uint64_t(W) * H;
                    c->bytes = (n == 1 ? px * 8 : px * 4 + px * 4 * n + px * 4 * n) + (depthResult && n > 1 ? px * 4 : 0);
                    configs.push_back(std::move(c));
                }
                own.resize(configs.size());
                YR_LOG("[msaaperf] %ux%u, %u triangles, configs %zu (capture after frame %zu)\n", W, H, tris, configs.size(), configs.size() * PHASE);
                return true;
            }

            void update(uint32_t frame) override {
                const auto now = std::chrono::steady_clock::now();
                const uint32_t n = uint32_t(configs.size());
                if(frame == 0) return;
                const uint32_t p = (frame - 1) / PHASE, in = (frame - 1) % PHASE;
                if(in == 0 && p < n) target->setPredecessor(0, configs[p]->node.get());
                if(in == WARM && p < n) configs[p]->start = now;
                if(in == PHASE - 1 && p < n) configs[p]->node->copyColorAfter(0, configs[p]->tiny, 0, 0);
                if(in == 0 && p > 0 && p <= n) {
                    own[p - 1] = { this, p - 1 };
                    ++pending;
                    Graphics::readback(configs[p - 1]->tiny, onOwn, &own[p - 1]);
                }
                if(p >= n && in == 0) target->setPredecessor(0, nullptr);
            }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if(frame <= configs.size() * PHASE) { YR_LOG("[msaaperf] capture frame must be after %zu (got %u)\n", configs.size() * PHASE, frame); return false; }
                return true;
            }
            bool busy() const override { return pending > 0 || done < configs.size(); }
            bool passed() const override {
                YR_LOG("[msaaperf] %s %ux%u  samples  ms/frame  target MB\n", backendName(), W, H);
                for(const auto& c : configs) YR_LOG("[msaaperf] %u  %8.3f  %8.2f\n", c->samples, c->msPerFrame, double(c->bytes) / (1024.0 * 1024.0));
                return !failed && done == configs.size();
            }

        private:
            struct Config {
                uint32_t samples = 1;
                RenderPass pass;
                SceneRecorder rec;
                std::unique_ptr<PassGraph> node;
                CopyTarget tiny;
                uint64_t bytes = 0;
                std::chrono::steady_clock::time_point start;
                double msPerFrame = 0;
            };
            struct Own { MsaaPerfBlock* self; uint32_t phase; };

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0;
            ShaderModule vs, fs;
            std::vector<std::unique_ptr<Config>> configs;
            std::vector<Own> own;
            uint32_t pending = 0, done = 0;
            bool failed = false;

            Mesh sceneMesh(ClipConvention conv, uint32_t tris) const {
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const bool zm1 = conv == ClipConvention::Z_MINUS1 || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                std::vector<Vtx> v;
                v.reserve(size_t(tris) * 3 + 6);
                uint32_t s = 12345u;
                auto rnd = [&s]() { s = s * 1664525u + 1013904223u; return float(s >> 8) / float(1u << 24); };
                for(uint32_t i = 0; i < tris; ++i) {
                    const float cx = rnd() * 2.0f - 1.0f, cy = rnd() * 2.0f - 1.0f, d = 0.3f + 0.6f * rnd(), g = i & 1 ? 1.0f : 0.6f;
                    for(int k = 0; k < 3; ++k) {
                        const float x = cx + (rnd() - 0.5f) * 0.12f, y = cy + (rnd() - 0.5f) * 0.12f;
                        v.push_back({ { x, flipY ? -y : y, zm1 ? 2.0f * d - 1.0f : d, 1.0f }, { g, g, g, 1.0f } });
                    }
                }
                const float back = zm1 ? 2.0f * 0.1f - 1.0f : 0.1f;
                const float q[6][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
                for(const auto& c : q) v.push_back({ { c[0], c[1], back, 1.0f }, { 0.25f, 0.25f, 0.25f, 1.0f } });
                MeshCreationOptions mo;
                mo.vertices = v.data(); mo.vertexCount = uint32_t(v.size()); mo.vertexStride = sizeof(Vtx);
                return Graphics::createMesh(mo);
            }

            static void onOwn(const ReadbackResult& r, void* user) {
                const auto now = std::chrono::steady_clock::now();
                const Own* o = static_cast<const Own*>(user);
                MsaaPerfBlock* self = o->self;
                --self->pending;
                if(r.result != GfxResult::OK) { YR_LOG("[msaaperf] own readback %u failed\n", o->phase); self->failed = true; return; }
                Config& c = *self->configs[o->phase];
                c.msPerFrame = std::chrono::duration<double, std::milli>(now - c.start).count() / double(PHASE - WARM);
                ++self->done;
            }
        };
    }

    GpuTestBlock* createMsaaPerfBlock() { return new MsaaPerfBlock(); }
}
