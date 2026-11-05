#include "yr_lit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include <cmath>

#include "scene/lit_vert_yrsh.h"
#include "scene/lit_frag_yrsh.h"
#include "scene/lit_tonemap_frag_yrsh.h"
#include "scene/lit_tonemap_srgb_frag_yrsh.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/tonemap_frag_yrsh.h"
#include "scene/tonemap_srgb_frag_yrsh.h"

namespace yr {
    /// 머리말 "정점"(depthPrepassOptions 가 가리키므로 정적).
    static const VertexAttribute LIT_VERTEX_ATTRIBUTES[4] = {
        { 0, 0, 3, VertexType::F32, false },
        { 1, 12, 3, VertexType::F32, false },
        { 2, 24, 2, VertexType::F32, false },
        { 3, 32, 4, VertexType::F32, false },
    };

    bool LitPipeline::create(LitOutput output_) {
        if (output_ != LitOutput::HDR && output_ != LitOutput::TONEMAPPED) {
            YR_DEBUG_ALERT("LitPipeline::create: 모르는 출력 꼴", static_cast<uint32_t>(output_));
            return false;
        }
        if (isCreated()) {
            if (output_ != output) { YR_DEBUG_ALERT("LitPipeline::create: 이미 다른 출력 꼴로 만듦"); return false; }
            return true;
        }
        if (!kinds[0].isValid()) {
            const ScenePass k[PASS_COUNT] = {
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::BACK_TO_FRONT),
            };
            // 상한을 넘으면 create 가 이미 알림. 일부만 등록된 것은 풀 수 없으니 버림
            if (!k[0].isValid() || !k[1].isValid() || !k[2].isValid()) { return false; }
            for (uint32_t i = 0; i < PASS_COUNT; ++i) { kinds[i] = k[i]; }
        }
        ShaderModuleCreationOptions so;
        so.data = lit_vert_yrsh;
        so.size = lit_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        if (output_ == LitOutput::HDR) { so.data = lit_frag_yrsh; so.size = lit_frag_yrsh_size; }
        else { so.data = lit_tonemap_frag_yrsh; so.size = lit_tonemap_frag_yrsh_size; }
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        ShaderModule fsSrgb;
        if (output_ == LitOutput::TONEMAPPED && fs) {
            so.data = lit_tonemap_srgb_frag_yrsh;
            so.size = lit_tonemap_srgb_frag_yrsh_size;
            fsSrgb = Graphics::createShaderModule(so);
        }
        const bool shadersOk = fs && (output_ == LitOutput::HDR || fsSrgb);
        static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
        static const uint8_t FLAT[4] = { 128, 128, 255, 255 };   // 접선 공간 (0, 0, 1)(glTF 관례, 8비트라 xy 는 0.004)
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = 1;
        to.height = 1;
        to.data = WHITE;
        Texture w = shadersOk ? Graphics::createTexture(to) : Texture();
        to.data = FLAT;
        Texture n = w ? Graphics::createTexture(to) : Texture();
        SamplerCreationOptions sa;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::REPEAT;
        Sampler smp = n ? Graphics::createSampler(sa) : Sampler();
        if (!smp) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LitPipeline::create: 셰이더·텍스처·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        flatNormal = n;
        sampler = smp;
        output = output_;
        white = w;
        return true;
    }

    bool LitPipeline::depthPrepassOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader_) const {
        if (!options) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: nullptr"); return false; }
        if (!isCreated()) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: 만들기 전"); return false; }
        if (vertexShader_ && !*vertexShader_) { YR_DEBUG_ALERT("LitPipeline::depthPrepassOptions: 빈 정점 셰이더"); return false; }
        options->vertexAttributes = LIT_VERTEX_ATTRIBUTES;
        options->vertexAttributeCount = 4;
        options->vertexStride = 48;
        options->vertexShader = vertexShader_ ? vertexShader_ : &vertexShader;
        options->fragmentShader = nullptr;
        options->depthStencil.depthTest = true;
        options->depthStencil.comparison = CompareOp::GREATER;
        options->depthStencil.depthWrite = true;
        // 조각 셰이더가 없으므로 색을 쓰지 않음(패스의 색 타깃 수와 무관하게 모든 칸)
        for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { options->colorWriteMask[i] = 0; }
        return true;
    }

    bool LitMaterial::create(const LitPipeline& pipeline, LitMode mode_, const ShaderModule* fragment, const ShaderModule* srgbFragment) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("LitMaterial::create: 만들지 않은 LitPipeline"); return false; }
        if (mode_ != LitMode::SOLID && mode_ != LitMode::BLENDED) {
            YR_DEBUG_ALERT("LitMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
        if (srgbFragment && !fragment) { YR_DEBUG_ALERT("LitMaterial::create: fragment 없이 srgbFragment 만 줌"); return false; }
        if ((fragment && !*fragment) || (srgbFragment && !*srgbFragment)) { YR_DEBUG_ALERT("LitMaterial::create: 빈 셰이더 모듈"); return false; }
        const ShaderModule& fs = fragment ? *fragment : pipeline.fragmentShader;
        const ShaderModule* srgb = fragment ? srgbFragment : (pipeline.srgbFragmentShader ? &pipeline.srgbFragmentShader : nullptr);
        UniformBuffer ub = valueBuffer;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(Values);
            uo.initialData = &values;
            ub = Graphics::createUniformBuffer(uo);
        }
        ShaderResourceSet s;
        if (ub) {
            const Texture* fallback[LIT_TEXTURE_COUNT] = { &pipeline.white, &pipeline.flatNormal, &pipeline.white, &pipeline.white };
            const UniformBuffer* ubs[1] = { &ub };
            const Texture* ts[LIT_TEXTURE_COUNT];
            for (uint32_t i = 0; i < LIT_TEXTURE_COUNT; ++i) { ts[i] = textures[i] ? &textures[i] : fallback[i]; }
            const Sampler* ss[1] = { sampler ? &sampler : &pipeline.sampler };
            ShaderResourceSetCreationOptions o;
            o.shader = &fs;
            o.set = 2;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            o.textures = ts;
            o.textureCount = LIT_TEXTURE_COUNT;
            o.samplers = ss;
            o.samplerCount = 1;
            s = Graphics::createShaderResourceSet(o);
        }
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LitMaterial::create: 값 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        PipelineCreationOptions po;
        pipeline.depthPrepassOptions(&po);   // 정점 꼴·정점 셰이더·깊이 시험은 종류 셋이 같음
        if (mode_ == LitMode::SOLID) {
            setPass(pipeline.depthPrepass(), po);
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = COLOR_WRITE_ALL; }
            po.fragmentShader = &fs;
            po.depthStencil.comparison = CompareOp::EQUAL;
            po.depthStencil.depthWrite = false;
            setPass(pipeline.opaque(), po);
            if (srgb) { setSrgbFragmentShader(pipeline.opaque(), srgb); }
            clearPass(pipeline.transparent());
        }
        else {
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = COLOR_WRITE_ALL; }
            po.fragmentShader = &fs;
            po.depthStencil.comparison = CompareOp::GREATER;
            po.depthStencil.depthWrite = false;
            po.alphaBlend[0] = AlphaBlend::normal();
            clearPass(pipeline.depthPrepass());
            clearPass(pipeline.opaque());
            setPass(pipeline.transparent(), po);
            if (srgb) { setSrgbFragmentShader(pipeline.transparent(), srgb); }
        }
        valueBuffer = ub;
        defaults[0] = pipeline.white;
        defaults[1] = pipeline.flatNormal;
        defaults[2] = pipeline.white;
        defaults[3] = pipeline.white;
        defaultSampler = pipeline.sampler;
        shader = fs;
        mode = mode_;
        setSet(s);
        return true;
    }

    bool LitMaterial::upload() {
        if (!valueBuffer) { return true; }
        return valueBuffer.update(&values);
    }

    bool LitMaterial::setBaseColor(const vec4& c) {
        for (int i = 0; i < 4; ++i) {
            if (!(c.entry[i] >= 0.0f && std::isfinite(c.entry[i]))) { YR_DEBUG_ALERT("LitMaterial::setBaseColor: 음수이거나 유한하지 않은 성분"); return false; }
        }
        values.baseColor = c;
        return upload();
    }

    bool LitMaterial::setMetallic(float m) {
        if (!(m >= 0.0f && m <= 1.0f)) { YR_DEBUG_ALERT("LitMaterial::setMetallic: 0~1 밖"); return false; }
        values.params.x = m;
        return upload();
    }

    bool LitMaterial::setRoughness(float r) {
        if (!(r >= 0.0f && r <= 1.0f)) { YR_DEBUG_ALERT("LitMaterial::setRoughness: 0~1 밖"); return false; }
        values.params.y = r;
        return upload();
    }

    bool LitMaterial::setEmissive(const vec3& e) {
        if (!(e.x >= 0.0f && e.y >= 0.0f && e.z >= 0.0f && std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.z))) {
            YR_DEBUG_ALERT("LitMaterial::setEmissive: 음수이거나 유한하지 않은 성분");
            return false;
        }
        values.emissive = vec4(e.x, e.y, e.z, 0.0f);
        return upload();
    }

    bool LitMaterial::setNormalScale(float s) {
        if (!std::isfinite(s)) { YR_DEBUG_ALERT("LitMaterial::setNormalScale: 유한하지 않음"); return false; }
        values.params.z = s;
        return upload();
    }

    bool LitMaterial::setTexture(LitTexture slot, const Texture* texture) {
        const uint32_t i = static_cast<uint32_t>(slot);
        if (i >= LIT_TEXTURE_COUNT) { YR_DEBUG_ALERT("LitMaterial::setTexture: 자리가 열거형 밖", i); return false; }
        textures[i] = texture ? *texture : Texture();
        return rebuildSet("LitMaterial::setTexture: 세트를 만들지 못함");
    }

    bool LitMaterial::setSampler(const Sampler* sampler_) {
        sampler = sampler_ ? *sampler_ : Sampler();
        return rebuildSet("LitMaterial::setSampler: 세트를 만들지 못함");
    }

    bool LitMaterial::rebuildSet(const char* what) {
        if (!valueBuffer) { return true; }
        const UniformBuffer* ubs[1] = { &valueBuffer };
        const Texture* ts[LIT_TEXTURE_COUNT];
        for (uint32_t i = 0; i < LIT_TEXTURE_COUNT; ++i) { ts[i] = textures[i] ? &textures[i] : &defaults[i]; }
        const Sampler* ss[1] = { sampler ? &sampler : &defaultSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shader;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = LIT_TEXTURE_COUNT;
        o.samplers = ss;
        o.samplerCount = 1;
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT(what, static_cast<uint32_t>(Graphics::lastResult())); }
            (void)what;   // 릴리스에서는 알림이 비어 쓰지 않음
            return false;
        }
        setSet(s);
        return true;
    }

    // ================================================================ ToneMapper

    ToneMapper::~ToneMapper() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (graph && hasSuccessor(graph)) {
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
        }
    }

    bool ToneMapper::create(const ShaderModule* fragment, const ShaderModule* srgbFragment) {
        if (!fragment != !srgbFragment) { YR_DEBUG_ALERT("ToneMapper::create: 조각 셰이더 짝 중 하나만 줌"); return false; }
        if (fragment && (!*fragment || !*srgbFragment)) { YR_DEBUG_ALERT("ToneMapper::create: 빈 셰이더 모듈"); return false; }
        if (isCreated()) {
            if (!fragment && !customShaders) { return true; }
            if (fragment && customShaders && fragment->get() == fragmentShader.get() && srgbFragment->get() == srgbFragmentShader.get()) { return true; }
        }
        ShaderModuleCreationOptions so;
        ShaderModule vs = vertexShader;
        if (!vs) {
            so.data = tonemap_vert_yrsh;
            so.size = tonemap_vert_yrsh_size;
            vs = Graphics::createShaderModule(so);
        }
        ShaderModule fs, fsSrgb;
        if (fragment) {
            fs = *fragment;
            fsSrgb = *srgbFragment;
        }
        else if (vs) {
            so.data = tonemap_frag_yrsh;
            so.size = tonemap_frag_yrsh_size;
            fs = Graphics::createShaderModule(so);
            so.data = tonemap_srgb_frag_yrsh;
            so.size = tonemap_srgb_frag_yrsh_size;
            fsSrgb = fs ? Graphics::createShaderModule(so) : ShaderModule();
        }
        Sampler smp = sampler;
        if (!smp && vs && fsSrgb) {
            SamplerCreationOptions sa;
            sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
            smp = Graphics::createSampler(sa);
        }
        if (!vs || !fsSrgb || !smp) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ToneMapper::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        customShaders = fragment != nullptr;
        sampler = smp;
        cache.clear();   // 조각 셰이더가 바뀜
        set = ShaderResourceSet();
        if (source) { rebuildSet(); }
        return true;
    }

    bool ToneMapper::setSource(const Texture* hdr) {
        source = hdr ? *hdr : Texture();
        set = ShaderResourceSet();
        if (!source || !isCreated()) { return true; }
        return rebuildSet();
    }

    bool ToneMapper::rebuildSet() {
        const Texture* ts[1] = { &source };
        const Sampler* ss[1] = { &sampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = ts;
        o.textureCount = 1;
        o.samplers = ss;
        o.samplerCount = 1;
        set = Graphics::createShaderResourceSet(o);
        if (!set) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ToneMapper::setSource: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    void ToneMapper::setExposure(float e) {
        if (!(e > 0.0f && std::isfinite(e))) { YR_DEBUG_ALERT("ToneMapper::setExposure: 0 이하이거나 유한하지 않음"); return; }
        exposure = e;
    }

    void ToneMapper::setCurve(ToneMapCurve c) {
        if (c != ToneMapCurve::ACES && c != ToneMapCurve::REINHARD && c != ToneMapCurve::NONE) {
            YR_DEBUG_ALERT("ToneMapper::setCurve: 곡선이 열거형 밖", static_cast<uint32_t>(c));
            return;
        }
        curve = c;
    }

    bool ToneMapper::setTarget(PassGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        pass = node;
        graph = node;
        key = key_;
        return true;
    }

    bool ToneMapper::setTarget(PresentGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        present = node;
        graph = node;
        key = key_;
        return true;
    }

    void ToneMapper::clearTarget() {
        if (graph && hasSuccessor(graph)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            GfxGraph* node = pass ? static_cast<GfxGraph*>(pass) : static_cast<GfxGraph*>(present);
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        pass = nullptr;
        present = nullptr;
        graph = nullptr;
    }

    void ToneMapper::execute() {
        // 노드가 먼저 소멸하거나 키를 덮어쓰면 이것은 그 노드의 선행이 아니므로 실행되지 않는다. 그 정리는 clearTarget 몫.
        if (!graph || !isCreated()) { return; }
        TargetLayout layout;
        if (pass) {
            const RenderPass& rp = pass->getPass();
            if (!rp) { return; }
            layout = rp.targetLayout();
        }
        else {
            layout = present->targetLayout();
            if (layout.color[0] == TextureFormat::NONE) { return; }   // 스왑체인 전
        }
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = srgb ? &srgbFragmentShader : &fragmentShader;
        po.cullMode = Culling::NONE;   // 회전·뒤집기로 감김이 바뀜
        po.targets = layout;
        Pipeline p = Graphics::createPipeline(po);
        if (!p) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }   // 다음 실행에서 다시
            YR_DEBUG_ALERT("ToneMapper: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.push_back({ layout, std::move(p) });
    }

    void ToneMapper::record(RenderPass& pass_) {
        if (!set) { return; }
        const TargetLayout layout = pass_.targetLayout();
        const Pipeline* pipeline = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { pipeline = c.pipeline ? &c.pipeline : nullptr; break; }
        }
        if (!pipeline) { return; }   // 이 배치는 아직 준비 전(첫 프레임·포맷 바뀐 프레임) 또는 실패
        const ClipConvention c = pass_.clipConvention();
        const float params[4] = {
            (c == ClipConvention::STANDARD || c == ClipConvention::Z_MINUS1) ? 1.0f : 0.0f,
            float(pass_.rotationQuarters()),
            exposure,
            float(static_cast<uint32_t>(curve)),
        };
        DrawItem d;
        d.pipeline = pipeline;
        d.sets[0] = &set;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass_.record(d);
    }
}
