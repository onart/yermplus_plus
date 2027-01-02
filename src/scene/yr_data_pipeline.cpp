#include "yr_data_pipeline.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "../core/yr_mutex.h"

#include <cmath>
#include <cstring>

namespace yr {

    static_assert(uint8_t(ViewSortOrder::NONE) == PipelineDescriptor::SORT_NONE && uint8_t(ViewSortOrder::FRONT_TO_BACK) == PipelineDescriptor::SORT_FRONT_TO_BACK &&
                  uint8_t(ViewSortOrder::BACK_TO_FRONT) == PipelineDescriptor::SORT_BACK_TO_FRONT, "PipelineDescriptor::Sort follows ViewSortOrder");

    ScenePass DataPipeline::findKind(const char* name) const noexcept {
        if (!name) { return ScenePass(); }
        const Array<PipelineDescriptor::Pass>& ps = desc.passes();
        for (size_t i = 0; i < ps.size() && i < kinds_.size(); ++i) {
            if (ps[i].kind == name) { return kinds_[i]; }
        }
        return ScenePass();
    }

    /// 선 패스 구성들이 그리는 것과 만들어진 파이프라인들. 마지막 핸들은 다른 스레드에서 놓일 수 있어(AssetManagerMT) 잠급니다.
    struct DataPipeline::Planned {
        Mutex mutex;
        bool active = false;
        uint32_t kinds = 0;
        Array<String> unused;
        DataPipeline* first = nullptr;

        /// 처음 쓸 때 만들고 지우지 않습니다(정적 객체가 쥔 파이프라인이 프로그램 끝에 소멸해도 됨).
        static Planned& get() {
            static Planned* planned = new Planned;
            return *planned;
        }
    };

    DataPipeline::~DataPipeline() {
        if (!created) { return; }
        Planned& planned = Planned::get();
        LockGuard<Mutex> lock(planned.mutex);
        (previous ? previous->next : planned.first) = next;
        if (next) { next->previous = previous; }
    }

    void DataPipeline::setPlannedPasses(bool active, uint32_t kinds, Array<String>&& unused, bool check) {
        Planned& planned = Planned::get();
        LockGuard<Mutex> lock(planned.mutex);
        planned.active = active;
        planned.kinds = kinds;
        planned.unused = std::move(unused);
        for (DataPipeline* p = check ? planned.first : nullptr; p; p = p->next) { p->reportUnplanned(planned); }
    }

    void DataPipeline::reportUnplanned(const Planned& planned) {
        if (!planned.active) { return; }
        for (size_t i = 0; i < kinds_.size(); ++i) {
            const uint32_t bit = 1u << kinds_[i].index();
            if ((planned.kinds | reported) & bit) { continue; }
            const String& name = desc.passes()[i].kind;
            bool skip = false;
            for (const String& u : planned.unused) { skip = skip || u == name; }
            if (skip) { continue; }
            reported |= bit;
            LOGWARN("[plan] no render plan draws this pass - technique:", desc.name(), "pass:", name);
        }
    }

    bool AssetLoader<DataPipeline>::checkContext(const Context& context) {
        if (context.builtinCount && !context.builtins) { YR_DEBUG_ALERT("AssetLoader<DataPipeline>: 이름표가 nullptr 인데 개수가 있음"); return false; }
        for (uint32_t i = 0; i < context.builtinCount; ++i) {
            if (!context.builtins[i].name || !context.builtins[i].kind.isValid()) {
                YR_DEBUG_ALERT("AssetLoader<DataPipeline>: 이름표 줄의 이름이 없거나 빈 종류", i);
                return false;
            }
        }
        return true;
    }

