// pattern 블록: 픽셀마다 다른 색(정수 해시)과 기울기 깊이(D24S8, 스텐실은 0xA5 로 지움)를 그리고, 읽기 결과를 CPU 식과 비교합니다.
// 지난 G8 프로브는 지운 값이 균일해 부분 사각형의 오프셋 오류를, 스텐실 0 이라 D24 마스크 오류를 잡지 못했습니다. 이 블록이 그 둘을 봅니다.
//   틀이 찍은 색·깊이: 전체가 식과 같아야 함(색은 정확, 깊이는 D24 양자화 안).
//   블록 자기 읽기(프레임 1 에 복사, 2 에 읽기): 색 BUFFER·TEXTURE, 깊이 BUFFER·AUTO 받는 쪽에 패스 안쪽의 부분 사각형을 복사해 식과 비교.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "pattern_vert_yrsh.h"
#include "pattern_frag_yrsh.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace yr {
    namespace {
        class PatternBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].clear[3] = 1.0f;
                o.depth.format = TextureFormat::D24_UNORM_S8_UINT;
                o.depth.clearDepth = 0.0f;
                o.depth.clearStencil = 0xA5;   // 깊이 읽기가 스텐실 비트를 섞으면 값이 크게 틀어짐
                o.depth.store = StoreOp::STORE;
                o.depth.copySource = true;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if(W < 64 || H < 64) { std::printf("[pattern] size must be at least 64x64\n"); return false; }
                ShaderModuleCreationOptions vs{ pattern_vert_yrsh, pattern_vert_yrsh_size }, fs{ pattern_frag_yrsh, pattern_frag_yrsh_size };
                ShaderModule v = Graphics::createShaderModule(vs), f = Graphics::createShaderModule(fs);
                if(!v || !f) { std::printf("[pattern] shader modules\n"); return false; }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                p.vertexShader = &v; p.fragmentShader = &f;
                p.cullMode = Culling::NONE;
                p.depthStencil.depthTest = true;
                p.depthStencil.depthWrite = true;
                p.targets = pass.targetLayout();
                pipe = Graphics::createPipeline(p);
                if(!pipe) { std::printf("[pattern] pipeline\n"); return false; }

                // 화면 전체 사각형. 깊이는 화면 위 선형(w = 1) 이라 픽셀 중심에서 depthAt 과 같습니다.
                const ClipConvention conv = pass.clipConvention();
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                const bool zm1 = conv == ClipConvention::Z_MINUS1 || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                Vtx q[4];
                for(int i = 0; i < 4; ++i) {
                    const float px = (i & 1) ? float(W) : 0.0f, py = (i & 2) ? float(H) : 0.0f;
                    const float d = depthPlane(px / float(W), py / float(H));
                    const float yc = 1.0f - 2.0f * py / float(H);
                    q[i] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, zm1 ? 2.0f * d - 1.0f : d, 1.0f }, { px, py } };
                }
                const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                MeshCreationOptions mo;
                mo.vertices = q; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                quad = Graphics::createMesh(mo);
                if(!quad) { std::printf("[pattern] mesh\n"); return false; }
                target.setRecorder(this);

                // 자기 읽기용 부분 사각형(크기·자리는 일부러 4 의 배수가 아님)
                cx = W * 31 / 100 + 1; cy = H * 23 / 100 + 3;
                dx = W * 47 / 100 + 3; dy = H * 61 / 100 + 1;
                colorBuf = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER, CW, CH);
                colorTex = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::TEXTURE, CW, CH);
                depthBuf = Graphics::createDepthCopyTarget(pass, CopyTargetKind::BUFFER, DW, DH);
                depthAuto = Graphics::createDepthCopyTarget(pass, CopyTargetKind::AUTO, DW, DH);
                if(!colorBuf || !colorTex || !depthBuf || !depthAuto) { std::printf("[pattern] copy targets\n"); return false; }
                std::printf("[pattern] clip convention %u, depth AUTO kind %u format %u\n", unsigned(conv), unsigned(depthAuto.kind()), unsigned(depthAuto.format()));
                return true;
            }

            ~PatternBlock() override {
                if(node) { node->setRecorder(nullptr); }
            }

            void record(RenderPass& pass) override {
                pass.bindPipeline(pipe);
                pass.draw(&quad);
            }

            void update(uint32_t frame) override {
                if(frame == 1) {
                    node->copyColorAfter(0, colorBuf, cx, cy);
                    node->copyColorAfter(0, colorTex, cx, cy);
                    node->copyDepthAfter(depthBuf, dx, dy);
                    node->copyDepthAfter(depthAuto, dx, dy);
                }
                else if(frame == 2) {
                    // 프레임 1 의 노드가 복사까지 제출한 뒤(다음 tick)라 그 결과를 봅니다.
                    own[0] = { this, 0 }; own[1] = { this, 1 }; own[2] = { this, 2 }; own[3] = { this, 3 };
                    pending = 4;
                    Graphics::readback(colorBuf, onOwn, &own[0]);
                    Graphics::readback(colorTex, onOwn, &own[1]);
                    Graphics::readback(depthBuf, onOwn, &own[2]);
                    Graphics::readback(depthAuto, onOwn, &own[3]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                return checkColor(r, 0, 0, W, H, ("frame " + String::number(frame) + " color").cStr());
            }
            bool checkDepth(uint32_t frame, const ReadbackResult& r) override {
                return checkDepthRect(r, 0, 0, W, H, ("frame " + String::number(frame) + " depth").cStr());
            }
            bool busy() const override { return pending > 0 || done < 4; }
            bool passed() const override { return ownOk && done == 4; }

        private:
            struct Vtx { float clip[4]; float pixel[2]; };
            struct Own { PatternBlock* self; int which; };
            static constexpr uint32_t CW = 37, CH = 23, DW = 29, DH = 17;

            PassGraph* node = nullptr;
            Pipeline pipe;
            Mesh quad;
            CopyTarget colorBuf, colorTex, depthBuf, depthAuto;
            uint32_t W = 0, H = 0, cx = 0, cy = 0, dx = 0, dy = 0;
            Own own[4];
            int pending = 0, done = 0;
            bool ownOk = true;

            static float depthPlane(float u, float v) { return 0.1f + 0.4f * u + 0.4f * v; }
            static void hashColor(uint32_t x, uint32_t y, uint8_t out[4]) {
                out[0] = uint8_t((x * 7u + y * 13u) & 255u);
                out[1] = uint8_t((x ^ (y * 3u)) & 255u);
                out[2] = uint8_t(((x >> 2u) * 29u + (y >> 1u) * 5u) & 255u);
                out[3] = 255;
            }

            bool checkColor(const ReadbackResult& r, uint32_t ox, uint32_t oy, uint32_t w, uint32_t h, const char* what) const {
                if(r.result != GfxResult::OK || r.width != w || r.height != h || r.format != TextureFormat::RGBA8_UNORM || r.size != size_t(w) * h * 4) {
                    std::printf("[pattern] %s: result %u %ux%u format %u size %zu\n", what, unsigned(r.result), r.width, r.height, unsigned(r.format), r.size);
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t bad = 0;
                for(uint32_t y = 0; y < h; ++y) {
                    for(uint32_t x = 0; x < w; ++x) {
                        uint8_t want[4];
                        hashColor(ox + x, oy + y, want);
                        const uint8_t* got = p + (size_t(y) * w + x) * 4;
                        if(std::memcmp(got, want, 4) != 0) {
                            if(bad < 3) {
                                std::printf("[pattern] %s: (%u,%u) got %u %u %u %u want %u %u %u %u\n", what, ox + x, oy + y,
                                    got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                            }
                            ++bad;
                        }
                    }
                }
                std::printf("[pattern] %s rect (%u,%u) %ux%u: bad %u\n", what, ox, oy, w, h, bad);
                return bad == 0;
            }

            bool checkDepthRect(const ReadbackResult& r, uint32_t ox, uint32_t oy, uint32_t w, uint32_t h, const char* what) const {
                if(r.result != GfxResult::OK || r.width != w || r.height != h || r.format != TextureFormat::D32_FLOAT || r.size != size_t(w) * h * 4) {
                    std::printf("[pattern] %s: result %u %ux%u format %u size %zu\n", what, unsigned(r.result), r.width, r.height, unsigned(r.format), r.size);
                    return false;
                }
                // D24 양자화(2^-24) + 보간·Z_MINUS1 변환의 float 오차. 스텐실 비트가 섞이면 1e-3 이상 틀어짐.
                const float tol = 1e-5f;
                const float* p = static_cast<const float*>(r.data);
                uint32_t bad = 0;
                float worst = 0;
                for(uint32_t y = 0; y < h; ++y) {
                    for(uint32_t x = 0; x < w; ++x) {
                        const float want = depthPlane((float(ox + x) + 0.5f) / float(W), (float(oy + y) + 0.5f) / float(H));
                        const float got = p[size_t(y) * w + x];
                        const float e = std::fabs(got - want);
                        if(!(e <= tol)) {
                            if(bad < 3) { std::printf("[pattern] %s: (%u,%u) got %.8f want %.8f\n", what, ox + x, oy + y, got, want); }
                            ++bad;
                        }
                        if(e > worst) { worst = e; }
                    }
                }
                std::printf("[pattern] %s rect (%u,%u) %ux%u: bad %u max err %.3g\n", what, ox, oy, w, h, bad, worst);
                return bad == 0;
            }

            static void onOwn(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                PatternBlock* s = o->self;
                --s->pending;
                ++s->done;
                bool ok = false;
                switch(o->which) {
                    case 0: ok = s->checkColor(r, s->cx, s->cy, CW, CH, "partial color BUFFER"); break;
                    case 1: ok = s->checkColor(r, s->cx, s->cy, CW, CH, "partial color TEXTURE"); break;
                    case 2: ok = s->checkDepthRect(r, s->dx, s->dy, DW, DH, "partial depth BUFFER"); break;
                    case 3: ok = s->checkDepthRect(r, s->dx, s->dy, DW, DH, "partial depth AUTO"); break;
                    default: YR_DEBUG_ALERT("pattern: unknown readback"); break;
                }
                if(!ok) { s->ownOk = false; }
            }
        };
    }

    GpuTestBlock* createPatternBlock() { return new PatternBlock; }
}
