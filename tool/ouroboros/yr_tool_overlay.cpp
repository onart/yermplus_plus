#include "yr_tool_overlay.h"

#include "../../src/core/yr_log.h"

#include "tool_line_vert_yrsh.h"
#include "tool_line_frag_yrsh.h"
#include "tool_grid_vert_yrsh.h"
#include "tool_grid_frag_yrsh.h"
#include "tool_outline_vert_yrsh.h"
#include "tool_outline_frag_yrsh.h"

#include <cmath>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr::tool {

    bool ViewOverlay::isLines(OverlayMesh m) noexcept {
        return m != OverlayMesh::SQUARE && m != OverlayMesh::BOX && m != OverlayMesh::BILLBOARD;
    }

    bool ViewOverlay::create() {
        const struct {
            const uint8_t* data;
            size_t size;
            ShaderModule* out;
        } shaders[6] = {
            { tool_line_vert_yrsh, tool_line_vert_yrsh_size, &lineVertex_ },
            { tool_line_frag_yrsh, tool_line_frag_yrsh_size, &lineFragment_ },
            { tool_grid_vert_yrsh, tool_grid_vert_yrsh_size, &gridVertex_ },
            { tool_grid_frag_yrsh, tool_grid_frag_yrsh_size, &gridFragment_ },
            { tool_outline_vert_yrsh, tool_outline_vert_yrsh_size, &outlineVertex_ },
            { tool_outline_frag_yrsh, tool_outline_frag_yrsh_size, &outlineFragment_ },
        };
        for (const auto& s : shaders) {
            ShaderModuleCreationOptions so;
            so.data = s.data;
            so.size = s.size;
            *s.out = Graphics::createShaderModule(so);
            if (!*s.out) {
                LOGERROR("[tool] overlay shader", unsigned(Graphics::lastResult()));
                return false;
            }
        }
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        point_ = Graphics::createSampler(sa);
        if (!point_) {
            LOGERROR("[tool] overlay sampler", unsigned(Graphics::lastResult()));
            return false;
        }

        // ---- 고정 모양(위치만, 간격 12) ----
        Array<float> v;
        auto put = [&v](float x, float y, float z) {
            v.pushBack(x);
            v.pushBack(y);
            v.pushBack(z);
        };
        // 정점 꼴(간격 28): 위치, 다른 끝, 옆(±1). 선 모양은 마디(점 둘)마다 세모 둘로 펴서 정점 셰이더가 화면에서 두께만큼 벌리고
        // (선 래스터 규칙이 백엔드마다 달라 세모로 그림), 면 모양은 다른 끝 = 자기·옆 0 이라 그대로입니다.
        Array<float> out;
        auto make = [&](OverlayMesh m) -> bool {
            out.clear();
            const size_t n = v.size() / 3;
            if (isLines(m)) {
                for (size_t i = 0; i + 1 < n; i += 2) {
                    const float* a = &v[i * 3];
                    const float* b = &v[i * 3 + 3];
                    // (끝, 다른 끝, 옆): a- a+ b+ / a- b+ b-  (b 의 옆은 방향이 반대라 부호를 뒤집어 같은 쪽)
                    const struct { const float* p; const float* o; float side; } c[6] = {
                        { a, b, -1 }, { a, b, 1 }, { b, a, -1 }, { a, b, -1 }, { b, a, -1 }, { b, a, 1 },
                    };
                    for (const auto& q : c) {
                        const float row[7] = { q.p[0], q.p[1], q.p[2], q.o[0], q.o[1], q.o[2], q.side };
                        out.insert(out.end(), row, row + 7);
                    }
                }
            }
            else {
                for (size_t i = 0; i < n; ++i) {
                    const float row[7] = { v[i * 3], v[i * 3 + 1], v[i * 3 + 2], v[i * 3], v[i * 3 + 1], v[i * 3 + 2], 0.0f };
                    out.insert(out.end(), row, row + 7);
                }
            }
            MeshCreationOptions mo;
            mo.vertices = out.data();
            mo.vertexCount = uint32_t(out.size() / 7);
            mo.vertexStride = STRIDE;
            meshes_[size_t(m)] = Graphics::createMesh(mo);
            v.clear();
            if (!meshes_[size_t(m)]) {
                LOGERROR("[tool] overlay mesh", unsigned(m), unsigned(Graphics::lastResult()));
                return false;
            }
            return true;
        };
        constexpr float TAU = 6.28318531f;
        put(0, 0, 0);
        put(0, 0, 1);
        if (!make(OverlayMesh::LINE)) { return false; }
        put(0, 0, 0);
        put(0, 0, 1);
        {
            const float h[4][2] = { { 0.07f, 0 }, { -0.07f, 0 }, { 0, 0.07f }, { 0, -0.07f } };
            for (const auto& p : h) {
                put(0, 0, 1);
                put(p[0], p[1], 0.82f);
            }
        }
        if (!make(OverlayMesh::ARROW)) { return false; }
        for (int i = 0; i < 64; ++i) {
            const float a0 = TAU * float(i) / 64.0f, a1 = TAU * float(i + 1) / 64.0f;
            put(std::cos(a0), std::sin(a0), 0);
            put(std::cos(a1), std::sin(a1), 0);
        }
        if (!make(OverlayMesh::CIRCLE)) { return false; }
        put(0, 0, 0); put(1, 0, 0); put(1, 1, 0);
        put(0, 0, 0); put(1, 1, 0); put(0, 1, 0);
        if (!make(OverlayMesh::SQUARE)) { return false; }
        {
            // 상자 여섯 면(면마다 세모 둘)
            const float c[8][3] = { { -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } };
            const int f[6][4] = { { 0, 1, 2, 3 }, { 5, 4, 7, 6 }, { 4, 0, 3, 7 }, { 1, 5, 6, 2 }, { 3, 2, 6, 7 }, { 4, 5, 1, 0 } };
            for (const auto& q : f) {
                const int t[6] = { q[0], q[1], q[2], q[0], q[2], q[3] };
                for (int k : t) { put(c[k][0], c[k][1], c[k][2]); }
            }
        }
        if (!make(OverlayMesh::BOX)) { return false; }
        put(-1, -1, 0); put(1, -1, 0); put(1, 1, 0);
        put(-1, -1, 0); put(1, 1, 0); put(-1, 1, 0);
        if (!make(OverlayMesh::BILLBOARD)) { return false; }
        {
            const float r[4][2] = { { -0.6f, -0.4f }, { 0.6f, -0.4f }, { 0.6f, 0.4f }, { -0.6f, 0.4f } };
            for (int i = 0; i < 4; ++i) {
                put(0, 0, 0);
                put(r[i][0], r[i][1], 1);
                put(r[i][0], r[i][1], 1);
                put(r[(i + 1) % 4][0], r[(i + 1) % 4][1], 1);
            }
            // 위 표시(카메라 위쪽이 어디인지)
            put(-0.25f, 0.45f, 1); put(0.25f, 0.45f, 1);
            put(0.25f, 0.45f, 1); put(0, 0.7f, 1);
            put(0, 0.7f, 1); put(-0.25f, 0.45f, 1);
        }
        if (!make(OverlayMesh::FRUSTUM)) { return false; }
        for (int i = 0; i < 4; ++i) {
            const float a = TAU * float(i) / 4.0f;
            put(0, 0, 0);
            put(std::cos(a), std::sin(a), 1);
        }
        for (int i = 0; i < 32; ++i) {
            const float a0 = TAU * float(i) / 32.0f, a1 = TAU * float(i + 1) / 32.0f;
            put(std::cos(a0), std::sin(a0), 1);
            put(std::cos(a1), std::sin(a1), 1);
        }
        if (!make(OverlayMesh::CONE)) { return false; }
        {
            put(-1, 0, -1); put(1, 0, -1); put(1, 0, 1);
            put(-1, 0, -1); put(1, 0, 1); put(-1, 0, 1);
            MeshCreationOptions mo;
            mo.vertices = v.data();
            mo.vertexCount = 6;
            mo.vertexStride = 12;
            grid_ = Graphics::createMesh(mo);
            v.clear();
            if (!grid_) {
                LOGERROR("[tool] grid mesh", unsigned(Graphics::lastResult()));
                return false;
            }
        }
        return true;
    }

    PassGraph* ViewOverlay::resize(const RenderPass& main, const RenderPass& mask, UniquePtr<PassGraph>* old) {
        RenderPassCreationOptions o;
        o.width = main.width();
        o.height = main.height();
        o.color[0].format = TextureFormat::RGBA8_UNORM;
        o.color[0].load = LoadOp::LOAD;
        o.color[0].sampledAfter = true;
        o.color[0].copySource = true;   // 뷰포트 캡처(T7) — 원본(장 보기 패스)이 켠 것
        o.color[0].shareFrom = main;
        o.color[0].shareIndex = 0;
        RenderPass pass = Graphics::createRenderPass(o);
        if (!pass) {
            LOGERROR("[tool] overlay pass", o.width, o.height, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
            return nullptr;
        }
        if (!faces_) {
            const VertexAttribute attributes[3] = {
                { 0, 0, 3, VertexType::F32, false },
                { 1, 12, 3, VertexType::F32, false },
                { 2, 24, 1, VertexType::F32, false },
            };
            PipelineCreationOptions po;
            po.vertexAttributes = attributes;
            po.vertexAttributeCount = 3;
            po.vertexStride = STRIDE;
            po.cullMode = Culling::NONE;
            po.alphaBlend[0] = AlphaBlend::normal();
            po.targets = pass.targetLayout();
            po.vertexShader = &lineVertex_;
            po.fragmentShader = &lineFragment_;
            po.topology = Topology::TRIANGLE_LIST;
            faces_ = Graphics::createPipeline(po);
            const VertexAttribute position{ 0, 0, 3, VertexType::F32, false };
            po.vertexAttributes = &position;
            po.vertexAttributeCount = 1;
            po.vertexStride = 12;
            po.vertexShader = &gridVertex_;
            po.fragmentShader = &gridFragment_;
            gridPipeline_ = Graphics::createPipeline(po);
            po.vertexAttributes = nullptr;
            po.vertexAttributeCount = 0;
            po.vertexStride = 0;
            po.vertexShader = &outlineVertex_;
            po.fragmentShader = &outlineFragment_;
            outlinePipeline_ = Graphics::createPipeline(po);
            if (!faces_ || !gridPipeline_ || !outlinePipeline_) {
                LOGERROR("[tool] overlay pipelines", unsigned(Graphics::lastResult()));
                return nullptr;
            }
        }
        // 세트: 장 깊이(격자), 가림·가림 깊이·장 깊이(윤곽)
        const Texture sceneDepth = main.depthTarget();
        {
            const Texture* ts[1] = { &sceneDepth };
            const Sampler* ss[1] = { &point_ };
            ShaderResourceSetCreationOptions so;
            so.shader = &gridFragment_;
            so.set = 0;
            so.textures = ts;
            so.textureCount = 1;
            so.samplers = ss;
            so.samplerCount = 1;
            gridSet_ = Graphics::createShaderResourceSet(so);
        }
        outlineSet_ = ShaderResourceSet();
        if (mask) {
            const Texture m = mask.colorTarget(0), md = mask.depthTarget();
            const Texture* ts[3] = { &m, &md, &sceneDepth };
            const Sampler* ss[1] = { &point_ };
            ShaderResourceSetCreationOptions so;
            so.shader = &outlineFragment_;
            so.set = 0;
            so.textures = ts;
            so.textureCount = 3;
            so.samplers = ss;
            so.samplerCount = 1;
            outlineSet_ = Graphics::createShaderResourceSet(so);
            if (!outlineSet_) { LOGERROR("[tool] outline set", unsigned(Graphics::lastResult())); }
        }
        if (!gridSet_) { LOGERROR("[tool] grid set", unsigned(Graphics::lastResult())); }
        *old = std::move(node_);
        node_ = makeUnique<PassGraph>(pass, this);
        return node_.get();
    }

    void ViewOverlay::record(RenderPass& pass) {
        const Frame& f = frame_;
        if (f.grid && gridSet_) {
            struct {
                float viewProj[16];
                float place[4];
                float camera[4];
                float color[4];
            } push;
            for (int i = 0; i < 16; ++i) { push.viewProj[i] = f.viewProj.entry[i]; }
            push.place[0] = f.gridCenter.x;
            push.place[1] = f.gridCenter.y;
            push.place[2] = f.gridExtent;
            push.place[3] = f.gridCell;
            push.camera[0] = f.eye.x;
            push.camera[1] = f.eye.y;
            push.camera[2] = f.eye.z;
            push.camera[3] = f.gridFade;
            for (int i = 0; i < 4; ++i) { push.color[i] = f.gridColor[i]; }
            pass.bindPipeline(gridPipeline_);
            pass.bindSet(0, gridSet_);
            pass.push(&push, sizeof(push));
            pass.draw(&grid_);
        }
        if (f.outline && outlineSet_) {
            struct {
                float color[4];
                float params[4];
            } push;
            for (int i = 0; i < 4; ++i) { push.color[i] = f.outlineColor[i]; }
            push.params[0] = f.outlineWidth;
            push.params[1] = f.outlineHidden;
            push.params[2] = push.params[3] = 0.0f;
            pass.bindPipeline(outlinePipeline_);
            pass.bindSet(0, outlineSet_);
            pass.push(&push, sizeof(push));
            pass.draw(nullptr, 0, 3);
        }
        struct {
            float mvp[16];
            float color[4];
            float clip[4];
            float params[4];
        } push;
        pass.bindPipeline(faces_);
        for (const Shape& s : f.shapes) {
            const Mesh& m = meshes_[size_t(s.mesh)];
            if (!m) { continue; }
            for (int i = 0; i < 16; ++i) { push.mvp[i] = s.mvp.entry[i]; }
            for (int i = 0; i < 4; ++i) {
                push.color[i] = s.color[i];
                push.clip[i] = s.clip[i];
            }
            push.params[0] = float(pass.width());
            push.params[1] = float(pass.height());
            push.params[2] = s.width;
            push.params[3] = 0.0f;
            pass.push(&push, sizeof(push));
            pass.draw(&m);
        }
    }
}
