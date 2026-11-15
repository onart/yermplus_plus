#include "yr_tool_idpass.h"

#include "../../src/core/yr_log.h"

#include "tool_id_vert_yrsh.h"
#include "tool_id_frag_yrsh.h"
#include "tool_mask_frag_yrsh.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    bool IdPass::create(TextureFormat format) {
        format_ = format;
        ShaderModuleCreationOptions so;
        so.data = tool_id_vert_yrsh;
        so.size = tool_id_vert_yrsh_size;
        vertex_ = Graphics::createShaderModule(so);
        // 정수 타깃은 정수 출력(uint), 가림은 실수 출력 — 조각 셰이더가 다름
        const bool integer = format == TextureFormat::R32_UINT;
        so.data = integer ? tool_id_frag_yrsh : tool_mask_frag_yrsh;
        so.size = integer ? tool_id_frag_yrsh_size : tool_mask_frag_yrsh_size;
        fragment_ = vertex_ ? Graphics::createShaderModule(so) : ShaderModule();
        if (!fragment_) {
            LOGERROR("[tool] id pass shaders", unsigned(Graphics::lastResult()));
            return false;
        }
        return true;
    }

    PassGraph* IdPass::resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old) {
        const bool pick = format_ == TextureFormat::R32_UINT;
        RenderPassCreationOptions o;
        o.width = width;
        o.height = height;
        o.color[0].format = format_;
        o.color[0].clearUint[0] = 0;   // 정수 타깃의 지우기(0 = 없음 — G10c, clear 는 보지 않음)
        o.color[0].copySource = pick;
        o.color[0].sampledAfter = !pick;
        o.depth.format = TextureFormat::D32_FLOAT;
        o.depth.store = pick ? StoreOp::DISCARD : StoreOp::STORE;
        o.depth.sampledAfter = !pick;
        RenderPass pass = Graphics::createRenderPass(o);
        if (!pass) {
            LOGERROR("[tool] id pass", width, height, unsigned(Graphics::lastResult()));
            return nullptr;
        }
        CopyTarget pixel;
        if (pick) {
            pixel = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER, 1, 1);
            if (!pixel) {
                LOGERROR("[tool] id pass copy target", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return nullptr;
            }
        }
        // 배치(포맷·표본 수)는 크기와 무관해 파이프라인은 그대로 씀
        layout_ = pass.targetLayout();
        *old = std::move(node_);
        node_ = makeUnique<PassGraph>(pass, this);
        pixel_ = pixel;
        width_ = width;
        height_ = height;
        return node_.get();
    }

    void IdPass::prepare() {
        for (const Draw& d : draws_) {
            bool found = false;
            for (const Cached& c : pipelines_) {
                if (c.stride == d.stride && c.offset == d.positionOffset && c.topology == d.topology) { found = true; }
            }
            if (found) { continue; }
            const VertexAttribute attribute{ 0, d.positionOffset, 3, VertexType::F32, false };
            PipelineCreationOptions po;
            po.vertexAttributes = &attribute;
            po.vertexAttributeCount = 1;
            po.vertexStride = d.stride;
            po.vertexShader = &vertex_;
            po.fragmentShader = &fragment_;
            po.topology = d.topology;
            po.depthStencil.depthTest = true;
            po.depthStencil.depthWrite = true;
            po.depthStencil.comparison = CompareOp::GTE;
            po.cullMode = Culling::NONE;
            po.targets = layout_;
            Cached c{ d.stride, d.positionOffset, d.topology, Graphics::createPipeline(po) };
            if (!c.pipeline) { LOGERROR("[tool] id pipeline stride", d.stride, "offset", d.positionOffset, unsigned(Graphics::lastResult())); }
            pipelines_.pushBack(c);
        }
    }

    bool IdPass::copyPixel(uint32_t x, uint32_t y) {
        if (!node_ || !pixel_ || x >= width_ || y >= height_) { return false; }
        node_->copyColorAfter(0, pixel_, x, y);
        return true;
    }

    void IdPass::record(RenderPass& pass) {
        struct Push {
            float mvp[16];
            uint32_t id[4];
        };
        for (const Draw& d : draws_) {
            const Pipeline* p = nullptr;
            for (const Cached& c : pipelines_) {
                if (c.stride == d.stride && c.offset == d.positionOffset && c.topology == d.topology && c.pipeline) { p = &c.pipeline; }
            }
            if (!p || !d.mesh) { continue; }
            pass.bindPipeline(*p);
            Push push;
            for (int i = 0; i < 16; ++i) { push.mvp[i] = d.mvp.entry[i]; }
            push.id[0] = d.value;
            push.id[1] = push.id[2] = push.id[3] = 0;
            pass.push(&push, sizeof(push));
            pass.draw(&d.mesh, d.first, d.count);
        }
    }
}
