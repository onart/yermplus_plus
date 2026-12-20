#include "yr_debug_draw3d.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "scene/debug_draw3d_vert_yrsh.h"
#include "scene/debug_draw3d_line_vert_yrsh.h"
#include "scene/debug_draw3d_frag_yrsh.h"

#include <cmath>

namespace yr {

    DebugDraw3D::~DebugDraw3D() { removeFromScene(); }

    bool DebugDraw3D::create() {
        if (isCreated()) { return true; }
        if (!kind_.isValid()) {
            const ScenePass k = ScenePass::create(ViewSortOrder::BACK_TO_FRONT);
            if (!k.isValid()) { return false; }   // 상한을 넘으면 create 가 이미 알림
            kind_ = k;
        }
        ShaderModuleCreationOptions so;
        so.data = debug_draw3d_vert_yrsh;
        so.size = debug_draw3d_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = debug_draw3d_frag_yrsh;
        so.size = debug_draw3d_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = debug_draw3d_line_vert_yrsh;
        so.size = debug_draw3d_line_vert_yrsh_size;
        ShaderModule ls = fs ? Graphics::createShaderModule(so) : ShaderModule();
        if (!ls) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DebugDraw3D::create: 셰이더를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader_ = vs;
        fragmentShader_ = fs;
        lineShader_ = ls;

        const VertexAttribute attributes[2] = {
            { 0, 0, 3, VertexType::F32, false },
            { 1, 12, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.vertexAttributes = attributes;
        po.vertexAttributeCount = 2;
        po.vertexStride = sizeof(Vertex);
        po.vertexShader = &vertexShader_;
        po.fragmentShader = &fragmentShader_;
        po.depthStencil.depthTest = true;
        po.depthStencil.comparison = CompareOp::GREATER;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::normal();
        po.cullMode = Culling::NONE;
        po.topology = Topology::TRIANGLE_LIST;
        if (!triangleMaterial_.setPass(kind_, po)) { return false; }
        const VertexAttribute lineAttributes[4] = {
            { 0, 0, 3, VertexType::F32, false },
            { 1, 12, 3, VertexType::F32, false },
            { 2, 24, 4, VertexType::U8, true },
            { 3, 28, 1, VertexType::F32, false },
        };
        po.vertexAttributes = lineAttributes;
        po.vertexAttributeCount = 4;
        po.vertexStride = sizeof(LineVertex);
        po.vertexShader = &lineShader_;
        if (!lineMaterial_.setPass(kind_, po)) {
            triangleMaterial_.clearPass(kind_);
            return false;
        }
        triangleItem_.setMaterial(&triangleMaterial_);
        lineItem_.setMaterial(&lineMaterial_);
        triangleItem_.setSortPriority(INT16_MAX);
        lineItem_.setSortPriority(INT16_MAX);
        triangleItem_.setSortBias(0.0f);
        lineItem_.setSortBias(1.0f);
        return true;
    }

    bool DebugDraw3D::addTo(Scene3D<>* scene) {
        if (!isCreated() || !scene) {
            YR_DEBUG_ALERT("DebugDraw3D::addTo: 만들기 전이거나 씬이 없음");
            return false;
        }
        if (scene_ == scene) { return true; }
        removeFromScene();
        // 씬은 지역 경계가 빈 항목을 받지 않음: 아직 올린 것이 없으면 원점의 작은 상자(개수 0 이라 그리지 않음)
        for (RenderItem3D<>* item : { &triangleItem_, &lineItem_ }) {
            if (item->getLocalAABB().isEmpty()) { item->setLocalAABB(AABB3D(vec4(-1, -1, -1, 0), vec4(1, 1, 1, 0))); }
        }
        if (!scene->add(&triangleItem_)) { return false; }
        if (!scene->add(&lineItem_)) {
            scene->remove(&triangleItem_);
            return false;
        }
        scene_ = scene;
        return true;
    }

    void DebugDraw3D::removeFromScene() {
        if (!scene_) { return; }
        scene_->remove(&triangleItem_);
        scene_->remove(&lineItem_);
        scene_ = nullptr;
    }

    template <class V>
    bool DebugDraw3D::upload(const Array<V>& data, Mesh& mesh, uint32_t& capacity, RenderItem3D<>& item) {
        const uint32_t count = uint32_t(data.size());
        SceneGeometry g;
        if (count > capacity || !mesh) {
            uint32_t cap = capacity ? capacity : 1024u;
            while (cap < count) { cap *= 2; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = sizeof(V);
            mo.fixed = false;
            mesh = Graphics::createMesh(mo);
            capacity = mesh ? cap : 0;
        }
        if (!mesh || (count && !mesh.update(data.data(), count))) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DebugDraw3D::commit: 메시를 만들거나 올리지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            item.setGeometry(g);
            return false;
        }
        // 경계: 모은 점의 AABB(비면 이전 경계 그대로 — 개수 0 이라 그리지 않음)
        if (count) {
            vec4 lo(data[0].x, data[0].y, data[0].z, 0.0f), hi = lo;
            for (const V& v : data) {
                lo.x = v.x < lo.x ? v.x : lo.x; lo.y = v.y < lo.y ? v.y : lo.y; lo.z = v.z < lo.z ? v.z : lo.z;
                hi.x = v.x > hi.x ? v.x : hi.x; hi.y = v.y > hi.y ? v.y : hi.y; hi.z = v.z > hi.z ? v.z : hi.z;
            }
            const float pad = 1e-3f;
            item.setLocalAABB(AABB3D(vec4(lo.x - pad, lo.y - pad, lo.z - pad, 0.0f), vec4(hi.x + pad, hi.y + pad, hi.z + pad, 0.0f)));
        }
        g.mesh = mesh;
        g.count = count;
        item.setGeometry(g);
        return true;
    }

    bool DebugDraw3D::commit() {
        if (!isCreated()) { return false; }
        const bool a = upload(triangles_, triangleMesh_, triangleCapacity_, triangleItem_);
        // 선분 (a, b) → 사각형 모서리 A+·A-·B+·B-(B 쪽은 다른 끝점이 a 라 방향이 뒤집혀 side 도 뒤집음), 삼각형 A+ A- B+ / A- B- B+
        lineQuads_.clear();
        for (size_t i = 0; i + 1 < lines_.size(); i += 2) {
            const Vertex& a = lines_[i];
            const Vertex& b = lines_[i + 1];
            const LineVertex ap{ a.x, a.y, a.z, b.x, b.y, b.z, a.color, 1.0f };
            const LineVertex am{ a.x, a.y, a.z, b.x, b.y, b.z, a.color, -1.0f };
            const LineVertex bp{ b.x, b.y, b.z, a.x, a.y, a.z, b.color, -1.0f };
            const LineVertex bm{ b.x, b.y, b.z, a.x, a.y, a.z, b.color, 1.0f };
            lineQuads_.pushBack(ap);
            lineQuads_.pushBack(am);
            lineQuads_.pushBack(bp);
            lineQuads_.pushBack(am);
            lineQuads_.pushBack(bm);
            lineQuads_.pushBack(bp);
        }
        const bool b = upload(lineQuads_, lineMesh_, lineCapacity_, lineItem_);
        return a && b;
    }
}
