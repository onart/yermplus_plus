#include "yr_ui_renderer.h"
#include "yr_ui_draw_list.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

#include "ui/ui_vert_yrsh.h"
#include "ui/ui_frag_yrsh.h"

#include "../core/yr_algorithm.h"

namespace yr::ui {

    Renderer::Renderer() = default;
    Renderer::~Renderer() = default;

    bool Renderer::create() {
        if (isCreated()) { return true; }
        ShaderModuleCreationOptions vo;
        vo.data = ui_vert_yrsh;
        vo.size = ui_vert_yrsh_size;
        const ShaderModule v = Graphics::createShaderModule(vo);
        ShaderModuleCreationOptions fo;
        fo.data = ui_frag_yrsh;
        fo.size = ui_frag_yrsh_size;
        const ShaderModule f = v ? Graphics::createShaderModule(fo) : ShaderModule();
        static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = 1;
        to.height = 1;
        to.data = WHITE;
        const Texture w = f ? Graphics::createTexture(to) : Texture();
        if (!w) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ui::Renderer::create: 셰이더·텍스처를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertex_ = v;
        fragment_ = f;
        white_ = w;
        return true;
    }

    void Renderer::record(RenderPass& pass, const DrawList& list) {
        lastDraws_ = 0;
        if (!isCreated()) { YR_DEBUG_ALERT("ui::Renderer::record: 만들기 전"); return; }
        ++records_;
        const uint32_t count = list.itemCount();
        if (!count) { return; }

        // 1. 목록이 바뀌었으면 인스턴스 메시에 통째로 올림(용량이 모자라면 두 배로 새로).
        if (list.uploadedVersion_ != list.version_) {
            if (count > list.meshCapacity_ || !list.mesh_) {
                const uint32_t cap = yr::max(count, list.meshCapacity_ > UINT32_MAX / 2 ? UINT32_MAX : list.meshCapacity_ * 2);
                MeshCreationOptions mo;
                mo.vertexCount = uint64_t(cap) * DrawList::INSTANCE_STRIDE > UINT32_MAX ? count : cap;
                mo.vertexStride = DrawList::INSTANCE_STRIDE;
                mo.fixed = false;
                const Mesh m = Graphics::createMesh(mo);
                if (!m) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ui::Renderer::record: 인스턴스 메시를 만들지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
                list.mesh_ = m;
                list.meshCapacity_ = mo.vertexCount;
            }
            if (!list.mesh_.update(list.instances_.data(), count)) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("ui::Renderer::record: 인스턴스 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return;
            }
            list.uploadedVersion_ = list.version_;
        }

        // 2. 이 타깃 배치의 파이프라인(곱하지 않은 알파 · 미리 곱한 알파 중 목록이 쓰는 것).
        const TargetLayout layout = pass.targetLayout();
        bool used[2] = { false, false };
        for (const DrawList::Run& run : list.runs_) { used[run.pma ? 1 : 0] = true; }
        size_t slots[2] = { 0, 0 };   // pipelines_ 의 번호(쓰는 것만 뜻이 있음)
        for (uint32_t k = 0; k < 2; ++k) {
            if (!used[k]) { continue; }
            size_t at = 0;
            while (at < pipelines_.size() && !(pipelines_[at].pma == (k == 1) && pipelines_[at].layout == layout)) { ++at; }
            slots[k] = at;
            if (at < pipelines_.size()) { continue; }
            // 인스턴스 꼴(DrawList::add): pos0·pos1·클립·uv·매개변수(vec4 다섯) + 색(RGBA8).
            const VertexAttribute attributes[6] = {
                { 0, 0, 4, VertexType::F32, false },
                { 1, 16, 4, VertexType::F32, false },
                { 2, 32, 4, VertexType::F32, false },
                { 3, 48, 4, VertexType::F32, false },
                { 4, 80, 4, VertexType::U8, true },
                { 5, 64, 4, VertexType::F32, false },
            };
            PipelineCreationOptions po;
            po.instanceAttributes = attributes;
            po.instanceAttributeCount = 6;
            po.instanceStride = DrawList::INSTANCE_STRIDE;
            po.vertexShader = &vertex_;
            po.fragmentShader = &fragment_;
            po.topology = Topology::TRIANGLE_STRIP;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = false;
            po.depthStencil.depthWrite = false;
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.alphaBlend[i] = k == 1 ? AlphaBlend::pma() : AlphaBlend::normal(); }
            po.targets = layout;
            const Pipeline p = Graphics::createPipeline(po);
            if (!p) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("ui::Renderer::record: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return;
            }
            pipelines_.pushBack(PipelineSlot{ layout, k == 1, p });
        }

