#include "yr_temporal.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "yr_scene.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/taa_frag_yrsh.h"

namespace yr {
    bool TemporalHistory::advance(const RenderPassCreationOptions& options, bool cut) {
        bool anyColor = false;
        for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            if (options.color[i].format == TextureFormat::NONE) { continue; }
            anyColor = true;
            if (!options.color[i].sampledAfter) {
                YR_DEBUG_ALERT("TemporalHistory::advance: 색 타깃이 sampledAfter 가 아님(다음 프레임에 읽음)", i);
                return false;
            }
        }
        if (!anyColor) { YR_DEBUG_ALERT("TemporalHistory::advance: 색 타깃이 없음"); return false; }
        // 꼴: 크기·색·깊이 포맷·표본 수(지울 값·load 등은 패스마다 같으니 보지 않음 — 바뀌면 다시 만들지 않고 그대로 씀)
        bool same = made && shape.width == options.width && shape.height == options.height && shape.sampleCount == options.sampleCount
            && shape.depth.format == options.depth.format;
        for (uint32_t i = 0; same && i < TargetLayout::MAX_COLOR_TARGETS; ++i) { same = shape.color[i].format == options.color[i].format; }
        const uint32_t restored = detail::deviceRestoreCount();
        const bool emptied = restores != restored;   // 디바이스를 되살림: 패스는 그대로지만 지난 프레임 내용이 없음
        restores = restored;
        if (!same) {
            RenderPass a = Graphics::createRenderPass(options);
            RenderPass b = a ? Graphics::createRenderPass(options) : RenderPass();
            if (!b) {
                passes[0] = RenderPass();
                passes[1] = RenderPass();
                made = false;
                historyValid = false;
                return false;
            }
            passes[0] = a;
            passes[1] = b;
            shape = options;
            made = true;
            index = 0;
            historyValid = false;
            dropNext = false;
            return true;
        }
        index ^= 1u;
        historyValid = !cut && !dropNext && !emptied;
        dropNext = false;
        return true;
    }
}

namespace yr {
    // ================================================================ TemporalAA

