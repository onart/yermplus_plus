// 헤어 보드의 사람 모델(hb_model.h).
#include "hb_model.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../externals/cgltf/cgltf.h"
#include "hb_model_vert_yrsh.h"
#include "hb_model_frag_yrsh.h"

// 구현은 엔진(yr_gltf_importer.cpp)과 겹치지 않게 이 파일 안에만.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb_image.h>

#include <cmath>
#include <cstddef>
#include <utility>

namespace yr::hb {
    namespace {
        struct Vertex {
            vec3 position, normal;
            float u, v;
        };
        static_assert(sizeof(Vertex) == 32);

        /// 모델 → 머리 좌표. 고개가 돌아간 각과 한가운데는 두피의 좌우가 가장 잘 맞는 값, 크기는 두피가 HairGroom 의 기본 타원체에 맞는 값입니다(재 봄 2026-12-29).
        constexpr float YAW = -23.0f * 3.14159265f / 180.0f, SCALE = 3.05f;
        const vec3 CENTER(0.01f, 0.615f, 0.026f);
        /// 고개를 바로 돌리고, glTF 는 오른손·엔진은 왼손 좌표라 좌우를 뒤집음.
        class ToHead {
        public:
            vec3 direction(const vec3& m) const { return vec3(m.z * s - m.x * c, m.y, m.x * s + m.z * c); }
            vec3 point(const vec3& m) const { return (direction(m) - vec3(-CENTER.x, CENTER.y, CENTER.z)) * SCALE; }

        private:
            float c = std::cos(YAW), s = std::sin(YAW);
        };
    }

