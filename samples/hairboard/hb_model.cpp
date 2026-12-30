// 헤어 보드의 사람 모델(hb_model.h).
#include "hb_model.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../src/scene/yr_gltf_importer.h"
#include "hb_model_vert_yrsh.h"
#include "hb_model_skin_vert_yrsh.h"
#include "hb_model_frag_yrsh.h"

#include <cmath>
#include <utility>

namespace yr::hb {
    namespace {
        /// 모델(엔진 좌표, 앞이 -z) → 머리 좌표(앞이 +z). 고개가 돌아간 각과 한가운데는 두피의 좌우가 가장 잘 맞는 값, 크기는 두피가 HairGroom 의 기본 타원체에 맞는 값입니다(재 봄 2026-12-29).
        constexpr float PI = 3.14159265f, YAW = -2.3f * PI / 180.0f, SCALE = 3.0546f;
        const vec3 CENTER(0.0071f, 1.5659f, -0.0385f);
        quat toHead() { return quat::rotationByUnit(vec3(0.0f, 1.0f, 0.0f), YAW + PI); }
        vec3 pointToHead(const vec3& m) { return toHead().rotate(m - CENTER) * SCALE; }
    }

    bool HeadModel::load(const Array<uint8_t>& glb, bool inVertex) {
        vertexSkin = inVertex || !Skinning::supported();
        GltfImportResult r;
        GltfImporter importer(0);
        GltfImportOptions options;
        options.cpuCopy = true;
        const GltfImportOrder order = importer.importGltf(glb.clone(), options, [&r](GltfImportResult&& done) { r = std::move(done); });
        importer.wait(order);
        if (!order || !r.ok() || !r.model) { LOGERROR("[hairboard] model: import", unsigned(r.status), r.detail, r.error.cStr()); return false; }
        const MaterialTexture* texture = r.materials.empty() ? nullptr : r.materials[0].table->findTexture("baseColorTexture");
        const GltfImportedTexture* image = texture ? r.findTexture(StringView(texture->path.data(), texture->path.size())) : nullptr;
        if (r.meshes.size() != 1 || r.model->skinCount() != 1 || !image || !image->texture || !r.meshes[0].mesh->hasCpuCopy()) {
            LOGERROR("[hairboard] model: one skinned mesh with a color image is needed");
            return false;
        }
        // 메시 노드는 모델 원점에 그대로 있어야 함(관절 행렬을 바로 씀).
        for (uint32_t i = 0; i < r.model->nodeCount(); ++i) {
            for (uint32_t n = r.model->node(i).mesh == MODEL_FILE_NONE ? MODEL_FILE_NONE : i; n != MODEL_FILE_NONE; n = r.model->node(n).parent) {
                const ModelNode& node = r.model->node(n);
                const bool still = vec3(node.translation[0], node.translation[1], node.translation[2]) == vec3(0.0f, 0.0f, 0.0f) && node.rotation[3] > 0.99999f &&
                                   vec3(node.scale[0], node.scale[1], node.scale[2]) == vec3(1.0f, 1.0f, 1.0f);
                if (!still) { LOGERROR("[hairboard] model: the mesh node is moved"); return false; }
            }
        }
        if (!AnimRig::fromModel(*r.model, &rig)) { LOGERROR("[hairboard] model: rig"); return false; }
        const uint32_t bone = rig.find(NECK_BONE);
        if (bone == ANIM_FILE_NONE) { LOGERROR("[hairboard] model: no bone", NECK_BONE); return false; }
        player.setRig(&rig);
        neck = player.expose(bone, AnimAccess::READ_WRITE);
        const float* q = rig.restRotation().data();
        neckRest = quat(q[bone * 4], q[bone * 4 + 1], q[bone * 4 + 2], q[bone * 4 + 3]);
        neckParent = quat();
        for (uint32_t n = rig.parent(bone); n != ANIM_FILE_NONE; n = rig.parent(n)) { neckParent = quat(q[n * 4], q[n * 4 + 1], q[n * 4 + 2], q[n * 4 + 3]) * neckParent; }
        const float* at = player.modelMatrix(neck);
        pivot = pointToHead(vec3(at[3], at[7], at[11]));

        source = r.meshes[0].mesh;
        color = image->texture;
        const uint32_t joints = uint32_t(rig.skin(0).joints.size());
        if (vertexSkin) {
            if (joints > MAX_JOINTS || source->vertexStride() != SKIN_SOURCE_STRIDE) { LOGERROR("[hairboard] model: joints", joints, "stride", source->vertexStride()); return false; }
            UniformBufferCreationOptions uo;
            uo.size = MAX_JOINTS * 48;
            palette = Graphics::createUniformBuffer(uo);
            vertex = Graphics::createShaderModule({ hb_model_skin_vert_yrsh, hb_model_skin_vert_yrsh_size });
            const UniformBuffer* one[1] = { &palette };
            ShaderResourceSetCreationOptions so;
            so.shader = &vertex;
            so.set = 1;
            so.uniformBuffers = one;
            so.uniformBufferCount = 1;
            if (palette && vertex) { paletteSet = Graphics::createShaderResourceSet(so); }
            if (!paletteSet) { LOGERROR("[hairboard] model: palette", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        else { job = skinning.add(source->mesh(), source->vertexCount(), source->vertexStride(), source->indexCount(), source->indexSize(), joints); }
        if (!vertexSkin && job == Skinning::NONE) { LOGERROR("[hairboard] model: skinning", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        turn(quat());
        points.resize(source->vertexCount());
        for (uint32_t i = 0; i < source->vertexCount(); ++i) {
            const float* p = source->cpuPositions() + size_t(i) * 3;
            points[i] = pointToHead(vec3(p[0], p[1], p[2]));
        }
        indices.resize(source->indexCount());
        for (uint32_t i = 0; i < source->indexCount(); ++i) { indices[i] = source->cpuIndices()[i]; }

        SamplerCreationOptions sampling;
        sampler = Graphics::createSampler(sampling);
        if (!vertexSkin) { vertex = Graphics::createShaderModule({ hb_model_vert_yrsh, hb_model_vert_yrsh_size }); }
        fragment = Graphics::createShaderModule({ hb_model_frag_yrsh, hb_model_frag_yrsh_size });
        if (sampler && fragment) {
            const Texture* one[1] = { color.get() };
            const Sampler* samplers[1] = { &sampler };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragment;
            so.textures = one;
            so.textureCount = 1;
            so.samplers = samplers;
            so.samplerCount = 1;
            set = Graphics::createShaderResourceSet(so);
        }
        if (!vertex || !set) { LOGERROR("[hairboard] model: gpu", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        return true;
    }

    vec3 HeadModel::turn(const quat& rotation) {
        // 모델 좌표의 회전을 뼈의 부모 좌표로 옮겨 쉴 때 회전 앞에.
        const quat inModel = toHead().conjugate() * rotation * toHead();
        const quat local = (neckParent.conjugate() * inModel * neckParent * neckRest).normal();
        AnimJointValue value;
        for (uint32_t i = 0; i < 4; ++i) { value.rotation[i] = local.entry[i]; }
        player.write(neck, value, AnimPlayer::WRITE_ROTATION);
        player.build();
        const uint32_t joints = uint32_t(rig.skin(0).joints.size());
        if (!(vertexSkin ? palette.update(player.skinMatrices(0), 0, 0, joints * 48) : skinning.setPalette(job, player.skinMatrices(0), joints))) { YR_DEBUG_ALERT("HeadModel::turn: 관절 행렬"); }
        return pivot - rotation.rotate(pivot);
    }

    bool HeadModel::fit(HairGroom* groom) const {
        // 뒤 → 앞. 귀 앞의 옆머리가 내려오고 이마는 조금 낮게.
        const float hairline[HairGroom::HAIRLINE_KNOTS] = { -0.46f, -0.38f, -0.27f, -0.12f, 0.02f, 0.10f, 0.50f, 0.58f };
        for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { groom->hairline[i] = hairline[i]; }
        return groom->setHeadMesh(points.data(), uint32_t(points.size()), indices.data(), uint32_t(indices.size()));
    }

    void HeadModel::body(const vec3& position, HairLimit* out) const {
        // 모델 좌표의 가운데, 반지름, y 축으로 돌아간 각. 정점에 맞춰 낸 값: 목, 어깨와 몸통, 등 뒤로 접힌 후드.
        const struct { vec3 center, radii; float yaw; } shapes[BODY_LIMITS] = {
            { vec3(0.0093f, 1.2574f, 0.0093f), vec3(0.122f, 0.331f, 0.115f), 0.035f },
            { vec3(0.0085f, 0.6682f, 0.0143f), vec3(0.537f, 0.435f, 0.250f), -0.007f },
            { vec3(-0.0443f, 0.9269f, 0.1342f), vec3(0.329f, 0.214f, 0.227f), -0.433f },
        };
        for (uint32_t i = 0; i < BODY_LIMITS; ++i) {
            out[i].kind = HairLimit::Kind::KEEP_OUT;
            // 목의 살은 쇄골 바로 위부터 거의 다(0.8 ~ 0.98) 고개의 뼈를 따르므로 머리에 붙임 — 몸에 세워 두면 숙인 목 뒤로 튀어나와 뒷덜미의 머리를 가름.
            out[i].onHead = i == 0;
            out[i].position = pointToHead(shapes[i].center) + (out[i].onHead ? vec3(0.0f, 0.0f, 0.0f) : position);
            out[i].rotation = quat::rotationByUnit(vec3(0.0f, 1.0f, 0.0f), shapes[i].yaw + YAW);
            out[i].radii = shapes[i].radii * (i == 0 ? SCALE : SCALE * 1.08f);   // 옷 주름·후드 가장자리만큼 넉넉히
        }
    }

    void HeadModel::draw(RenderPass& pass, const HairView& v, const vec3& position) {
        const TargetLayout layout = pass.targetLayout();
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            // Skinning 의 출력 꼴. 뒤의 둘은 원본에만 있음.
            const VertexAttribute attributes[5] = {
                { 0, 0, 3, VertexType::F32, false },
                { 1, 12, 3, VertexType::F32, false },
                { 2, 24, 2, VertexType::F32, false },
                { 3, 48, 4, VertexType::U16, false },
                { 4, 56, 4, VertexType::U16, true },
            };
            PipelineCreationOptions po;
            po.vertexAttributes = attributes;
            po.vertexAttributeCount = vertexSkin ? 5 : 3;
            po.vertexStride = vertexSkin ? SKIN_SOURCE_STRIDE : SKIN_OUTPUT_STRIDE;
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
        const bool twoSided = clip == ClipConvention::Z_MINUS1 || clip == ClipConvention::Z_MINUS1_Y_FLIPPED;   // 깊이가 -w ~ w
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        // hair_view.glsl 의 project 와 같은 식.
        const vec3 x = v.right * (1.0f / v.tanX) + v.forward * v.shiftX, y = (v.up * (1.0f / v.tanY) + v.forward * v.shiftY) * flip;
        const quat rotation = toHead();
        const vec3 r0 = rotation.rotate(vec3(SCALE, 0.0f, 0.0f)), r1 = rotation.rotate(vec3(0.0f, SCALE, 0.0f)), r2 = rotation.rotate(vec3(0.0f, 0.0f, SCALE));
        const vec3 to = position + pointToHead(vec3(0.0f, 0.0f, 0.0f));
        const vec4 push[8] = {
            vec4(x, -x.dot(v.eye)), vec4(y, -y.dot(v.eye)),
            twoSided ? vec4(-v.forward, 2.0f * v.nearPlane + v.forward.dot(v.eye)) : vec4(0.0f, 0.0f, 0.0f, v.nearPlane), vec4(v.forward, -v.forward.dot(v.eye)),
            vec4(r0.x, r1.x, r2.x, to.x), vec4(r0.y, r1.y, r2.y, to.y), vec4(r0.z, r1.z, r2.z, to.z),
            vec4(v.light, (srgb ? 1.0f : 0.0f) + (v.toon.enabled ? 2.0f : 0.0f)),
        };
        DrawItem item;
        item.pipeline = &pipelines[at].pipeline;
        item.sets[0] = &set;
        if (vertexSkin) { item.sets[1] = &paletteSet; }
        item.mesh = vertexSkin ? &source->mesh() : &skinning.output(job);
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }
}