    TemporalAA::~TemporalAA() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
    }

    bool TemporalAA::create() {
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions so;
        so.data = tonemap_vert_yrsh;
        so.size = tonemap_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = taa_frag_yrsh;
        so.size = taa_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler point = fs ? Graphics::createSampler(sa) : Sampler();
        sa.magFilter = sa.minFilter = Filter::LINEAR;
        Sampler linear = point ? Graphics::createSampler(sa) : Sampler();
        if (!linear) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("TemporalAA::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        pointSampler = point;
        linearSampler = linear;
        return true;
    }

    bool TemporalAA::setView(const View3D* view_) {
        if (view_ && view_->maxTargetSamples() > 1) {   // 조합 거절(spec-09c Q13)
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEMPORAL_MULTISAMPLE);
            return false;
        }
        view = view_;
        return true;
    }

    bool TemporalAA::setSources(const Texture& color_, const Texture& depth_, const Texture& motion_, TemporalAAMotion channels_) {
        if (!isCreated() || !color_ || !depth_ || !motion_) { YR_DEBUG_ALERT("TemporalAA::setSources: 만들기 전이거나 빈 텍스처"); return false; }
        if (channels_ != TemporalAAMotion::RG && channels_ != TemporalAAMotion::GB) {
            YR_DEBUG_ALERT("TemporalAA::setSources: 모션 칸이 열거형 밖", static_cast<uint32_t>(channels_));
            return false;
        }
        const uint32_t w = color_.width(), h = color_.height();
        if (depth_.width() != w || depth_.height() != h || motion_.width() != w || motion_.height() != h) {
            YR_DEBUG_ALERT("TemporalAA::setSources: 원본 크기가 다름", w, h);
            return false;
        }
        color = color_;
        depth = depth_;
        motion = motion_;
        channels = channels_;
        sets[0] = sets[1] = ShaderResourceSet();   // 실행이 다시 만듦
        setFor[0] = setFor[1] = RenderPass();
        if (historyMade && historyWidth == w && historyHeight == h) { return true; }
        return makeHistory();
    }

    bool TemporalAA::makeHistory() {
        RenderPassCreationOptions o;
        o.width = color.width();
        o.height = color.height();
        o.color[0].format = TextureFormat::RGBA16_FLOAT;
        o.color[0].load = LoadOp::DONT_CARE;   // 전체 화면을 덮어 그림
        o.color[0].sampledAfter = true;        // 톤 매핑과 다음 프레임이 읽음
        historyMade = history.advance(o, false);   // 꼴이 다르므로 새로 만듦(기록 없음)
        if (!historyMade) {
            outputTexture = Texture();
            return false;
        }
        historyWidth = o.width;
        historyHeight = o.height;
        skipAdvance = true;
        outputTexture = history.current().colorTarget(0);
        return true;
    }

    bool TemporalAA::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("TemporalAA::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("TemporalAA::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void TemporalAA::clearTarget() {
        if (node && hasSuccessor(node)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
        drawSet = -1;
    }

    void TemporalAA::setBlend(float a) {
        if (!(a > 0.0f && a <= 1.0f)) { YR_DEBUG_ALERT("TemporalAA::setBlend: 0 < a <= 1 밖"); return; }
        blend = a;
    }

    void TemporalAA::setSharpen(float s) {
        if (!(s >= 0.0f && s <= 1.0f)) { YR_DEBUG_ALERT("TemporalAA::setSharpen: 0 ~ 1 밖"); return; }
        sharpen = s;
    }

    bool TemporalAA::setRenderScale(float s) {
        if (s != 1.0f) { YR_DEBUG_ALERT("TemporalAA::setRenderScale: 업스케일은 아직 없음(1 만 받음)"); return false; }
        return true;
    }

    void TemporalAA::execute() {
        // 노드가 먼저 소멸하거나 키를 덮어쓰면 이것은 그 노드의 선행이 아니므로 실행되지 않는다. 그 정리는 clearTarget 몫.
        drawSet = -1;
        if (!node || !isCreated() || !color) { return; }
        if (view && view->maxTargetSamples() > 1) {   // 건 뒤 MSAA 로 바뀜(조합 거절 — 그리지 않음)
            if (!msaaAlerted) { YR_DEBUG_ALERT("TemporalAA: 보기 타깃이 표본 수 > 1 — 그리지 않음(조합 거절, spec-09c Q13)"); msaaAlerted = true; }
            return;
        }
        if (!historyMade && !makeHistory()) {   // setSources 때 만들지 못함: 다시
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("TemporalAA: 기록 패스를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return;
        }
        if (skipAdvance) { skipAdvance = false; }   // 막 만든 기록: 첫 패스에 그림(기록 없음)
        else {
            RenderPassCreationOptions o;
            o.width = historyWidth;
            o.height = historyHeight;
            o.color[0].format = TextureFormat::RGBA16_FLOAT;
            o.color[0].load = LoadOp::DONT_CARE;
            o.color[0].sampledAfter = true;
            history.advance(o, false);   // 같은 꼴이라 넘기기만(끊김은 record 가 봄 — 보기 갱신이 그때는 끝남)
        }
        const RenderPass& cur = history.current();
        node->setPass(cur);
        outputTexture = history.previous().colorTarget(0);   // 다음 실행이 그릴 것(윗단이 그래프 전에 톤 매핑에 넘김)
        // 세트: 이번 패스로 만든 것을 찾고, 없으면(처음·기록 다시 만듦·원본 바뀜) 지난 패스용이 아닌 칸에 만듦
        int k = (sets[0] && setFor[0].get() == cur.get()) ? 0 : (sets[1] && setFor[1].get() == cur.get()) ? 1 : -1;
        if (k < 0) {
            k = (sets[0] && setFor[0].get() == history.previous().get()) ? 1 : 0;
            const Texture prev = history.previous().colorTarget(0);
            const Texture* ts[4] = { &color, &depth, &motion, &prev };
            const Sampler* ss[2] = { &pointSampler, &linearSampler };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragmentShader;
            so.set = 0;
            so.textures = ts;
            so.textureCount = 4;
            so.samplers = ss;
            so.samplerCount = 2;
            sets[k] = Graphics::createShaderResourceSet(so);
            setFor[k] = sets[k] ? cur : RenderPass();
            if (!sets[k]) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("TemporalAA: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return;
            }
        }
        const TargetLayout layout = cur.targetLayout();
        if (!pipeline || !(pipelineLayout == layout)) {
            PipelineCreationOptions po;
            po.vertexShader = &vertexShader;
            po.fragmentShader = &fragmentShader;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = false;
            po.depthStencil.depthWrite = false;
            po.targets = layout;
            pipeline = Graphics::createPipeline(po);
            pipelineLayout = layout;
            if (!pipeline) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("TemporalAA: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return;
            }
        }
        drawSet = k;
    }

    void TemporalAA::record(RenderPass& pass) {
        if (drawSet < 0 || !pipeline) { return; }
        usedHistory = history.valid() && !(view && view->isHistoryCut());
        const float params[4] = {
            0.0f,   // 정점 셰이더: 뒤집지 않음(uv 를 쓰지 않음)
            0.0f,   // 회전 없음(오프스크린)
            usedHistory ? blend : -blend,
            sharpen + (channels == TemporalAAMotion::GB ? 2.0f : 0.0f),
        };
        DrawItem d;
        d.pipeline = &pipeline;
        d.sets[0] = &sets[drawSet];
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
}
