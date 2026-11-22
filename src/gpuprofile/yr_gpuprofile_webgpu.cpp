#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <webgpu/webgpu.h>

// 측정 모듈의 WebGPU 쪽(spec-29 GT ②c — 웹은 앱에 정적 연결이라 wgpu 를 바로 부름). 시각은 패스 앞뒤(기술자의 timestampWrites)에만
// 찍을 수 있어(사양에 인코더 writeTimestamp 없음) 노드의 렌더·컴퓨트 패스 하나를 잼, 구간은 못 잼(GPU_PROFILE_SCOPE_IN_PASS).
// 자리: 칸마다 질의 모음 하나(노드마다 앞뒤 2 — MAX_NODES × 2), 노드 뒤 자국에서 같은 인코더에 결과를 옮김 판(256 바이트 정렬 —
// resolveQuerySet 의 대상 오프셋 규칙)에 옮기고 그 칸의 읽기 버퍼로 복사. 칸을 마치면 읽기 버퍼를 맵(비동기) → 맵이 끝난 칸만 읽음.
// 칸을 다시 쓸 때(첫 노드) 맵을 풂(기다리던 맵이면 취소). 통계 질의는 없음(PIPELINE_STATISTICS).
// 디버그 이름(③c): 객체 종류마다 wgpu*SetLabel, 패스 표시는 명령 인코더의 push/popDebugGroup(패스 밖 — 노드를 감쌈).

namespace yr::gpuprofile {
    namespace {
        constexpr uint32_t PER_SLOT = MAX_NODES * 2;          // 칸 하나의 질의 수
        constexpr uint64_t RESOLVE_STRIDE = 256;              // resolveQuerySet 대상 오프셋 정렬
        constexpr uint64_t READ_BYTES = uint64_t(PER_SLOT) * 8;

        enum class MapState : uint32_t { IDLE, PENDING, MAPPED };

        struct Gpu {
            WGPUDevice device = nullptr;
            WGPUQuerySet sets[RING] = {};
            WGPUBuffer resolve = nullptr;                       // 노드 칸 번호 × 256(노드 뒤 자국마다 옮기고 바로 복사 — 칸끼리 같이 씀)
            WGPUBuffer read[RING] = {};                         // 칸마다 MapRead
            MapState state[RING] = {};
            uint32_t generation[RING] = {};                     // 맵 콜백이 지난 맵의 것이면 버림
            bool used[RING] = {};                               // 이 칸에 옮긴 노드가 있음
            bool started[RING] = {};
            const uint64_t* mapped[RING] = {};
        };
        Gpu* gpu = nullptr;

        void destroy() {
            if(!gpu) return;
            for(uint32_t s = 0; s < RING; ++s) {
                if(gpu->read[s]) {
                    if(gpu->state[s] != MapState::IDLE) wgpuBufferUnmap(gpu->read[s]);
                    wgpuBufferRelease(gpu->read[s]);
                }
                if(gpu->sets[s]) wgpuQuerySetRelease(gpu->sets[s]);
            }
            if(gpu->resolve) wgpuBufferRelease(gpu->resolve);
            delete gpu;
            gpu = nullptr;
        }

        WGPUBuffer makeBuffer(WGPUBufferUsage usage, uint64_t size) {
            WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
            d.usage = usage;
            d.size = size;
            return wgpuDeviceCreateBuffer(gpu->device, &d);
        }

