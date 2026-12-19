// gltfimport 블록(spec-54 GL2): 런타임 glTF 가져오기(GltfImporter)를 자기 검사합니다. 그림은 지우기 색뿐입니다.
// 원본은 mesh 블록과 같은 tests/gpu/models/mesh_sample.gltf(바깥 PNG 셋)를 굽지 않고 BLOB 팩(gputest_gltfsrc)으로 싣고, 맞댈 쪽은 mesh 팩
// (도구 yr_gltf 가 구운 m/f·m/q)입니다. 첫 update 에서 차례로:
//   ① m/f: 기술 없이(엔진에 심은 lit.yrpipe) + LitPipeline(FLOAT) + keepBaked, wait 로 그 자리에서. 구운 꼴 바이트(머티리얼·메시·모델)가
//      도구 산출과 바이트로 같음. 모델의 메시·칸 경로가 결과에서 다 찾아지고 머티리얼마다 LitMaterial 이 있음. 텍스처가 다 만들어졌고
//      크기가 도구 KTX2 와 같음.
//   ② m/q: 팩의 lit_quantized 기술(PipelineDescriptor) + keepBaked → 도구 산출과 바이트로 같음(기술 → 굽기 프로필이 도구의 .yrpipe 읽기와 같음).
//   ③ 잘못된 입력 → 실패(BAKE): 반으로 자른 바이트, 모르는 필수 확장(extensionsRequired), 없는 바깥 버퍼.
//   ④ 이미지 셋을 하나는 없게, 하나는 깨진 PNG, 하나는 WebP 로 읽어 줌 → 성공 + 알림 셋 + 그 텍스처만 빈 핸들, LitMaterial 은 만들어짐.
//   ⑤ 하나는 넣고 바로 cancel(콜백 안 옴), 하나는 기다리지 않음(프레임 맨 앞 펌프가 콜백) — busy 가 둘이 끝날 때까지 틀을 붙잡고,
//      끝나면 cancel 쪽 콜백이 없었고 펌프 쪽은 성공, 넣지 않은 수 0.
//   ⑥ KHR_texture_basisu(GL3): 원본 JSON 을 고쳐 텍스처마다 KHR_texture_basisu 이미지(바깥 *.ktx2 — 읽기 콜백이 도구가 구운 mesh 팩의 KTX2 를
//      줌)를 달고 extensionsRequired 에도 넣음 → 성공, 텍스처 셋이 다 basisu 쪽 이미지(번호 3~5)에서 만들어지고 크기가 도구 KTX2 와 같음.
#include "yr_gputest.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_ktx2.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_string.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_gltf_importer.h"
#include "../../src/scene/yr_lit.h"
#include "yr_gputest_gltfsrc_yrpack.h"
#include "yr_gputest_mesh_yrpack.h"
#include <cstring>

namespace yr {
    namespace {
        /// 읽기 콜백의 사용자 값: 고른 이름은 없거나·깨지거나·WebP 로 줍니다(작업 스레드에서 읽기만).
        struct SourceRead {
            const char* missing = nullptr;
            const char* brokenPng = nullptr;
            const char* webp = nullptr;
            /// *.ktx2 를 mesh 팩의 도구 KTX2(m/f/textures/…)로 줌(⑥).
            bool ktx2 = false;
        };

        bool readSource(void* user, StringView path, Array<uint8_t>* out) {
            const SourceRead* s = static_cast<const SourceRead*>(user);
            const String p(path);
            if (s->missing && p == s->missing) { return false; }
            if (s->brokenPng && p == s->brokenPng) {
                static const uint8_t BROKEN[16] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'X' };
                out->assign(BROKEN, sizeof(BROKEN));
                return true;
            }
            if (s->webp && p == s->webp) {
                static const uint8_t WEBP[16] = { 'R', 'I', 'F', 'F', 8, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', ' ' };
                out->assign(WEBP, sizeof(WEBP));
                return true;
            }
            if (s->ktx2) {
                const char* tool = p == "quadrant.ktx2" ? "m/f/textures/0_srgb" : p == "gradient.ktx2" ? "m/f/textures/1_srgb"
                                 : p == "bumps.ktx2" ? "m/f/textures/2_linear" : nullptr;
                if (tool) {
                    *out = readAsset(AssetType::TEXTURE, tool);
                    return !out->empty();
                }
            }
            *out = readAsset(AssetType::BLOB, ("g/" + p).cStr());
            return !out->empty();
        }

