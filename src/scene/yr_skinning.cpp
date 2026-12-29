// 스키닝(spec-58 AN4) — yr_skinning.h 머리말.
#include "yr_skinning.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/skin_comp_yrsh.h"

#include <cstring>

namespace yr {
    Skinning::Skinning() : ComputeGraph(nullptr) {
        setRecorder(this);
        setDebugName("skinning");
    }

    Skinning::~Skinning() = default;

    bool Skinning::supported() { return Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_BUFFER); }

    bool Skinning::createPipeline() {
        if (pipeline) { return true; }
        if (pipelineTried) { return false; }
        pipelineTried = true;
        ShaderModuleCreationOptions o{ skin_comp_yrsh, skin_comp_yrsh_size };
        ShaderModule m = Graphics::createShaderModule(o);
        if (!m) { LOGWARN("Skinning: 셰이더를 만들지 못함", uint32_t(Graphics::lastResult())); return false; }
        ComputePipelineCreationOptions cp;
        cp.computeShader = &m;
        ComputePipeline p = Graphics::createComputePipeline(cp);
        if (!p) { LOGWARN("Skinning: 파이프라인을 만들지 못함", uint32_t(Graphics::lastResult())); return false; }
        shader = std::move(m);
        pipeline = std::move(p);
        return true;
    }

    uint32_t Skinning::add(const Mesh& source, uint32_t vertexCount, uint32_t vertexStride, uint32_t indexCount, uint32_t indexSize, uint32_t jointCount) {
        if (!supported()) { LOGWARN("Skinning: 이 백엔드에는 컴퓨트 스키닝이 없음"); return NONE; }
        if (!source || vertexCount == 0 || vertexStride != SKIN_SOURCE_STRIDE || jointCount == 0 || (indexCount && indexSize != 2 && indexSize != 4)) {
            LOGWARN("Skinning: 원본 꼴이 맞지 않음(보폭 64 의 스킨 원본, 관절 1 개 이상)", vertexStride, jointCount);
            return NONE;
        }
        if (!createPipeline()) { return NONE; }
        Job j;
        j.source = source;
        StorageBuffer sourceView = Graphics::meshStorage(source);
        if (!sourceView) { LOGWARN("Skinning: 원본이 gpuWritable 메시가 아님"); return NONE; }
        MeshCreationOptions mo;
        mo.vertexCount = vertexCount;
        mo.vertexStride = SKIN_OUTPUT_STRIDE;
        mo.indexCount = indexCount;
        mo.indexSize = indexSize;
        mo.fixed = true;
        mo.gpuWritable = true;
        mo.positionOffset = 0;
        mo.positionFormat = MeshPositionFormat::FLOAT3;
        j.output = Graphics::createMesh(mo);
        if (!j.output) { LOGWARN("Skinning: 출력 메시를 만들지 못함", uint32_t(Graphics::lastResult()), uint32_t(Graphics::lastReason())); return NONE; }
        StorageBuffer outputView = Graphics::meshStorage(j.output);
        Array<float> identity(size_t(jointCount) * 12, 0.0f);
        for (uint32_t i = 0; i < jointCount; ++i) { identity[size_t(i) * 12] = identity[size_t(i) * 12 + 5] = identity[size_t(i) * 12 + 10] = 1.0f; }
        StorageBufferCreationOptions po;
        po.size = jointCount * 48;
        po.fixed = false;
        po.initialData = identity.data();
        j.palette = Graphics::createStorageBuffer(po);
        if (!outputView || !j.palette) { LOGWARN("Skinning: 저장 버퍼를 만들지 못함", uint32_t(Graphics::lastResult()), uint32_t(Graphics::lastReason())); return NONE; }

        ShaderResourceSetCreationOptions s;
        const StorageBuffer* one[1] = { &sourceView };
        s.shader = &shader;
        s.storageBuffers = one;
        s.storageBufferCount = 1;
        s.set = 0;
        j.sourceSet = Graphics::createShaderResourceSet(s);
        one[0] = &outputView;
        s.set = 1;
        j.outputSet = j.sourceSet ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
        one[0] = &j.palette;
        s.set = 2;
        j.paletteSet = j.outputSet ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
        if (!j.paletteSet) { LOGWARN("Skinning: 세트를 만들지 못함", uint32_t(Graphics::lastResult()), uint32_t(Graphics::lastReason())); return NONE; }

        j.vertexCount = vertexCount;
        j.sourceWords = SKIN_SOURCE_STRIDE / 4;
        j.indexWords = (indexCount * indexSize + 3) / 4;
        j.sourceIndexWord = (vertexCount * SKIN_SOURCE_STRIDE) / 4;   // 두 보폭 모두 4 의 배수라 인덱스 시작이 단어 경계
        j.outputIndexWord = (vertexCount * SKIN_OUTPUT_STRIDE) / 4;
        j.jointCount = jointCount;
        j.used = true;
        uint32_t id = 0;
        if (!freeJobs.empty()) {
            id = freeJobs.back();
            freeJobs.popBack();
            jobs[id] = std::move(j);
        }
        else {
            id = uint32_t(jobs.size());
            jobs.pushBack(std::move(j));
        }
        ++live;
        return id;
    }

    const Mesh& Skinning::output(uint32_t job) const noexcept {
        static const Mesh EMPTY;
        return job < jobs.size() && jobs[job].used ? jobs[job].output : EMPTY;
    }

    bool Skinning::setPalette(uint32_t job, const float* matrices, uint32_t count) {
        if (job >= jobs.size() || !jobs[job].used || count != jobs[job].jointCount || !matrices) { return false; }
        return jobs[job].palette.update(matrices);
    }

    void Skinning::remove(uint32_t job) {
        if (job >= jobs.size() || !jobs[job].used) { return; }
        jobs[job] = Job();
        freeJobs.pushBack(job);
        --live;
    }

    void Skinning::record(ComputePass& pass) {
        if (!live) { return; }
        const uint32_t restored = detail::deviceRestoreCount();
        if (restores != restored) {   // 디바이스를 되살림(spec-62): 출력이 0 이라 인덱스도 다시
            restores = restored;
            for (Job& j : jobs) { j.indicesCopied = false; }
        }
        pass.bindPipeline(pipeline);
        for (Job& j : jobs) {
            if (!j.used || detail::isLostObject(j.source.get())) { continue; }   // 원본을 주인이 아직 다시 채우지 않음 → 채운 뒤에
            const uint32_t copyWords = j.indicesCopied ? 0 : j.indexWords;
            const uint32_t push[8] = { j.vertexCount, j.sourceWords, copyWords, j.sourceIndexWord, j.outputIndexWord, j.jointCount, 0, 0 };
            pass.bindSet(0, j.sourceSet);
            pass.bindSet(1, j.outputSet);
            pass.bindSet(2, j.paletteSet);
            pass.push(push, sizeof(push));
            const uint32_t n = j.vertexCount > copyWords ? j.vertexCount : copyWords;
            pass.dispatch((n + 63) / 64);
            j.indicesCopied = true;
        }
    }
}
