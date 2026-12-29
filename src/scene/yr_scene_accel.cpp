// SceneAccelBuilder(씬 가속 구조). 선언은 yr_scene.h.
#include "yr_scene.h"
#include "yr_material.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_algorithm.h"

#include <cmath>
#include <cstring>

namespace yr {

    // ================================================================ SceneAccelBuilder

    SceneAccelBuilder::SceneAccelBuilder() : ComputeGraph(this) { setDebugName("accel_build"); }   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)

    SceneAccelBuilder::~SceneAccelBuilder() {
        // 선행 연결은 ExecGraph 소멸자가 끊습니다. 씬 쪽 포인터만 비웁니다.
        if (scene && scene->accel == this) { scene->accel = nullptr; }
    }

    bool SceneAccelBuilder::setScene(Scene3DBase* scene_) {
        if (scene_ == scene) { return true; }
        if (scene_ && scene_->accel) { YR_DEBUG_ALERT("SceneAccelBuilder::setScene: 그 씬에 이미 다른 빌더가 있음"); return false; }
        if (scene) {
            scene->accel = nullptr;
            setPredecessor(0, nullptr);
        }
        scene = scene_;
        if (scene) {
            scene->accel = this;
            setPredecessor(0, static_cast<ExecGraph*>(scene));
        }
        return true;
    }

    uint64_t SceneAccelBuilder::memorySize() const {
        uint64_t n = tlas ? tlas.memorySize() : 0;
        for (const auto& kv : bottoms) {
            if (kv.second->blas) { n += kv.second->blas.memorySize(); }
        }
        return n;
    }

    size_t SceneAccelBuilder::BottomKeyHash::operator()(const BottomKey& k) const noexcept {
        uint64_t h = reinterpret_cast<uintptr_t>(k.mesh);
        h ^= (uint64_t(k.first) << 32 | k.count) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }

    void SceneAccelBuilder::gather() {
        if (!Graphics::supports(GfxFeature::RAY_QUERY)) { return; }
        for (auto& kv : bottoms) { kv.second->used = false; }
        deformingBottoms.clear();
        instances.clear();
        instanceBlas.clear();
        instanceFirst.clear();
        instanceMesh.clear();
        for (uint32_t k = 0; k < SCENE_MOTION_COUNT; ++k) {
            const Scene3DBase::Block& b = scene->blocks[k];
            const uint32_t base = scene->instanceRecordBase(static_cast<SceneMotion>(k));
            for (uint32_t i = 0; i < static_cast<uint32_t>(b.items.size()); ++i) {
                const SceneGeometry& g = b.items[i]->getGeometry();
                if (g.kind != SceneGeometryKind::TRIANGLES || !g.mesh || g.instances || g.count == 0) { continue; }
                const BottomKey key{ g.mesh.get(), g.first, g.count };
                UniquePtr<Bottom>* found = bottoms.find(key);
                if (!found) {
                    auto owned = makeUnique<Bottom>();
                    Bottom& e = *owned;
                    e.mesh = g.mesh;
                    e.deforming = g.deforming;
                    BottomLevelCreationOptions bo;
                    bo.first = g.first;
                    bo.count = g.count;
                    bo.allowUpdate = g.deforming;
                    e.blas = Graphics::createBottomLevel(g.mesh, bo);
                    if (e.blas) { if (!e.deforming) { fresh.pushBack(e.blas); } }   // 모양이 바뀌는 것은 refit 이 처음 빌드도 함
                    // 갱신 가능 메시(UNSUPPORTED)는 머리말 "광선"대로 조용히 뺌
                    else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && Graphics::lastResult() != GfxResult::UNSUPPORTED && !alerted) {
                        YR_DEBUG_ALERT("SceneAccelBuilder: BLAS 를 만들지 못함(그 메시는 넣지 않음)", static_cast<uint32_t>(Graphics::lastResult()));
                        alerted = true;
                    }
                    found = bottoms.tryEmplace(key, std::move(owned)).first;
                }
                Bottom& bottom = **found;
                if (bottom.deforming && !bottom.used && bottom.blas) { deformingBottoms.pushBack(&bottom); }   // 같은 BLAS 의 인스턴스가 여럿이어도 한 번
                bottom.used = true;
                if (!bottom.blas) { continue; }
                AccelerationInstance a;
                std::memcpy(a.transform, b.records[i].world, sizeof(a.transform));
                a.customIndex = base + i;
                const Material* material = b.items[i]->getMaterial();   // 머리말 "광선" — 반투명은 그림자 광선에 가리지 않음
                a.mask = material && material->isTranslucent() ? SCENE_RAY_MASK_TRANSLUCENT : SCENE_RAY_MASK_OPAQUE;
                a.bottomLevel = &bottom.blas;
                instances.pushBack(a);
                instanceBlas.pushBack(bottom.blas.get());
                if (geometryAccess == SceneGeometryAccess::POOL) {
                    instanceFirst.pushBack(g.first);
                    instanceMesh.pushBack(&bottom.mesh);
                }
            }
        }
        // 이번에 쓰지 않은 BLAS 는 놓습니다(지난 TLAS 가 쥔 참조는 그 제출이 끝난 뒤 풀림).
        for (auto it = bottoms.begin(); it != bottoms.end();) {
            if (it->second->used) { ++it; }
            else { it = bottoms.erase(it); }
        }

        // 기하 풀(SceneGeometryAccess::POOL): 인스턴스가 쓰는 메시(처음 나온 차례)가 지난 풀과 다르면 풀을 새로 만들어 통째로 복사하고,
        // 표(인스턴스 칸 번호 자리)를 다시 짜서 바뀌었으면 올립니다.
        if (geometryAccess == SceneGeometryAccess::POOL) {
            Array<const detail::GfxObject*> meshes;
            Array<uint32_t> meshOf(instances.size());
            Array<const Mesh*> handles;
            for (size_t k = 0; k < instances.size(); ++k) {
                const detail::GfxObject* m = instanceMesh[k]->get();
                const auto found = yr::find(meshes.begin(), meshes.end(), m);
                meshOf[k] = static_cast<uint32_t>(found - meshes.begin());
                if (found == meshes.end()) {
                    meshes.pushBack(m);
                    handles.pushBack(instanceMesh[k]);
                }
            }
            bool samePool = meshes.size() == poolMeshes.size() && pool;
            for (size_t k = 0; samePool && k < meshes.size(); ++k) { samePool = poolMeshes[k].mesh.get() == meshes[k]; }
            if (!samePool && !meshes.empty()) {
                Array<PoolMesh> next;
                uint64_t total = 0;
                for (const Mesh* handle : handles) {
                    PoolMesh p;
                    p.mesh = *handle;
                    p.layout = handle->byteLayout();
                    p.offset = static_cast<uint32_t>(total);
                    total = (total + p.layout.size + 15) & ~uint64_t(15);
                    next.pushBack(p);
                }
                StorageBuffer madePool;
                if (total > 0 && total <= UINT32_MAX) {
                    StorageBufferCreationOptions o;
                    o.size = static_cast<uint32_t>(total);
                    madePool = Graphics::createStorageBuffer(o);
                }
                if (madePool) {
                    pool = madePool;
                    poolMeshes.swap(next);
                    poolBytes = total;
                    poolDirty = true;
                }
                else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !poolAlerted) {
                    YR_DEBUG_ALERT("SceneAccelBuilder: 기하 풀을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()), total);
                    poolAlerted = true;
                }
            }
            uint32_t need = 0;
            for (const AccelerationInstance& a : instances) { need = yr::max(need, a.customIndex + 1); }
            Array<uint32_t> words(size_t(yr::max(need, 1u)) * 8, 0u);
            const bool poolMatches = poolMeshes.size() == meshes.size();
            for (size_t k = 0; poolMatches && k < instances.size(); ++k) {
                const PoolMesh& p = poolMeshes[meshOf[k]];
                const MeshByteLayout& l = p.layout;
                uint32_t* e = &words[size_t(instances[k].customIndex) * 8];
                if (l.vertexStride == 0 || (l.vertexStride & 3u) || (l.positionOffset & 3u)) { continue; }   // 머리말: 4 의 배수만
                e[0] = p.offset;
                e[1] = l.vertexStride;
                e[2] = l.positionOffset;
                e[3] = static_cast<uint32_t>(l.positionFormat);
                e[4] = p.offset + l.indexOffset;
                e[5] = l.indexSize;
                e[6] = instanceFirst[k];
                e[7] = 1;
            }
            if (words != tableWords || !table) {
                const uint64_t bytes = words.size() * 4;
                if (!table || bytes > tableBytes) {
                    StorageBufferCreationOptions o;
                    o.size = static_cast<uint32_t>(yr::max<uint64_t>(bytes, tableBytes * 2));
                    o.fixed = false;
                    StorageBuffer made = Graphics::createStorageBuffer(o);
                    if (made) {
                        table = made;
                        tableBytes = o.size;
                    }
                    else if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !poolAlerted) {
                        YR_DEBUG_ALERT("SceneAccelBuilder: 기하 표를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                        poolAlerted = true;
                    }
                }
                if (table && table.update(words.data(), 0, 0, static_cast<uint32_t>(bytes))) { tableWords.swap(words); }
            }
        }
        instanceFirst.clear();
        instanceMesh.clear();
        const uint32_t count = static_cast<uint32_t>(instances.size());
        bool same = tlas && count == lastInstances.size();
        for (uint32_t i = 0; same && i < count; ++i) {
            const AccelerationInstance& a = instances[i];
            const AccelerationInstance& o = lastInstances[i];
            same = instanceBlas[i] == lastBlas[i] && a.customIndex == o.customIndex && a.mask == o.mask
                && std::memcmp(a.transform, o.transform, sizeof(a.transform)) == 0;
        }
        if (same) { return; }
        if (!tlas || count > tlas.capacity()) {
            const uint32_t cap = yr::max(count, tlas ? tlas.capacity() * 2 : 16u);
            AccelerationStructure t = Graphics::createTopLevel(cap);
            if (!t) {   // 지난 TLAS 그대로, 다음 씬 갱신에서 다시
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST && !alerted) {
                    YR_DEBUG_ALERT("SceneAccelBuilder: TLAS 를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                    alerted = true;
                }
                return;
            }
            tlas = t;
        }
        if (!tlas.update(instances.data(), count)) {
            YR_DEBUG_ALERT("SceneAccelBuilder: TLAS 인스턴스를 바꾸지 못함(사용자 번호가 24비트를 넘음)", count);
            return;
        }
        lastInstances.swap(instances);
        lastBlas.swap(instanceBlas);
    }

    void SceneAccelBuilder::setGeometryAccess(SceneGeometryAccess access) {
        if (static_cast<uint32_t>(access) > static_cast<uint32_t>(SceneGeometryAccess::POOL)) {
            YR_DEBUG_ALERT("SceneAccelBuilder::setGeometryAccess: 열거형 밖", static_cast<uint32_t>(access));
            return;
        }
        geometryAccess = access;
        if (access == SceneGeometryAccess::NONE) {
            pool = table = StorageBuffer();
            poolMeshes.clear();
            tableWords.clear();
            poolBytes = tableBytes = 0;
            poolDirty = false;
        }
    }

    void SceneAccelBuilder::record(ComputePass& pass) {
        const uint32_t restored = detail::deviceRestoreCount(), refilled = detail::lostRefillCount();
        const bool rebuild = refills != refilled;
        if (restores != restored || rebuild) {   // 디바이스를 되살림(spec-62): 풀이 0 이라 통째로 다시. 메시가 늦게 채워지면 그것에서 만든 스키닝 출력도 바뀜
            restores = restored;
            refills = refilled;
            for (PoolMesh& p : poolMeshes) { p.dirty = true; }
            poolDirty = !poolMeshes.empty();
        }
        if (poolDirty && pool) {   // 기하 풀(머리말): 메시마다 버퍼 한 벌을 그 자리로
            poolDirty = false;
            for (PoolMesh& p : poolMeshes) {
                if (!p.dirty) { continue; }
                if (detail::isLostObject(p.mesh.get())) { poolDirty = true; continue; }   // 주인이 아직 다시 채우지 않음 → 채운 뒤에
                pass.copyMesh(p.mesh, pool, p.offset);
                p.dirty = false;
            }
        }
        if (!tlas) { return; }
        for (const AccelerationStructure& b : fresh) { pass.build(b); }
        // 모양이 바뀌는 BLAS(스키닝 출력, spec-58 AN4): 앞 노드(Skinning)가 쓴 메시로 refit, 간격마다 처음부터
        // 스키닝 원본이 되살린 뒤 늦게 채워지면 출력의 인덱스도 그때 바뀜 → refit 이 아니라 처음부터
        for (Bottom* d : deformingBottoms) { pass.refit(d->blas, ++d->refits % SCENE_DEFORM_REBUILD_FRAMES == 0 || rebuild); }
        if (!fresh.empty() || !deformingBottoms.empty()) { pass.memoryBarrier(); }   // BLAS 쓰기 → TLAS 빌드의 읽기
        fresh.clear();
        deformingBottoms.clear();
        pass.build(tlas);
    }
}