        AssetType typeOf(GltfBakeKind k) {
            if (k == GltfBakeKind::MATERIAL) { return AssetType::MATERIAL; }
            if (k == GltfBakeKind::MODEL) { return AssetType::MODEL; }
            return AssetType::MESH;
        }

        class GltfImportBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~GltfImportBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].clear[0] = 0.4f;
                o.color[0].clear[1] = 0.2f;
                o.color[0].clear[2] = 0.6f;
                o.color[0].clear[3] = 1.0f;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                target.setRecorder(this);
                if (!attachAssetPack(yr_gputest_mesh_yrpack, yr_gputest_mesh_yrpack_size) ||
                    !attachAssetPack(yr_gputest_gltfsrc_yrpack, yr_gputest_gltfsrc_yrpack_size)) {
                    YR_LOG("[gltfimport] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                    return false;
                }
                if (!lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) {
                    YR_LOG("[gltfimport] LitPipeline::create (%u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                source = readAsset(AssetType::BLOB, "g/mesh_sample.gltf");
                if (source.empty()) { YR_LOG("[gltfimport] no g/mesh_sample.gltf\n"); return false; }
                return true;
            }

            void record(RenderPass& pass) override { (void)pass; }

            void update(uint32_t frame) override {
                (void)frame;
                if (ran) { return; }
                ran = true;

                // ① m/f — 심은 lit + LitMaterial
                {
                    GltfImportOptions o;
                    o.path = "m/f";
                    o.lit = &lit;
                    o.read = readSource;
                    o.readUser = &plainRead;
                    o.keepBaked = true;
                    GltfImportResult r = importNow(o, source.clone(), "m/f");
                    if (r.ok()) {
                        compareBaked(r, "m/f");
                        if (!r.model) { fail("m/f no model"); }
                        else {
                            for (uint32_t i = 0; i < r.model->meshCount(); ++i) {
                                if (!r.findMesh(r.model->mesh(i).path)) { fail("m/f model mesh not in result"); }
                            }
                            for (uint32_t i = 0; i < r.model->slotCount(); ++i) {
                                const GltfImportedMaterial* m = r.findMaterial(r.model->slotPath(i));
                                if (!m || !m->table || !m->lit) { fail("m/f slot material / LitMaterial missing"); }
                            }
                        }
                        if (r.textures.empty()) { fail("m/f no textures"); }
                        for (const GltfImportedTexture& t : r.textures) {
                            Ktx2File k;
                            if (Ktx2File::open(readAsset(AssetType::TEXTURE, t.path.cStr()), &k) != Ktx2File::Result::OK) {
                                YR_LOG("[gltfimport] tool texture %s\n", t.path.cStr());
                                fail("m/f tool texture not in pack");
                                continue;
                            }
                            if (!t.texture) { YR_LOG("[gltfimport] %s\n", t.path.cStr()); fail("m/f texture not created"); continue; }
                            if (t.texture->width() != k.width() || t.texture->height() != k.height()) {
                                YR_LOG("[gltfimport] %s %ux%u vs tool %ux%u\n", t.path.cStr(), t.texture->width(), t.texture->height(), k.width(), k.height());
                                fail("m/f texture size differs from the tool");
                            }
                        }
                        YR_LOG("[gltfimport] m/f: %u files, %u meshes, %u materials, %u textures, %u warnings\n", unsigned(r.baked.size()),
                               unsigned(r.meshes.size()), unsigned(r.materials.size()), unsigned(r.textures.size()), unsigned(r.warnings.size()));
                    }
                }
                // ② m/q — 팩의 lit_quantized 기술
                {
                    const Array<uint8_t> text = readAsset(AssetType::PIPELINE_DESC, "scene/lit_quantized");
                    PipelineDescriptor desc;
                    if (PipelineDescriptor::parse(reinterpret_cast<const char*>(text.data()), text.size(), &desc) != PipelineDescriptor::Result::OK) {
                        fail("lit_quantized parse");
                    }
                    else {
                        GltfImportOptions o;
                        o.path = "m/q";
                        o.descriptor = &desc;
                        o.read = readSource;
                        o.readUser = &plainRead;
                        o.keepBaked = true;
                        GltfImportResult r = importNow(o, source.clone(), "m/q");
                        if (r.ok()) { compareBaked(r, "m/q"); }
                    }
                }
                // ③ 잘못된 입력 → BAKE
                {
                    GltfImportOptions o;
                    o.read = readSource;
                    o.readUser = &plainRead;
                    Array<uint8_t> half;
                    half.assign(source.data(), source.size() / 2);
                    expectBake(o, std::move(half), "truncated", nullptr);

                    const char* ext = "\"extensionsRequired\":[\"EXT_yerm_unknown_test\"],";
                    Array<uint8_t> required;
                    required.pushBack(source[0]);   // '{'
                    for (const char* c = ext; *c; ++c) { required.pushBack(uint8_t(*c)); }
                    for (size_t i = 1; i < source.size(); ++i) { required.pushBack(source[i]); }
                    if (source[0] != '{') { fail("sample does not start with {"); }
                    expectBake(o, std::move(required), "unknown extensionsRequired", "EXT_yerm_unknown_test");

                    // 버퍼의 data URI 를 바깥 파일 이름으로 → 읽기 콜백이 없다고 함
                    const String text(StringView(reinterpret_cast<const char*>(source.data()), source.size()));
                    const size_t at = text.find("data:application/octet-stream;base64,");
                    const size_t end = at == String::NPOS ? String::NPOS : text.find('"', at);
                    if (end == String::NPOS) { fail("sample has no data URI buffer"); }
                    else {
                        const String patched = text.substr(0, at) + "missing.bin" + text.substr(end);
                        Array<uint8_t> b;
                        b.assign(reinterpret_cast<const uint8_t*>(patched.data()), patched.size());
                        expectBake(o, std::move(b), "missing external buffer", nullptr);
                    }
                }
                // ④ 없는·깨진·WebP 이미지 → 성공 + 알림 + 빈 텍스처
                {
                    GltfImportOptions o;
                    o.path = "bad";
                    o.lit = &lit;
                    o.read = readSource;
                    o.readUser = &badRead;
                    GltfImportResult r = importNow(o, source.clone(), "bad images");
                    if (r.ok()) {
                        uint32_t empty = 0, made = 0;
                        for (const GltfImportedTexture& t : r.textures) { if (t.texture) { ++made; } else { ++empty; } }
                        bool wMissing = false, wBroken = false, wWebp = false;
                        for (const String& w : r.warnings) {
                            if (w.find("bumps.png") != String::NPOS) { wMissing = true; }
                            if (w.find("WebP") != String::NPOS) { wWebp = true; }
                            if (w.find("이미지를 풀지 못해") != String::NPOS) { wBroken = true; }
                        }
                        if (!wMissing || !wBroken || !wWebp) { fail("bad images: a warning is missing"); }
                        if (made != 0 || empty != r.textures.size() || r.textures.empty()) {
                            YR_LOG("[gltfimport] bad images: made %u empty %u\n", made, empty);
                            fail("bad images: textures should all be empty");
                        }
                        for (const GltfImportedMaterial& m : r.materials) { if (!m.lit) { fail("bad images: LitMaterial missing"); } }
                        for (const String& w : r.warnings) { YR_LOG("[gltfimport]   warn: %s\n", w.cStr()); }
                    }
                }
                // ⑥ KHR_texture_basisu
                {
                    String text(StringView(reinterpret_cast<const char*>(source.data()), source.size()));
                    bool patched = text.size() > 1 && text[0] == '{';
                    for (int i = 0; i < 3 && patched; ++i) {
                        const String from = "\"source\": " + String::number(size_t(i)) + ",";
                        const size_t at = text.find(from);
                        if (at == String::NPOS) { patched = false; break; }
                        const String to = from + " \"extensions\": {\"KHR_texture_basisu\": {\"source\": " + String::number(size_t(i + 3)) + "}},";
                        text = text.substr(0, at) + to + text.substr(at + from.size());
                    }
                    const size_t bumps = patched ? text.find("\"uri\": \"bumps.png\"") : String::NPOS;
                    const size_t close = bumps == String::NPOS ? String::NPOS : text.find('}', bumps);
                    if (close == String::NPOS) { patched = false; }
                    if (!patched) { fail("basisu: sample JSON not as expected"); }
                    else {
                        text = text.substr(0, close + 1) +
                               ", {\"uri\": \"quadrant.ktx2\", \"mimeType\": \"image/ktx2\"}, {\"uri\": \"gradient.ktx2\", \"mimeType\": \"image/ktx2\"},"
                               " {\"uri\": \"bumps.ktx2\", \"mimeType\": \"image/ktx2\"}" + text.substr(close + 1);
                        text = "{\"extensionsRequired\": [\"KHR_texture_basisu\"], \"extensionsUsed\": [\"KHR_texture_basisu\"]," + text.substr(1);
                        Array<uint8_t> b;
                        b.assign(reinterpret_cast<const uint8_t*>(text.data()), text.size());
                        GltfImportOptions o;
                        o.path = "basisu";
                        o.lit = &lit;
                        o.read = readSource;
                        o.readUser = &ktx2Read;
                        GltfImportResult r = importNow(o, std::move(b), "basisu");
                        if (r.ok()) {
                            if (r.textures.size() != 3) { fail("basisu: texture count"); }
                            static const char* const WANT[3] = { "basisu/textures/3_srgb", "basisu/textures/4_srgb", "basisu/textures/5_linear" };
                            static const char* const TOOL[3] = { "m/f/textures/0_srgb", "m/f/textures/1_srgb", "m/f/textures/2_linear" };
                            for (int i = 0; i < 3; ++i) {
                                const GltfImportedTexture* t = r.findTexture(WANT[i]);
                                Ktx2File k;
                                if (!t || !t->texture) { YR_LOG("[gltfimport] basisu: %s\n", WANT[i]); fail("basisu: texture not from the basisu image"); continue; }
                                if (Ktx2File::open(readAsset(AssetType::TEXTURE, TOOL[i]), &k) != Ktx2File::Result::OK ||
                                    t->texture->width() != k.width() || t->texture->height() != k.height()) {
                                    fail("basisu: size differs from the tool KTX2");
                                }
                            }
                            for (const String& w : r.warnings) { YR_LOG("[gltfimport]   basisu warn: %s\n", w.cStr()); }
                            for (const GltfImportedMaterial& m : r.materials) { if (!m.lit) { fail("basisu: LitMaterial missing"); } }
                            YR_LOG("[gltfimport] basisu: %u textures from KHR_texture_basisu\n", unsigned(r.textures.size()));
                        }
                    }
                }
                // ⑤ cancel·펌프
                {
                    GltfImportOptions o;
                    o.path = "async";
                    o.read = readSource;
                    o.readUser = &plainRead;
                    const GltfImportOrder c = importer.importGltf(source.clone(), o, [this](GltfImportResult&&) { cancelledFired = true; });
                    importer.cancel(c);
                    if (c == 0 || importer.wait(c)) { fail("wait on a cancelled import"); }
                    const GltfImportOrder p = importer.importGltf(source.clone(), o, [this](GltfImportResult&& r) {
                        pumped = true;
                        pumpedOk = r.ok() && r.model && !r.meshes.empty();
                    });
                    if (p == 0) { fail("async import"); }
                    asyncStarted = true;
                }
                checked = true;
            }

            bool busy() const override { return asyncStarted && (!pumped || importer.pendingCount() != 0); }

            bool passed() const override {
                if (!checked) { YR_LOG("[gltfimport] FAIL: not checked\n"); return false; }
                bool good = ok;
                if (cancelledFired) { YR_LOG("[gltfimport] FAIL: cancelled import called back\n"); good = false; }
                if (!pumped || !pumpedOk) { YR_LOG("[gltfimport] FAIL: async import (fired %d ok %d)\n", int(pumped), int(pumpedOk)); good = false; }
                if (importer.pendingCount() != 0) { YR_LOG("[gltfimport] FAIL: pending %u\n", unsigned(importer.pendingCount())); good = false; }
                return good;
            }

        private:
            /// 넣고 wait 로 그 자리에서 받습니다.
            GltfImportResult importNow(const GltfImportOptions& o, Array<uint8_t>&& bytes, const char* what) {
                GltfImportResult got;
                bool fired = false;
                const GltfImportOrder id = importer.importGltf(std::move(bytes), o, [&](GltfImportResult&& r) { got = std::move(r); fired = true; });
                if (id == 0 || !importer.wait(id) || !fired) { YR_LOG("[gltfimport] %s: import/wait\n", what); fail("import/wait"); return got; }
                if (!got.ok()) {
                    YR_LOG("[gltfimport] %s: status %u detail %u: %s\n", what, unsigned(got.status), got.detail, got.error.cStr());
                    fail("import failed");
                }
                return got;
            }

            void expectBake(const GltfImportOptions& o, Array<uint8_t>&& bytes, const char* what, const char* inError) {
                GltfImportResult got;
                bool fired = false;
                const GltfImportOrder id = importer.importGltf(std::move(bytes), o, [&](GltfImportResult&& r) { got = std::move(r); fired = true; });
                if (id == 0 || !importer.wait(id) || !fired) { YR_LOG("[gltfimport] %s: import/wait\n", what); fail("import/wait"); return; }
                if (got.status != GltfImportResult::Status::BAKE || got.model || !got.meshes.empty()) {
                    YR_LOG("[gltfimport] %s: status %u (want BAKE)\n", what, unsigned(got.status));
                    fail("bad input not rejected");
                    return;
                }
                if (inError && got.error.find(inError) == String::NPOS) { YR_LOG("[gltfimport] %s: error '%s'\n", what, got.error.cStr()); fail("error text"); }
                YR_LOG("[gltfimport] %s -> BAKE: %s\n", what, got.error.cStr());
            }

            void compareBaked(const GltfImportResult& r, const char* what) {
                if (r.baked.empty()) { fail("keepBaked gave nothing"); return; }
                uint32_t same = 0;
                for (const GltfBakeFile& f : r.baked) {
                    if (f.kind == GltfBakeKind::SLOTS) { fail("SLOTS in a model import"); continue; }
                    const Array<uint8_t> tool = readAsset(typeOf(f.kind), f.path.cStr());
                    if (tool.empty()) { YR_LOG("[gltfimport] %s: %s not in the tool pack\n", what, f.path.cStr()); fail("tool file missing"); continue; }
                    if (tool.size() != f.bytes.size() || std::memcmp(tool.data(), f.bytes.data(), tool.size()) != 0) {
                        size_t at = 0;
                        while (at < tool.size() && at < f.bytes.size() && tool[at] == f.bytes[at]) { ++at; }
                        YR_LOG("[gltfimport] %s: %s differs (runtime %u bytes, tool %u, first diff at %u)\n", what, f.path.cStr(), unsigned(f.bytes.size()),
                               unsigned(tool.size()), unsigned(at));
                        fail("runtime bytes differ from the tool");
                        continue;
                    }
                    ++same;
                }
                YR_LOG("[gltfimport] %s: %u/%u baked files equal to the tool\n", what, same, unsigned(r.baked.size()));
            }

            void fail(const char* what) {
                YR_LOG("[gltfimport] FAIL: %s\n", what);
                ok = false;
            }

            PassGraph* node = nullptr;
            LitPipeline lit;
            Array<uint8_t> source;
            SourceRead plainRead;
            SourceRead badRead{ "bumps.png", "quadrant.png", "gradient.png" };
            SourceRead ktx2Read{ nullptr, nullptr, nullptr, true };
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
            GltfImporter importer{ 0 };
#else
            GltfImporter importer{ 1 };
#endif
            bool ran = false;
            bool checked = false;
            bool ok = true;
            bool asyncStarted = false;
            bool cancelledFired = false;
            bool pumped = false;
            bool pumpedOk = false;
        };
    }

    GpuTestBlock* createGltfImportBlock() { return new GltfImportBlock; }
}
