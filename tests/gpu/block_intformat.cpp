// intformat 블록(spec-04r G10c): 정수 포맷 R32_UINT·R32_SINT·RG32_UINT 를 색 타깃·샘플링·저장 텍스처·복사 읽기로 돌려 값을 정수 그대로
// 맞춥니다(2^24 를 넘는 값 — float 로 거치면 깨지는 자리).
//   패스  색 0 RGBA8(틀이 찍음, 보지 않음) + 색 1 R32_UINT·2 R32_SINT·3 RG32_UINT, 지움 값은 clearUint(2^24 위·음수 비트).
//         그리기 1: 왼쪽 절반(x < W/2)에 intformat_write.frag 의 식. 그리기 2: 왼쪽 위 사분의 일 아래쪽(x < W/4, y ≥ H/2)에
//         intformat_fetch.frag — 올린 16×16 정수 텍스처(R32_UINT·RG32_UINT 는 세트 0 의 utexture2D, R32_SINT 는 세트 1 의 itexture2D)를
//         texelFetch. 나머지는 지움 값. 프레임 1 에 색 1~3 을 복사하고 프레임 2 에 읽어 CPU 식과 픽셀마다 맞춤.
//   넓은  RGBA32_UINT 는 색 타깃 상한(4) 때문에 앞에 도는 16×16 패스 하나로: updateRegion 으로 갈아 넣은 텍스처를 intformat_wide.frag 가
//         gl_FragCoord 의 텍셀로 읽어 쓰고, 같은 식을 CPU 와 맞춤.
//   저장  GfxFeature::STORAGE_TEXTURE 면 32×32 정수 저장 텍스처 셋에 intformat_store.comp(writeonly r32ui·r32i·rg32ui)를 쓰고, r32ui 읽고 쓰기가
//         되면 intformat_rw.comp(| 0x00F000F0)를 이어 돌려 Graphics::readback(Texture) 로 맞춤.
//   거절  정수 타깃 블렌딩 → INVALID_ARGUMENT·INTEGER_BLEND, 정수 텍스처에 거르는 기본 샘플러 → MISMATCH·SAMPLE_TYPE, float 텍스처를
//         utexture2D 자리에·정수 텍스처(올린 것·패스 타깃)를 texture2D 자리에 → MISMATCH·SAMPLE_TYPE(패스 타깃의 utexture2D 자리는 됨),
//         정수 사슬 → UNSUPPORTED·FORMAT_COLOR_TARGET, supportsFormat(R32_UINT, COLOR_TARGET, 4) 거짓.
// 찍을 프레임 3 이상(--frames 3), 크기는 64×64 이상.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "pattern_vert_yrsh.h"
#include "intformat_write_frag_yrsh.h"
#include "intformat_fetch_frag_yrsh.h"
#include "intformat_float_frag_yrsh.h"
#include "intformat_wide_frag_yrsh.h"
#include "intformat_store_comp_yrsh.h"
#include "intformat_rw_comp_yrsh.h"