        // 3. 픽셀 → 클립 공간: x = 2 px / W − 1, y = ±(2 py / H − 1)(y 위 규약은 뒤집음), 그다음 화면 회전
        //    (클립 (x, y) 에 1 → (−y, x), 2 → (−x, −y), 3 → (y, −x), yr_scene.cpp 와 같음).
        const float w = float(pass.width()), h = float(pass.height());
        if (!(w > 0) || !(h > 0)) { return; }
        const ClipConvention cc = pass.clipConvention();
        float sy;
        if (cc == ClipConvention::STANDARD || cc == ClipConvention::Z_MINUS1) { sy = -1.0f; }   // NDC y 위
        else if (cc == ClipConvention::Y_FLIPPED || cc == ClipConvention::Z_MINUS1_Y_FLIPPED) { sy = 1.0f; }
        else {
            YR_DEBUG_ALERT("ui::Renderer::record: 모르는 클립 규약", static_cast<uint32_t>(cc));
            return;
        }
        float rx[3] = { 2.0f / w, 0.0f, -1.0f };
        float ry[3] = { 0.0f, sy * 2.0f / h, -sy };
        const uint32_t rot = pass.rotationQuarters() & 3u;
        float push[8] = {};
        for (int k = 0; k < 3; ++k) {
            const float x = rx[k], y = ry[k];
            if (rot == 1) { rx[k] = -y; ry[k] = x; }
            else if (rot == 2) { rx[k] = -x; ry[k] = -y; }
            else if (rot == 3) { rx[k] = y; ry[k] = -x; }
            push[k] = rx[k];
            push[4 + k] = ry[k];
        }

        // 4. 줄마다(또는 항목마다) 그리기.
        int bound = -1;   // 묶은 파이프라인(slots 의 칸)
        for (const DrawList::Run& run : list.runs_) {
            const int want = run.pma ? 1 : 0;
            if (bound != want) {
                pass.bindPipeline(pipelines_[slots[want]].pipeline);
                pass.push(push, sizeof(push));
                bound = want;
            }
            detail::GfxObject* const key = run.texture.get();
            SetSlot* slot = nullptr;
            for (SetSlot& s : sets_) {
                if (s.texture.get() == key) { slot = &s; break; }
            }
            if (!slot) {
                const Texture* ts[1] = { key ? &run.texture : &white_ };
                ShaderResourceSetCreationOptions o;
                o.shader = &fragment_;
                o.set = 0;
                o.textures = ts;
                o.textureCount = 1;
                o.samplerCount = 0;   // 텍스처의 기본 샘플러
                const ShaderResourceSet set = Graphics::createShaderResourceSet(o);
                if (!set) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ui::Renderer::record: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    continue;
                }
                sets_.pushBack(SetSlot{ run.texture, set, records_ });
                slot = &sets_.back();
            }
            slot->lastUse = records_;
            pass.bindSet(0, slot->set);
            if (batching_) {
                pass.draw(nullptr, 0, 4, &list.mesh_, run.first, run.count);
                ++lastDraws_;
            }
            else {
                for (uint32_t i = 0; i < run.count; ++i) { pass.draw(nullptr, 0, 4, &list.mesh_, run.first + i, 1); }
                lastDraws_ += run.count;
            }
        }

        // 5. 오래 쓰지 않은 텍스처 세트를 놓음(텍스처를 붙잡아 두지 않게).
        if (sets_.size() > 16) {
            sets_.erase(yr::removeIf(sets_.begin(), sets_.end(), [this](const SetSlot& s) { return s.lastUse + 1024 < records_; }), sets_.end());
        }
    }
}