        bool create(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason) {
            destroy();
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);   // WebGPU 사양에 파이프라인 통계 질의가 없음
            WGPUDevice device = static_cast<WGPUDevice>(host.webgpuDevice);
            if(!device) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            if(!wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery)) {   // 엔진이 어댑터에 있으면 장치에 켬
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            gpu = new Gpu();
            gpu->device = device;
            for(uint32_t s = 0; s < RING; ++s) {
                WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
                qd.type = WGPUQueryType_Timestamp;
                qd.count = PER_SLOT;
                gpu->sets[s] = wgpuDeviceCreateQuerySet(device, &qd);
                gpu->read[s] = makeBuffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, READ_BYTES);
            }
            gpu->resolve = makeBuffer(WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, uint64_t(MAX_NODES) * RESOLVE_STRIDE);
            for(uint32_t s = 0; s < RING; ++s) {
                if(!gpu->sets[s] || !gpu->read[s] || !gpu->resolve) {
                    destroy();
                    *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                    return false;
                }
            }
            *reason = 0;
            return true;
        }

        void onMapped(WGPUMapAsyncStatus status, WGPUStringView, void* slot, void* generation) {
            const uint32_t s = uint32_t(reinterpret_cast<uintptr_t>(slot));
            if(!gpu || s >= RING || gpu->generation[s] != uint32_t(reinterpret_cast<uintptr_t>(generation))) return;   // 지난 맵
            if(status != WGPUMapAsyncStatus_Success) {
                gpu->state[s] = MapState::IDLE;
                return;
            }
            gpu->mapped[s] = static_cast<const uint64_t*>(wgpuBufferGetConstMappedRange(gpu->read[s], 0, size_t(READ_BYTES)));
            gpu->state[s] = gpu->mapped[s] ? MapState::MAPPED : MapState::IDLE;
        }

        /// 칸의 첫 노드: 지난 바퀴의 맵을 풂(기다리던 맵이면 취소 — 콜백은 세대가 달라 버림). 패스 밖·인코더 기록 전.
        void reset(void*, uint32_t node) {
            const uint32_t s = node / MAX_NODES;
            if(gpu->started[s]) return;
            gpu->started[s] = true;
            gpu->used[s] = false;
            ++gpu->generation[s];
            if(gpu->state[s] != MapState::IDLE) wgpuBufferUnmap(gpu->read[s]);
            gpu->state[s] = MapState::IDLE;
            gpu->mapped[s] = nullptr;
        }

        /// 노드 앞 자국(패스를 열기 전): 패스 기술자의 timestampWrites 를 채움(앞뒤 둘 다 — 뒤 자국은 패스가 닫힐 때 GPU 가 씀).
        void write(void* cmd, uint32_t query, bool end) {
            if(end) return;
            const uint32_t node = query / QUERIES_PER_NODE;
            const uint32_t s = node / MAX_NODES, local = node % MAX_NODES;
            auto* tw = static_cast<WGPUPassTimestampWrites*>(static_cast<GpuProfileWebGpuPass*>(cmd)->timestampWrites);
            tw->querySet = gpu->sets[s];
            tw->beginningOfPassWriteIndex = local * 2;
            tw->endOfPassWriteIndex = local * 2 + 1;
        }

        /// 노드 뒤 자국 다음(패스를 닫은 뒤): 두 값을 옮김 판으로, 그 칸의 읽기 버퍼로 복사.
        void nodeDone(void* cmd, uint32_t node) {
            const uint32_t s = node / MAX_NODES, local = node % MAX_NODES;
            WGPUCommandEncoder e = static_cast<WGPUCommandEncoder>(static_cast<GpuProfileWebGpuPass*>(cmd)->encoder);
            wgpuCommandEncoderResolveQuerySet(e, gpu->sets[s], local * 2, 2, gpu->resolve, uint64_t(local) * RESOLVE_STRIDE);
            wgpuCommandEncoderCopyBufferToBuffer(e, gpu->resolve, uint64_t(local) * RESOLVE_STRIDE, gpu->read[s], uint64_t(local) * 16, 16);
            gpu->used[s] = true;
        }

        void statsBegin(void*, uint32_t, GpuProfileKind) {}
        void statsEnd(void*, uint32_t, GpuProfileKind) {}

        /// 칸을 마침(노드는 모두 제출됨): 읽기 버퍼 맵을 걺.
        void slotDone(uint32_t s) {
            gpu->started[s] = false;
            if(!gpu->used[s] || gpu->state[s] != MapState::IDLE) return;
            gpu->state[s] = MapState::PENDING;
            WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
            cb.mode = WGPUCallbackMode_AllowSpontaneous;
            cb.callback = onMapped;
            cb.userdata1 = reinterpret_cast<void*>(uintptr_t(s));
            cb.userdata2 = reinterpret_cast<void*>(uintptr_t(gpu->generation[s]));
            wgpuBufferMapAsync(gpu->read[s], WGPUMapMode_Read, 0, size_t(READ_BYTES), cb);
        }

        bool readMs(uint32_t first, float* ms) {
            if(first % QUERIES_PER_NODE != 0) return false;   // 노드 앞뒤만(구간은 없음)
            const uint32_t node = first / QUERIES_PER_NODE;
            const uint32_t s = node / MAX_NODES, local = node % MAX_NODES;
            if(gpu->state[s] != MapState::MAPPED || !gpu->mapped[s]) return false;
            const uint64_t a = gpu->mapped[s][local * 2], b = gpu->mapped[s][local * 2 + 1];
            if(b < a) return false;
            *ms = float(double(b - a) / 1.0e6);   // 사양: ns
            return true;
        }

        bool readStats(uint32_t, uint64_t[STAT_COUNT]) { return false; }
        bool statsFor(GpuProfileKind) { return false; }

        WGPUCommandEncoder encoderOf(void* cmd) {
            return cmd ? static_cast<WGPUCommandEncoder>(static_cast<GpuProfileWebGpuPass*>(cmd)->encoder) : nullptr;
        }
        void labelBegin(void* cmd, const char* name) {
            if(WGPUCommandEncoder e = encoderOf(cmd)) wgpuCommandEncoderPushDebugGroup(e, WGPUStringView{ name, WGPU_STRLEN });
        }
        void labelEnd(void* cmd) {
            if(WGPUCommandEncoder e = encoderOf(cmd)) wgpuCommandEncoderPopDebugGroup(e);
        }
        /// handle 은 그 종류의 WGPU 객체(엔진이 종류를 맞춰 넘김 — 렌더·컴퓨트 파이프라인은 따로).
        void objectName(GpuDebugObjectType type, uint64_t handle, const char* name) {
            void* h = reinterpret_cast<void*>(uintptr_t(handle));
            const WGPUStringView v{ name, WGPU_STRLEN };
            switch(type) {
                case GpuDebugObjectType::TEXTURE: wgpuTextureSetLabel(static_cast<WGPUTexture>(h), v); break;
                case GpuDebugObjectType::TEXTURE_VIEW: wgpuTextureViewSetLabel(static_cast<WGPUTextureView>(h), v); break;
                case GpuDebugObjectType::BUFFER: wgpuBufferSetLabel(static_cast<WGPUBuffer>(h), v); break;
                case GpuDebugObjectType::SAMPLER: wgpuSamplerSetLabel(static_cast<WGPUSampler>(h), v); break;
                case GpuDebugObjectType::SHADER: wgpuShaderModuleSetLabel(static_cast<WGPUShaderModule>(h), v); break;
                case GpuDebugObjectType::PIPELINE: wgpuRenderPipelineSetLabel(static_cast<WGPURenderPipeline>(h), v); break;
                case GpuDebugObjectType::COMPUTE_PIPELINE: wgpuComputePipelineSetLabel(static_cast<WGPUComputePipeline>(h), v); break;
                case GpuDebugObjectType::SET: wgpuBindGroupSetLabel(static_cast<WGPUBindGroup>(h), v); break;
                default: break;   // 렌더 패스·프레임버퍼·가속 구조·렌더버퍼는 WebGPU 객체가 없음
            }
        }
        uint32_t namesReason() { return 0; }
    }

    extern const Backend WEBGPU_BACKEND;
    const Backend WEBGPU_BACKEND = { "webgpu", create, destroy, reset, write, statsBegin, statsEnd, nodeDone, slotDone, readMs, readStats, statsFor, false,
                                     uint32_t(GfxReason::GPU_PROFILE_SCOPE_IN_PASS),
                                     labelBegin, labelEnd, objectName, namesReason };
}
