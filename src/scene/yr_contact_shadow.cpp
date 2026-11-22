#include "yr_contact_shadow.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/contact_shadow_frag_yrsh.h"

#include <cmath>

namespace yr {
    namespace {
        /// 손잡이 UBO(contact_shadow_layout.glsl ContactShadowParams, std140).
        struct ContactShadowParamsData {
            float values[4];    // 길이, 두께, 법선 띄움, 0
            uint32_t flags[4];  // 걸음 수, 법선 부호화(1 = G 버퍼), 0, 0
        };
    }

    ContactShadow::ContactShadow() {
        stage.owner = this;
    }

    // 안의 패스 노드(stage)는 이 노드의 선행이라 그 소멸자가 연결을 끊습니다(멤버가 이 노드보다 먼저 소멸).
    ContactShadow::~ContactShadow() {
        if (view) { view->setContactShadow(nullptr); }
    }

    bool ContactShadow::create() {
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions so;
        so.data = tonemap_vert_yrsh;
        so.size = tonemap_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = contact_shadow_frag_yrsh;
        so.size = contact_shadow_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        PipelineCreationOptions po;
        po.vertexShader = &vs;
        po.fragmentShader = &fs;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets.color[0] = TextureFormat::RGBA8_UNORM;
        Pipeline p = fs ? Graphics::createPipeline(po) : Pipeline();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler point = p ? Graphics::createSampler(sa) : Sampler();
        UniformBufferCreationOptions uo;
        uo.size = sizeof(ContactShadowParamsData);
        UniformBuffer ub = point ? Graphics::createUniformBuffer(uo) : UniformBuffer();
        if (!ub) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ContactShadow::create: 셰이더·파이프라인·샘플러·UBO 를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        pointSampler = point;
        params = ub;
        pipeline = p;   // isCreated 의 기준이라 끝에
        return true;
    }

    bool ContactShadow::setInput(const ContactShadowInput& in) {
        if (!isCreated()) { YR_DEBUG_ALERT("ContactShadow::setInput: 만들기 전"); return false; }
        if (!in.depth && !in.normal) {
            input = in;
            release();
            return true;
        }
        if (!in.depth || !in.normal) { YR_DEBUG_ALERT("ContactShadow::setInput: 깊이·법선 중 하나만 빔"); return false; }
        if (in.encoding != ProbeNormalEncoding::OCTAHEDRAL && in.encoding != ProbeNormalEncoding::GBUFFER) {
            YR_DEBUG_ALERT("ContactShadow::setInput: 법선 부호화가 열거형 밖", static_cast<uint32_t>(in.encoding));
            return false;
        }
        const uint32_t w = in.depth.width(), h = in.depth.height();
        if (in.normal.width() != w || in.normal.height() != h) {
            YR_DEBUG_ALERT("ContactShadow::setInput: 입력 크기가 다름", w, h);
            return false;
        }
        input = in;
        if (!outputTexture || w != width || h != height) {
            release();
            width = w;
            height = h;
            RenderPassCreationOptions o;
            o.width = w;
            o.height = h;
            o.color[0].format = TextureFormat::RGBA8_UNORM;
            o.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
            o.color[0].sampledAfter = true;        // 읽는 쪽(주 패스·조명 패스)
            RenderPass pass = Graphics::createRenderPass(o);
            if (!pass) { release(); return false; }
            stage.node.reset(new PassGraph(pass, &stage));
            stage.node->setDebugName("contact_shadow");   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
            setPredecessor(INTERNAL_KEY, stage.node.get());
            outputTexture = pass.colorTarget(0);
        }
        const UniformBuffer* ub[1] = { &params };
        const Texture* ts[2] = { &input.depth, &input.normal };
        const Sampler* ss[1] = { &pointSampler };
        ShaderResourceSetCreationOptions s;
        s.shader = &fragmentShader;
        s.set = 0;
        s.uniformBuffers = ub;
        s.uniformBufferCount = 1;
        s.textures = ts;
        s.textureCount = 2;
        s.samplers = ss;
        s.samplerCount = 1;
        inputSet = Graphics::createShaderResourceSet(s);
        if (!inputSet) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ContactShadow: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            release();
            return false;
        }
        return true;
    }

    void ContactShadow::release() {
        setPredecessor(INTERNAL_KEY, nullptr);
        stage.node.reset();
        inputSet = ShaderResourceSet();
        outputTexture = Texture();
        width = height = 0;
        running = false;
    }

    void ContactShadow::setLength(float l) {
        if (!(l > 0.0f && std::isfinite(l))) { YR_DEBUG_ALERT("ContactShadow::setLength: > 0 유한이 아님"); return; }
        length = l;
    }

    void ContactShadow::setStepCount(uint32_t n) {
        if (n < 1 || n > 64) { YR_DEBUG_ALERT("ContactShadow::setStepCount: 1 ~ 64 밖", n); return; }
        steps = n;
    }

    void ContactShadow::setThickness(float t) {
        if (!(t > 0.0f && std::isfinite(t))) { YR_DEBUG_ALERT("ContactShadow::setThickness: > 0 유한이 아님"); return; }
        thickness = t;
    }

    void ContactShadow::setNormalOffset(float o) {
        if (!(o >= 0.0f && std::isfinite(o))) { YR_DEBUG_ALERT("ContactShadow::setNormalOffset: ≥ 0 유한이 아님"); return; }
        normalOffset = o;
    }

    uint64_t ContactShadow::memorySize() const {
        if (!outputTexture) { return 0; }
        return uint64_t(width) * height * 4;
    }

    void ContactShadow::update(const UniformBuffer& viewBuffer, uint32_t slot) {
        running = false;
        if (!isCreated() || !outputTexture || !viewBuffer) { return; }
        if (viewBuffer.get() != viewBufferHandle) {   // 세트 1(보기 UBO, 동적 — 빛 블록까지)
            const UniformBuffer* dyn[1] = { &viewBuffer };
            ShaderResourceSetCreationOptions s;
            s.shader = &fragmentShader;
            s.set = 1;
            s.dynamicUniformBuffers = dyn;
            s.dynamicUniformBufferCount = 1;
            viewBufferHandle = nullptr;
            viewSet = Graphics::createShaderResourceSet(s);
            if (!viewSet) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("ContactShadow: 보기 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return;
            }
            viewBufferHandle = viewBuffer.get();
        }
        const ContactShadowParamsData d{ { length, thickness, normalOffset, 0.0f },
                                         { steps, input.encoding == ProbeNormalEncoding::GBUFFER ? 1u : 0u, 0u, 0u } };
        if (!params.update(&d)) { return; }
        viewSlot = slot;
        running = true;
    }

    void ContactShadow::execute() {
        running = false;   // 안의 노드가 기록함
    }

    void ContactShadow::StageNode::record(RenderPass& pass) {
        ContactShadow& o = *owner;
        if (!o.running) { return; }
        // push.params(정점 셰이더 tonemap.vert 와 같은 블록): 모두 0(뒤집기·회전 없음 — 오프스크린, 손잡이는 UBO)
        const float push[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        DrawItem d;
        d.pipeline = &o.pipeline;
        d.sets[0] = &o.inputSet;
        d.sets[1] = &o.viewSet;
        d.dynamicIndices = &o.viewSlot;
        d.dynamicIndexCount = 1;
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        pass.record(d);
    }
}