    bool HeadModel::load(const Array<uint8_t>& glb) {
        cgltf_options options = {};
        cgltf_data* data = nullptr;
        if (cgltf_parse(&options, glb.data(), glb.size(), &data) != cgltf_result_success) { LOGERROR("[hairboard] model: parse"); return false; }
        const cgltf_primitive* p = nullptr;
        const cgltf_accessor *position = nullptr, *normal = nullptr, *uv = nullptr;
        if (cgltf_load_buffers(&options, data, nullptr) == cgltf_result_success && cgltf_validate(data) == cgltf_result_success && data->meshes_count == 1 && data->meshes[0].primitives_count == 1) {
            p = &data->meshes[0].primitives[0];
            for (cgltf_size i = 0; i < p->attributes_count; ++i) {
                const cgltf_attribute& a = p->attributes[i];
                if (a.index != 0) { continue; }
                if (a.type == cgltf_attribute_type_position) { position = a.data; }
                else if (a.type == cgltf_attribute_type_normal) { normal = a.data; }
                else if (a.type == cgltf_attribute_type_texcoord) { uv = a.data; }
            }
        }
        const cgltf_texture* texture = p && p->material ? p->material->pbr_metallic_roughness.base_color_texture.texture : nullptr;
        const cgltf_buffer_view* image = texture && texture->image ? texture->image->buffer_view : nullptr;
        if (!position || !normal || !uv || !p->indices || !image) {
            LOGERROR("[hairboard] model: one mesh with positions, normals, uvs, indices and an embedded color image is needed");
            cgltf_free(data);
            return false;
        }
        const ToHead toHead;
        Array<Vertex> vertices;
        vertices.resize(position->count);
        points.resize(position->count);
        for (cgltf_size i = 0; i < position->count; ++i) {
            float a[3] = {}, n[3] = {}, t[2] = {};
            cgltf_accessor_read_float(position, i, a, 3);
            cgltf_accessor_read_float(normal, i, n, 3);
            cgltf_accessor_read_float(uv, i, t, 2);
            Vertex& v = vertices[i];
            v.position = toHead.point(vec3(a[0], a[1], a[2]));
            v.normal = toHead.direction(vec3(n[0], n[1], n[2]));
            v.u = t[0];
            v.v = t[1];
            points[i] = v.position;
        }
        indices.resize(p->indices->count);
        for (cgltf_size i = 0; i < p->indices->count; ++i) { indices[i] = uint32_t(cgltf_accessor_read_index(p->indices, i)); }
        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(static_cast<const stbi_uc*>(image->buffer->data) + image->offset, int(image->size), &width, &height, &channels, 4);
        cgltf_free(data);
        if (!pixels) { LOGERROR("[hairboard] model: color image"); return false; }

        TextureCreationOptions to;
        to.width = uint32_t(width);
        to.height = uint32_t(height);
        to.data = pixels;
        while ((uint32_t(width > height ? width : height) >> to.mipLevels) > 0) { ++to.mipLevels; }
        to.generateMips = true;
        color = Graphics::createTexture(to);
        stbi_image_free(pixels);
        MeshCreationOptions mo;
        mo.vertices = vertices.data();
        mo.vertexCount = uint32_t(vertices.size());
        mo.vertexStride = sizeof(Vertex);
        mo.indices = indices.data();
        mo.indexCount = uint32_t(indices.size());
        mo.indexSize = 4;
        mesh = Graphics::createMesh(mo);
        vertex = Graphics::createShaderModule({ hb_model_vert_yrsh, hb_model_vert_yrsh_size });
        fragment = Graphics::createShaderModule({ hb_model_frag_yrsh, hb_model_frag_yrsh_size });
        if (color && fragment) {
            const Texture* one[1] = { &color };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragment;
            so.textures = one;
            so.textureCount = 1;
            set = Graphics::createShaderResourceSet(so);
        }
        if (!mesh || !vertex || !set) { LOGERROR("[hairboard] model: gpu", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        return true;
    }

    bool HeadModel::fit(HairGroom* groom) const {
        // 뒤 → 앞. 귀 앞의 옆머리가 내려오고 이마는 조금 낮게.
        const float hairline[HairGroom::HAIRLINE_KNOTS] = { -0.46f, -0.38f, -0.27f, -0.12f, 0.02f, 0.10f, 0.50f, 0.58f };
        for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { groom->hairline[i] = hairline[i]; }
        return groom->setHeadMesh(points.data(), uint32_t(points.size()), indices.data(), uint32_t(indices.size()));
    }

    void HeadModel::body(const vec3& position, HairLimit* out) const {
        // 모델 좌표의 가운데, 반지름, y 축으로 돌아간 각(몸이 고개와 반대로 돌아가 있음). 정점에 맞춰 낸 값: 목, 어깨와 몸통, 등 뒤로 접힌 후드.
        const struct { vec3 center, radii; float yaw; } shapes[BODY_LIMITS] = {
            { vec3(0.029f, 0.306f, -0.018f), vec3(0.122f, 0.331f, 0.115f), 0.396f },
            { vec3(0.030f, -0.284f, -0.023f), vec3(0.537f, 0.435f, 0.250f), 0.354f },
            { vec3(0.023f, -0.025f, -0.154f), vec3(0.329f, 0.214f, 0.227f), -0.072f },
        };
        const ToHead toHead;
        for (uint32_t i = 0; i < BODY_LIMITS; ++i) {
            out[i].kind = HairLimit::Kind::KEEP_OUT;
            out[i].position = position + toHead.point(shapes[i].center);
            out[i].rotation = quat::rotationByUnit(vec3(0.0f, 1.0f, 0.0f), shapes[i].yaw + YAW);
            out[i].radii = shapes[i].radii * (i == 0 ? SCALE : SCALE * 1.08f);   // 옷 주름·후드 가장자리만큼 넉넉히
        }
    }

    void HeadModel::draw(RenderPass& pass, const HairView& v, const vec3& position, const quat& rotation) {
        const TargetLayout layout = pass.targetLayout();
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            const VertexAttribute attributes[3] = {
                { 0, offsetof(Vertex, position), 3, VertexType::F32, false },
                { 1, offsetof(Vertex, normal), 3, VertexType::F32, false },
                { 2, offsetof(Vertex, u), 2, VertexType::F32, false },
            };
            PipelineCreationOptions po;
            po.vertexAttributes = attributes;
            po.vertexAttributeCount = 3;
            po.vertexStride = sizeof(Vertex);
            po.vertexShader = &vertex;
            po.fragmentShader = &fragment;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = true;
            po.depthStencil.depthWrite = true;
            po.targets = layout;
            Made made;
            made.layout = layout;
            made.pipeline = Graphics::createPipeline(po);
            if (!made.pipeline) { LOGERROR("[hairboard] model: pipeline", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            pipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        if (!pipelines[at].pipeline) { return; }
        const ClipConvention clip = pass.clipConvention();
        const float flip = clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? -1.0f : 1.0f;
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        // hair_view.glsl 의 project 와 같은 식.
        const vec3 x = v.right * (1.0f / v.tanX) + v.forward * v.shiftX, y = (v.up * (1.0f / v.tanY) + v.forward * v.shiftY) * flip;
        const vec3 r0 = rotation.rotate(vec3(1.0f, 0.0f, 0.0f)), r1 = rotation.rotate(vec3(0.0f, 1.0f, 0.0f)), r2 = rotation.rotate(vec3(0.0f, 0.0f, 1.0f));
        const vec4 push[8] = {
            vec4(x, -x.dot(v.eye)), vec4(y, -y.dot(v.eye)), vec4(0.0f, 0.0f, 0.0f, v.nearPlane), vec4(v.forward, -v.forward.dot(v.eye)),
            vec4(r0.x, r1.x, r2.x, position.x), vec4(r0.y, r1.y, r2.y, position.y), vec4(r0.z, r1.z, r2.z, position.z),
            vec4(v.light, (srgb ? 1.0f : 0.0f) + (v.toon.enabled ? 2.0f : 0.0f)),
        };
        DrawItem item;
        item.pipeline = &pipelines[at].pipeline;
        item.sets[0] = &set;
        item.mesh = &mesh;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }
}
