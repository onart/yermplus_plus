// ktx2 블록(spec-07a K5): yr_add_textures 로 구운 KTX2 여섯을 팩(EMBED)에 넣고 애셋 관리자(AssetLoader<Texture>)로 만들어 그린 뒤,
// 같은 파일을 CPU 로 변환(Ktx2File::transcode → RGBA8)한 값과 비교합니다. 배열 텍스처(TEXTURE_2D_ARRAY)·큐브도 여기서 봅니다.
//   uastc  UASTC + zstd, 밉        밉 0(64×64 에 1:1) · 밉 1(32×32 에 그림)
//   etc1s  ETC1S(BasisLZ), 밉      밉 0
//   raw    압축 안 함 RGBA8 + zstd   밉 0 · 밉 1 — 정확히 같아야 함
//   srgb   압축 안 함 RGBA8 sRGB    밉 0, 샘플링이 선형으로 풂 → 기대값은 sRGB→선형(차 1 이하)
//   array  2D 배열 3 층, UASTC      층마다 32×32
//   cube   큐브, 압축 안 함          면마다 16×16(셰이더가 면의 uv 로 방향을 만듦) — 정확히 같아야 함
// 샘플러는 가장 가까운 텍셀·밉이고 사각형은 정수 픽셀 자리라 픽셀 중심이 텍셀 중심에 닿습니다(밉 1 은 미분이 정확히 2).
// 손실 판(uastc·etc1s·array)은 장치가 고른 블록 포맷(BC7·ASTC·ETC2)의 하드웨어 풀기와 CPU 의 RGBA32 변환을 비교하므로 허용치가 있습니다.
// 사각형 밖은 지운 색과 같아야 합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "ktx2_vert_yrsh.h"
#include "ktx2_2d_frag_yrsh.h"
#include "ktx2_array_frag_yrsh.h"
#include "ktx2_cube_frag_yrsh.h"
#include "yr_gputest_ktx2_yrpack.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"

namespace yr {
    namespace {
        enum class Kind { TEX2D, ARRAY, CUBE };

        /// 그릴 사각형 하나.
        struct Place {
            const char* path;   // 팩 안 경로(TEXTURE)
            Kind kind;
            uint32_t select;    // 층·면
            uint32_t x, y, w, h;
            uint32_t mip;       // 기대값의 밉
            int maxTol;         // 성분 차 상한
            double meanTol;     // 평균 차 상한
            bool srgb;          // 기대값을 sRGB → 선형으로
        };

        const Place PLACES[] = {
            { "k/uastc", Kind::TEX2D, 0, 8, 8, 64, 64, 0, 24, 2.0, false },
            { "k/uastc", Kind::TEX2D, 0, 336, 8, 32, 32, 1, 24, 2.0, false },
            { "k/etc1s", Kind::TEX2D, 0, 80, 8, 64, 64, 0, 32, 3.0, false },
            { "k/raw", Kind::TEX2D, 0, 152, 8, 64, 64, 0, 0, 0.0, false },
            { "k/raw", Kind::TEX2D, 0, 296, 8, 32, 32, 1, 0, 0.0, false },
            { "k/srgb", Kind::TEX2D, 0, 224, 8, 64, 64, 0, 1, 0.5, true },
            { "k/array", Kind::ARRAY, 0, 8, 88, 32, 32, 0, 24, 2.0, false },
            { "k/array", Kind::ARRAY, 1, 48, 88, 32, 32, 0, 24, 2.0, false },
            { "k/array", Kind::ARRAY, 2, 88, 88, 32, 32, 0, 24, 2.0, false },
            { "k/cube", Kind::CUBE, 0, 8, 136, 16, 16, 0, 0, 0.0, false },
            { "k/cube", Kind::CUBE, 1, 32, 136, 16, 16, 0, 0, 0.0, false },
            { "k/cube", Kind::CUBE, 2, 56, 136, 16, 16, 0, 0, 0.0, false },
            { "k/cube", Kind::CUBE, 3, 80, 136, 16, 16, 0, 0, 0.0, false },
            { "k/cube", Kind::CUBE, 4, 104, 136, 16, 16, 0, 0, 0.0, false },
            { "k/cube", Kind::CUBE, 5, 128, 136, 16, 16, 0, 0, 0.0, false },
        };
        constexpr uint32_t PLACE_COUNT = uint32_t(sizeof(PLACES) / sizeof(PLACES[0]));
        const char* const TEXTURES[] = { "k/uastc", "k/etc1s", "k/raw", "k/srgb", "k/array", "k/cube" };
        constexpr uint32_t TEXTURE_COUNT = 6;
        const uint8_t CLEAR[4] = { 10, 20, 30, 255 };

        uint32_t textureIndex(const char* path) {
            for(uint32_t i = 0; i < TEXTURE_COUNT; ++i) { if(std::strcmp(TEXTURES[i], path) == 0) { return i; } }
            return 0;
        }