    bool AssetLoader<DataPipeline>::dependencies(const Context&, const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
        PipelineDescriptor d;
        uint32_t line = 0;
        const PipelineDescriptor::Result r = PipelineDescriptor::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &d, &line);
        if (r != PipelineDescriptor::Result::OK) { *detail = (line << 8) | uint32_t(r); return false; }
        if (d.computeCount()) { *detail = uint32_t(DataPipelineResult::COMPUTE); return false; }
        if (d.passes().empty()) { *detail = uint32_t(DataPipelineResult::NO_PASS); return false; }
        // 셰이더 경로(겹침 없이, 패스 차례 · vertex, fragment, srgb, clusterVertex, clusterFragment, clusterSrgb 차례) — decode 와 같은 차례
        Array<const String*> seen;
        for (const PipelineDescriptor::Pass& p : d.passes()) {
            const String* paths[6] = { &p.vertex, &p.fragment, &p.srgbFragment, &p.clusterVertex, &p.clusterFragment, &p.clusterSrgbFragment };
            for (const String* s : paths) {
                if (s->empty()) { continue; }
                bool dup = false;
                for (const String* o : seen) { dup = dup || *o == *s; }
                if (dup) { continue; }
                seen.pushBack(s);
                out->pushBack(AssetId{ AssetType::SHADER, s->clone() });
            }
        }
        return true;
    }

    bool AssetLoader<DataPipeline>::decode(const Context&, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
        uint32_t line = 0;
        const PipelineDescriptor::Result r = PipelineDescriptor::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &out->desc, &line);
        if (r != PipelineDescriptor::Result::OK) { *detail = (line << 8) | uint32_t(r); return false; }
        out->shaders.clear();
        for (const PipelineDescriptor::Pass& p : out->desc.passes()) {
            const String* paths[6] = { &p.vertex, &p.fragment, &p.srgbFragment, &p.clusterVertex, &p.clusterFragment, &p.clusterSrgbFragment };
            for (const String* s : paths) {
                if (s->empty()) { continue; }
                bool dup = false;
                for (const String& o : out->shaders) { dup = dup || o == *s; }
                if (!dup) { out->shaders.pushBack(s->clone()); }
            }
        }
        return true;
    }

    bool AssetLoader<DataPipeline>::build(const Context& context, Staged&& staged, const ShaderAsset* const* shaders, DataPipeline* out, uint32_t* detail) {
        const PipelineDescriptor& d = staged.desc;
        const Array<PipelineDescriptor::Pass>& passes = d.passes();
        const uint32_t n = uint32_t(staged.shaders.size());
        // 경로 → 의존 번호(없으면 n)
        auto index = [&](StringView path) -> uint32_t {
            for (uint32_t j = 0; j < n; ++j) {
                if (staged.shaders[j] == path) { return j; }
            }
            return n;
        };
        auto fail = [&](uint32_t pass, DataPipelineResult r) {
            *detail = (pass << 8) | uint32_t(r);
            return false;
        };

        // 1. 단계: 패스마다 칸 여섯(vertex·fragment·srgb·clusterVertex·clusterFragment·clusterSrgb)의 의존 번호와 단계
        Array<uint32_t> slots(passes.size() * 6, n);
        static const ShaderStage STAGES[6] = { ShaderStage::VERTEX, ShaderStage::FRAGMENT, ShaderStage::FRAGMENT,
                                               ShaderStage::VERTEX, ShaderStage::FRAGMENT, ShaderStage::FRAGMENT };
        for (uint32_t i = 0; i < passes.size(); ++i) {
            const PipelineDescriptor::Pass& p = passes[i];
            const String* paths[6] = { &p.vertex, &p.fragment, &p.srgbFragment, &p.clusterVertex, &p.clusterFragment, &p.clusterSrgbFragment };
            for (uint32_t c = 0; c < 6; ++c) {
                if (paths[c]->empty()) { continue; }
                const uint32_t j = index(*paths[c]);
                if (j == n || !shaders[j] || shaders[j]->blob.stage() != STAGES[c]) { return fail(i, DataPipelineResult::SHADER_STAGE); }
                slots[i * 6 + c] = j;
            }
        }

        // 2. 세트 2 꼴: 선언한 셰이더는 모두 기술과 같아야 함
        const bool hasBlock = !d.block().empty();
        const bool wantSet = hasBlock || !d.slots().empty() || d.samplerCount();
        uint32_t setAsset = n;
        for (uint32_t i = 0; i < passes.size(); ++i) {
            for (uint32_t c = 0; c < 6; ++c) {
                const uint32_t j = slots[i * 6 + c];
                if (j == n) { continue; }
                const ShaderSetLayout* l = shaders[j]->blob.setLayout(2);
                bool declared = false;
                for (uint32_t t = 0; l && t < SHADER_RESOURCE_TYPE_COUNT; ++t) { declared = declared || l->count[t] != 0; }
                if (!declared) { continue; }
                for (uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    const ShaderResourceType type = ShaderResourceType(t);
                    if (type == ShaderResourceType::STATIC_UBO || type == ShaderResourceType::SAMPLED_TEXTURE || type == ShaderResourceType::SAMPLER) { continue; }
                    if (l->count[t]) { return fail(i, DataPipelineResult::SET_TYPES); }
                }
                if (l->count[uint32_t(ShaderResourceType::STATIC_UBO)] != (hasBlock ? 1u : 0u)) { return fail(i, DataPipelineResult::SET_TYPES); }
                if (hasBlock && l->staticUboSize != d.blockSize()) { return fail(i, DataPipelineResult::BLOCK_SIZE); }
                if (l->count[uint32_t(ShaderResourceType::SAMPLED_TEXTURE)] != d.slots().size()) { return fail(i, DataPipelineResult::TEXTURE_COUNT); }
                if (l->count[uint32_t(ShaderResourceType::SAMPLER)] != d.samplerCount()) { return fail(i, DataPipelineResult::SAMPLER_COUNT); }
                if (setAsset == n) { setAsset = j; }
            }
        }
        if (wantSet && setAsset == n) { return fail(0, DataPipelineResult::NO_SET); }

        // 3. GPU: 경로마다 모듈 하나(forward+ 판은 저장 버퍼가 있는 백엔드만 — 머리말 "패스")
        const bool clusters = Graphics::supports(GfxFeature::STORAGE_BUFFER);
        Array<ShaderModule> made(n);
        Array<uint8_t> wanted(n, 0);
        for (uint32_t i = 0; i < passes.size(); ++i) {
            for (uint32_t c = 0; c < 6; ++c) {
                const uint32_t j = slots[i * 6 + c];
                if (j != n && (c < 3 || clusters)) { wanted[j] = 1; }
            }
        }
        if (setAsset != n) { wanted[setAsset] = 1; }
        for (uint32_t j = 0; j < n; ++j) {
            if (!wanted[j]) { continue; }
            ShaderModuleCreationOptions so;
            so.data = shaders[j]->bytes.data();
            so.size = shaders[j]->bytes.size();
            made[j] = Graphics::createShaderModule(so);
            if (!made[j]) { return fail(0, DataPipelineResult::GRAPHICS); }
        }
        bool usedFallback[3] = { false, false, false };
        for (const PipelineDescriptor::Slot& s : d.slots()) { usedFallback[s.fallback] = true; }
        static const uint8_t TEXELS[3][4] = { { 255, 255, 255, 255 }, { 0, 0, 0, 255 }, { 128, 128, 255, 255 } };   // white·black·normal(접선 공간 (0, 0, 1))
        Texture fallbacks[3];
        for (uint32_t k = 0; k < 3; ++k) {
            if (!usedFallback[k]) { continue; }
            TextureCreationOptions to;
            to.format = TextureFormat::RGBA8_UNORM;
            to.width = 1;
            to.height = 1;
            to.data = TEXELS[k];
            fallbacks[k] = Graphics::createTexture(to);
            if (!fallbacks[k]) { return fail(0, DataPipelineResult::GRAPHICS); }
        }
        Sampler sampler;
        if (d.samplerCount()) {
            SamplerCreationOptions sa;
            sa.addressU = sa.addressV = sa.addressW = AddressMode::REPEAT;
            sampler = Graphics::createSampler(sa);
            if (!sampler) { return fail(0, DataPipelineResult::GRAPHICS); }
        }

        // 4. 종류(마지막: 등록은 풀 수 없음): 이름표 → 등록된 이름, 거절할 것이 없으면 남은 이름을 새로 등록
        Array<ScenePass> kinds(passes.size());
        for (uint32_t i = 0; i < passes.size(); ++i) {
            for (uint32_t b = 0; b < context.builtinCount; ++b) {
                if (passes[i].kind == context.builtins[b].name) { kinds[i] = context.builtins[b].kind; break; }
            }
            if (kinds[i].isValid()) { continue; }
            kinds[i] = ScenePass::find(passes[i].kind.cStr());
            if (kinds[i].isValid() && kinds[i].sortOrder() != ViewSortOrder(passes[i].sort)) {
                LOGWARN("[pipeline]", d.name(), ": 등록된 종류와 정렬 순서가 다름(sort=)", passes[i].kind);
                return fail(i, DataPipelineResult::KIND_SORT);
            }
        }
        for (uint32_t i = 0; i < passes.size(); ++i) {
            if (kinds[i].isValid()) { continue; }
            kinds[i] = ScenePass::create(passes[i].kind.cStr(), ViewSortOrder(passes[i].sort));
            if (!kinds[i].isValid()) { return fail(i, DataPipelineResult::KIND_LIMIT); }
        }

        out->modules.assign(passes.size(), DataPipeline::Modules{});
        for (uint32_t i = 0; i < passes.size(); ++i) {
            ShaderModule* to[6] = { &out->modules[i].vertex, &out->modules[i].fragment, &out->modules[i].srgbFragment,
                                    &out->modules[i].clusterVertex, &out->modules[i].clusterFragment, &out->modules[i].clusterSrgbFragment };
            for (uint32_t c = 0; c < 6; ++c) {
                const uint32_t j = slots[i * 6 + c];
                if (j != n) { *to[c] = made[j]; }   // forward+ 판은 저장 버퍼가 없으면 빈 핸들(변형 없음)
            }
        }
        const MeshVertexLayout& layout = d.vertexLayout();
        out->attributes.clear();
        for (uint32_t k = 0; k < layout.count; ++k) {
            const MeshVertexLayout::Entry& e = layout.entries[k];
            out->attributes.pushBack(VertexAttribute{ k, e.offset, e.components, VertexType(e.type), e.normalized != 0 });
        }
        out->setShader = setAsset != n ? made[setAsset] : ShaderModule();
        for (uint32_t k = 0; k < 3; ++k) { out->fallbacks[k] = fallbacks[k]; }
        out->sampler = sampler;
        out->kinds_ = std::move(kinds);
        out->desc = std::move(staged.desc);
        out->created = true;
        {
            DataPipeline::Planned& planned = DataPipeline::Planned::get();
            LockGuard<Mutex> lock(planned.mutex);
            out->next = planned.first;
            if (out->next) { out->next->previous = out; }
            planned.first = out;
            out->reportUnplanned(planned);
        }
        *detail = 0;
        return true;
    }

    bool AssetLoader<DataMaterial>::checkContext(const Context& context) {
        if (!context.pipeline || !context.pipeline->isCreated()) { YR_DEBUG_ALERT("AssetLoader<DataMaterial>: 파이프라인이 없거나 만들기 전"); return false; }
        return true;
    }

    bool AssetLoader<DataMaterial>::dependencies(const Context& context, const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
        MaterialAsset table;
        const MaterialAsset::Result r = MaterialAsset::open(bytes.data(), bytes.size(), &table);
        if (r != MaterialAsset::Result::OK) { *detail = uint32_t(r); return false; }
        for (const PipelineDescriptor::Slot& s : context.pipeline->descriptor().slots()) {
            const MaterialTexture* t = table.findTexture(s.key.cStr());
            if (!t || !t->baked) { continue; }
            out->pushBack(AssetId{ AssetType::TEXTURE, t->path.clone() });
        }
        return true;
    }

    bool AssetLoader<DataMaterial>::decode(const Context& context, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
        const MaterialAsset::Result r = MaterialAsset::open(bytes.data(), bytes.size(), &out->table);
        if (r != MaterialAsset::Result::OK) { *detail = uint32_t(r); return false; }
        // dependencies 와 같은 차례로 의존 번호를 셉니다.
        const Array<PipelineDescriptor::Slot>& slots = context.pipeline->descriptor().slots();
        out->textureDeps.assign(slots.size(), ~0u);
        uint32_t next = 0;
        for (size_t s = 0; s < slots.size(); ++s) {
            const MaterialTexture* t = out->table.findTexture(slots[s].key.cStr());
            if (!t || !t->baked) { continue; }
            out->textureDeps[s] = next++;
        }
        return true;
    }

    bool AssetLoader<DataMaterial>::build(const Context& context, const Staged& staged, const Texture* const* textures, DataMaterial* out, uint32_t* detail) {
        const DataPipeline& p = *context.pipeline;
        const PipelineDescriptor& d = p.desc;
        const MaterialAsset& table = staged.table;

        // 블록: 표 → 기술의 기본값(타입이 다른 표 값은 없는 것으로 봄), std140 오프셋 그대로
        Array<uint8_t> bytes((d.blockSize() + 15u) / 16u * 16u, 0);
        for (const PipelineDescriptor::BlockMember& m : d.block()) {
            if (m.key.empty()) { continue; }   // 빈칸은 0
            const MaterialProperty* pr = table.find(m.key.cStr());
            const PipelineDescriptor::Value* v = d.findValue(m.key.cStr());   // 파서가 있음을 봄
            const bool fromTable = pr && pr->type == m.type;
            uint8_t* to = bytes.data() + m.offset;
            if (m.type == MaterialValueType::INT) {
                const int32_t x = fromTable ? pr->integer : v->integer;
                std::memcpy(to, &x, 4);
            }
            else if (m.type == MaterialValueType::BOOL) {
                const uint32_t x = (fromTable ? pr->integer : v->integer) != 0 ? 1u : 0u;
                std::memcpy(to, &x, 4);
            }
            else {
                const uint32_t count = m.type == MaterialValueType::FLOAT ? 1u : m.type == MaterialValueType::VEC2 ? 2u : m.type == MaterialValueType::VEC3 ? 3u : 4u;
                const float* x = fromTable ? pr->number : v->number;
                for (uint32_t c = 0; c < count; ++c) {
                    if (!std::isfinite(x[c])) { *detail = uint32_t(DataMaterialLoadResult::BAD_VALUE); return false; }
                }
                std::memcpy(to, x, sizeof(float) * count);
            }
        }
        // 알파 꼴·양면(머리말 "알파"·"양면")
        uint8_t alpha = PipelineDescriptor::ALPHA_OPAQUE;
        {
            const MaterialProperty* pr = table.find("alphaMode");
            const PipelineDescriptor::Value* v = d.findValue("alphaMode");
            const String* mode = pr && pr->type == MaterialValueType::STRING ? &pr->text : v && v->type == MaterialValueType::STRING ? &v->text : nullptr;
            if (mode && *mode == "BLEND") { alpha = PipelineDescriptor::ALPHA_BLEND; }
            else if (mode && *mode == "MASK") { alpha = PipelineDescriptor::ALPHA_MASK; }
        }
        bool doubleSided = false;
        if (d.doubleSided()) {
            const MaterialProperty* pr = table.find("doubleSided");
            const PipelineDescriptor::Value* v = d.findValue("doubleSided");
            if (pr && pr->type == MaterialValueType::BOOL) { doubleSided = pr->integer != 0; }
            else if (v && v->type == MaterialValueType::BOOL) { doubleSided = v->integer != 0; }
        }

        // 세트 2
        UniformBuffer ub;
        if (!d.block().empty()) {
            UniformBufferCreationOptions uo;
            uo.size = uint32_t(bytes.size());
            uo.initialData = bytes.data();
            ub = Graphics::createUniformBuffer(uo);
            if (!ub) { *detail = uint32_t(DataMaterialLoadResult::GRAPHICS); return false; }
        }
        const Array<PipelineDescriptor::Slot>& slots = d.slots();
        Array<Texture> held(slots.size());
        Array<const Texture*> ts(slots.size());
        for (size_t s = 0; s < slots.size(); ++s) {
            held[s] = textures[s] ? *textures[s] : p.fallbacks[slots[s].fallback];
            ts[s] = &held[s];
        }
        Array<const Sampler*> ss(d.samplerCount(), &p.sampler);
        ShaderResourceSet set;
        if (p.setShader) {
            const UniformBuffer* ubs[1] = { &ub };
            ShaderResourceSetCreationOptions o;
            o.shader = &p.setShader;
            o.set = 2;
            o.uniformBuffers = ub ? ubs : nullptr;
            o.uniformBufferCount = ub ? 1u : 0u;
            o.textures = ts.empty() ? nullptr : ts.data();
            o.textureCount = uint32_t(ts.size());
            o.samplers = ss.empty() ? nullptr : ss.data();
            o.samplerCount = uint32_t(ss.size());
            set = Graphics::createShaderResourceSet(o);
            if (!set) { *detail = uint32_t(DataMaterialLoadResult::GRAPHICS); return false; }
        }

        // 패스마다 조리법(알파 꼴이 든 패스만)
        const Array<PipelineDescriptor::Pass>& passes = d.passes();
        for (size_t i = 0; i < passes.size(); ++i) {
            const PipelineDescriptor::Pass& ps = passes[i];
            if (!(ps.alphaModes & alpha)) { continue; }
            const DataPipeline::Modules& mo = p.modules[i];
            PipelineCreationOptions po;
            po.vertexAttributes = p.attributes.data();
            po.vertexAttributeCount = uint32_t(p.attributes.size());
            po.vertexStride = d.vertexLayout().stride;
            po.vertexShader = &mo.vertex;
            po.fragmentShader = mo.fragment ? &mo.fragment : nullptr;
            po.topology = ps.topology;
            po.depthStencil.depthTest = ps.depthTest;
            po.depthStencil.comparison = ps.depthCompare;
            po.depthStencil.depthWrite = ps.depthWrite;
            po.depthStencil.depthBiasConstant = ps.depthBias[0];
            po.depthStencil.depthBiasSlope = ps.depthBias[1];
            po.depthStencil.depthBiasClamp = ps.depthBias[2];
            po.alphaBlend[0] = ps.blend;
            for (uint32_t c = 0; c < TargetLayout::MAX_COLOR_TARGETS; ++c) { po.colorWriteMask[c] = ps.colorWriteMask; }
            po.cullMode = doubleSided ? Culling::NONE : ps.cull;
            po.frontFace = ps.frontFace;
            const ScenePass kind = p.kinds_[i];
            if (!out->setPass(kind, po)) { *detail = uint32_t(DataMaterialLoadResult::GRAPHICS); return false; }
            if (mo.srgbFragment) { out->setSrgbFragmentShader(kind, &mo.srgbFragment); }
            if (mo.clusterFragment) {
                out->setLightClusterShaders(kind, mo.clusterVertex ? &mo.clusterVertex : nullptr, &mo.clusterFragment,
                                            mo.clusterSrgbFragment ? &mo.clusterSrgbFragment : nullptr);
            }
        }
        out->owner = &p;
        out->block = ub;
        out->textures = std::move(held);
        out->setSet(set);
        *detail = 0;
        return true;
    }
}
