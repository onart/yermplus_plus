// ToneMapper(HDR → 화면). 선언은 yr_lit.h.
#include "yr_lit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

#include <cmath>

#include "scene/tonemap_vert_yrsh.h"
#include "scene/tonemap_frag_yrsh.h"
#include "scene/tonemap_srgb_frag_yrsh.h"
#include "scene/tonemap_input_frag_yrsh.h"
#include "scene/tonemap_input_srgb_frag_yrsh.h"
#include "scene/tonemap_input_ms_frag_yrsh.h"
#include "scene/tonemap_input_srgb_ms_frag_yrsh.h"

namespace yr {

    // ================================================================ ToneMapper

    ToneMapper::~ToneMapper() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (graph && hasSuccessor(graph)) {
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
            if (subpass && subpass->getRecorder() == this) { subpass->setRecorder(nullptr); }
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
        ShaderModule fs, fsSrgb, ifs, ifsSrgb;
        if (fragment) {
            fs = ifs = *fragment;
            fsSrgb = ifsSrgb = *srgbFragment;
        }
        else if (vs) {
            so.data = tonemap_frag_yrsh;
            so.size = tonemap_frag_yrsh_size;
            fs = Graphics::createShaderModule(so);
            so.data = tonemap_srgb_frag_yrsh;
            so.size = tonemap_srgb_frag_yrsh_size;
            fsSrgb = fs ? Graphics::createShaderModule(so) : ShaderModule();
            so.data = tonemap_input_frag_yrsh;
            so.size = tonemap_input_frag_yrsh_size;
            ifs = fsSrgb ? Graphics::createShaderModule(so) : ShaderModule();
            so.data = tonemap_input_srgb_frag_yrsh;
            so.size = tonemap_input_srgb_frag_yrsh_size;
            ifsSrgb = ifs ? Graphics::createShaderModule(so) : ShaderModule();
        }
        Sampler smp = sampler;
        if (!smp && vs && ifsSrgb) {
            SamplerCreationOptions sa;
            sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
            smp = Graphics::createSampler(sa);
        }
        if (!vs || !ifsSrgb || !smp) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ToneMapper::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        inputFragmentShader = ifs;
        inputSrgbFragmentShader = ifsSrgb;
        inputMsFragmentShader = ShaderModule();   // 다중 표본 판은 표본 > 1 사슬을 처음 볼 때(execute — GLES·WebGL 에는 그 블롭이 없음)
        inputMsSrgbFragmentShader = ShaderModule();
        customShaders = fragment != nullptr;
        sampler = smp;
        cache.clear();   // 조각 셰이더가 바뀜
        set = ShaderResourceSet();
        priorSource = Texture();
        priorSet = ShaderResourceSet();
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
        if (source) { rebuildSet(); }
        return true;
    }