        uint8_t srgbToLinear8(uint8_t v) {
            const float c = float(v) / 255.0f;
            const float l = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
            return uint8_t(std::lround(l * 255.0f));
        }

        class Ktx2Block final : public GpuTestBlock, public PassRecorder {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                for(int i = 0; i < 4; ++i) { o.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                return o;
            }

            ~Ktx2Block() override {
                if(node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if(W < 400 || H < 160) { YR_LOG("[ktx2] size must be at least 400x160\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if(!attached) {
                    if(!attachAssetPack(yr_gputest_ktx2_yrpack, yr_gputest_ktx2_yrpack_size)) {
                        YR_LOG("[ktx2] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                if(!loadTextures() || !makeReferences() || !makePipelines(pass) || !makeQuads(pass)) { return false; }
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override {
                for(uint32_t i = 0; i < PLACE_COUNT; ++i) {
                    const Place& p = PLACES[i];
                    const int k = int(p.kind);
                    pass.bindPipeline(pipes[k]);
                    pass.bindSet(0, sets[textureIndex(p.path)]);
                    if(p.kind != Kind::TEX2D) {
                        const float select[4] = { float(p.select), 0, 0, 0 };
                        pass.push(select, sizeof(select));
                    }
                    pass.draw(&quads[i]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if(r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[ktx2] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* img = static_cast<const uint8_t*>(r.data);
                Array<uint8_t> covered(size_t(W) * H, 0);
                bool ok = true;
                for(const Place& p : PLACES) {
                    const Reference& ref = refs[textureIndex(p.path)];
                    const uint32_t tw = yr::max(1u, ref.width >> p.mip), th = yr::max(1u, ref.height >> p.mip);
                    const uint8_t* src = ref.rgba.data() + ref.imageOffset(p.select, p.mip);
                    int worst = 0;
                    double sum = 0;
                    uint32_t wx = 0, wy = 0;
                    for(uint32_t y = 0; y < p.h; ++y) {
                        for(uint32_t x = 0; x < p.w; ++x) {
                            covered[size_t(p.y + y) * W + p.x + x] = 1;
                            const uint8_t* got = img + (size_t(p.y + y) * W + p.x + x) * 4;
                            const uint8_t* want = src + (size_t(yr::min(y, th - 1)) * tw + yr::min(x, tw - 1)) * 4;
                            for(int c = 0; c < 4; ++c) {
                                const int w = p.srgb && c < 3 ? srgbToLinear8(want[c]) : want[c];
                                const int d = std::abs(int(got[c]) - w);
                                sum += d;
                                if(d > worst) { worst = d; wx = x; wy = y; }
                            }
                        }
                    }
                    const double mean = sum / (double(p.w) * p.h * 4);
                    const bool good = worst <= p.maxTol && mean <= p.meanTol;
                    YR_LOG("[ktx2] %s sel %u mip %u at (%u,%u) %ux%u: max %d at (%u,%u) mean %.3f%s\n", p.path, p.select, p.mip, p.x, p.y, p.w, p.h,
                        worst, wx, wy, mean, good ? "" : "  <-- over");
                    ok = ok && good;
                }
                uint32_t stray = 0;
                for(uint32_t i = 0; i < W * H; ++i) {
                    if(!covered[i] && std::memcmp(img + size_t(i) * 4, CLEAR, 4) != 0) { ++stray; }
                }
                YR_LOG("[ktx2] frame %u: outside pixels not clear %u\n", frame, stray);
                return ok && stray == 0;
            }

        private:
            struct Vtx { float clip[4]; float uv[2]; };
            /// CPU 기대값: RGBA8, 엔진 순서(층·면마다 밉 0, 1, …).
            struct Reference {
                Array<uint8_t> rgba;
                uint32_t width = 0, height = 0, mips = 1;
                size_t imageOffset(uint32_t image, uint32_t mip) const {
                    size_t per = 0, at = 0;
                    for(uint32_t m = 0; m < mips; ++m) {
                        const size_t n = size_t(yr::max(1u, width >> m)) * yr::max(1u, height >> m) * 4;
                        per += n;
                        if(m < mip) { at += n; }
                    }
                    return per * image + at;
                }
            };

            bool loadTextures() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(1);
#endif
                assets.addLoader<Texture>();
                AssetReceipt<Texture> slots[TEXTURE_COUNT];
                for(uint32_t i = 0; i < TEXTURE_COUNT; ++i) { assets.order<Texture>(TEXTURES[i], &slots[i]); }
                for(uint32_t i = 0; i < TEXTURE_COUNT; ++i) {
                    assets.wait(slots[i].order());
                    if(slots[i].status() != AssetReceipt<Texture>::Status::RECEIVED) {
                        YR_LOG("[ktx2] %s: result %u detail %u (gfx %u reason %u)\n", TEXTURES[i], unsigned(slots[i].result()), slots[i].detail(),
                            unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    textures[i] = slots[i].ref();
                }
                return true;
            }

            bool makeReferences() {
                for(uint32_t i = 0; i < TEXTURE_COUNT; ++i) {
                    Ktx2File f;
                    if(Ktx2File::open(readAsset(AssetType::TEXTURE, TEXTURES[i]), &f) != Ktx2File::Result::OK) {
                        YR_LOG("[ktx2] %s: open for reference\n", TEXTURES[i]);
                        return false;
                    }
                    TextureFormat chosen = TextureFormat::NONE;
                    f.chooseFormat(nullptr, 0, &chosen);
                    const TextureFormat rgba = f.content() == Ktx2File::Content::RAW ? f.rawFormat()
                        : f.isSrgb() ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNORM;
                    if(f.transcode(rgba, &refs[i].rgba) != Ktx2File::Result::OK) {
                        YR_LOG("[ktx2] %s: transcode for reference\n", TEXTURES[i]);
                        return false;
                    }
                    refs[i].width = f.width();
                    refs[i].height = f.height();
                    refs[i].mips = f.mipLevels();
                    YR_LOG("[ktx2] %s: content %u type %u %ux%u layers %u mips %u srgb %d -> format %u\n", TEXTURES[i], unsigned(f.content()),
                        unsigned(f.type()), f.width(), f.height(), f.arrayLayers(), f.mipLevels(), int(f.isSrgb()), unsigned(chosen));
                }
                return true;
            }

            bool makePipelines(const RenderPass& pass) {
                ShaderModuleCreationOptions vo{ ktx2_vert_yrsh, ktx2_vert_yrsh_size };
                const ShaderModuleCreationOptions fo[3] = {
                    { ktx2_2d_frag_yrsh, ktx2_2d_frag_yrsh_size },
                    { ktx2_array_frag_yrsh, ktx2_array_frag_yrsh_size },
                    { ktx2_cube_frag_yrsh, ktx2_cube_frag_yrsh_size },
                };
                vert = Graphics::createShaderModule(vo);
                if(!vert) { YR_LOG("[ktx2] vertex shader\n"); return false; }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if(!nearest) { YR_LOG("[ktx2] sampler\n"); return false; }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                for(int k = 0; k < 3; ++k) {
                    frags[k] = Graphics::createShaderModule(fo[k]);
                    if(!frags[k]) { YR_LOG("[ktx2] fragment shader %d\n", k); return false; }
                    PipelineCreationOptions p;
                    p.vertexAttributes = va; p.vertexAttributeCount = 2; p.vertexStride = sizeof(Vtx);
                    p.vertexShader = &vert; p.fragmentShader = &frags[k];
                    p.cullMode = Culling::NONE;
                    p.targets = pass.targetLayout();
                    pipes[k] = Graphics::createPipeline(p);
                    if(!pipes[k]) { YR_LOG("[ktx2] pipeline %d (result %u reason %u)\n", k, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                const Kind kinds[TEXTURE_COUNT] = { Kind::TEX2D, Kind::TEX2D, Kind::TEX2D, Kind::TEX2D, Kind::ARRAY, Kind::CUBE };
                for(uint32_t i = 0; i < TEXTURE_COUNT; ++i) {
                    const Texture* t[1] = { textures[i].get() };
                    const Sampler* s[1] = { &nearest };
                    ShaderResourceSetCreationOptions ro;
                    ro.shader = &frags[int(kinds[i])];
                    ro.set = 0;
                    ro.textures = t; ro.textureCount = 1;
                    ro.samplers = s; ro.samplerCount = 1;
                    sets[i] = Graphics::createShaderResourceSet(ro);
                    if(!sets[i]) { YR_LOG("[ktx2] set %u (result %u reason %u)\n", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                return true;
            }

            bool makeQuads(const RenderPass& pass) {
                const ClipConvention conv = pass.clipConvention();
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                for(uint32_t i = 0; i < PLACE_COUNT; ++i) {
                    const Place& p = PLACES[i];
                    Vtx q[4];
                    for(int v = 0; v < 4; ++v) {
                        const float u = (v & 1) ? 1.0f : 0.0f, t = (v & 2) ? 1.0f : 0.0f;
                        const float px = float(p.x) + u * float(p.w), py = float(p.y) + t * float(p.h);
                        const float yc = 1.0f - 2.0f * py / float(H);
                        q[v] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, 0.5f, 1.0f }, { u, t } };
                    }
                    const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mo;
                    mo.vertices = q; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                    mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                    quads[i] = Graphics::createMesh(mo);
                    if(!quads[i]) { YR_LOG("[ktx2] mesh %u\n", i); return false; }
                }
                return true;
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            AssetRef<Texture> textures[TEXTURE_COUNT];
            Reference refs[TEXTURE_COUNT];
            ShaderModule vert, frags[3];
            Sampler nearest;
            Pipeline pipes[3];
            ShaderResourceSet sets[TEXTURE_COUNT];
            Mesh quads[PLACE_COUNT];
        };
    }

    GpuTestBlock* createKtx2Block() { return new Ktx2Block; }
}
