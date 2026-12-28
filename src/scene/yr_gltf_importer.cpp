#include "yr_gltf_importer.h"
#include "yr_animator3d.h"
#include "yr_lit_asset.h"
#include "../core/yr_gfx.h"
#include "../core/yr_ktx2.h"
#include "../core/yr_log.h"
#include "../core/yr_map.h"
#include "../core/yr_pipeline_descriptor.h"
#include "../core/yr_thread_pool.h"
#include "../core/yr_update.h"
#include "../core/yr_update_priority.h"

#include <climits>
#include <cstring>
#include <utility>

// stb_image(externals/stb, v2.29): PNG·JPEG 만, 이 번역 단위 안에만(STB_IMAGE_STATIC — 시험 바탕 yr_gputest_stb.cpp 의 구현과 겹치지 않게).
// 바깥 헤더는 원본 그대로 두고 이 include 에서만 경고를 끕니다(yr_gltf_import.cpp 와 같음).
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wall"
#pragma clang diagnostic ignored "-Wextra"
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../../externals/stb/stb_image.h"
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace yr {
    namespace detail {
        // 심은 src/scene/lit.yrpipe(빌드가 구성 때 만든 소스 — src/CMakeLists.txt). 끝에 0 하나가 더 붙고 SIZE 는 그것을 세지 않습니다.
        extern const unsigned char GLTF_LIT_YRPIPE[];
        extern const size_t GLTF_LIT_YRPIPE_SIZE;
    }

    struct GltfImporter::Impl {
        /// 작업 스레드가 만든 이미지 하나.
        struct StagedImage {
            enum class Kind : uint8_t { NONE, RGBA, KTX2 };
            String path;
            bool srgb = false;
            Kind kind = Kind::NONE;
            uint32_t width = 0, height = 0;
            Array<uint8_t> rgba;
            Ktx2File ktx;
        };

        /// 가져오기 하나. 표(Impl::jobs)가 들고, 작업 스레드는 work 동안만 만집니다(그동안 관리자 스레드는 cancelled·ticket 만 봄).
        struct Job {
            GltfImportOrder id = 0;
            ThreadPool::Ticket ticket = 0;
            bool cancelled = false;
            Function<void(GltfImportResult&&)> done;

            // 입력(작업 스레드가 읽음)
            Array<uint8_t> bytes;
            String path;
            GltfBakeProfile profile;
            GltfReadFile read = nullptr;
            void* readUser = nullptr;
            float scale = 1.0f;
            bool cpuCopy = false, cpuOnly = false, index32 = false, keepBaked = false;
            bool makeLit = false;
            LitMaterialLoading litContext;

            // 작업 스레드의 결과
            GltfImportResult::Status status = GltfImportResult::Status::OK;
            uint32_t detail = 0;
            String error;
            Array<String> warnings;
            Array<MeshAsset> meshes;
            Array<String> meshPaths;
            ModelAsset model;
            Array<MaterialAsset> tables;
            Array<String> materialPaths;
            Array<LitMaterialStaged> lits;
            Array<Array<AssetId>> litDeps;
            Array<StagedImage> images;
            Array<GltfBakeFile> baked;
            Array<AnimClipAsset> clips;
            Array<String> clipPaths;
            Array<String> clipSourceNames;
        };

        class Pump final : public Updatee {
        public:
            explicit Pump(Impl* impl) : Updatee(Duration::zero(), PRIORITY_ASSET), impl(impl) {}
        private:
            void update(Duration) override {
                impl->pool.flush();
                if (impl->jobs.empty()) {
                    impl->pumpTask = nullptr;
                    delete this;   // 자기 update 안의 파괴는 안전(설계 01)
                }
            }
            Impl* impl;
        };

        explicit Impl(uint32_t threads) : pool(threads) {}

        ThreadPool pool;
        Map<GltfImportOrder, Job*> jobs;
        GltfImportOrder nextId = 1;
        Pump* pumpTask = nullptr;
        bool shutting = false;
        /// 심은 lit.yrpipe(처음 쓸 때 읽음).
        PipelineDescriptor builtin;
        bool builtinRead = false;

        /// 작업 스레드: 굽기 + 구운 꼴 열기 + 이미지 풀기.
        static void work(Job* job) {
            GltfBakeOptions bo;
            bo.profile = &job->profile;
            bo.path = job->path;
            bo.name = "model";
            bo.read = job->read;
            bo.readUser = job->readUser;
            bo.scale = job->scale;
            bo.cpuCopy = job->cpuCopy;
            bo.cpuOnly = job->cpuOnly;
            bo.index32 = job->index32;
            bo.textureExtensions = true;
            GltfBakeResult baked;
            const bool ok = bakeGltf(job->bytes.data(), job->bytes.size(), bo, &baked);
            job->warnings = std::move(baked.warnings);
            job->bytes = Array<uint8_t>();   // glb 의 BIN 은 굽기 동안만 제자리에서 읽힘
            if (!ok) {
                job->status = GltfImportResult::Status::BAKE;
                job->error = std::move(baked.error);
                return;
            }
            for (GltfBakeFile& f : baked.files) {
                if (job->keepBaked) {
                    GltfBakeFile k;
                    k.kind = f.kind;
                    k.path = f.path.clone();
                    k.file = f.file.clone();
                    k.bytes = f.bytes.clone();
                    job->baked.pushBack(std::move(k));
                }
                if (f.kind == GltfBakeKind::MESH) {
                    MeshAsset m;
                    const MeshAsset::Result r = MeshAsset::open(std::move(f.bytes), &m);
                    if (r != MeshAsset::Result::OK) {
                        job->status = GltfImportResult::Status::OPEN; job->detail = uint32_t(r); job->error = "구운 메시를 열지 못함: " + f.path;
                        return;
                    }
                    job->meshes.pushBack(std::move(m));
                    job->meshPaths.pushBack(std::move(f.path));
                }
                else if (f.kind == GltfBakeKind::MODEL) {
                    const ModelAsset::Result r = ModelAsset::open(f.bytes.data(), f.bytes.size(), &job->model);
                    if (r != ModelAsset::Result::OK) {
                        job->status = GltfImportResult::Status::OPEN; job->detail = uint32_t(r); job->error = "구운 모델을 열지 못함: " + f.path;
                        return;
                    }
                }
                else if (f.kind == GltfBakeKind::MATERIAL) {
                    MaterialAsset table;
                    const MaterialAsset::Result r = MaterialAsset::open(f.bytes.data(), f.bytes.size(), &table);
                    if (r != MaterialAsset::Result::OK) {
                        job->status = GltfImportResult::Status::OPEN; job->detail = uint32_t(r); job->error = "구운 머티리얼을 열지 못함: " + f.path;
                        return;
                    }
                    if (job->makeLit) {
                        // AssetLoader<LitMaterial> 의 작업 스레드 단계 그대로(의존 = 텍스처 가상 경로, create 는 관리자 스레드의 build)
                        Array<AssetId> deps;
                        LitMaterialStaged staged;
                        uint32_t detail = 0;
                        if (!AssetLoader<LitMaterial>::dependencies(job->litContext, f.bytes, &deps, &detail) ||
                            !AssetLoader<LitMaterial>::decode(job->litContext, std::move(f.bytes), &staged, &detail)) {
                            job->status = GltfImportResult::Status::MATERIAL; job->detail = detail; job->error = "Lit 머티리얼을 읽지 못함: " + f.path;
                            return;
                        }
                        job->lits.pushBack(std::move(staged));
                        job->litDeps.pushBack(std::move(deps));
                    }
                    job->tables.pushBack(std::move(table));
                    job->materialPaths.pushBack(std::move(f.path));
                }
                else if (f.kind == GltfBakeKind::ANIM_CLIP) {
                    AnimClipAsset clip;
                    const AnimClipAsset::Result r = AnimClipAsset::open(f.bytes.data(), f.bytes.size(), &clip);
                    if (r != AnimClipAsset::Result::OK) {
                        job->status = GltfImportResult::Status::OPEN; job->detail = uint32_t(r); job->error = "구운 클립을 열지 못함: " + f.path;
                        return;
                    }
                    job->clips.pushBack(std::move(clip));
                    job->clipPaths.pushBack(std::move(f.path));
                    job->clipSourceNames.pushBack(std::move(f.sourceName));
                }
                // SLOTS 는 noModel 일 때만 나옴(런타임은 늘 모델)
            }
            for (GltfBakeTexture& t : baked.textures) {
                StagedImage img;
                img.path = std::move(t.path);
                img.srgb = t.srgb;
                Array<uint8_t> bytes = std::move(t.bytes);
                if (!t.uri.empty()) {
                    if (!job->read || !job->read(job->readUser, t.uri, &bytes)) {
                        job->warnings.pushBack("이미지를 읽지 못해 텍스처 없이: " + t.uri);
                        job->images.pushBack(std::move(img));
                        continue;
                    }
                }
                // 꼴은 바이트 머리로 가립니다(바깥 URI 는 mime 이 없을 수 있음).
                static const uint8_t PNG[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
                static const uint8_t KTX2[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
                const size_t n = bytes.size();
                const bool png = n >= 8 && std::memcmp(bytes.data(), PNG, 8) == 0;
                const bool jpeg = n >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF;
                const bool ktx2 = n >= 12 && std::memcmp(bytes.data(), KTX2, 12) == 0;
                const bool webp = n >= 12 && std::memcmp(bytes.data(), "RIFF", 4) == 0 && std::memcmp(bytes.data() + 8, "WEBP", 4) == 0;
                if (png || jpeg) {
                    int w = 0, h = 0, c = 0;
                    stbi_uc* px = n <= size_t(INT_MAX) ? stbi_load_from_memory(bytes.data(), int(n), &w, &h, &c, 4) : nullptr;
                    if (!px) {
                        const char* why = n <= size_t(INT_MAX) ? stbi_failure_reason() : "too large";
                        job->warnings.pushBack("이미지를 풀지 못해 텍스처 없이(" + String(why ? why : "?") + "): " + img.path);
                    }
                    else {
                        img.kind = StagedImage::Kind::RGBA;
                        img.width = uint32_t(w);
                        img.height = uint32_t(h);
                        img.rgba.assign(px, size_t(w) * size_t(h) * 4);
                        stbi_image_free(px);
                    }
                }
                else if (ktx2) {
                    const Ktx2File::Result r = Ktx2File::open(std::move(bytes), &img.ktx);
                    if (r == Ktx2File::Result::OK) { img.kind = StagedImage::Kind::KTX2; }
                    else { job->warnings.pushBack("KTX2 를 열지 못해 텍스처 없이(Ktx2File::Result " + String::number(size_t(r)) + "): " + img.path); }
                }
                else if (webp) { job->warnings.pushBack("WebP 는 받지 않아 텍스처 없이: " + img.path); }
                else { job->warnings.pushBack("모르는 이미지 꼴이라 텍스처 없이: " + img.path); }
                job->images.pushBack(std::move(img));
            }
        }

        /// 관리자 스레드: GPU 생성 + 완료 콜백. 그 가져오기를 표에서 지웁니다.
        void deliver(GltfImportOrder id) {
            Job** slot = jobs.find(id);
            if (!slot) { return; }
            Job* job = *slot;
            jobs.erase(id);
            if (job->cancelled || shutting) { delete job; return; }

            GltfImportResult r;
            r.status = job->status;
            r.detail = job->detail;
            r.error = std::move(job->error);
            r.warnings = std::move(job->warnings);
            r.baked = std::move(job->baked);
            if (r.status == GltfImportResult::Status::OK) {
                for (StagedImage& img : job->images) {
                    GltfImportedTexture t;
                    t.path = std::move(img.path);
                    if (img.kind == StagedImage::Kind::RGBA) {
                        TextureCreationOptions o;
                        o.format = img.srgb ? TextureFormat::RGBA8_SRGB : TextureFormat::RGBA8_UNORM;
                        o.width = img.width;
                        o.height = img.height;
                        uint32_t levels = 1;
                        for (uint32_t e = img.width > img.height ? img.width : img.height; e > 1; e >>= 1) { ++levels; }
                        if (levels > 1 && Graphics::supportsFormat(o.format, FormatUsage::GENERATE_MIPS)) {
                            o.mipLevels = levels;
                            o.generateMips = true;
                        }
                        else if (levels > 1) { r.warnings.pushBack("이 장치는 밉을 만들지 못해 밉 1: " + t.path); }
                        o.data = img.rgba.data();
                        Texture tex = Graphics::createTexture(o);
                        if (tex) {
                            t.texture = makeShared<Texture, true>();
                            *t.texture = std::move(tex);
                        }
                        else { r.warnings.pushBack("텍스처를 만들지 못해 텍스처 없이(Graphics::lastResult): " + t.path); }
                    }
                    else if (img.kind == StagedImage::Kind::KTX2) {
                        Texture tex;
                        const Ktx2File::Result kr = img.ktx.createTexture(&tex);
                        if (kr == Ktx2File::Result::OK) {
                            t.texture = makeShared<Texture, true>();
                            *t.texture = std::move(tex);
                        }
                        else { r.warnings.pushBack("KTX2 텍스처를 만들지 못해 텍스처 없이(Ktx2File::Result " + String::number(size_t(kr)) + "): " + t.path); }
                    }
                    r.textures.pushBack(std::move(t));
                }
                for (size_t i = 0; i < job->meshes.size() && r.status == GltfImportResult::Status::OK; ++i) {
                    const MeshAsset::Result mr = job->meshes[i].createMesh();
                    if (mr != MeshAsset::Result::OK) {
                        r.status = GltfImportResult::Status::MESH; r.detail = uint32_t(mr); r.error = "메시를 만들지 못함: " + job->meshPaths[i];
                        break;
                    }
                    GltfImportedMesh m;
                    m.path = std::move(job->meshPaths[i]);
                    m.mesh = makeShared<MeshAsset, true>();
                    *m.mesh = std::move(job->meshes[i]);
                    r.meshes.pushBack(std::move(m));
                }
                for (size_t i = 0; i < job->tables.size() && r.status == GltfImportResult::Status::OK; ++i) {
                    GltfImportedMaterial m;
                    m.path = std::move(job->materialPaths[i]);
                    if (job->makeLit) {
                        const Texture* textures[LIT_TEXTURE_COUNT] = {};
                        const LitMaterialStaged& staged = job->lits[i];
                        for (uint32_t s = 0; s < LIT_TEXTURE_COUNT; ++s) {
                            if (staged.textureDeps[s] == ~0u) { continue; }
                            const String& want = job->litDeps[i][staged.textureDeps[s]].path;
                            const GltfImportedTexture* t = r.findTexture(want);
                            textures[s] = (t && t->texture) ? t->texture.get() : nullptr;   // 만들지 못한 텍스처는 빈 자리(흰색·평면 법선)
                        }
                        m.lit = makeShared<LitMaterial, true>();
                        uint32_t detail = 0;
                        if (!AssetLoader<LitMaterial>::build(job->litContext, staged, textures, m.lit.get(), &detail)) {
                            r.status = GltfImportResult::Status::MATERIAL; r.detail = detail; r.error = "Lit 머티리얼을 만들지 못함: " + m.path;
                            break;
                        }
                    }
                    m.table = makeShared<MaterialAsset, true>();
                    *m.table = std::move(job->tables[i]);
                    r.materials.pushBack(std::move(m));
                }
                if (r.status == GltfImportResult::Status::OK) {
                    r.model = makeShared<ModelAsset, true>();
                    *r.model = std::move(job->model);
                    for (size_t i = 0; i < job->clips.size(); ++i) {
                        GltfImportedClip c;
                        c.path = std::move(job->clipPaths[i]);
                        c.sourceName = std::move(job->clipSourceNames[i]);
                        c.clip = makeShared<AnimClipAsset, true>();
                        *c.clip = std::move(job->clips[i]);
                        r.clips.pushBack(std::move(c));
                    }
                }
                else {
                    r.meshes.clear();
                    r.materials.clear();
                    r.textures.clear();
                }
            }
            Function<void(GltfImportResult&&)> done = std::move(job->done);
            delete job;
            if (done) { done(std::move(r)); }   // 콜백이 다시 importGltf 를 불러도 됨(표에서 이미 뺐음)
        }
    };

    GltfImporter::GltfImporter(uint32_t threads) : impl(new Impl(threads)) {}

    GltfImporter::~GltfImporter() {
        impl->shutting = true;
        delete impl->pumpTask;
        impl->pumpTask = nullptr;
        impl->pool.cancelAll();
        do { impl->pool.flushAll(); } while (impl->pool.busy());   // 남은 완료 콜백은 결과만 버림
        for (auto& kv : impl->jobs) { delete kv.second; }
        impl->jobs.clear();
        delete impl;
    }

    GltfImportOrder GltfImporter::importGltf(Array<uint8_t>&& bytes, const GltfImportOptions& options, Function<void(GltfImportResult&&)> done) {
        const PipelineDescriptor* desc = options.descriptor;
        if (!desc) {
            if (!impl->builtinRead) {
                uint32_t line = 0;
                const PipelineDescriptor::Result pr = PipelineDescriptor::parse(reinterpret_cast<const char*>(detail::GLTF_LIT_YRPIPE),
                                                                                detail::GLTF_LIT_YRPIPE_SIZE, &impl->builtin, &line);
                if (pr != PipelineDescriptor::Result::OK) { YR_DEBUG_ALERT("GltfImporter: 심은 lit.yrpipe 를 읽지 못함", uint32_t(pr), line); return 0; }
                impl->builtinRead = true;
            }
            desc = &impl->builtin;
        }
        LitMaterialLoading litContext{ options.lit, desc };
        if (options.lit && !AssetLoader<LitMaterial>::checkContext(litContext)) { return 0; }

        Impl::Job* job = new Impl::Job;
        job->id = impl->nextId++;
        job->done = std::move(done);
        job->bytes = std::move(bytes);
        job->path = String(options.path);
        // 굽기 프로필: 도구에 기술 하나를 준 것과 같은 꼴(tools/yr_gltf 의 readDescriptor)
        const MeshVertexLayout& layout = desc->vertexLayout();
        for (uint32_t i = 0; i < layout.count; ++i) {
            const MeshVertexLayout::Entry& e = layout.entries[i];
            GltfVertexElement v;
            v.semantic = e.semantic;
            v.type = e.type;
            v.components = e.components;
            v.normalized = e.normalized != 0;
            job->profile.vertex.pushBack(v);
        }
        for (const PipelineDescriptor::TextureUse& t : desc->textures()) { job->profile.textures.tryEmplace(t.key.clone(), t.srgb); }
        for (const PipelineDescriptor::Value& v : desc->values()) { job->profile.values.insert(v.key.clone()); }
        if (desc->alphaModes() & PipelineDescriptor::ALPHA_OPAQUE) { job->profile.alpha.insert(String("OPAQUE")); }
        if (desc->alphaModes() & PipelineDescriptor::ALPHA_MASK) { job->profile.alpha.insert(String("MASK")); }
        if (desc->alphaModes() & PipelineDescriptor::ALPHA_BLEND) { job->profile.alpha.insert(String("BLEND")); }
        job->profile.doubleSided = desc->doubleSided();
        job->read = options.read;
        job->readUser = options.readUser;
        job->scale = options.scale;
        job->cpuCopy = options.cpuCopy;
        job->cpuOnly = options.cpuOnly;
        job->index32 = options.index32;
        job->keepBaked = options.keepBaked;
        job->makeLit = options.lit != nullptr;
        job->litContext = litContext;

        const GltfImportOrder id = job->id;
        impl->jobs.tryEmplace(id, job);
        Impl* im = impl;
        job->ticket = impl->pool.post([job]() -> variant8 { Impl::work(job); return variant8(); },
                                      [im, id](variant8) { im->deliver(id); });
        if (!impl->pumpTask) { impl->pumpTask = new Impl::Pump(impl); }
        return id;
    }

    bool GltfImporter::wait(GltfImportOrder order) {
        Impl::Job** slot = impl->jobs.find(order);
        if (!slot || (*slot)->cancelled) { return false; }
        return impl->pool.finish((*slot)->ticket);
    }

    void GltfImporter::cancel(GltfImportOrder order) {
        Impl::Job** slot = impl->jobs.find(order);
        if (slot) { (*slot)->cancelled = true; }
    }

    size_t GltfImporter::pendingCount() const {
        size_t n = 0;
        for (const auto& kv : impl->jobs) { if (!kv.second->cancelled) { ++n; } }
        return n;
    }

    bool GltfImportResult::spawn(StageSceneContext& context, const ModelSpawnOptions& options, Array<Entity>* out) const {
        if (status != Status::OK || !model) { return false; }
        Array<AssetRef<MeshAsset>> m;
        m.reserve(model->meshCount());
        for (uint32_t i = 0; i < model->meshCount(); ++i) {
            const GltfImportedMesh* f = findMesh(model->mesh(i).path);
            if (!f) { return false; }
            m.pushBack(f->mesh);
        }
        Array<AssetRef<LitMaterial>> mats;
        mats.reserve(model->slotCount());
        for (uint32_t i = 0; i < model->slotCount(); ++i) {
            const GltfImportedMaterial* f = findMaterial(model->slotPath(i));
            if (!f || !f->lit) { return false; }
            mats.pushBack(f->lit);
        }
        return context.spawnModel<LitMaterial>(model, m, mats, options, out);
    }

    bool GltfImportResult::spawnAnimated(StageSceneContext& context, const ModelSpawnOptions& options, Array<Entity>* out, Skinning* skinning) const {
        if (!spawn(context, options, out)) { return false; }
        if (out->empty()) { return true; }
        Array<const MeshAsset*> m;
        m.reserve(model->meshCount());
        for (uint32_t i = 0; i < model->meshCount(); ++i) { m.pushBack(findMesh(model->mesh(i).path)->mesh.get()); }   // spawn 이 찾았음
        Animator3D* a = (*out)[0].addComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>().operator->();
        if (!a->bindSpawned(*model, m, *out, skinning)) { LOGWARN("GltfImportResult::spawnAnimated: 모델 골격·노드로 리그를 짓지 못함(Animator 만 붙음)"); return true; }
        if (!clips.empty()) {
            a->clip = clips[0].clip;
            a->loop = clips[0].clip->defaultLoop();
            a->setClip(a->clip.get(), a->loop);
            a->start();
        }
        a->apply();
        return true;
    }

    const GltfImportedClip* GltfImportResult::findClip(StringView name) const noexcept {
        for (const GltfImportedClip& c : clips) { if (StringView(c.clip->name()) == name) { return &c; } }
        return nullptr;
    }

    const GltfImportedMesh* GltfImportResult::findMesh(StringView path) const noexcept {
        for (const GltfImportedMesh& m : meshes) { if (StringView(m.path) == path) { return &m; } }
        return nullptr;
    }
    const GltfImportedMaterial* GltfImportResult::findMaterial(StringView path) const noexcept {
        for (const GltfImportedMaterial& m : materials) { if (StringView(m.path) == path) { return &m; } }
        return nullptr;
    }
    const GltfImportedTexture* GltfImportResult::findTexture(StringView path) const noexcept {
        for (const GltfImportedTexture& t : textures) { if (StringView(t.path) == path) { return &t; } }
        return nullptr;
    }
}