    bool ToneMapper::setSource(const Texture* hdr) {
        if (hdr && *hdr && hdr->get() == source.get() && set) { return true; }
        if (hdr && *hdr && hdr->get() == priorSource.get() && priorSet) {   // 번갈아 주는 원본(핑퐁): 세트를 맞바꿈
            std::swap(source, priorSource);
            std::swap(set, priorSet);
            return true;
        }
        priorSource = source;
        priorSet = set;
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

    bool ToneMapper::setTarget(SubpassGraph* node, int key_) {
        if (!node) { YR_DEBUG_ALERT("ToneMapper::setTarget: nullptr"); return false; }
        if (node->getRecorder() && node->getRecorder() != this) { YR_DEBUG_ALERT("ToneMapper::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node->setRecorder(this);
        node->setPredecessor(key_, static_cast<ExecGraph*>(this));
        subpass = node;
        graph = node;
        key = key_;
        return true;
    }

    void ToneMapper::clearTarget() {
        if (graph && hasSuccessor(graph)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            GfxGraph* node = pass ? static_cast<GfxGraph*>(pass) : present ? static_cast<GfxGraph*>(present) : static_cast<GfxGraph*>(subpass);
            if (pass && pass->getRecorder() == this) { pass->setRecorder(nullptr); }
            if (present && present->getRecorder() == this) { present->setRecorder(nullptr); }
            if (subpass && subpass->getRecorder() == this) { subpass->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        pass = nullptr;
        present = nullptr;
        subpass = nullptr;
        graph = nullptr;
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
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
        else if (present) {
            layout = present->targetLayout();
            if (layout.color[0] == TextureFormat::NONE) { return; }   // 스왑체인 전
        }
        else {
            const RenderPassChain& chain = subpass->getChain();
            const RenderPass rp = chain.pass(subpass->getSubpass());
            if (!rp) { return; }
            // 표본 > 1 사슬(spec-04q G9c): 표본마다 도는 판(빌트인 tonemap_input*_ms — 처음 쓸 때 만듦, 윗단 짝이면 그것 그대로)
            const bool ms = rp.targetLayout().samples > 1;
            if (ms && !customShaders && !inputMsSrgbFragmentShader) {
                ShaderModuleCreationOptions so;
                so.data = tonemap_input_ms_frag_yrsh;
                so.size = tonemap_input_ms_frag_yrsh_size;
                ShaderModule m = Graphics::createShaderModule(so);
                so.data = tonemap_input_srgb_ms_frag_yrsh;
                so.size = tonemap_input_srgb_ms_frag_yrsh_size;
                ShaderModule ms2 = m ? Graphics::createShaderModule(so) : ShaderModule();
                if (!ms2) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ToneMapper: 다중 표본 입력 판 셰이더를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
                inputMsFragmentShader = m;
                inputMsSrgbFragmentShader = ms2;
            }
            const ShaderModule& inputShader = ms && !customShaders ? inputMsFragmentShader : inputFragmentShader;
            // 입력 세트: 사슬을 갈아 끼웠으면 다시(세트 0 은 입력 첨부뿐이라 두 판의 레이아웃이 같음)
            if (inputChain.get() != chain.get()) {
                ShaderResourceSetCreationOptions o;
                o.shader = &inputShader;
                o.set = 0;
                o.inputChain = &chain;
                o.inputSubpass = subpass->getSubpass();
                inputSet = Graphics::createShaderResourceSet(o);
                if (!inputSet) {   // 다음 실행에서 다시
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ToneMapper: 입력 세트를 만들지 못함(사슬 꼴은 yr_lit.h 머리말 \"톤 매핑 패스\")", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    inputChain = RenderPassChain();
                    return;
                }
                inputChain = chain;
            }
            layout = rp.targetLayout();
        }
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        // 인코딩은 쓰는 첫 색 칸의 포맷으로(사슬 판은 첨부 1)
        TextureFormat out = TextureFormat::NONE;
        for (uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS && out == TextureFormat::NONE; ++a) { out = layout.color[a]; }
        const bool srgb = out == TextureFormat::RGBA8_SRGB || out == TextureFormat::BGRA8_SRGB;
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        if (subpass) {
            const bool ms = layout.samples > 1 && !customShaders;
            po.fragmentShader = srgb ? (ms ? &inputMsSrgbFragmentShader : &inputSrgbFragmentShader) : (ms ? &inputMsFragmentShader : &inputFragmentShader);
        }
        else { po.fragmentShader = srgb ? &srgbFragmentShader : &fragmentShader; }
        po.cullMode = Culling::NONE;   // 회전·뒤집기로 감김이 바뀜
        po.targets = layout;
        Pipeline p = Graphics::createPipeline(po);
        if (!p) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }   // 다음 실행에서 다시
            YR_DEBUG_ALERT("ToneMapper: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack({ layout, std::move(p) });
    }

    void ToneMapper::record(RenderPass& pass_) {
        const ShaderResourceSet& s = subpass ? inputSet : set;
        if (!s) { return; }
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
        d.sets[0] = &s;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass_.record(d);
    }
}