#include <cstring>
#include <utility>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t DATA = 16, STORE = 32;
        constexpr uint32_t CLEAR_U = 0xFFFFFFF7u, CLEAR_RG0 = 0x01000001u, CLEAR_RG1 = 0xFEDCBA98u;
        constexpr int32_t CLEAR_I = -16777219;

        class IntFormatBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
            struct Own { IntFormatBlock* self; int which; };   // 0..2 = 색 1..3, 3..5 = 저장 텍스처 U·I·RG
            struct WideDraw final : PassRecorder {
                IntFormatBlock* self = nullptr;
                void record(RenderPass& pass) override {
                    pass.bindPipeline(self->widePipe);
                    pass.bindSet(0, self->wideSet);
                    pass.draw(&self->wideQuad);
                }
            };

        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[1].format = TextureFormat::R32_UINT;
                o.color[2].format = TextureFormat::R32_SINT;
                o.color[3].format = TextureFormat::RG32_UINT;
                o.color[1].clearUint[0] = CLEAR_U;
                std::memcpy(&o.color[2].clearUint[0], &CLEAR_I, 4);
                o.color[3].clearUint[0] = CLEAR_RG0;
                o.color[3].clearUint[1] = CLEAR_RG1;
                for (uint32_t i = 1; i < 4; ++i) {
                    o.color[i].copySource = true;
                    o.color[i].sampledAfter = true;
                }
                return o;
            }

            ~IntFormatBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                const RenderPass& pass = target.getPass();
                W = pass.width();
                H = pass.height();
                if (W < 64 || H < 64) { YR_LOG("[intformat] size must be at least 64x64\n"); return false; }
                for (TextureFormat f : { TextureFormat::R32_UINT, TextureFormat::R32_SINT, TextureFormat::RG32_UINT, TextureFormat::RGBA32_UINT }) {
                    if (!Graphics::supportsFormat(f, FormatUsage::COLOR_TARGET) || !Graphics::supportsFormat(f, FormatUsage::SAMPLED)) {
                        YR_LOG("[intformat] format %u: color target %d sampled %d\n", unsigned(f), int(Graphics::supportsFormat(f, FormatUsage::COLOR_TARGET)),
                               int(Graphics::supportsFormat(f, FormatUsage::SAMPLED)));
                        return false;
                    }
                }
                if (!makeDraws(pass) || !makeData() || !makeWide()) { return false; }
                for (uint32_t i = 0; i < 3; ++i) {
                    copies[i] = Graphics::createColorCopyTarget(pass, i + 1, CopyTargetKind::BUFFER);
                    if (!copies[i]) { YR_LOG("[intformat] copy target %u (result %u reason %u)\n", i + 1, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                storage = Graphics::supports(GfxFeature::STORAGE_TEXTURE);
                if (storage && !makeStorage()) { return false; }
                checkRefusals(pass);
                target.setRecorder(this);
                target.setPredecessor(1, wideNode.get());
                if (storage) {
                    computeNode.setRecorder(this);
                    target.setPredecessor(0, &computeNode);
                }
                YR_LOG("[intformat] storage %s (read_write r32ui %s)\n", storage ? "on" : "off", readWrite ? "on" : "off");
                return true;
            }

            void record(RenderPass& pass) override {
                pass.bindPipeline(writePipe);
                pass.draw(&leftHalf);
                pass.bindPipeline(fetchPipe);
                pass.bindSet(0, fetchSetU);
                pass.bindSet(1, fetchSetI);
                pass.draw(&fetchQuad);
            }

            void record(ComputePass& pass) override {
                pass.bindPipeline(storePipe);
                for (uint32_t s = 0; s < 3; ++s) { pass.bindSet(s, storeSets[s]); }
                pass.dispatch(STORE / 8, STORE / 8);
                if (!readWrite) { return; }
                pass.memoryBarrier();
                pass.bindPipeline(rwPipe);
                pass.bindSet(0, rwSet);
                pass.dispatch(STORE / 8, STORE / 8);
            }

            void update(uint32_t frame) override {
                if (frame == 1) {
                    for (uint32_t i = 0; i < 3; ++i) { node->copyColorAfter(i + 1, copies[i]); }
                    wideNode->copyColorAfter(0, wideCopy);
                }
                else if (frame == 2) {
                    for (int i = 0; i < 3; ++i) {
                        own[i] = { this, i };
                        ++pending;
                        Graphics::readback(copies[i], onRead, &own[i]);
                    }
                    ++pending;
                    Graphics::readback(wideCopy, onWide, this);
                    if (storage) {
                        for (int i = 0; i < 3; ++i) {
                            own[3 + i] = { this, 3 + i };
                            ++pending;
                            Graphics::readback(storeTex[i], 0, 0, 0, 0, onRead, &own[3 + i]);
                        }
                    }
                    requested = true;
                }
            }

            bool busy() const override { return pending > 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (!requested) { YR_LOG("[intformat] capture frame must be 3 or later (got %u)\n", frame); return false; }
                return true;
            }

            bool passed() const override {
                const uint32_t want = storage ? 7 : 4;
                YR_LOG("[intformat] reads %u of %u, wrong %u (first %d), refusals %s\n", reads, want, wrong, firstWrong, refusalsOk ? "ok" : "WRONG");
                return reads == want && wrong == 0 && refusalsOk;
            }

        private:
            struct Vtx { float clip[4]; float pixel[2]; };

            /// 색 타깃 c(1..3) 픽셀 (x, y) 의 기대 값(성분 둘째는 RG32_UINT 만).
            void expectedTarget(uint32_t c, uint32_t x, uint32_t y, uint32_t out[2]) const {
                out[1] = 0;
                if (x < W / 4 && y >= H / 2) {   // 그리기 2: 올린 텍스처 texelFetch
                    const uint32_t k = (y & 15u) * DATA + (x & 15u);
                    if (c == 1) { out[0] = dataU[k] ^ 0x5A5A5A5Au; }
                    else if (c == 2) { out[0] = uint32_t(dataI[k] - 7); }
                    else { out[0] = dataRG[k * 2] + 1u; out[1] = dataRG[k * 2 + 1] + 2u; }
                }
                else if (x < W / 2) {   // 그리기 1: 식
                    if (c == 1) { out[0] = 0x89ABCDEFu ^ (x | (y << 16)); }
                    else if (c == 2) { out[0] = uint32_t(-16777217 - int32_t(x * 1000u + y)); }
                    else { out[0] = 0xFFFFFFFFu - x; out[1] = 0x01000000u + y * 65536u + x; }
                }
                else {   // 지움 값
                    if (c == 1) { out[0] = CLEAR_U; }
                    else if (c == 2) { out[0] = uint32_t(CLEAR_I); }
                    else { out[0] = CLEAR_RG0; out[1] = CLEAR_RG1; }
                }
            }

            /// 저장 텍스처 s(0 U, 1 I, 2 RG) (x, y) 의 기대 값.
            void expectedStore(uint32_t s, uint32_t x, uint32_t y, uint32_t out[2]) const {
                out[1] = 0;
                if (s == 0) {
                    out[0] = 0xC0000000u + x * 0x00010001u + y * 0x01000100u;
                    if (readWrite) { out[0] |= 0x00F000F0u; }
                }
                else if (s == 1) { out[0] = uint32_t(-2000000000 + int32_t(x * 3u + y * 70001u)); }
                else { out[0] = 0xFFFF0000u | (y << 8) | x; out[1] = 0x7F000000u + x * y; }
            }

            static void onRead(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                IntFormatBlock* self = o->self;
                --self->pending;
                const bool store = o->which >= 3;
                const uint32_t kind = store ? uint32_t(o->which - 3) : uint32_t(o->which);   // 0 U, 1 I, 2 RG
                const TextureFormat want = kind == 0 ? TextureFormat::R32_UINT : kind == 1 ? TextureFormat::R32_SINT : TextureFormat::RG32_UINT;
                const uint32_t w = store ? STORE : self->W, h = store ? STORE : self->H, texel = kind == 2 ? 8 : 4;
                ++self->reads;
                bool ok = r.result == GfxResult::OK && r.data && r.width == w && r.height == h && r.format == want;
                if (!ok) {
                    YR_LOG("[intformat] read %d: result %u %ux%u format %u\n", o->which, unsigned(r.result), r.width, r.height, unsigned(r.format));
                }
                uint32_t bad = 0;
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; ok && y < h; ++y) {
                    for (uint32_t x = 0; x < w; ++x) {
                        uint32_t e[2], g[2] = { 0, 0 };
                        if (store) { self->expectedStore(kind, x, y, e); }
                        else { self->expectedTarget(kind + 1, x, y, e); }
                        std::memcpy(g, p + size_t(y) * r.rowBytes + size_t(x) * texel, texel);
                        if (g[0] != e[0] || (kind == 2 && g[1] != e[1])) {
                            if (bad < 3) {
                                YR_LOG("[intformat] %s %u (%u, %u): %08x %08x want %08x %08x\n", store ? "storage" : "target", store ? kind : kind + 1, x, y,
                                       g[0], g[1], e[0], e[1]);
                            }
                            ++bad;
                        }
                    }
                }
                if (ok) { YR_LOG("[intformat] %s %u: bad %u of %u\n", store ? "storage" : "target", store ? kind : kind + 1, bad, w * h); }
                if (!ok || bad) {
                    if (self->wrong == 0) { self->firstWrong = o->which; }
                    ++self->wrong;
                }
            }

            static void onWide(const ReadbackResult& r, void* user) {
                IntFormatBlock* self = static_cast<IntFormatBlock*>(user);
                --self->pending;
                ++self->reads;
                const bool ok = r.result == GfxResult::OK && r.data && r.width == DATA && r.height == DATA && r.format == TextureFormat::RGBA32_UINT;
                uint32_t bad = 0;
                for (uint32_t k = 0; ok && k < DATA * DATA; ++k) {
                    uint32_t g[4];
                    std::memcpy(g, static_cast<const uint8_t*>(r.data) + size_t(k / DATA) * r.rowBytes + size_t(k % DATA) * 16, 16);
                    const uint32_t* d = self->dataWide + k * 4;
                    if (g[0] != (d[0] ^ 0x5A5A5A5Au) || g[1] != d[1] || g[2] != (d[2] ^ 0x80000000u) || g[3] != (d[3] ^ 1u)) { ++bad; }
                }
                YR_LOG("[intformat] wide: result %u %ux%u format %u, bad %u of %u\n", unsigned(r.result), r.width, r.height, unsigned(r.format), bad, DATA * DATA);
                if (!ok || bad) {
                    if (self->wrong == 0) { self->firstWrong = 6; }
                    ++self->wrong;
                }
            }

            bool makeWide() {
                for (uint32_t k = 0; k < DATA * DATA; ++k) {
                    dataWide[k * 4] = 0xFF800001u + k;   // float 로 거치면 바뀌는 NaN 비트
                    dataWide[k * 4 + 1] = 0x01000001u + k * 65537u;
                    dataWide[k * 4 + 2] = 0xFFFFFFFFu - k;
                    dataWide[k * 4 + 3] = k;
                }
                TextureCreationOptions t;
                t.width = t.height = DATA;
                t.format = TextureFormat::RGBA32_UINT;
                t.updatable = true;
                texWide = Graphics::createTexture(t);
                // 위아래 반씩 — 줄이 맞는지도 봄.
                const bool filled = texWide && texWide.updateRegion(dataWide + DATA * DATA * 2, 0, 0, 0, DATA / 2, DATA, DATA / 2)
                    && texWide.updateRegion(dataWide, 0, 0, 0, 0, DATA, DATA / 2);
                wideFrag = Graphics::createShaderModule({ intformat_wide_frag_yrsh, intformat_wide_frag_yrsh_size });
                RenderPassCreationOptions o;
                o.width = o.height = DATA;
                o.color[0].format = TextureFormat::RGBA32_UINT;
                o.color[0].copySource = true;
                RenderPass pass = Graphics::createRenderPass(o);
                if (!filled || !wideFrag || !pass) { YR_LOG("[intformat] wide (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va;
                p.vertexAttributeCount = 2;
                p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vert;
                p.fragmentShader = &wideFrag;
                p.cullMode = Culling::NONE;
                p.targets = pass.targetLayout();
                widePipe = Graphics::createPipeline(p);
                const Texture* list[1] = { &texWide };
                ShaderResourceSetCreationOptions s;
                s.shader = &wideFrag;
                s.textures = list;
                s.textureCount = 1;
                wideSet = Graphics::createShaderResourceSet(s);
                const Vtx q[3] = { { { -1.0f, -1.0f, 0.5f, 1.0f }, {} }, { { 3.0f, -1.0f, 0.5f, 1.0f }, {} }, { { -1.0f, 3.0f, 0.5f, 1.0f }, {} } };
                const uint16_t idx[3] = { 0, 1, 2 };
                MeshCreationOptions mo;
                mo.vertices = q;
                mo.vertexCount = 3;
                mo.vertexStride = sizeof(Vtx);
                mo.indices = idx;
                mo.indexCount = 3;
                mo.indexSize = 2;
                wideQuad = Graphics::createMesh(mo);
                wideCopy = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                if (!widePipe || !wideSet || !wideQuad || !wideCopy) { YR_LOG("[intformat] wide draw (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                wideDraw.self = this;
                wideNode = UniquePtr<PassGraph>(new PassGraph(std::move(pass), &wideDraw));
                return true;
            }

            bool makeDraws(const RenderPass& pass) {
                ShaderModuleCreationOptions vs{ pattern_vert_yrsh, pattern_vert_yrsh_size }, ws{ intformat_write_frag_yrsh, intformat_write_frag_yrsh_size },
                    fs{ intformat_fetch_frag_yrsh, intformat_fetch_frag_yrsh_size }, ff{ intformat_float_frag_yrsh, intformat_float_frag_yrsh_size };
                vert = Graphics::createShaderModule(vs);
                writeFrag = Graphics::createShaderModule(ws);
                fetchFrag = Graphics::createShaderModule(fs);
                floatFrag = Graphics::createShaderModule(ff);
                if (!vert || !writeFrag || !fetchFrag || !floatFrag) { YR_LOG("[intformat] shader modules (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                const VertexAttribute va[2] = { { 0, 0, 4, VertexType::F32, false }, { 1, 16, 2, VertexType::F32, false } };
                PipelineCreationOptions p;
                p.vertexAttributes = va;
                p.vertexAttributeCount = 2;
                p.vertexStride = sizeof(Vtx);
                p.vertexShader = &vert;
                p.fragmentShader = &writeFrag;
                p.cullMode = Culling::NONE;
                p.targets = pass.targetLayout();
                writePipe = Graphics::createPipeline(p);
                p.fragmentShader = &fetchFrag;
                fetchPipe = Graphics::createPipeline(p);
                if (!writePipe || !fetchPipe) { YR_LOG("[intformat] pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                // 정수 타깃에 블렌딩(색 0 은 float 이라 됨) → INVALID_ARGUMENT·INTEGER_BLEND
                p.alphaBlend[0] = AlphaBlend::normal();
                p.alphaBlend[2] = AlphaBlend::normal();
                const Pipeline blended = Graphics::createPipeline(p);
                blendOk = !blended && Graphics::lastResult() == GfxResult::INVALID_ARGUMENT && Graphics::lastReason() == GfxReason::INTEGER_BLEND;
                p.alphaBlend[2] = AlphaBlend::overwrite();
                const Pipeline floatBlend = Graphics::createPipeline(p);   // 색 0 만 블렌딩은 됨
                blendOk = blendOk && floatBlend;

                const ClipConvention conv = pass.clipConvention();
                const bool flipY = conv == ClipConvention::Y_FLIPPED || conv == ClipConvention::Z_MINUS1_Y_FLIPPED;
                auto quad = [&](float x0, float y0, float x1, float y1, Mesh* out) {
                    Vtx q[4];
                    for (int i = 0; i < 4; ++i) {
                        const float px = (i & 1) ? x1 : x0, py = (i & 2) ? y1 : y0;
                        const float yc = 1.0f - 2.0f * py / float(H);
                        q[i] = { { 2.0f * px / float(W) - 1.0f, flipY ? -yc : yc, 0.5f, 1.0f }, { px, py } };
                    }
                    const uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mo;
                    mo.vertices = q;
                    mo.vertexCount = 4;
                    mo.vertexStride = sizeof(Vtx);
                    mo.indices = idx;
                    mo.indexCount = 6;
                    mo.indexSize = 2;
                    *out = Graphics::createMesh(mo);
                    return static_cast<bool>(*out);
                };
                if (!quad(0.0f, 0.0f, float(W / 2), float(H), &leftHalf) || !quad(0.0f, float(H / 2), float(W / 4), float(H), &fetchQuad)) {
                    YR_LOG("[intformat] meshes\n");
                    return false;
                }
                return true;
            }

            bool makeData() {
                for (uint32_t k = 0; k < DATA * DATA; ++k) {
                    dataU[k] = 0xF0000000u + k * 0x01010101u;
                    dataI[k] = int32_t(-2147483000 + int32_t(k) * 7919);
                    dataRG[k * 2] = 0x80000000u | k;
                    dataRG[k * 2 + 1] = 0xFFFFFF00u + k;
                }
                TextureCreationOptions t;
                t.width = t.height = DATA;
                t.format = TextureFormat::R32_UINT;
                t.data = dataU;
                texU = Graphics::createTexture(t);
                t.format = TextureFormat::R32_SINT;
                t.data = dataI;
                texI = Graphics::createTexture(t);
                t.format = TextureFormat::RG32_UINT;
                t.data = dataRG;
                texRG = Graphics::createTexture(t);
                if (!texU || !texI || !texRG) { YR_LOG("[intformat] data textures (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const Texture* u[2] = { &texU, &texRG };
                ShaderResourceSetCreationOptions s;
                s.shader = &fetchFrag;
                s.set = 0;
                s.textures = u;
                s.textureCount = 2;
                fetchSetU = Graphics::createShaderResourceSet(s);
                const Texture* i[1] = { &texI };
                s.set = 1;
                s.textures = i;
                s.textureCount = 1;
                fetchSetI = Graphics::createShaderResourceSet(s);
                if (!fetchSetU || !fetchSetI) { YR_LOG("[intformat] fetch sets (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                return true;
            }

            bool makeStorage() {
                ShaderModuleCreationOptions so{ intformat_store_comp_yrsh, intformat_store_comp_yrsh_size }, ro{ intformat_rw_comp_yrsh, intformat_rw_comp_yrsh_size };
                storeShader = Graphics::createShaderModule(so);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &storeShader;
                storePipe = storeShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                if (!storePipe) { YR_LOG("[intformat] store pipeline (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                const TextureFormat formats[3] = { TextureFormat::R32_UINT, TextureFormat::R32_SINT, TextureFormat::RG32_UINT };
                for (uint32_t i = 0; i < 3; ++i) {
                    if (!Graphics::supportsFormat(formats[i], FormatUsage::STORAGE)) { YR_LOG("[intformat] storage format %u unsupported\n", unsigned(formats[i])); return false; }
                    TextureCreationOptions t;
                    t.width = t.height = STORE;
                    t.format = formats[i];
                    t.storage = true;
                    storeTex[i] = Graphics::createTexture(t);
                    if (!storeTex[i]) { YR_LOG("[intformat] storage texture %u (result %u reason %u)\n", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    const Texture* st[1] = { &storeTex[i] };
                    ShaderResourceSetCreationOptions s;
                    s.shader = &storeShader;
                    s.set = i;
                    s.storageTextures = st;
                    s.storageTextureCount = 1;
                    storeSets[i] = Graphics::createShaderResourceSet(s);
                    if (!storeSets[i]) { YR_LOG("[intformat] store set %u (result %u reason %u)\n", i, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                readWrite = Graphics::supportsFormat(TextureFormat::R32_UINT, FormatUsage::STORAGE_READ_WRITE);
                if (!readWrite) { return true; }
                rwShader = Graphics::createShaderModule(ro);
                cp.computeShader = &rwShader;
                rwPipe = rwShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                const Texture* st[1] = { &storeTex[0] };
                ShaderResourceSetCreationOptions s;
                s.shader = &rwShader;
                s.set = 0;
                s.storageTextures = st;
                s.storageTextureCount = 1;
                rwSet = rwPipe ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!rwSet) { YR_LOG("[intformat] read_write pipeline/set (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                return true;
            }

            void checkRefusals(const RenderPass& pass) {
                // 정수 텍스처에 거르는 기본 샘플러
                const Sampler linear = Graphics::createSampler(SamplerCreationOptions{});
                TextureCreationOptions t;
                t.width = t.height = DATA;
                t.format = TextureFormat::R32_UINT;
                t.data = dataU;
                t.defaultSampler = linear;
                const Texture filtered = Graphics::createTexture(t);
                const bool samplerOk = linear && !filtered && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::SAMPLE_TYPE;
                SamplerCreationOptions no;
                no.magFilter = no.minFilter = no.mipFilter = Filter::NEAREST;
                t.defaultSampler = Graphics::createSampler(no);
                const Texture nearest = Graphics::createTexture(t);
                const bool nearestOk = static_cast<bool>(nearest);

                // 샘플 타입: utexture2D 자리에 float 텍스처, texture2D 자리에 정수 텍스처(올린 것·패스 타깃)
                Array<uint8_t> rgba(DATA * DATA * 4, 7);
                TextureCreationOptions f;
                f.width = f.height = DATA;
                f.data = rgba.data();
                const Texture floatTex = Graphics::createTexture(f);
                auto refused = [](const ShaderModule& shader, uint32_t set, const Texture* const* list, uint32_t n) {
                    ShaderResourceSetCreationOptions s;
                    s.shader = &shader;
                    s.set = set;
                    s.textures = list;
                    s.textureCount = n;
                    const ShaderResourceSet made = Graphics::createShaderResourceSet(s);
                    return !made && Graphics::lastResult() == GfxResult::MISMATCH && Graphics::lastReason() == GfxReason::SAMPLE_TYPE;
                };
                const Texture* floatInU[2] = { &texU, &floatTex };
                const Texture* intInFloat[1] = { &texI };
                const Texture target1 = pass.colorTarget(1);
                const Texture* targetInFloat[1] = { &target1 };
                const Texture target3 = pass.colorTarget(3);
                const Texture* targetsInU[2] = { &target1, &target3 };
                ShaderResourceSetCreationOptions good;
                good.shader = &fetchFrag;
                good.set = 0;
                good.textures = targetsInU;
                good.textureCount = 2;
                const ShaderResourceSet targetSet = Graphics::createShaderResourceSet(good);
                const bool typeOk = floatTex && refused(fetchFrag, 0, floatInU, 2) && refused(floatFrag, 0, intInFloat, 1) && refused(floatFrag, 0, targetInFloat, 1)
                    && targetSet;

                // 사슬·MSAA
                RenderPassChainCreationOptions co;
                co.width = co.height = 16;
                co.color[0].format = TextureFormat::R32_UINT;
                co.subpasses[0].colorMask = 1;
                co.subpassCount = 1;
                const RenderPassChain chain = Graphics::createRenderPassChain(co);
                const bool chainOk = !chain && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == GfxReason::FORMAT_COLOR_TARGET;
                const bool msaaOk = !Graphics::supportsFormat(TextureFormat::R32_UINT, FormatUsage::COLOR_TARGET, 4)
                    && !Graphics::supportsFormat(TextureFormat::RG32_UINT, FormatUsage::COLOR_TARGET, 4);

                refusalsOk = blendOk && samplerOk && nearestOk && typeOk && chainOk && msaaOk;
                YR_LOG("[intformat] refusals: integer blend %s, filtering default sampler %s (nearest made %s), sample type %s, chain %s, MSAA %s\n",
                       blendOk ? "ok" : "WRONG", samplerOk ? "ok" : "WRONG", nearestOk ? "ok" : "WRONG", typeOk ? "ok" : "WRONG", chainOk ? "ok" : "WRONG",
                       msaaOk ? "ok" : "WRONG");
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0;
            ShaderModule vert, writeFrag, fetchFrag, floatFrag, storeShader, rwShader;
            Pipeline writePipe, fetchPipe;
            ComputePipeline storePipe, rwPipe;
            Mesh leftHalf, fetchQuad;
            Texture texU, texI, texRG, storeTex[3];
            ShaderResourceSet fetchSetU, fetchSetI, storeSets[3], rwSet;
            CopyTarget copies[3];
            ComputeGraph computeNode;
            uint32_t dataU[DATA * DATA]{};
            int32_t dataI[DATA * DATA]{};
            uint32_t dataRG[DATA * DATA * 2]{};
            uint32_t dataWide[DATA * DATA * 4]{};
            Texture texWide;
            ShaderModule wideFrag;
            Pipeline widePipe;
            ShaderResourceSet wideSet;
            Mesh wideQuad;
            CopyTarget wideCopy;
            WideDraw wideDraw;
            UniquePtr<PassGraph> wideNode;
            Own own[6];
            uint32_t pending = 0, reads = 0, wrong = 0;
            int firstWrong = -1;
            bool storage = false, readWrite = false, requested = false, blendOk = false, refusalsOk = false;
        };
    }

    GpuTestBlock* createIntFormatBlock() { return new IntFormatBlock; }
}
