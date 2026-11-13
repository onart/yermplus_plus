// storagecopy 블록(spec-04r G10b P6): 저장 텍스처의 (층, 밉) 하나·3D 의 (z 조각, 밉) 하나를 복사(TransferPass::copy(…, layer, mip),
// Graphics::createCopyTarget(…, mip))해 읽고(Graphics::readback) CPU 값과 정확히 맞춥니다. 찍는 패스는 비움(블록 타깃 지움 값) — 판정은 읽기 결과.
//   배열  RGBA16F 64² · 층 3 · 밉 4, storagearray_fill.comp(밉마다 그 밉을 묶은 세트로 모든 층에 (l / 4, m / 8, x / 64, y / 64)).
//         (층, 밉) 12 개 모두 BUFFER 받는 쪽으로 통째, 층 2·밉 1 의 부분 사각형 (8, 4) 16 × 8, 층 1·밉 2 를 TEXTURE 받는 쪽으로.
//   3D    RGBA16F 16³ · 밉 2(GfxFeature::STORAGE_TEXTURE_3D 일 때), storagecopy_fill3d.comp((x / 16, y / 16, z / 16, m / 8)).
//         (z, 밉) = (0, 0)·(5, 0)·(15, 0)·(0, 1)·(7, 1).
//   직접  Graphics::readback(배열) = 층 0·밉 0, Graphics::readback(3D) = UNSUPPORTED·COPY_SOURCE.
//   거절  createCopyTarget 의 밉 수 이상·그 밉보다 큰 사각형 → INVALID_ARGUMENT, 저장 텍스처 아닌 원본 → UNSUPPORTED·COPY_SOURCE.
// 프레임 1 에 채우고 복사, 프레임 2 의 update 에서 읽기를 요청 — 찍을 프레임 3 이상(--frames 3).
// GfxFeature::STORAGE_TEXTURE 가 없는 백엔드(GLES 3.0·WebGL2)는 createCopyTarget(배열) 이 UNSUPPORTED 인지 보고 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "storagearray_fill_comp_yrsh.h"
#include "storagecopy_fill3d_comp_yrsh.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace yr {
    namespace {
        constexpr uint32_t SIDE = 64, LAYERS = 3, MIPS = 4, VSIDE = 16, VMIPS = 2;

        class StorageCopyBlock final : public GpuTestBlock, public ComputeRecorder, public TransferRecorder {
            struct Copy {
                bool volume;
                uint32_t layer, mip, x, y, w, h;
                CopyTargetKind kind;
                CopyTarget target;
            };
            struct Own { StorageCopyBlock* self; int index; };   // index −1 = 직접 읽기(배열)

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            bool setup(PassGraph& target) override {
                TextureCreationOptions ao;
                ao.type = TextureType::TEXTURE_2D_ARRAY;
                ao.format = TextureFormat::RGBA16_FLOAT;
                ao.width = ao.height = SIDE;
                ao.arrayLayers = LAYERS;
                ao.mipLevels = MIPS;
                ao.storage = true;
                if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE)) {
                    const CopyTarget c = Graphics::createCopyTarget(Texture(), CopyTargetKind::BUFFER, 0, 0, 1);
                    TextureCreationOptions plain;
                    plain.width = plain.height = 4;
                    std::vector<uint8_t> px(64, 255);
                    plain.data = px.data();
                    const Texture t = Graphics::createTexture(plain);
                    const CopyTarget c2 = t ? Graphics::createCopyTarget(t, CopyTargetKind::BUFFER, 0, 0, 1) : CopyTarget();
                    YR_LOG("[storagecopy] no STORAGE_TEXTURE: copy target from a plain texture %s (result %u reason %u)\n", c2 ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    return !c && !c2 && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                layers = Graphics::createTexture(ao);
                if (!layers) { YR_LOG("[storagecopy] array texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                volume3D = Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D);
                if (volume3D) {
                    TextureCreationOptions vo;
                    vo.type = TextureType::TEXTURE_3D;
                    vo.format = TextureFormat::RGBA16_FLOAT;
                    vo.width = vo.height = vo.depth = VSIDE;
                    vo.mipLevels = VMIPS;
                    vo.storage = true;
                    volume = Graphics::createTexture(vo);
                    if (!volume) { YR_LOG("[storagecopy] 3D texture (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                if (!makeCompute() || !makeCopies()) { return false; }
                checkRefusals();
                computeNode.setRecorder(this);
                transferNode.setRecorder(this);
                transferNode.setPredecessor(0, &computeNode);
                target.setPredecessor(0, &transferNode);
                YR_LOG("[storagecopy] %zu copies (3D %s)\n", copies.size(), volume3D ? "on" : "off");
                return true;
            }

            void record(ComputePass& pass) override {
                pass.bindPipeline(fillPipe);
                for (uint32_t m = 0; m < MIPS; ++m) {
                    const int32_t push[4] = { int32_t(m), int32_t(SIDE >> m), int32_t(LAYERS), 0 };
                    pass.bindSet(0, fillSets[m]);
                    pass.push(push, sizeof(push));
                    pass.dispatch(((SIDE >> m) + 7) / 8, ((SIDE >> m) + 7) / 8);
                }
                if (!volume3D) { return; }
                pass.bindPipeline(fill3dPipe);
                for (uint32_t m = 0; m < VMIPS; ++m) {
                    const uint32_t side = VSIDE >> m;
                    const int32_t push[4] = { int32_t(m), int32_t(side), 0, 0 };
                    pass.bindSet(0, fill3dSets[m]);
                    pass.push(push, sizeof(push));
                    pass.dispatch((side + 3) / 4, (side + 3) / 4, (side + 3) / 4);
                }
            }

            void record(TransferPass& pass) override {
                for (const Copy& c : copies) { pass.copy(c.volume ? volume : layers, c.target, c.x, c.y, c.layer, c.mip); }
            }

            void update(uint32_t frame) override {
                if (skipped || frame != 2) { return; }
                own.resize(copies.size() + 1);
                for (size_t i = 0; i < copies.size(); ++i) {
                    own[i] = { this, int(i) };
                    ++pending;
                    Graphics::readback(copies[i].target, onRead, &own[i]);
                }
                own[copies.size()] = { this, -1 };
                ++pending;
                Graphics::readback(layers, 0, 0, 0, 0, onRead, &own[copies.size()]);
                if (volume3D) {   // 3D 는 직접 원본이 아님
                    struct Nop { static void call(const ReadbackResult&, void*) {} };
                    Graphics::readback(volume, 0, 0, 0, 0, Nop::call, nullptr);
                    direct3DOk = Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::COPY_SOURCE;
                }
                else { direct3DOk = true; }
                requested = true;
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (!requested) { YR_LOG("[storagecopy] capture frame must be 3 or later (got %u)\n", frame); return false; }
                YR_LOG("[storagecopy] frame %u: copies wrong %u of %zu (first %d), direct array read %s, direct 3D read refused %s, refusals %s\n", frame,
                       wrongCopies, copies.size(), firstWrong, directOk ? "ok" : "WRONG", direct3DOk ? "ok" : "WRONG", refusalsOk ? "ok" : "WRONG");
                return wrongCopies == 0 && readCopies == copies.size() && directOk && direct3DOk && refusalsOk;
            }

        private:
            static float half(uint16_t h) {
                const uint32_t sg = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return sg ? -v : v;
            }

            /// 원본 텍셀 (x, y) 의 기대값(머리말).
            static void expected(const Copy& c, uint32_t x, uint32_t y, float out[4]) {
                if (c.volume) {
                    out[0] = float(x) / 16.0f; out[1] = float(y) / 16.0f; out[2] = float(c.layer) / 16.0f; out[3] = float(c.mip) / 8.0f;
                }
                else {
                    out[0] = float(c.layer) / 4.0f; out[1] = float(c.mip) / 8.0f; out[2] = float(x) / 64.0f; out[3] = float(y) / 64.0f;
                }
            }

            static void onRead(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                StorageCopyBlock* self = o->self;
                --self->pending;
                Copy direct{ false, 0, 0, 0, 0, SIDE, SIDE, CopyTargetKind::BUFFER, CopyTarget() };
                const Copy& c = o->index < 0 ? direct : self->copies[size_t(o->index)];
                bool ok = r.result == GfxResult::OK && r.width == c.w && r.height == c.h && r.format == TextureFormat::RGBA16_FLOAT;
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; ok && y < c.h; ++y) {
                    for (uint32_t x = 0; ok && x < c.w; ++x) {
                        float want[4];
                        expected(c, c.x + x, c.y + y, want);
                        for (int k = 0; k < 4; ++k) {
                            uint16_t h;
                            std::memcpy(&h, p + size_t(y) * r.rowBytes + size_t(x) * 8 + k * 2, 2);
                            if (half(h) != want[k]) {
                                YR_LOG("[storagecopy] copy %d (%s layer %u mip %u) texel (%u, %u) channel %d: %g want %g\n", o->index, c.volume ? "3D" : "array",
                                       c.layer, c.mip, c.x + x, c.y + y, k, half(h), want[k]);
                                ok = false;
                                break;
                            }
                        }
                    }
                }
                if (o->index < 0) { self->directOk = ok; return; }
                ++self->readCopies;
                if (!ok) {
                    if (self->wrongCopies == 0) { self->firstWrong = o->index; }
                    ++self->wrongCopies;
                }
            }

            bool makeCompute() {
                ShaderModuleCreationOptions fo{ storagearray_fill_comp_yrsh, storagearray_fill_comp_yrsh_size };
                fillShader = Graphics::createShaderModule(fo);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &fillShader;
                fillPipe = fillShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!fillPipe) { YR_LOG("[storagecopy] fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const Texture* lt[1] = { &layers };
                for (uint32_t m = 0; m < MIPS; ++m) {
                    ShaderResourceSetCreationOptions s;
                    s.shader = &fillShader;
                    s.set = 0;
                    s.storageTextures = lt;
                    s.storageTextureCount = 1;
                    s.storageTextureMips = &m;
                    fillSets[m] = Graphics::createShaderResourceSet(s);
                    if (!fillSets[m]) { YR_LOG("[storagecopy] fill set %u (result %u)\n", m, unsigned(Graphics::lastResult())); return false; }
                }
                if (!volume3D) { return true; }
                ShaderModuleCreationOptions vo{ storagecopy_fill3d_comp_yrsh, storagecopy_fill3d_comp_yrsh_size };
                fill3dShader = Graphics::createShaderModule(vo);
                cp.computeShader = &fill3dShader;
                fill3dPipe = fill3dShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!fill3dPipe) { YR_LOG("[storagecopy] 3D fill pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const Texture* vt[1] = { &volume };
                for (uint32_t m = 0; m < VMIPS; ++m) {
                    ShaderResourceSetCreationOptions s;
                    s.shader = &fill3dShader;
                    s.set = 0;
                    s.storageTextures = vt;
                    s.storageTextureCount = 1;
                    s.storageTextureMips = &m;
                    fill3dSets[m] = Graphics::createShaderResourceSet(s);
                    if (!fill3dSets[m]) { YR_LOG("[storagecopy] 3D fill set %u (result %u)\n", m, unsigned(Graphics::lastResult())); return false; }
                }
                return true;
            }

            bool makeCopies() {
                for (uint32_t l = 0; l < LAYERS; ++l) {
                    for (uint32_t m = 0; m < MIPS; ++m) { copies.push_back({ false, l, m, 0, 0, SIDE >> m, SIDE >> m, CopyTargetKind::BUFFER, CopyTarget() }); }
                }
                copies.push_back({ false, 2, 1, 8, 4, 16, 8, CopyTargetKind::BUFFER, CopyTarget() });
                copies.push_back({ false, 1, 2, 0, 0, SIDE >> 2, SIDE >> 2, CopyTargetKind::TEXTURE, CopyTarget() });
                if (volume3D) {
                    const uint32_t zm[5][2] = { { 0, 0 }, { 5, 0 }, { 15, 0 }, { 0, 1 }, { 7, 1 } };
                    for (const auto& q : zm) { copies.push_back({ true, q[0], q[1], 0, 0, VSIDE >> q[1], VSIDE >> q[1], CopyTargetKind::BUFFER, CopyTarget() }); }
                }
                for (Copy& c : copies) {
                    c.target = Graphics::createCopyTarget(c.volume ? volume : layers, c.kind, c.w, c.h, c.mip);
                    if (!c.target) { YR_LOG("[storagecopy] copy target (layer %u mip %u, result %u reason %u)\n", c.layer, c.mip, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                return true;
            }

            void checkRefusals() {
                const CopyTarget farMip = Graphics::createCopyTarget(layers, CopyTargetKind::BUFFER, 0, 0, MIPS);
                const bool mipOk = !farMip && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                const CopyTarget tooBig = Graphics::createCopyTarget(layers, CopyTargetKind::BUFFER, (SIDE >> 1) + 1, 1, 1);
                const bool bigOk = !tooBig && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT;
                TextureCreationOptions plain;
                plain.width = plain.height = 4;
                std::vector<uint8_t> px(64, 255);
                plain.data = px.data();
                const Texture t = Graphics::createTexture(plain);
                const CopyTarget notStorage = t ? Graphics::createCopyTarget(t, CopyTargetKind::BUFFER) : CopyTarget();
                const bool plainOk = t && !notStorage && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::COPY_SOURCE;
                refusalsOk = mipOk && bigOk && plainOk;
                YR_LOG("[storagecopy] refusals: mip out of range %s, rectangle bigger than the mip %s, plain texture %s\n", mipOk ? "ok" : "WRONG",
                       bigOk ? "ok" : "WRONG", plainOk ? "ok" : "WRONG");
            }

            bool skipped = false, volume3D = false, requested = false, directOk = false, direct3DOk = false, refusalsOk = false;
            uint32_t pending = 0, readCopies = 0, wrongCopies = 0;
            int firstWrong = -1;
            Texture layers, volume;
            ShaderModule fillShader, fill3dShader;
            ComputePipeline fillPipe, fill3dPipe;
            ShaderResourceSet fillSets[MIPS], fill3dSets[VMIPS];
            std::vector<Copy> copies;
            std::vector<Own> own;
            ComputeGraph computeNode;
            TransferGraph transferNode;
        };
    }

    GpuTestBlock* createStorageCopyBlock() { return new StorageCopyBlock; }
}
