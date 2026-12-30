#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_log.h"
#include "../../core/yr_frame_stats.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../../core/yr_published.h"
#include "../../core/yr_record_pool.h"
#include "../../platform/yr_gui_internal.h"
#include "../../shaders/yr_shader_blob.h"

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d12.h>
#include <dxgi1_6.h>

// D3D12MA(Vulkan 의 VMA 자리). 구현부는 externals 의 정적 라이브러리(yr::d3d12ma)입니다.
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#elif defined(__clang__)
#   pragma clang diagnostic push
#   pragma clang diagnostic ignored "-Weverything"
#endif
#include "../../../externals/d3d12ma/D3D12MemAlloc.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__)
#   pragma clang diagnostic pop
#endif
#include "yr_gfx_d3d12.h"   // 저수준 접근(GfxLowLevel)
#include "../yr_gfx_node_data.h"
#include "../yr_gfx_recipe.h"
// 셰이더 resolve 빌트인(spec-04q G9b, src/shaders/gfx)
#include "gfx/msaa_resolve_vert_yrsh.h"
#include "gfx/msaa_resolve_color_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_nearest_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_sample0_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_farthest_frag_yrsh.h"
#include "gfx/mipgen_frag_yrsh.h"

#include <cmath>
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <iterator>
#include "../../core/yr_unique_ptr.h"
#include <mutex>
#include "../../core/yr_array.h"
#include "../../core/yr_algorithm.h"
#include "../../core/yr_pair.h"
#include "../../core/yr_string.h"
#include "../../core/yr_texture_table_slots.h"

namespace yr {
    const char* backendName() noexcept { return "d3d12"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::DXIL)); }

    namespace {
        /// COM 객체를 놓고 nullptr 로 둡니다.
        template<class T> void release(T*& p) {
            if(p) { p->Release(); p = nullptr; }
        }

        // ---- 큐 제출 번호 (spec-04b §6) ------------------------------------------------------
        //
        // Vulkan 과 같은 모델입니다. 큐마다 제출할 때 번호를 하나씩 올리고, 리소스는 "마지막으로 쓴 번호"를 듭니다.
        // D3D12 의 펜스는 처음부터 타임라인이라(Signal(값)·GetCompletedValue) 그 번호가 곧 펜스 값입니다 — Vulkan 에서
        // 제출마다 펜스를 따로 두고 흉내 내던 것이 그대로 API 에 있습니다. 해제·업로드 완료·링 사본 재사용이 모두 이 비교 하나입니다.

        /// 아직 제출하지 않은 묶음 안의 업로드. 제출할 때 진짜 번호로 바뀝니다.
        constexpr uint64_t UNSUBMITTED = UINT64_MAX;

        struct D3D12Object;

        /// GPU 를 이만큼 기다리면 로그를 남깁니다(5초). 그래도 계속 기다립니다.
        constexpr DWORD SLOW_WAIT_MS = 5000;

        /// 펜스 값이 UINT64_MAX(디바이스를 잃음)일 때: 그 펜스의 디바이스에서 까닭을 물어 보고합니다(spec-62).
        void reportRemoved(ID3D12Fence* fence, const char* where) {
            if(detail::deviceLostPending()) return;
            ID3D12Device* device{};
            HRESULT reason = DXGI_ERROR_DEVICE_REMOVED;
            if(SUCCEEDED(fence->GetDevice(IID_PPV_ARGS(&device)))) reason = device->GetDeviceRemovedReason();
            release(device);
            detail::reportDeviceLost(where, reason);
        }

        struct QueueTimeline {
            struct Pending {
                uint64_t serial;
                Array<ID3D12CommandAllocator*> allocators;   // 이 제출이 쓴 명령 할당자(업로드). 끝나면 돌려받음
                Array<D3D12Object*> release;                 // 이 제출이 끝나면 놓을 것
            };
            ID3D12CommandQueue* queue{};
            ID3D12Fence* fence{};
            HANDLE event{};            // waitFor 가 기다리는 사건(자동 리셋). 처음 기다릴 때 만듦
            uint64_t submitted = 0;    // 마지막으로 매긴 번호(= 마지막으로 Signal 한 펜스 값)
            uint64_t reserved = 0;     // 마지막으로 예약한 번호(≥ submitted). 그래픽스 큐의 노드는 execute 때 예약하고 묶음으로 낼 때
                                       // 끝 번호로 신호를 겁니다(spec-04j G5c 와 같음). 예약했지만 내지 않은 번호는 "제출 전"입니다
            uint64_t completed = 0;    // 이 번호까지 끝남(단조 증가)
            Array<Pending> pending;   // 제출 순서(= 번호 순서)
            Array<ID3D12CommandAllocator*> freeAllocators;
            Array<D3D12Object*> nextRelease;   // 아직 제출하지 않은 번호를 기다리는 것(기록 중인 그리기, 열린 묶음)
            Array<D3D12Object*> finished;      // 칸이 끝나 나온 것. D3D12Context::releaseFinished 가 다시 판정

            /// 예약한 번호 serial 로 신호를 겁니다(그 앞 번호도 함께 끝남). 그 번호의 칸을 만듭니다.
            void signalTo(uint64_t serial) {
                queue->Signal(fence, serial);   // 실패는 디바이스 소실뿐이고, 그러면 완료 값이 UINT64_MAX 가 되어 기다림이 풀림
                submitted = serial;
                pending.pushBack({ serial, {}, {} });
            }

            /// 큐에 다음 번호로 신호를 겁니다. 그 번호의 칸을 만들고 돌려줍니다. 예약해 두고 내지 않은 번호가 없어야 합니다.
            uint64_t signal() {
                signalTo(++reserved);
                return submitted;
            }

            /// serial 까지 끝났다고 알게 됐을 때. 칸을 거두고 매달린 것을 finished 로 옮깁니다.
            void markCompleted(uint64_t serial) {
                size_t n = 0;
                while(n < pending.size() && pending[n].serial <= serial) {
                    Pending& p = pending[n++];
                    freeAllocators.insert(freeAllocators.end(), p.allocators.begin(), p.allocators.end());
                    finished.insert(finished.end(), p.release.begin(), p.release.end());
                }
                pending.erase(pending.begin(), pending.begin() + static_cast<ptrdiff_t>(n));
                if(serial > completed) completed = serial;
            }

            /// 막지 않고 끝난 것을 거둡니다. 디바이스가 소실되면 완료 값이 UINT64_MAX 라 제출한 것 전부가 끝난 것이 됩니다.
            void poll() {
                const uint64_t value = fence->GetCompletedValue();
                if(value == UINT64_MAX) reportRemoved(fence, "fence");
                markCompleted(yr::min(value, submitted));
            }

            /// serial 이 끝났는가. 모르면 한 번 거둔 뒤 다시 봅니다.
            bool isDone(uint64_t serial) {
                if(serial <= completed) return true;
                if(serial == UNSUBMITTED || serial > submitted) return false;
                poll();
                return serial <= completed;
            }

            /// serial 이 끝날 때까지 CPU 가 기다립니다. 아직 제출하지 않은 번호면 기다릴 수 없어 false.
            bool waitFor(uint64_t serial) {
                if(serial <= completed) return true;
                if(serial == UNSUBMITTED || serial > submitted) return false;
                uint64_t value = fence->GetCompletedValue();
                if(value < serial) {
                    if(!event) event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    if(event && SUCCEEDED(fence->SetEventOnCompletion(serial, event))) {
                        bool slow = false;
                        while((value = fence->GetCompletedValue()) < serial) {   // 앞선 기다림이 남긴 신호로 일찍 깨도 다시 봄
                            if(WaitForSingleObject(event, SLOW_WAIT_MS) != WAIT_TIMEOUT || slow) continue;
                            LOGWARN("Waiting for the GPU for more than 5 seconds, submission", serial);   // 알리기만 하고 계속 기다림(spec-62)
                            slow = true;
                        }
                    }
                    else {
                        fence->SetEventOnCompletion(serial, nullptr);   // 이벤트 없이 부르면 그 자리에서 막힘
                        value = fence->GetCompletedValue();
                    }
                }
                if(value == UINT64_MAX) reportRemoved(fence, "fence wait");
                markCompleted(serial);
                return true;
            }

            /// o 가 serial 을 기다려야 하면 그 번호 이상인 가장 이른 칸에 매달고 true. 이미 끝났으면 false.
            /// 제출 전인 번호면 nextRelease 에 두고, 다음 제출 때 다시 판정합니다.
            bool attachRelease(D3D12Object* o, uint64_t serial) {
                if(serial <= completed) return false;
                if(serial > submitted) {
                    nextRelease.pushBack(o);
                    return true;
                }
                for(Pending& p : pending) {
                    if(p.serial >= serial) {
                        p.release.pushBack(o);
                        return true;
                    }
                }
                return false;   // completed < serial <= submitted 이면 마지막 칸(번호 submitted)이 늘 있음
            }

            /// 제출한 직후: 제출 전 번호를 기다리던 것을 다시 판정하도록 넘깁니다.
            void onSubmitted() {
                finished.insert(finished.end(), nextRelease.begin(), nextRelease.end());
                nextRelease.clear();
            }

            /// 디바이스 유휴 뒤: 제출한 것은 전부 끝났습니다.
            void markAllCompleted() { markCompleted(submitted); }

            /// 이 큐가 만든 것을 놓습니다. 디바이스가 쉬고 있어야 합니다(매달린 객체는 그 전에 비워야 함).
            void destroy() {
                for(Pending& p : pending) for(ID3D12CommandAllocator* a : p.allocators) a->Release();
                for(ID3D12CommandAllocator* a : freeAllocators) a->Release();
                release(fence);
                release(queue);
                if(event) CloseHandle(event);
                *this = QueueTimeline{};
            }
        };

        // ---- 리소스 객체 공통 -------------------------------------------------------------------
        //
        // D3D11 처럼 가상 함수로 GPU 쪽을 놓고, Vulkan 처럼 지연 해제합니다: 마지막 참조가 놓이면 그래픽스 큐의 "그 리소스를 마지막으로
        // 쓴 번호"가 끝난 뒤 지웁니다(D3D12 는 D3D11 과 달리 GPU 가 쓰는 중인 리소스를 Release 하면 안 됩니다).

        struct D3D12Object : detail::GfxObject {
            D3D12Object* livePrev = nullptr;   // LiveList
            D3D12Object* liveNext = nullptr;
            uint32_t generation = 0;           // 만든 디바이스 세대
            uint64_t graphicsUse = 0;          // 그래픽스 큐에서 마지막으로 쓴 번호(기록할 때 노드의 예약 번호를 찍음 — G4d-2·G5d)
            uint64_t uploadSerial = 0;         // 업로드가 그래픽스 큐에서 쓸 수 있게 된 번호. 올린 게 없으면 0
            UniquePtr<detail::GfxRecipe> recipe;   // 잃은 뒤 다시 만들 재료(spec-62, DeviceLostPolicy::RECREATE 일 때만)

            D3D12Object() = default;
            /// 파생의 옮기기가 내용만 옮기게 합니다(takeBody): 참조 수·목록 고리·세대·이름은 객체의 신원이라 그대로 둡니다.
            D3D12Object& operator=(D3D12Object&&) noexcept { return *this; }
            /// GPU 쪽이 빈(잃은) 이것에 같은 종류의 o 의 내용을 옮기고 o 를 비웁니다(detail::moveIntoLost). 못 옮기는 종류이거나 꼴이 다르면 false.
            virtual bool takeBody(D3D12Object*) { return false; }
            virtual ~D3D12Object() = default;
            /// GPU 쪽을 놓고 비웁니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다(핸들은 빈 껍데기가 됨).
            virtual void releaseGpu() = 0;
#if YR_GPU_PROFILE
            /// 디버그 이름(spec-29 GT ③b): 지금 있는 원래 핸들 모두에 n 을 닮(종류마다 덮어씀 — 원래 객체가 없는 종류는 그대로).
            virtual void applyDebugName(const char*) {}
#endif
            /// 지금 디바이스의 것인가. 디바이스를 바꿨거나(switchAdapter) free 뒤면 GPU 쪽은 이미 놓였습니다(아래 ctx 뒤에 정의).
            bool isCurrent() const;
            /// 마지막 참조가 놓였을 때(핸들의 disposeValue). 살아 있는 목록에서 빼고 해제 목록에 넣습니다.
            void dispose();
        };

        /// 핸들이 살아 있는 리소스(침입형 양방향 목록). 디바이스를 놓을 때 남은 것의 GPU 쪽을 강제로 놓는 데 씁니다.
        struct LiveList {
            D3D12Object* head = nullptr;
            uint32_t count = 0;

            void link(D3D12Object* o) {
                o->livePrev = nullptr;
                o->liveNext = head;
                if(head) head->livePrev = o;
                head = o;
                ++count;
            }
            void unlink(D3D12Object* o) {
                if(o->livePrev) o->livePrev->liveNext = o->liveNext;
                else head = o->liveNext;
                if(o->liveNext) o->liveNext->livePrev = o->livePrev;
                o->livePrev = o->liveNext = nullptr;
                --count;
            }
            /// o 의 것을 모두 가져옵니다(o 는 빔).
            void take(LiveList& o) {
                if(!o.head) return;
                D3D12Object* tail = o.head;
                while(tail->liveNext) tail = tail->liveNext;
                tail->liveNext = head;
                if(head) head->livePrev = tail;
                head = o.head;
                count += o.count;
                o = LiveList{};
            }
            /// 잃은 목록 from 의 o 를 지금 디바이스(generation)의 것으로 되돌립니다. GPU 쪽은 이미 다시 만든 뒤여야 합니다.
            void revive(D3D12Object* o, LiveList& from, uint32_t generation) {
                from.unlink(o);
                link(o);
                o->generation = generation;
                o->staleLogged = false;
#if YR_GPU_PROFILE
                if(!o->debugName.empty()) detail::gfxDebugNameChanged(o);
#endif
            }
        };
        /// 디바이스를 놓아 GPU 쪽이 비었는데 핸들이 살아 있는 것(spec-62). 디바이스를 다시 만들면 여기서 되살리므로 컨텍스트보다 오래 삽니다.
        LiveList lost;

        /// 밉 사슬 채우기 한 건(spec-38 GB② — TextureCreationOptions::generateMips·TransferPass::generateMips): 층 [firstLayer, +layerCount) 마다
        /// 밉 m-1 을 읽어 밉 m 에 그립니다(전체 화면 삼각형 + 2×2 박스 셰이더 mipgen.frag — D3D12 에는 고정 기능 밉 생성이 없음).
        /// 그리기라 DIRECT 목록에만 기록합니다. 시작과 끝 모두 그 층의 모든 밉이 텍스처의 노드 밖 상태(COMMON)입니다. 몸통은 텍스처 절.
        struct MipChain {
            D3D12Object* texture = nullptr;   // TextureObject(generateMips, 밉 2 이상)
            uint32_t firstLayer = 0, layerCount = 1;
            void record(ID3D12GraphicsCommandList* list) const;
        };

        /// 업로드 명령 목록(COPY 큐)과 거기 모은 것. 묶음이 없으면 생성 하나마다 열고 바로 제출합니다.
        struct UploadRecorder {
            ID3D12GraphicsCommandList* list{};        // COPY 형. 제출 직후 다시 열 수 있어 하나를 계속 씀
            ID3D12CommandAllocator* allocator{};      // 열려 있으면 그 할당자. 없으면 닫힌 것
            Array<MipChain> mipChains;                // 복사가 끝난 뒤 그래픽스 큐에서 채울 밉 사슬(generateMips — submitUploads)
            Array<D3D12Object*> stamps;         // 제출할 때 uploadSerial 을 찍을 것(스테이징 포함)
            uint32_t depth = 0;                       // beginUploadBatch 중첩 깊이
        };

        /// 디스크립터 힙의 칸 나눠 주기. 연속 칸 묶음(Range)을 처음 맞는 빈칸에서 떼어 주고, 돌려받으면 이웃과 합칩니다.
        /// 셰이더에 보이는 힙은 한 번에 하나만 묶을 수 있어(SetDescriptorHeaps) 블록 하나로 고정이고, 안 보이는 힙(CPU 쪽 원본)은
        /// 모자라면 블록을 더합니다. D3D12 의 디스크립터는 Vulkan 의 디스크립터 세트 안 칸 하나와 같은 것이고, 힙이 풀 자리입니다.
        struct DescriptorAllocator {
            struct Block {
                ID3D12DescriptorHeap* heap{};
                D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
                D3D12_GPU_DESCRIPTOR_HANDLE gpu{};   // 셰이더에 보이는 힙만
                uint32_t size = 0;
                Array<Pair<uint32_t, uint32_t>> free;   // (시작, 칸 수), 시작 순
            };
            struct Range {
                Block* block = nullptr;   // nullptr 이면 빈 묶음(칸 0 개이거나 이미 돌려줌)
                uint32_t start = 0;
                uint32_t count = 0;
            };
            D3D12_DESCRIPTOR_HEAP_TYPE type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            bool shaderVisible = false;
            uint32_t blockSize = 0;
            uint32_t stride = 0;
            Array<UniquePtr<Block>> blocks;

            HRESULT addBlock(ID3D12Device* device, uint32_t size) {
                auto b = makeUnique<Block>();
                D3D12_DESCRIPTOR_HEAP_DESC hd{};
                hd.Type = type;
                hd.NumDescriptors = size;
                hd.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
                const HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&b->heap));
                if(FAILED(hr)) return hr;
                b->cpu = b->heap->GetCPUDescriptorHandleForHeapStart();
                if(shaderVisible) b->gpu = b->heap->GetGPUDescriptorHandleForHeapStart();
                b->size = size;
                b->free.pushBack({ 0, size });
                blocks.pushBack(std::move(b));
                return S_OK;
            }

            /// 셰이더에 보이는 힙이면 블록 하나(size 칸)를 바로 만듭니다.
            HRESULT init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE heapType, bool visible, uint32_t size) {
                type = heapType;
                shaderVisible = visible;
                blockSize = size;
                stride = device->GetDescriptorHandleIncrementSize(heapType);
                return visible ? addBlock(device, size) : S_OK;
            }

            /// 연속 count 칸. 셰이더에 보이는 힙이 모자라면 E_OUTOFMEMORY. 실패하면 *out 을 건드리지 않습니다.
            HRESULT allocate(ID3D12Device* device, uint32_t count, Range* out) {
                if(count == 0) {
                    *out = Range{};
                    return S_OK;
                }
                for(size_t pass = 0; pass < 2; ++pass) {
                    for(const auto& b : blocks) {
                        for(size_t i = 0; i < b->free.size(); ++i) {
                            auto& f = b->free[i];
                            if(f.second < count) continue;
                            *out = Range{ b.get(), f.first, count };
                            f.first += count;
                            f.second -= count;
                            if(f.second == 0) b->free.erase(b->free.begin() + static_cast<ptrdiff_t>(i));
                            return S_OK;
                        }
                    }
                    if(pass == 1 || shaderVisible) break;
                    const HRESULT hr = addBlock(device, yr::max(blockSize, count));
                    if(FAILED(hr)) return hr;
                }
                return E_OUTOFMEMORY;
            }

            /// 돌려받아 이웃 빈칸과 합칩니다. 빈 묶음이면 아무것도 하지 않습니다.
            void free(Range* r) {
                if(!r->block || r->count == 0) {
                    *r = Range{};
                    return;
                }
                auto& v = r->block->free;
                auto it = yr::lowerBound(v.begin(), v.end(), Pair<uint32_t, uint32_t>{ r->start, 0u });
                it = v.insert(it, { r->start, r->count });
                if(it + 1 != v.end() && it->first + it->second == (it + 1)->first) {
                    it->second += (it + 1)->second;
                    v.erase(it + 1);
                }
                if(it != v.begin() && (it - 1)->first + (it - 1)->second == it->first) {
                    (it - 1)->second += it->second;
                    v.erase(it);
                }
                *r = Range{};
            }

            D3D12_CPU_DESCRIPTOR_HANDLE cpu(const Range& r, uint32_t i) const {
                D3D12_CPU_DESCRIPTOR_HANDLE h = r.block->cpu;
                h.ptr += SIZE_T(r.start + i) * stride;
                return h;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE gpu(const Range& r, uint32_t i) const {
                D3D12_GPU_DESCRIPTOR_HANDLE h = r.block->gpu;
                h.ptr += UINT64(r.start + i) * stride;
                return h;
            }

            void destroy() {
                for(const auto& b : blocks) b->heap->Release();
                blocks.clear();
            }
        };

        /// 셰이더에 보이는 디스크립터 링. 기록 중에 칸을 이어서 떼어 주고, 칸마다 그 기록이 들어갈 제출 번호를 달아 두었다가
        /// 그 번호가 끝나면 돌려받습니다(Vulkan 의 동적 링과 같은 꼴). 샘플러 테이블에 씁니다(사용자 2026-10-24 — 샘플러 힙이 2048 칸뿐이라
        /// 세트마다 영구로 잡지 않고 그리기 때 원본을 복사). 끝에서 이어 붙일 수 없으면 남은 끝을 버리고 처음부터 씁니다.
        struct DescriptorRing {
            struct Span {
                uint64_t serial;   // 이 칸들을 쓰는 제출 번호
                uint32_t count;    // 버린 끝 칸 포함
            };
            ID3D12DescriptorHeap* heap{};
            D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
            D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
            uint32_t stride = 0;
            uint32_t size = 0;
            uint32_t head = 0;   // 다음에 쓸 칸
            uint32_t used = 0;   // 아직 돌려받지 않은 칸 수(head 바로 앞까지 이어짐)
            Array<Span> spans;   // 오래된 것부터

            HRESULT init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count) {
                D3D12_DESCRIPTOR_HEAP_DESC hd{};
                hd.Type = type;
                hd.NumDescriptors = count;
                hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                const HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
                if(FAILED(hr)) return hr;
                cpu = heap->GetCPUDescriptorHandleForHeapStart();
                gpu = heap->GetGPUDescriptorHandleForHeapStart();
                stride = device->GetDescriptorHandleIncrementSize(type);
                size = count;
                return S_OK;
            }

            /// 끝난 번호의 칸을 돌려받습니다. done(serial) 이 그 번호가 끝났는지 답합니다.
            template<class Done>
            void reclaim(Done&& done) {
                size_t n = 0;
                while(n < spans.size() && done(spans[n].serial)) used -= spans[n++].count;
                spans.erase(spans.begin(), spans.begin() + static_cast<ptrdiff_t>(n));
            }

            /// 연속 count 칸을 serial 의 기록에 떼어 줍니다. 모자라면 false(호출자가 오래된 번호를 기다린 뒤 다시 부름).
            bool allocate(uint32_t count, uint64_t serial, uint32_t* start) {
                const uint32_t pad = head + count > size ? size - head : 0;
                if(count > size || used + pad + count > size) return false;
                const uint32_t taken = pad + count;
                if(!spans.empty() && spans.back().serial == serial) spans.back().count += taken;
                else spans.pushBack({ serial, taken });
                used += taken;
                *start = pad ? 0 : head;
                head = (*start + count) % size;
                return true;
            }

            D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(uint32_t i) const { return { cpu.ptr + SIZE_T(i) * stride }; }
            D3D12_GPU_DESCRIPTOR_HANDLE gpuAt(uint32_t i) const { return { gpu.ptr + UINT64(i) * stride }; }

            void destroy() {
                release(heap);
                *this = DescriptorRing{};
            }
        };

        /// 셰이더에 보이는 CBV/SRV 힙의 칸 수(세트가 영구로 자리를 잡음, 사용자 2026-10-24). 칸 하나 32 바이트 안팎이라 4 MiB 쯤이고,
        /// 바인딩 티어 1 의 한도(1,000,000)보다 작게 둡니다. 모자라면 세트 생성이 OUT_OF_DEVICE_MEMORY 로 실패합니다.
        constexpr uint32_t GPU_DESCRIPTOR_CAPACITY = 1u << 17;
        /// 자원 표(spec-34 IBc) 하나의 칸 상한(GfxLimits::maxTextureTableSlots, 바인딩 티어 2 이상). 표의 링 사본마다 위 힙에서 칸 수만큼 잡습니다.
        constexpr uint32_t TABLE_SLOT_CAP = 16384;
        /// 셰이더에 안 보이는 힙(텍스처 SRV·샘플러의 원본, 렌더 타깃 RTV·DSV)의 블록 크기.
        constexpr uint32_t CPU_DESCRIPTOR_BLOCK = 256;

        /// 루트 서명 하나. Vulkan 의 파이프라인 레이아웃 자리입니다(세트 레이아웃 + push 범위 = 테이블 + 루트 CBV + 루트 상수).
        /// 루트 매개변수 순서: 세트 0~3 마다 [CBV/SRV/UAV 테이블][샘플러 테이블][동적 UBO 마다 루트 CBV][동적 저장 버퍼마다 루트 SRV·UAV],
        /// 끝에 push 루트 상수. 테이블 안은 정적 UBO 칸(CBV), 텍스처 칸(SRV), 정적 저장 버퍼 칸, 저장 텍스처 칸, 입력 첨부 칸(SRV — 사슬 폴백의
        /// 텍스처 판) 순이고(저장 칸은 셰이더가 읽기만 하면 SRV, 아니면 UAV — 타입마다 하나, yr_shader_format.h), 세트를 만들 때 이 순서로
        /// 디스크립터를 씁니다.
        struct RootSignatureEntry {
            /// 세트 하나의 루트 매개변수 번호. 없으면 -1.
            struct SetParams {
                int32_t table = -1;          // 정적 UBO + 텍스처 + 정적 저장 버퍼 + 저장 텍스처 + 입력 첨부
                int32_t samplerTable = -1;
                int32_t firstDynamic = -1;   // 동적 UBO 칸마다 하나씩 이어짐
                int32_t firstDynamicStorage = -1;   // 동적 저장 버퍼 칸마다 하나씩 이어짐
            };
            ShaderSetLayout sets[SHADER_SET_COUNT]{};   // 열쇠: 단계를 합친 세트 레이아웃(선언하지 않은 세트는 0)
            bool declared[SHADER_SET_COUNT]{};          // 열쇠
            uint32_t pushSize = 0;                      // 열쇠
            ID3D12RootSignature* rootSignature{};
            SetParams params[SHADER_SET_COUNT]{};
            int32_t pushParam = -1;
        };

        /// 루트 서명 표. 같은 열쇠는 하나만 만들고 디바이스 수명 동안 둡니다(Vulkan LayoutCache 와 같은 자리, 종류가 적어 참조를 세지 않음).
        /// 가시성은 단계 전부(ALL)라, 개수가 같은 세트는 어느 파이프라인에나 맞습니다.
        struct RootSignatureTable {
            Array<UniquePtr<RootSignatureEntry>> entries;

            /// 루트 서명 DWORD 수(테이블 1, 루트 CBV·SRV·UAV 2, 루트 상수는 4 바이트마다 1). 한도는 D3D12 의 64 입니다.
            static uint32_t cost(const ShaderSetLayout* sets, const bool* declared, uint32_t pushSize) {
                uint32_t n = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    const ShaderSetLayout& l = sets[s];
                    if(l.count[uint32_t(ShaderResourceType::STATIC_UBO)] + l.count[uint32_t(ShaderResourceType::SAMPLED_TEXTURE)]
                        + l.count[uint32_t(ShaderResourceType::STATIC_STORAGE)] + l.count[uint32_t(ShaderResourceType::STORAGE_TEXTURE)]
                        + l.count[uint32_t(ShaderResourceType::INPUT_ATTACHMENT)] + l.count[uint32_t(ShaderResourceType::ACCELERATION_STRUCTURE)]
                        + l.count[uint32_t(ShaderResourceType::TEXTURE_TABLE)]) n += 1;
                    if(l.count[uint32_t(ShaderResourceType::SAMPLER)]) n += 1;
                    n += 2u * (l.count[uint32_t(ShaderResourceType::DYNAMIC_UBO)] + l.count[uint32_t(ShaderResourceType::DYNAMIC_STORAGE)]);
                }
                return n + (pushSize + 3) / 4;
            }

            /// 없으면 만듭니다. 실패하면 *out 을 건드리지 않습니다.
            HRESULT acquire(ID3D12Device* device, const ShaderSetLayout* sets, const bool* declared, uint32_t pushSize, const RootSignatureEntry** out) {
                for(const auto& e : entries) {
                    if(e->pushSize == pushSize && yr::equal(declared, declared + SHADER_SET_COUNT, e->declared)
                        && std::memcmp(e->sets, sets, sizeof(e->sets)) == 0) {
                        *out = e.get();
                        return S_OK;
                    }
                }
                auto e = makeUnique<RootSignatureEntry>();
                std::memcpy(e->sets, sets, sizeof(e->sets));
                for(uint32_t k = 0; k < SHADER_SET_COUNT; ++k) e->declared[k] = declared[k];
                e->pushSize = pushSize;

                D3D12_DESCRIPTOR_RANGE ranges[SHADER_SET_COUNT][7]{};   // [세트][CBV, 텍스처 SRV, 저장 버퍼, 저장 텍스처, 입력 첨부 SRV, 가속 구조 SRV, 샘플러]
                Array<D3D12_ROOT_PARAMETER> params;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    const ShaderSetLayout& l = sets[s];
                    auto count = [&](ShaderResourceType t) { return uint32_t(l.count[static_cast<uint32_t>(t)]); };
                    auto reg = [&](ShaderResourceType t) { return uint32_t(l.d3d12Register[static_cast<uint32_t>(t)]); };
                    D3D12_ROOT_PARAMETER p{};
                    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                    uint32_t rangeCount = 0;
                    if(count(ShaderResourceType::STATIC_UBO)) {
                        ranges[s][rangeCount++] = { D3D12_DESCRIPTOR_RANGE_TYPE_CBV, count(ShaderResourceType::STATIC_UBO),
                            reg(ShaderResourceType::STATIC_UBO), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::SAMPLED_TEXTURE)) {
                        ranges[s][rangeCount++] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, count(ShaderResourceType::SAMPLED_TEXTURE),
                            reg(ShaderResourceType::SAMPLED_TEXTURE), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::STATIC_STORAGE)) {
                        ranges[s][rangeCount++] = { (l.readonlyStorage & 1u) ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV : D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                            count(ShaderResourceType::STATIC_STORAGE), reg(ShaderResourceType::STATIC_STORAGE), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::STORAGE_TEXTURE)) {
                        const bool readOnly = l.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY);
                        ranges[s][rangeCount++] = { readOnly ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV : D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                            count(ShaderResourceType::STORAGE_TEXTURE), reg(ShaderResourceType::STORAGE_TEXTURE), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::INPUT_ATTACHMENT)) {
                        ranges[s][rangeCount++] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, count(ShaderResourceType::INPUT_ATTACHMENT),
                            reg(ShaderResourceType::INPUT_ATTACHMENT), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::ACCELERATION_STRUCTURE)) {   // TLAS SRV(RaytracingAccelerationStructure)
                        ranges[s][rangeCount++] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, count(ShaderResourceType::ACCELERATION_STRUCTURE),
                            reg(ShaderResourceType::ACCELERATION_STRUCTURE), s, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(count(ShaderResourceType::TEXTURE_TABLE)) {   // 자원 표(spec-34 IBc): 세트 통째의 크기 없는 SRV 범위(바인딩 티어 2 이상)
                        ranges[s][rangeCount++] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, reg(ShaderResourceType::TEXTURE_TABLE), s,
                            D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND };
                    }
                    if(rangeCount) {
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                        p.DescriptorTable = { rangeCount, ranges[s] };
                        e->params[s].table = static_cast<int32_t>(params.size());
                        params.pushBack(p);
                    }
                    if(count(ShaderResourceType::SAMPLER)) {
                        ranges[s][6] = { D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, count(ShaderResourceType::SAMPLER),
                            reg(ShaderResourceType::SAMPLER), s, 0 };
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                        p.DescriptorTable = { 1, &ranges[s][6] };
                        e->params[s].samplerTable = static_cast<int32_t>(params.size());
                        params.pushBack(p);
                    }
                    for(uint32_t i = 0; i < count(ShaderResourceType::DYNAMIC_UBO); ++i) {
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                        p.Descriptor = { reg(ShaderResourceType::DYNAMIC_UBO) + i, s };
                        if(i == 0) e->params[s].firstDynamic = static_cast<int32_t>(params.size());
                        params.pushBack(p);
                    }
                    for(uint32_t i = 0; i < count(ShaderResourceType::DYNAMIC_STORAGE); ++i) {
                        p.ParameterType = (l.readonlyStorage & 2u) ? D3D12_ROOT_PARAMETER_TYPE_SRV : D3D12_ROOT_PARAMETER_TYPE_UAV;
                        p.Descriptor = { reg(ShaderResourceType::DYNAMIC_STORAGE) + i, s };
                        if(i == 0) e->params[s].firstDynamicStorage = static_cast<int32_t>(params.size());
                        params.pushBack(p);
                    }
                }
                if(pushSize) {
                    D3D12_ROOT_PARAMETER p{};
                    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                    p.Constants = { SHADER_D3D12_PUSH_REGISTER, SHADER_D3D12_PUSH_SPACE, (pushSize + 3) / 4 };
                    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                    e->pushParam = static_cast<int32_t>(params.size());
                    params.pushBack(p);
                }

                D3D12_ROOT_SIGNATURE_DESC desc{};
                desc.NumParameters = static_cast<UINT>(params.size());
                desc.pParameters = params.data();
                desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
                ID3DBlob* blob{};
                ID3DBlob* error{};
                HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
                if(FAILED(hr)) {
                    LOGWITH("D3D12SerializeRootSignature failed:", static_cast<long>(hr),
                        error ? static_cast<const char*>(error->GetBufferPointer()) : "");
                    release(error);
                    return hr;
                }
                hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&e->rootSignature));
                release(blob);
                if(FAILED(hr)) return hr;
                *out = e.get();
                entries.pushBack(std::move(e));
                return S_OK;
            }

            void destroy() {
                for(const auto& e : entries) e->rootSignature->Release();
                entries.clear();
            }
        };
    }

    // ---- 디바이스 (설계 03 U5/U11) -----------------------------------------------------------
    //
    // D3D11 과 같은 규칙입니다. 어댑터는 소프트웨어를 빼고 전용 비디오 메모리가 가장 많은 것(같으면 열거 순).
    // 메인 창의 present 노드가 초기화될 때 스왑체인 생성이 DEVICE_REMOVED 로 실패하면 그 어댑터를 빼고
    // 디바이스를 다시 만듭니다(GPU 를 살려둔 채 잠그는 휴대용 기기 대응).
    //
    // 큐 둘: 그래픽스(DIRECT)와 업로드(COPY, 사용자 2026-10-24). 각자 펜스 하나(QueueTimeline). COPY 큐가 실제로 따로 도는 복사
    // 엔진인지는 알 길이 없지만 늘 만들 수 있고, 따로 돌지 않아도 큐 사이 기다림만 남습니다. 최소 요구는 기능 수준 11_0 이고
    // 리소스 바인딩 티어 1 도 받습니다(파이프라인을 만들 때 티어 한도와 대어 봄).
    namespace {
        struct PassData;   // 노드 상태(아래 패스 노드 절)
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

        /// 진행 중인 병렬 기록을 기다리고(tick 도 남은 일을 집음), 그 노드들이 쓴 리소스에 예약 번호를 찍습니다(spec-04j §1-7).
        /// tick 에서 리소스 상태를 바꾸는 호출(update, 마지막 해제)과 제출 앞에서 부릅니다. 정의는 패스 노드 절.
        void waitRecording();
        /// 쌓인 노드를 도는 순서대로 냅니다(waitRecording 먼저). 정의는 패스 노드 절.
        void submitPending();

        /// 셰이더 resolve(spec-04q G9b — 깊이 모드 전부, 색 SAMPLE_ZERO)의 디바이스 공용 객체: 본체 SRV 하나(t0, space0)의 표 하나짜리 루트 서명,
        /// (결과 포맷, 종류)마다 PSO(전체 화면 삼각형, 깊이는 늘 통과·쓰기 / 색은 깊이 끔). 처음 쓸 때 만들고 디바이스와 함께 놓습니다.
        struct ResolveKit {
            /// MIP_BOX 는 밉 생성(spec-38 GB② — 같은 루트 서명: SRV 하나, 원본은 층 하나의 2D 배열 뷰)의 색 PSO 입니다.
            enum Kind : uint32_t { COLOR_SAMPLE_ZERO, DEPTH_NEAREST, DEPTH_SAMPLE_ZERO, DEPTH_FARTHEST, MIP_BOX, KIND_COUNT };
            struct Entry {
                DXGI_FORMAT format;
                uint32_t kind;
                ID3D12PipelineState* pso;
            };
            ID3D12RootSignature* root{};
            Array<Entry> entries;

            /// (결과 포맷, 종류)의 PSO. 없으면 만들고, 실패하면 nullptr(*hr 에 결과).
            ID3D12PipelineState* get(ID3D12Device* device, DXGI_FORMAT format, uint32_t kind, HRESULT* hr) {
                for(const Entry& e : entries) if(e.format == format && e.kind == kind) return e.pso;
                *hr = S_OK;
                if(!root) {
                    D3D12_DESCRIPTOR_RANGE range{};
                    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                    range.NumDescriptors = 1;
                    range.BaseShaderRegister = 0;
                    range.RegisterSpace = 0;
                    D3D12_ROOT_PARAMETER param{};
                    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    param.DescriptorTable = { 1, &range };
                    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                    D3D12_ROOT_SIGNATURE_DESC desc{};
                    desc.NumParameters = 1;
                    desc.pParameters = &param;
                    ID3DBlob* blob{};
                    ID3DBlob* error{};
                    *hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
                    release(error);
                    if(SUCCEEDED(*hr)) *hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root));
                    release(blob);
                    if(FAILED(*hr)) return nullptr;
                }
                const unsigned char* const blobData[KIND_COUNT] = { msaa_resolve_color_frag_yrsh, msaa_resolve_depth_nearest_frag_yrsh,
                    msaa_resolve_depth_sample0_frag_yrsh, msaa_resolve_depth_farthest_frag_yrsh, mipgen_frag_yrsh };
                const size_t blobSize[KIND_COUNT] = { msaa_resolve_color_frag_yrsh_size, msaa_resolve_depth_nearest_frag_yrsh_size,
                    msaa_resolve_depth_sample0_frag_yrsh_size, msaa_resolve_depth_farthest_frag_yrsh_size, mipgen_frag_yrsh_size };
                ShaderBlob vsBlob, psBlob;
                size_t vsSize = 0, psSize = 0;
                const void* vsCode = ShaderBlob::open(msaa_resolve_vert_yrsh, msaa_resolve_vert_yrsh_size, &vsBlob) == ShaderBlob::Result::OK
                    ? vsBlob.code(ShaderTarget::DXIL, &vsSize) : nullptr;
                const void* psCode = ShaderBlob::open(blobData[kind], blobSize[kind], &psBlob) == ShaderBlob::Result::OK ? psBlob.code(ShaderTarget::DXIL, &psSize) : nullptr;
                if(!vsCode || !psCode) { *hr = E_FAIL; return nullptr; }
                const bool depth = kind != COLOR_SAMPLE_ZERO && kind != MIP_BOX;
                D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
                pd.pRootSignature = root;
                pd.VS = { vsCode, vsSize };
                pd.PS = { psCode, psSize };
                pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                pd.SampleMask = UINT_MAX;
                pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                pd.RasterizerState.DepthClipEnable = TRUE;
                pd.DepthStencilState.DepthEnable = depth ? TRUE : FALSE;
                pd.DepthStencilState.DepthWriteMask = depth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
                pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                pd.NumRenderTargets = depth ? 0 : 1;
                if(!depth) pd.RTVFormats[0] = format;
                else pd.DSVFormat = format;
                pd.SampleDesc.Count = 1;
                Entry e{ format, kind, nullptr };
                *hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&e.pso));
                if(FAILED(*hr)) return nullptr;
                entries.pushBack(e);
                return e.pso;
            }

            void destroy() {
                for(Entry& e : entries) release(e.pso);
                entries.clear();
                release(root);
            }
        };

        struct D3D12Context {
            IDXGIFactory4* factory{};
            ID3D12Device* device{};          // switchAdapter 가 후보를 다 쓰면 nullptr
            QueueTimeline gq;                // 그래픽스 큐. 노드와 present 가 제출
            QueueTimeline cq;                // COPY 큐. 업로드가 제출하고, 그래픽스 큐가 GPU 에서 그 펜스를 기다림
            LUID adapter{};
            Array<LUID> excluded;      // 디바이스나 스왑체인을 만들 수 없었던 어댑터
            uint32_t generation = 0;         // 디바이스를 만들 때마다 +1
            bool tearing = false;            // DXGI_FEATURE_PRESENT_ALLOW_TEARING (설계 03 §2.4)
            GfxLimits gfxLimits{};           // Graphics::limits(spec-19). 생성·기록 검사도 이 칸을 봅니다(createDevice 가 채움)
            bool debugLayer = false;
#ifndef NDEBUG
            ID3D12InfoQueue* infoQueue{};
#endif
            // ---- 리소스 (디바이스와 함께 만들고 함께 놓음) ----
            D3D12MA::Allocator* memory{};
            UploadRecorder upload;
            LiveList live;                          // 핸들이 살아 있는 리소스
            Array<D3D12Object*> samplers;     // 살아 있는 샘플러(SamplerObject). 같은 옵션이면 다시 씀
            DescriptorAllocator srvCpu;             // 텍스처 SRV 원본(셰이더에 안 보임). 세트를 만들 때 셰이더에 보이는 힙으로 복사
            DescriptorAllocator samplerCpu;         // 샘플러 원본(셰이더에 안 보임). 그리기 때 샘플러 링으로 복사
            DescriptorAllocator rtvCpu;             // 오프스크린 패스의 RTV
            DescriptorAllocator dsvCpu;             // 패스(화면 포함)의 DSV
            DescriptorAllocator cbvSrvGpu;          // 셰이더에 보이는 CBV/SRV 힙. 세트가 영구로 자리를 잡음
            DescriptorRing samplerRing;             // 셰이더에 보이는 샘플러 힙(2048 칸). 그리기 때 세트의 샘플러를 복사해 테이블로 묶음
            D3D12_RENDER_PASS_TIER renderPassTier = D3D12_RENDER_PASS_TIER_0;   // OPTIONS5. 0 이면 런타임이 흉내 냄(그래도 씀)
            RootSignatureTable rootSignatures;      // 디바이스 수명
            ResolveKit resolve;                     // MSAA 셰이더 resolve(spec-04q G9b, 디바이스 수명)
            D3D12_RESOURCE_BINDING_TIER bindingTier = D3D12_RESOURCE_BINDING_TIER_1;
            bool alphaBlendFactor = false;          // OPTIONS13 의 AlphaBlendFactorSupported(D3D12_BLEND_ALPHA_FACTOR)
            /// ray query(spec-09a RT2): RaytracingTier 1.1 + 셰이더 모델 6.5. 꺼졌으면 reason 이 원인(GfxReason).
            struct {
                bool enabled = false;
                GfxReason reason = GfxReason::API_VERSION;
                ID3D12Device5* device5{};                // 빌드 크기 질의
                uint64_t batch = 1;                      // 빌드 묶음 번호(ComputePass::build 가 모으고 flushBuilds 가 올림)
            } rq;
            /// 직렬 노드가 tick 에서 기록하는 동안(G4d-2)은 업로드 뒤 그래픽스 큐에 따로 신호를 걸지 않고 그 노드의 예약 번호(recordingSerial)를
            /// 씁니다(Vulkan rides 와 같은 자리 — COPY 큐 기다림은 큐에 바로 걸리므로 실을 것이 없음). 병렬 노드의 기록 콜백에서는 생성·업로드가
            /// 금지라 여기 닿지 않습니다.
            bool recording = false;
            uint64_t recordingSerial = 0;
            /// 기록을 마쳤지만(또는 작업 스레드가 기록 중이지만) 아직 내지 않은 노드. 도는 순서(= 예약 번호 순)대로 쌓이고, submitPending 이
            /// 앞의 기록을 기다린 뒤 노드마다 ExecuteCommandLists 하고 끝 번호로 신호를 하나 겁니다(사용자 2026-10-25 — 노드 경계마다 쇠퇴가
            /// 일어나 저장 리소스가 노드 사이 COMMON 이라는 전제가 섬).
            struct PendingNode {
                ID3D12CommandList* list;
                uint64_t serial;
                const HRESULT* closed;   // 기록 몸통이 남긴 Close 결과. 실패면 실행하지 않고 번호만 끝냄
            };
            Array<PendingNode> pendingNodes;
            UniquePtr<RecordPool> pool;      // GraphicsConfig::recordThreads > 0 이면(supports(PARALLEL_RECORDING))
            Array<PassData*> activeJobs;     // 풀에 던졌고 아직 거두지 않은(사용 번호를 찍지 않은) 병렬 노드
            std::mutex variantMutex;               // 세트 변형 생성·해제(cbvSrvGpu)를 작업 스레드와 tick 이 함께 씀(pool 이 있을 때만 잠금)
            std::mutex samplerMutex;               // 샘플러 링 떼기(같음). 거두기·기다리기는 tick 만(큐 상태를 바꿈 — 사용자 2026-10-25)
            /// 서브패스 일부만 돈 렌더 패스 사슬(yr_gfx_pass.h 사슬 절). 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫습니다.
            ChainObject* openChain = nullptr;
#if YR_GPU_CAPTURE
            void* captureSubpassNode = nullptr;    // SubpassGraph 가 서브패스를 돌리는 동안 그 노드의 캡처 자리(spec-65 FC)
#endif
            RenderPassChain openChainRef;          // 열려 있는 동안 사슬을 살려 둠

            // ---- 읽기(spec-04n G8): 요청마다 원본을 READBACK 힙 버퍼(늘 COPY_DEST, 계속 매핑)로 옮기는 그래픽스 큐 제출 하나 ----
            struct ReadbackStaging {
                D3D12MA::Allocation* alloc{};
                ID3D12Resource* resource{};
                uint8_t* mapped = nullptr;
                uint64_t capacity = 0;
            };
            struct PendingReadback {
                uint64_t ticket = 0;
                ReadbackCallback callback = nullptr;
                void* user = nullptr;
                uint64_t serial = 0;                       // 옮기는 제출의 번호. 끝나면 콜백
                ReadbackStaging staging;                   // lost 면 비어 있음
                ID3D12CommandAllocator* allocator{};       // 옮기는 명령의 할당자. 끝나면 gq.freeAllocators 로
                bool lost = false;                         // 디바이스를 놓았음 → DEVICE_LOST 로 콜백
                bool depth24 = false;                      // D24 정수(32비트 칸의 아래 24비트) → float32 로 풀어 줌
                uint32_t rowPitch = 0;                     // 중간 버퍼의 행 간격(256 정렬). 0 이면 꽉 찬 바이트(버퍼 원본)
                ReadbackResult meta;                       // data 를 뺀 결과(크기·포맷)
            };
            ID3D12GraphicsCommandList* readbackList{};     // DIRECT. 요청마다 열고 바로 내므로 하나를 계속 씀
            ID3D12GraphicsCommandList* mipList{};          // DIRECT. 업로드 뒤 밉 생성(spec-38 GB②, submitUploads)마다 열고 바로 냄
            ID3D12GraphicsCommandList* updateList{};       // DIRECT. 텍스처 부분 갱신(spec-38 GB③, Texture::updateRegion)마다 열고 바로 냄
            /// 간접 인자 하나짜리 명령 서명(spec-34 IBa): 0 정점 그리기 · 1 인덱스 그리기 · 2 디스패치. 간격은 인자 구조체 크기.
            /// 간접 용도 저장 버퍼를 처음 만들 때(tick) 만듭니다. 루트 인자를 바꾸지 않으므로 루트 서명 없이 만듭니다.
            ID3D12CommandSignature* indirectSignatures[3]{};
            /// 간격이 인자 구조체 크기와 다른 다중 간접 그리기의 명령 서명(spec-34 IBb — 서명의 ByteStride 가 간격). (꼴 0·1, 간격)마다 하나를
            /// 처음 쓸 때 만들고 장치와 함께 놓습니다. 병렬 기록이 함께 찾으므로 signatureMutex 로 지킵니다.
            struct StrideSignature {
                uint32_t kind = 0;
                uint32_t stride = 0;
                ID3D12CommandSignature* signature = nullptr;
            };
            Array<StrideSignature> strideSignatures;
            std::mutex signatureMutex;
            bool indirectFallback = false;   // YR_INDIRECT_FALLBACK=1(시험): 다중·개수를 끄고 하나씩·최대 수로
            /// 자원 표(spec-34 IBc): 바인딩 티어 2 이상(크기 없는 SRV 범위). 칸 상한은 TABLE_SLOT_CAP.
            bool textureTable() const { return bindingTier >= D3D12_RESOURCE_BINDING_TIER_2; }
            Array<ReadbackStaging> freeStaging;      // 다시 쓸 중간 버퍼(링)
            Array<PendingReadback> readbacks;        // 요청 순서

            /// 마지막 참조가 놓인 것(스테이징 포함). GPU 사용이 다 끝났으면 바로 놓고, 아니면 그래픽스 큐의 제출 칸에 매답니다.
            /// 업로드 번호도 그래픽스 큐 번호라(COPY 큐 뒤 그래픽스 큐가 기다림) 그래픽스 큐 하나만 봅니다.
            void releaseWhenDone(D3D12Object* o) {
                if(gq.attachRelease(o, yr::max(o->graphicsUse, o->uploadSerial))) return;
                delete o;
            }

            /// 끝난 칸에서 나온 것을 다시 판정합니다.
            void releaseFinished() {
                while(!gq.finished.empty()) {
                    Array<D3D12Object*> v;
                    v.swap(gq.finished);
                    for(D3D12Object* o : v) releaseWhenDone(o);
                }
            }

            /// GPU 를 쉬게 한 뒤 리소스 쪽을 전부 놓습니다(큐·펜스·디바이스는 남김). 핸들이 아직 살아 있는 것(종료 순서상
            /// Updator::finalize 가 뒤라 Updatee 가 쥔 것 등)은 GPU 쪽만 놓고, 핸들은 빈 껍데기가 됩니다(세대가 달라 isCurrent 가 거짓).
            void releaseResources() {
                openChain = nullptr;
                openChainRef = RenderPassChain{};   // 마지막 참조면 여기서 놓임
                // 작업 스레드의 기록은 끝내되 내지 않습니다(남은 예약 번호는 아래 신호가 함께 끝냄).
                waitRecording();
                pendingNodes.clear();
                if(gq.queue && gq.fence) gq.waitFor(gq.signal());
                if(upload.allocator || upload.depth) {
                    LOGWITH("Upload batch still open at device destruction; its transfers are dropped");
                    if(upload.allocator) {
                        upload.list->Close();
                        cq.freeAllocators.pushBack(upload.allocator);
                    }
                }
                for(D3D12Object* o : upload.stamps) o->uploadSerial = 0;   // 실행되지 않음 → 기다릴 것 없음
                upload.stamps.clear();
                upload.mipChains.clear();
                upload.allocator = nullptr;
                upload.depth = 0;
                recording = false;
                // 유휴이므로 제출한 것은 모두 끝났고, 제출하지 못한 기록이 쓰던 것도 이제 놓아도 됩니다.
                gq.markAllCompleted();
                cq.markAllCompleted();
                detail::GfxNodeData::releaseAll();      // 노드가 쥔 것(스왑체인·할당자·명령 목록)과 화면 패스 핸들(spec-62)
                detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의 힙을 장치보다 먼저(spec-29 GT ②a)
                gq.onSubmitted();
                releaseFinished();
                while(!gq.nextRelease.empty()) {   // 지우는 중에 딸린 것(텍스처의 기본 샘플러)이 놓일 수 있음
                    Array<D3D12Object*> v;
                    v.swap(gq.nextRelease);
                    for(D3D12Object* o : v) delete o;
                }
                if(live.count) {
                    LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                    for(D3D12Object* o = live.head; o; o = o->liveNext) o->releaseGpu();
                    lost.take(live);
                }
                samplers.clear();
                // 읽기 중간 버퍼: 기다리던 읽기는 결과 없이 DEVICE_LOST 로 콜백합니다(다음 펌프 또는 Graphics::free).
                for(ReadbackStaging& s : freeStaging) release(s.alloc);
                freeStaging.clear();
                for(PendingReadback& p : readbacks) {
                    release(p.staging.alloc);
                    p.staging = ReadbackStaging{};
                    if(p.allocator) gq.freeAllocators.pushBack(p.allocator);   // 유휴이므로 다시 써도 됨(아래 gq.destroy 가 놓음)
                    p.allocator = nullptr;
                    p.lost = true;
                }
                release(readbackList);
                release(mipList);
                release(updateList);
                for(ID3D12CommandSignature*& sig : indirectSignatures) release(sig);
                for(StrideSignature& e : strideSignatures) release(e.signature);
                strideSignatures.clear();
                for(ID3D12CommandAllocator* a : gq.freeAllocators) a->Release();   // 읽기 명령 할당자(유휴라 다 돌아와 있음)
                gq.freeAllocators.clear();
                rootSignatures.destroy();
                resolve.destroy();
                srvCpu.destroy();
                samplerCpu.destroy();
                rtvCpu.destroy();
                dsvCpu.destroy();
                cbvSrvGpu.destroy();
                samplerRing.destroy();
                release(upload.list);
                release(memory);
            }

            void releaseDevice() {
                releaseResources();
#ifndef NDEBUG
                release(infoQueue);
#endif
                gq.destroy();
                cq.destroy();
                release(rq.device5);
                rq = {};
                if(device) {
                    // 어댑터마다 디바이스는 하나라, 옛 참조가 남으면 잃은 뒤 같은 어댑터에서 새 디바이스를 얻지 못합니다(spec-62).
                    const ULONG left = device->Release();
                    device = nullptr;
                    if(left) LOGWARN("The D3D12 device still has", left, "references after its release");
                }
                bindingTier = D3D12_RESOURCE_BINDING_TIER_1;
                alphaBlendFactor = false;
            }
            ~D3D12Context() {
                releaseDevice();
                release(factory);
            }
        };
        D3D12Context* ctx{};

        bool D3D12Object::isCurrent() const { return ctx && ctx->device && generation == ctx->generation; }

        void D3D12Object::dispose() {
            YR_GFX_TICK_ONLY();
            if(!isCurrent()) {   // 디바이스와 함께 GPU 쪽은 이미 사라짐
                lost.unlink(this);
                delete this;
                return;
            }
            waitRecording();   // 병렬 기록이 이것을 쓰는 중일 수 있고, 그 기록이 쓴 번호를 찍은 뒤에 판정해야 함
            ctx->live.unlink(this);
            ctx->releaseWhenDone(this);   // 거두기는 다음 제출·생성 때. 놓을 때마다 훑지 않습니다
        }

        void drainDebugMessages() {
#ifndef NDEBUG
            if(!ctx || !ctx->infoQueue) return;
            ID3D12InfoQueue* q = ctx->infoQueue;
            const UINT64 n = q->GetNumStoredMessages();
            for(UINT64 i = 0; i < n; ++i) {
                SIZE_T size = 0;
                if(FAILED(q->GetMessage(i, nullptr, &size))) continue;
                auto msg = static_cast<D3D12_MESSAGE*>(::operator new(size));
                if(SUCCEEDED(q->GetMessage(i, msg, &size))) {
                    // 손상·오류는 엔진이 막지 못한 잘못된 사용이므로 알립니다(시험이 알림 수로 셈). 경고 이하는 로그만.
                    if(msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) YR_GFX_VALIDATION_ERROR("D3D12 debug:", static_cast<int>(msg->Severity), msg->pDescription);
                    else LOGWITH("D3D12 debug:", static_cast<int>(msg->Severity), msg->pDescription);
                }
                ::operator delete(msg);
            }
            q->ClearStoredMessages();
#endif
        }

        /// 그래픽스 큐에 신호를 걸고 그 번호를 돌려줍니다.
        uint64_t signal() {
            const uint64_t serial = ctx->gq.signal();
            ctx->gq.onSubmitted();
            return serial;
        }

        /// 그래픽스 큐의 번호가 끝날 때까지 기다립니다.
        void waitFence(uint64_t serial) {
            ctx->gq.waitFor(serial);
        }

        /// 그래픽스 큐가 쉴 때까지 기다립니다. 쌓인 노드를 먼저 내고, 모든 실행 제출 뒤에는 신호가 따르므로 마지막 번호만 기다리면
        /// 됩니다 — 새 신호를 걸지 않아서 직렬 노드가 기록하는 중(예약 번호를 찍어 둠)에 불러도 번호가 어긋나지 않습니다. COPY 큐의 제출은
        /// 늘 그래픽스 큐가 뒤따라 기다리지만, 기록 중이면 그 기다림 뒤의 신호가 아직 없으므로 COPY 큐는 따로 기다립니다.
        void waitIdle() {
            if(!ctx || !ctx->device || !ctx->gq.queue || !ctx->gq.fence) return;
            submitPending();
            waitFence(ctx->gq.submitted);
            if(ctx->cq.fence) ctx->cq.waitFor(ctx->cq.submitted);
        }

        /// 끝난 제출을 거두고, 그 칸에 매달려 있던 것을 놓습니다. 제출할 때와 생성할 때 부릅니다.
        void collectRetired() {
            ctx->gq.poll();
            ctx->cq.poll();
            ctx->releaseFinished();
        }

        bool sameLuid(const LUID& a, const LUID& b) {
            return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
        }

        bool isExcluded(const LUID& luid) {
            for(const LUID& e : ctx->excluded) if(sameLuid(e, luid)) return true;
            return false;
        }

        /// 남은 후보 중 전용 비디오 메모리가 가장 많은 하드웨어 어댑터. 없으면 nullptr. 호출자가 Release 합니다.
        IDXGIAdapter1* pickAdapter() {
            IDXGIAdapter1* best{};
            SIZE_T bestMemory = 0;
            IDXGIAdapter1* a{};
            for(UINT i = 0; ctx->factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
                DXGI_ADAPTER_DESC1 desc{};
                const bool usable = SUCCEEDED(a->GetDesc1(&desc))
                    && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                    && !isExcluded(desc.AdapterLuid);
                if(usable && (!best || desc.DedicatedVideoMemory > bestMemory)) {
                    release(best);
                    best = a;
                    bestMemory = desc.DedicatedVideoMemory;
                    a = nullptr;
                }
                release(a);
            }
            return best;
        }

        /// 디바이스가 생긴 뒤의 리소스 준비: 큐 둘·펜스, D3D12MA, 업로드 명령 목록, 디스크립터 힙, 기능 질의.
        HRESULT createResourceObjects(IDXGIAdapter1* adapter) {
            ID3D12Device* device = ctx->device;
            HRESULT hr = S_OK;
            for(QueueTimeline* q : { &ctx->gq, &ctx->cq }) {
                D3D12_COMMAND_QUEUE_DESC qd{};
                qd.Type = q == &ctx->gq ? D3D12_COMMAND_LIST_TYPE_DIRECT : D3D12_COMMAND_LIST_TYPE_COPY;
                hr = device->CreateCommandQueue(&qd, IID_PPV_ARGS(&q->queue));
                if(SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&q->fence));
                if(FAILED(hr)) return hr;
            }

            D3D12MA::ALLOCATOR_DESC ad{};
            ad.Flags = D3D12MA_RECOMMENDED_ALLOCATOR_FLAGS | D3D12MA::ALLOCATOR_FLAG_SINGLETHREADED;   // tick 스레드 전용
            ad.pDevice = device;
            ad.pAdapter = adapter;
            hr = D3D12MA::CreateAllocator(&ad, &ctx->memory);
            if(FAILED(hr)) return hr;

            // 업로드 명령 목록은 할당자가 있어야 만들어지고 열린 채로 생기므로 닫아 두고, 그 할당자는 빈 것 목록으로.
            ID3D12CommandAllocator* allocator{};
            hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&allocator));
            if(FAILED(hr)) return hr;
            ctx->cq.freeAllocators.pushBack(allocator);
            hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator, nullptr, IID_PPV_ARGS(&ctx->upload.list));
            if(FAILED(hr)) return hr;
            ctx->upload.list->Close();

            hr = ctx->srvCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->samplerCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->rtvCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->dsvCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->cbvSrvGpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, true, GPU_DESCRIPTOR_CAPACITY);
            if(SUCCEEDED(hr)) hr = ctx->samplerRing.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE);
            if(FAILED(hr)) return hr;

            // 렌더 패스는 ID3D12GraphicsCommandList4::BeginRenderPass 하나로 갑니다(사용자 2026-10-24). 이 질의를 모르는 런타임
            // (Windows 10 1809 이전)에는 그 함수도 없으므로 디바이스를 쓰지 않습니다. 티어 0 은 런타임이 흉내 내므로 받습니다.
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
            hr = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5));
            if(FAILED(hr)) {
                LOGWITH("D3D12 render passes (BeginRenderPass) need Windows 10 1809 or later; OPTIONS5 query failed:", static_cast<long>(hr));
                return hr;
            }
            ctx->renderPassTier = options5.RenderPassesTier;

            D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
            if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) {
                ctx->bindingTier = options.ResourceBindingTier;
            }
            // 런타임이 이 질의를 모르면(Agility SDK 이전) 실패하고 없는 것으로 둡니다.
            D3D12_FEATURE_DATA_D3D12_OPTIONS13 options13{};
            ctx->alphaBlendFactor = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13, &options13, sizeof(options13)))
                && options13.AlphaBlendFactorSupported;
            // ray query(spec-09a RT2): 셰이더 모델 6.5(ray query 셰이더가 *_6_5) + RaytracingTier 1.1(inline) + ID3D12Device5(빌드 크기 질의)
            D3D12_FEATURE_DATA_SHADER_MODEL sm{ D3D_SHADER_MODEL_6_5 };
            const bool sm65 = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))) && sm.HighestShaderModel >= D3D_SHADER_MODEL_6_5;
            ctx->rq.enabled = false;
            if(!sm65) ctx->rq.reason = GfxReason::API_VERSION;
            else if(options5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) ctx->rq.reason = GfxReason::DEVICE_FEATURE;
            else if(FAILED(device->QueryInterface(IID_PPV_ARGS(&ctx->rq.device5)))) ctx->rq.reason = GfxReason::API_VERSION;
            else {
                ctx->rq.enabled = true;
                ctx->rq.reason = GfxReason::NONE;
            }
            return S_OK;
        }

        /// 남은 후보로 디바이스와 리소스 준비를 만듭니다. 만들 수 없는 어댑터는 후보에서 빼고 다음으로 넘어갑니다.
        bool createDevice() {
            for(;;) {
                IDXGIAdapter1* adapter = pickAdapter();
                if(!adapter) {
                    LOGWITH("No usable hardware adapter for D3D12");
                    return false;
                }
                DXGI_ADAPTER_DESC1 desc{};
                adapter->GetDesc1(&desc);
                HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&ctx->device));
                const std::string u8Name = std::filesystem::path(desc.Description).u8string();
                const String name(u8Name.data(), u8Name.size());
                if(SUCCEEDED(hr)) {
                    ++ctx->generation;
                    hr = createResourceObjects(adapter);
                }
                release(adapter);
                if(FAILED(hr)) {
                    LOGWITH("D3D12 device creation failed on", name, static_cast<long>(hr));
                    ctx->releaseDevice();
                    ctx->excluded.pushBack(desc.AdapterLuid);
                    continue;
                }
                ctx->adapter = desc.AdapterLuid;
#ifndef NDEBUG
                if(ctx->debugLayer) ctx->device->QueryInterface(IID_PPV_ARGS(&ctx->infoQueue));
#endif
                // ---- 장치 한도 표(spec-19 GfxLimits). FL 11.0 이상(D3D12CreateDevice 의 최소)의 API 상한이라 상수입니다.
                // 리소스 하나의 크기만 VRAM 에 따른 식: min(max(128 MB, VRAM × 0.25), 2048 MB)(D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_*) ----
                {
                    GfxLimits& g = ctx->gfxLimits;
                    g = GfxLimits{};
                    const uint64_t vramMb = uint64_t(desc.DedicatedVideoMemory) >> 20;
                    const uint64_t resourceMb = yr::min<uint64_t>(yr::max<uint64_t>(D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM,
                        uint64_t(double(vramMb) * D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM)), D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM);
                    g.maxStorageBufferTotal = resourceMb << 20;
                    g.maxStorageBufferBinding = yr::min<uint64_t>(uint64_t(4) << D3D12_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP, g.maxStorageBufferTotal);   // 원시 뷰 2^27 원소 × 4
                    g.maxUniformBufferBinding = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16;   // 상수 4096 개(64 KiB)
                    g.minStorageBufferOffsetAlignment = D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT;
                    g.minUniformBufferOffsetAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
                    g.maxTexture2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    g.maxTexture3D = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
                    g.maxTextureCube = D3D12_REQ_TEXTURECUBE_DIMENSION;
                    g.maxTextureArrayLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
                    g.maxTargetWidth = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    g.maxTargetHeight = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    // 표본 수: 그 수를 RGBA8_UNORM·D32_FLOAT 로 못 하면 장치가 못 하는 것(MULTISAMPLE)으로 봅니다
                    for(uint32_t samples = 1; samples <= 8; samples *= 2) {
                        if(Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, samples)) g.colorSampleCounts |= samples;
                        if(Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, samples)) g.depthSampleCounts |= samples;
                    }
                    g.maxDispatchGroups[0] = g.maxDispatchGroups[1] = g.maxDispatchGroups[2] = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
                    g.maxWorkgroupSize[0] = D3D12_CS_THREAD_GROUP_MAX_X;
                    g.maxWorkgroupSize[1] = D3D12_CS_THREAD_GROUP_MAX_Y;
                    g.maxWorkgroupSize[2] = D3D12_CS_THREAD_GROUP_MAX_Z;
                    g.maxWorkgroupInvocations = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
                    g.maxWorkgroupSharedBytes = D3D12_CS_TGSM_REGISTER_COUNT * 4;   // 32 KiB
                    g.maxAnisotropy = D3D12_REQ_MAXANISOTROPY;
                    g.maxVertexAttributes = D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
                    g.maxVertexStride = D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES;
                    g.maxDrawIndirectCount = UINT32_MAX;   // ExecuteIndirect 의 MaxCommandCount(UINT)
                    g.maxTextureTableSlots = ctx->textureTable() ? TABLE_SLOT_CAP : 0u;   // 자원 표(spec-34 IBc)
                    {   // 시험용 YR_INDIRECT_FALLBACK=1(spec-34 IBb): 다중·개수를 끔
                        char* e = nullptr;
                        size_t len = 0;
                        ctx->indirectFallback = _dupenv_s(&e, &len, "YR_INDIRECT_FALLBACK") == 0 && e && e[0] == '1';
                        std::free(e);
                        if(ctx->indirectFallback) LOGWITH("YR_INDIRECT_FALLBACK: multi-draw and count-buffer indirect draws use the fallback");
                    }
                    if(ctx->rq.enabled) {
                        g.maxAccelInstances = D3D12_RAYTRACING_MAX_INSTANCES_PER_TOP_LEVEL_ACCELERATION_STRUCTURE;
                        g.maxAccelPrimitives = D3D12_RAYTRACING_MAX_PRIMITIVES_PER_BOTTOM_LEVEL_ACCELERATION_STRUCTURE;
                    }
                }
                LOGWITH("D3D12", name, "dedicated MB", desc.DedicatedVideoMemory >> 20, "tearing", ctx->tearing,
                    "binding tier", static_cast<int>(ctx->bindingTier), "render pass tier", static_cast<int>(ctx->renderPassTier),
                    "alpha blend factor", ctx->alphaBlendFactor, "ray query", ctx->rq.enabled ? "on" : "off", "reason", static_cast<uint32_t>(ctx->rq.reason));
#if YR_GPU_PROFILE
                {   // GPU 측정 모듈에 장치·그래픽스 큐(spec-29 GT ②a)
                    GpuProfileHost host;
                    host.d3d12Device = ctx->device;
                    host.d3d12Queue = ctx->gq.queue;
                    detail::gpuProfileDeviceCreated(host);
                }
#endif
                return true;
            }
        }

        /// 지금 어댑터를 후보에서 빼고 다음 어댑터로 디바이스를 다시 만듭니다.
        bool switchAdapter() {
            ctx->excluded.pushBack(ctx->adapter);
            waitIdle();
            drainDebugMessages();
            ctx->releaseDevice();
            if(!createDevice()) return false;
            detail::clearDeviceLost();   // 옛 디바이스 것
            return true;
        }
    }

#if YR_GPU_CAPTURE
    namespace {   // 아래 읽기 절(spec-65 FC3)
        void captureReadNow();
        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]);
    }
#endif

    bool Graphics::init(const GraphicsConfig& config) {
        if(ctx) return true;
        // 아래 도우미들이 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다.
        // 실패하면 ctx 만 비우고 돌아가고(owner 가 정리), 다 성공하면 owner 가 소유를 놓습니다.
        auto owner = makeUnique<D3D12Context>();
        ctx = owner.get();

        UINT factoryFlags = 0;
#ifndef NDEBUG
        // 디버그 레이어(그래픽 도구 선택적 기능)가 없는 PC 에서는 없이 갑니다. 디바이스보다 먼저 켜야 합니다.
        ID3D12Debug* debug{};
        if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            ctx->debugLayer = true;
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
        else {
            LOGWITH("D3D12 debug layer unavailable, continuing without it");
        }
        release(debug);
#endif
        if(FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&ctx->factory)))) {
            LOGWITH("Failed to create DXGI factory");
            ctx = nullptr;
            return false;
        }

        IDXGIFactory5* factory5{};
        if(SUCCEEDED(ctx->factory->QueryInterface(IID_PPV_ARGS(&factory5)))) {
            BOOL allow = FALSE;
            if(SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow)))) {
                ctx->tearing = allow == TRUE;
            }
        }
        release(factory5);

        if(!createDevice()) {
            ctx = nullptr;
            return false;
        }
        // 병렬 기록: 명령 목록·할당자가 노드마다라(한 노드는 한 번에 한 스레드만 기록) 스레드별로 나눌 필요가 없습니다(Vulkan 과 같음).
        if(config.recordThreads) ctx->pool = makeUnique<RecordPool>(config.recordThreads);
        owner.release();
        YR_CAPTURE(detail::gpuCaptureReadNow = captureReadNow; detail::gpuCaptureMeshSize = captureMeshSize;)
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        // 기다리던 읽기는 꼭 한 번 콜백합니다: 유휴를 기다려 끝난 것은 결과와 함께, 나머지(디바이스를 이미 놓은 것)는 DEVICE_LOST 로.
        waitIdle();
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        ctx->releaseResources();   // 노드가 쥔 것·측정 모듈의 질의 힙까지. 아래 보고에 엔진 리소스가 섞이지 않게 먼저
#ifndef NDEBUG
        // 아직 살아 있는 객체를 보고합니다. 디바이스와 이 컨텍스트가 쥔 것(큐·펜스) 외에 나오면 누수입니다.
        ID3D12DebugDevice* debug{};
        if(ctx->infoQueue && SUCCEEDED(ctx->device->QueryInterface(IID_PPV_ARGS(&debug)))) {
            debug->ReportLiveDeviceObjects(D3D12_RLDO_SUMMARY | D3D12_RLDO_IGNORE_INTERNAL);
            release(debug);
        }
#endif
        drainDebugMessages();
        delete ctx;
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        waitIdle();
    }

    // ---- 디바이스 잃음(spec-62) ----

    void detail::reclaimGraphicsDevice() {
        if(!ctx || !ctx->device) return;
        drainDebugMessages();
        ctx->releaseDevice();
    }

    detail::DeviceRecreate detail::recreateGraphicsDevice() {
        if(!ctx || ctx->device) return DeviceRecreate::FAILED;
        if(!ctx->factory->IsCurrent()) {   // 어댑터 구성이 바뀌었으면(드라이버 갱신·장치 빼기) 옛 목록이라 새로
            IDXGIFactory4* fresh{};
            if(FAILED(CreateDXGIFactory2(ctx->debugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0, IID_PPV_ARGS(&fresh)))) return DeviceRecreate::FAILED;
            release(ctx->factory);
            ctx->factory = fresh;
        }
        const size_t excluded = ctx->excluded.size();
        if(createDevice()) return DeviceRecreate::DONE;
        ctx->excluded.resize(excluded);   // 지금 못 만든 어댑터도 다음에 다시 해 보게
        return DeviceRecreate::FAILED;
    }

#ifndef NDEBUG
    // 진짜로 잃게 합니다(ID3D12Device5::RemoveDevice). 보고는 다음 펜스·표시 호출이 스스로 합니다.
    bool detail::simulateDeviceLost() {
        if(!ctx || !ctx->device) return false;
        ID3D12Device5* device5{};
        if(FAILED(ctx->device->QueryInterface(IID_PPV_ARGS(&device5)))) return false;
        device5->RemoveDevice();
        release(device5);
        return true;
    }
#endif

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 같은 그래픽스 큐 안이라 동기화 객체가 없어 비어 있습니다 ----------
    // data 는 PresentGraph(PresentData)·PassGraph(PassData)가 씁니다. 다른 GfxGraph 는 nullptr 로 둡니다.
    namespace {
        constexpr UINT SLOTS = Graphics::FRAMES_IN_FLIGHT;
        constexpr UINT BUFFER_COUNT = SLOTS + 1;
        constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_B8G8R8A8_UNORM;
        constexpr TextureFormat SCREEN_FORMAT = TextureFormat::BGRA8_UNORM;   // FORMAT 의 엔진 포맷(화면 패스의 타깃 배치)

        /// 프레임 슬롯. 그 슬롯의 마지막 제출이 끝나면(fenceValue) 할당자를 다시 씁니다.
        struct Slot {
            ID3D12CommandAllocator* allocator{};
            uint64_t fenceValue = 0;
        };

        /// 노드별 백엔드 상태의 공통 기반(PresentData·PassData). 디바이스를 놓을 때 목록으로 훑습니다(yr_gfx_node_data.h).
        using NodeData = detail::GfxNodeData;

        struct PresentData : NodeData {
            // ---- 디바이스에 딸린 것. deviceGeneration 이 ctx->generation 과 같을 때만 유효 ----
            uint32_t deviceGeneration = 0;
            Slot slots[SLOTS]{};
            uint32_t slot = 0;
            ID3D12GraphicsCommandList4* list{};   // BeginRenderPass 가 있는 판
            ID3D12DescriptorHeap* rtvHeap{};
            UINT rtvStride = 0;

            IDXGISwapChain3* swapchain{};
            ID3D12Resource* buffers[BUFFER_COUNT]{};
            HWND hwnd{};
            UINT width = 0, height = 0;
            UINT flags = 0;   // 스왑체인 생성 플래그. ResizeBuffers 에 그대로 넘깁니다
            uint32_t swapchainSerial = 0;   // 백버퍼를 (다시) 얻을 때마다 +1. 화면 패스(깊이 타깃 크기)가 따라 다시 만듦

            // ---- 화면 패스(G4d-2). 색 타깃 0 은 프레임마다 얻은 백버퍼라 패스에 넣어 주고, 깊이 타깃은 패스가 듦 ----
            RenderPass screen;
            uint32_t screenSwapchainSerial = 0;   // screen 을 만들 때의 swapchainSerial·구성 판(PresentGraph::passOptionsVersion)
            uint32_t screenOptionsVersion = 0;
            /// 구성의 표본 수를 백버퍼 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;

            bool deviceObjectsValid() const {
                return ctx && ctx->device && list && deviceGeneration == ctx->generation;
            }

            void releaseBuffers() {
                for(auto& b : buffers) release(b);
            }

            /// 스왑체인과 백버퍼를 놓습니다. GPU 가 쉬고 있어야 합니다.
            void releaseSwapchain() {
                releaseBuffers();
                release(swapchain);
            }

            /// 디바이스에 딸린 것을 전부 놓습니다. 지금 디바이스 것이면 먼저 GPU 유휴를 기다립니다.
            void releaseDeviceObjects() override {
                if(deviceObjectsValid()) waitIdle();
                screen = RenderPass{};   // 지연 해제(디바이스가 바뀌었으면 GPU 쪽은 이미 놓였고 객체만 지움)
                releaseSwapchain();
                release(rtvHeap);
                release(list);
                for(Slot& s : slots) { release(s.allocator); s.fenceValue = 0; }
                slot = 0;
            }

            ~PresentData() override { releaseDeviceObjects(); }
        };

        bool ensureDeviceObjects(PresentData& p) {
            if(p.deviceObjectsValid()) return true;
            p.releaseDeviceObjects();   // 옛 디바이스 것이면 그냥 놓음

            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            hd.NumDescriptors = BUFFER_COUNT;
            bool ok = SUCCEEDED(ctx->device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&p.rtvHeap)));
            for(Slot& s : p.slots) {
                ok = ok && SUCCEEDED(ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)));
            }
            ok = ok && SUCCEEDED(ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                p.slots[0].allocator, nullptr, IID_PPV_ARGS(&p.list)));
            if(!ok) {
                LOGWITH("Failed to create per-frame D3D12 objects");
                p.releaseDeviceObjects();
                return false;
            }
            p.list->Close();   // 기록 상태로 만들어지므로 닫아 둠
            p.rtvStride = ctx->device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            p.deviceGeneration = ctx->generation;
            return true;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle(const PresentData& p, UINT i) {
            D3D12_CPU_DESCRIPTOR_HANDLE h = p.rtvHeap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += static_cast<SIZE_T>(i) * p.rtvStride;
            return h;
        }

        bool acquireBuffers(PresentData& p) {
            for(UINT i = 0; i < BUFFER_COUNT; ++i) {
                if(FAILED(p.swapchain->GetBuffer(i, IID_PPV_ARGS(&p.buffers[i])))) return false;
                ctx->device->CreateRenderTargetView(p.buffers[i], nullptr, rtvHandle(p, i));
            }
            ++p.swapchainSerial;
            return true;
        }

        HRESULT buildSwapchain(PresentData& p, HWND hwnd, UINT width, UINT height) {
            p.releaseSwapchain();
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = width;
            sd.Height = height;
            sd.Format = FORMAT;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = BUFFER_COUNT;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            sd.Flags = ctx->tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
            IDXGISwapChain1* sc1{};
            // D3D12 의 스왑체인은 디바이스가 아니라 큐에 묶입니다.
            HRESULT hr = ctx->factory->CreateSwapChainForHwnd(ctx->gq.queue, hwnd, &sd, nullptr, nullptr, &sc1);
            if(FAILED(hr)) {
                LOGWITH("CreateSwapChainForHwnd failed:", static_cast<long>(hr));
                return hr;
            }
            hr = sc1->QueryInterface(IID_PPV_ARGS(&p.swapchain));
            release(sc1);
            if(FAILED(hr)) return hr;
            ctx->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);   // 전체화면 전환은 범위 밖
            p.hwnd = hwnd;
            p.width = width;
            p.height = height;
            p.flags = sd.Flags;
            if(!acquireBuffers(p)) {
                LOGWITH("Failed to get back buffers");
                p.releaseSwapchain();
                return E_FAIL;
            }
            return S_OK;
        }

        /// 백버퍼를 GPU 가 다 쓴 뒤에 크기를 바꿉니다.
        bool resize(PresentData& p, UINT width, UINT height) {
            waitIdle();
            p.releaseBuffers();
            const HRESULT hr = p.swapchain->ResizeBuffers(BUFFER_COUNT, width, height, FORMAT, p.flags);
            if(FAILED(hr)) {
                LOGWITH("ResizeBuffers failed:", static_cast<long>(hr));
                return false;
            }
            p.width = width;
            p.height = height;
            return acquireBuffers(p);
        }

        bool isDeviceLost(HRESULT hr) {
            return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
        }

        bool framebufferSize(const detail::NativeHandle& h, UINT* width, UINT* height) {
            if(h.width <= 0 || h.height <= 0) return false;
            *width = static_cast<UINT>(h.width);
            *height = static_cast<UINT>(h.height);
            return true;
        }

        /// 리소스 상태 전이 배리어(규칙 6). 이미지 레이아웃 전이(Vulkan)와 같은 자리입니다.
        D3D12_RESOURCE_BARRIER layoutTransitionBarrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = r;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = from;
            b.Transition.StateAfter = to;
            return b;
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<NodeData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // =====================================================================
    // 리소스 (spec-04g G4d-1: G2b~G2g 를 따라감)
    // =====================================================================
    //
    // 업로드는 COPY 큐에 스테이징(UPLOAD 힙) → 복사를 제출하고 CPU 는 기다리지 않습니다. 이어서 그래픽스 큐에 그 COPY 큐 펜스 값을
    // GPU 에서 기다리게 하고(ID3D12CommandQueue::Wait — 명령 목록 없이 큐에 바로 거는 대기, Vulkan 의 세마포어 대기 자리) 그래픽스 큐에
    // 신호를 겁니다. 그 그래픽스 큐 번호가 리소스의 업로드 번호입니다(Vulkan TQ 경로와 같음).
    //
    // 배리어가 없습니다. Vulkan 은 TQ → GQ 로 큐 소유권 해제·획득 배리어 쌍을 쳤지만, D3D12 는 상태의 암묵 승격·쇠퇴 규칙이 그 일을 합니다:
    //   - 버퍼와 텍스처는 COMMON 으로 만들고, COPY 큐의 복사가 COPY_DEST 로 암묵 승격합니다.
    //   - COPY 큐에서 쓴 리소스는 ExecuteCommandLists 가 끝나면 COMMON 으로 쇠퇴합니다.
    //   - 그래픽스 큐가 읽을 때 COMMON 에서 읽기 상태(정점·상수 버퍼, 셰이더 리소스)로 다시 암묵 승격합니다. 버퍼는 어느 상태로든,
    //     텍스처(동시 접근 아님)는 읽기 상태로만 승격되는데 여기서는 읽기뿐입니다. 저장 리소스의 쓰기(UAV)는 컴퓨트 노드가 명시로
    //     전이하고 노드 끝에 COMMON 으로 되돌립니다(G5d, 컴퓨트 노드 절).
    //
    // 갱신 가능한 버퍼는 UPLOAD 힙(CPU 가 쓰는 메모리, GENERIC_READ 고정)의 링 사본입니다. 사본마다 그래픽스 큐 번호(graphicsUse)를 들고,
    // 갱신할 때 그 번호가 끝난 사본에 씁니다. G4d-2 의 기록은 사본과 객체 둘 다의 graphicsUse 를 찍어야 합니다.

    namespace {
        /// HRESULT → 공용 결과.
        GfxResult toResult(HRESULT hr) {
            if(hr == E_OUTOFMEMORY) return GfxResult::OUT_OF_DEVICE_MEMORY;
            if(isDeviceLost(hr)) {
                detail::reportDeviceLost("resource creation", hr);
                return GfxResult::DEVICE_LOST;
            }
            return GfxResult::BACKEND_ERROR;
        }

        /// 엔진 포맷 → DXGI 포맷. 열거형 밖이면 DXGI_FORMAT_UNKNOWN.
        DXGI_FORMAT toDxgiFormat(TextureFormat format) {
            switch(format) {
                case TextureFormat::NONE: return DXGI_FORMAT_UNKNOWN;
                case TextureFormat::RGBA8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
                case TextureFormat::RGBA8_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case TextureFormat::BGRA8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
                case TextureFormat::BGRA8_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                case TextureFormat::R8_UNORM: return DXGI_FORMAT_R8_UNORM;
                case TextureFormat::RG8_UNORM: return DXGI_FORMAT_R8G8_UNORM;
                case TextureFormat::RGBA16_FLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case TextureFormat::RG16_FLOAT: return DXGI_FORMAT_R16G16_FLOAT;
                case TextureFormat::R32_UINT: return DXGI_FORMAT_R32_UINT;
                case TextureFormat::R32_SINT: return DXGI_FORMAT_R32_SINT;
                case TextureFormat::RG32_UINT: return DXGI_FORMAT_R32G32_UINT;
                case TextureFormat::RGBA32_UINT: return DXGI_FORMAT_R32G32B32A32_UINT;
                case TextureFormat::R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
                case TextureFormat::D24_UNORM_S8_UINT: return DXGI_FORMAT_D24_UNORM_S8_UINT;
                case TextureFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
                case TextureFormat::BC4_UNORM: return DXGI_FORMAT_BC4_UNORM;
                case TextureFormat::BC7_UNORM: return DXGI_FORMAT_BC7_UNORM;
                case TextureFormat::BC7_SRGB: return DXGI_FORMAT_BC7_UNORM_SRGB;
                // D3D 에 없는 압축 포맷. 열거형 안이므로 알리지 않고, 부르는 쪽이 UNSUPPORTED 로 답합니다.
                case TextureFormat::EAC_R11_UNORM:
                case TextureFormat::ETC2_RGBA8_UNORM:
                case TextureFormat::ETC2_RGBA8_SRGB:
                case TextureFormat::ASTC_4X4_UNORM:
                case TextureFormat::ASTC_4X4_SRGB: return DXGI_FORMAT_UNKNOWN;
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return DXGI_FORMAT_UNKNOWN;
        }

        /// 생성 함수 머리. 병렬 기록 콜백에서 부르면(금지) 디버그에서 알리고 실패합니다.
        bool deviceReady() {
            YR_GFX_TICK_ONLY(false);
            if(ctx && ctx->device) return true;
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return false;
        }

        uint64_t alignUp(uint64_t v, uint64_t a) { return a ? (v + a - 1) / a * a : v; }

        struct BufferCopy {
            D3D12MA::Allocation* alloc{};   // 리소스를 함께 쥠(Release 하면 리소스도 놓임)
            ID3D12Resource* resource{};     // alloc 의 것
            uint8_t* mapped{};              // 갱신 가능 버퍼만(계속 매핑)
            uint64_t graphicsUse = 0;       // 이 사본을 그래픽스 큐에서 마지막으로 쓴 번호(G4d-2 가 찍음)
            uint32_t vertexCount = 0;       // 메시: 이 사본의 그리기 개수
            uint32_t indexCount = 0;
        };

        /// Mesh·UniformBuffer·StorageBuffer 공용. 고정이면 copies[0] 하나(DEFAULT 힙, 업로드로 채움),
        /// 갱신 가능이면 링 사본(UPLOAD 힙)이고 current 가 지금 사본입니다.
        /// 유니폼 버퍼의 칸은 CBV 규칙(주소·크기 모두 256 바이트 정렬)에 맞춰 256 의 배수 간격입니다(정적·동적 모두).
        /// 저장 버퍼는 원시(raw) 뷰라 동적이면 칸 간격이 16 바이트 정렬이고(정적은 크기 그대로), 쓰는 버퍼(writable)는 고정이고
        /// UAV 를 허용해 만듭니다. 상태는 노드 사이 늘 COMMON 입니다(컴퓨트 노드 절).
        struct BufferObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            bool fixed = true;
            uint64_t size = 0;              // 사본 하나의 바이트 수
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0;
            uint32_t indexSize = 0, indexCapacity = 0;
            uint64_t indexOffset = 0;       // 인덱스 영역 시작(4 바이트 정렬)
            uint32_t positionOffset = 0;    // 가속 구조가 읽는 위치(MeshCreationOptions, 생성은 보지 않음 — createBottomLevel 이 검사)
            MeshPositionFormat positionFormat = MeshPositionFormat::FLOAT3;
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            bool dynamic = false;
            bool writable = false;          // 저장 버퍼: 셰이더가 쓰는 자리에 묶을 수 있음(UAV)
            bool indirect = false;          // 저장 버퍼: 간접 인자로 읽을 수 있음(ExecuteIndirect, spec-34 IBa)
            bool zeroed = false;            // 고정인데 처음 내용 없이 0 으로 만듦(GPU 가 채움) — 잃은 뒤 다시 0 으로 되살림(spec-62)
            /// 갱신 가능 버퍼(메시 포함)의 최신 내용. 사본을 바꿀 때 통째로 옮깁니다. 고정 유니폼 버퍼도 detail::keepsForRestore 면 있습니다.
            /// 있으면 디바이스를 잃은 뒤 되살아납니다(spec-62).
            Array<uint8_t> shadow;

            BufferObject& operator=(BufferObject&&) = default;
            /// 이미 만든 세트·쓰는 쪽이 기대하는 꼴(메시인가, 동적 자리, 갱신 가능, 쓰기, 간접 인자)이 같아야 합니다.
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<BufferObject*>(o);
                if((vertexStride != 0) != (f->vertexStride != 0) || dynamic != f->dynamic || (vertexStride == 0 && fixed != f->fixed)
                    || (writable && !f->writable) || (indirect && !f->indirect)) return false;
                *this = std::move(*f);
                *f = BufferObject{};
                return true;
            }
            ~BufferObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(uint32_t i = 0; i < copyCount; ++i) release(copies[i].alloc);
                copyCount = 0;
            }
        };

        struct StagingObject : D3D12Object {
            D3D12MA::Allocation* alloc{};

            ~StagingObject() override { releaseGpu(); }
            void releaseGpu() override { release(alloc); }
        };

        /// 그래픽스 큐 명령 할당자를 그 제출 번호가 끝날 때까지 쥐는 껍데기(업로드 뒤 밉 생성 — spec-38 GB②, submitUploads).
        /// 놓이면 할당자가 gq.freeAllocators 로 돌아갑니다(디바이스를 놓을 때도 이 껍데기가 먼저 놓이고 그 뒤 freeAllocators 가 풀림).
        struct AllocatorObject : D3D12Object {
            ID3D12CommandAllocator* allocator{};

            ~AllocatorObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(allocator) ctx->gq.freeAllocators.pushBack(allocator);
                allocator = nullptr;
            }
        };

        /// hostWrite 면 UPLOAD 힙(GENERIC_READ, 계속 매핑), 아니면 DEFAULT 힙(COMMON — 업로드가 암묵 승격으로 씀).
        /// unordered 면 UAV 를 허용합니다(쓰는 저장 버퍼, DEFAULT 힙만).
        HRESULT createD3D12Buffer(uint64_t size, bool hostWrite, D3D12MA::Allocation** alloc, uint8_t** mapped, bool unordered = false) {
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width = size;
            rd.Height = 1;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_UNKNOWN;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            rd.Flags = unordered ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
            D3D12MA::ALLOCATION_DESC ad{};
            ad.HeapType = hostWrite ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
            D3D12MA::Allocation* a{};
            HRESULT hr = ctx->memory->CreateResource(&ad, &rd, hostWrite ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON,
                nullptr, &a, IID_NULL, nullptr);
            if(FAILED(hr)) return hr;
            if(hostWrite) {
                const D3D12_RANGE none{ 0, 0 };   // CPU 가 읽지 않음
                void* p = nullptr;
                hr = a->GetResource()->Map(0, &none, &p);
                if(FAILED(hr)) {
                    a->Release();
                    return hr;
                }
                *mapped = static_cast<uint8_t*>(p);
            }
            *alloc = a;
            return S_OK;
        }

        HRESULT createBufferCopy(uint64_t size, bool hostWrite, BufferCopy* c, bool unordered = false) {
            const HRESULT hr = createD3D12Buffer(size, hostWrite, &c->alloc, &c->mapped, unordered);
            if(SUCCEEDED(hr)) c->resource = c->alloc->GetResource();
            return hr;
        }

        // ---- 업로드 ------------------------------------------------------------------------------

        struct UploadRegion {
            const void* data;
            uint64_t offset;   // 대상 버퍼(= 스테이징)의 바이트 위치
            uint64_t size;
        };

        /// 업로드 명령 목록을 엽니다(이미 열려 있으면 그대로). 할당자는 COPY 큐가 끝난 것을 다시 쓰고, 없으면 만듭니다.
        HRESULT openUploadList() {
            UploadRecorder& u = ctx->upload;
            if(u.allocator) return S_OK;
            QueueTimeline& q = ctx->cq;
            ID3D12CommandAllocator* a{};
            HRESULT hr = S_OK;
            if(!q.freeAllocators.empty()) {
                a = q.freeAllocators.back();
                q.freeAllocators.popBack();
                hr = a->Reset();
            }
            else {
                hr = ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&a));
            }
            if(SUCCEEDED(hr)) hr = u.list->Reset(a, nullptr);
            if(FAILED(hr)) {
                if(a) q.freeAllocators.pushBack(a);
                return hr;
            }
            u.allocator = a;
            return S_OK;
        }

        /// 스테이징 객체를 업로드에 매답니다: 대상과 스테이징에 제출 때 번호를 찍고, 스테이징은 그 번호가 끝나면 놓입니다.
        void stampUpload(D3D12Object* dst, UniquePtr<StagingObject> staging) {
            UploadRecorder& u = ctx->upload;
            staging->generation = ctx->generation;
            for(D3D12Object* o : { dst, static_cast<D3D12Object*>(staging.get()) }) {
                o->uploadSerial = UNSUBMITTED;
                u.stamps.pushBack(o);
            }
            ctx->releaseWhenDone(staging.release());   // 제출 전이라 nextRelease 로. 제출해 끝나면 해제
        }

        /// regions 를 스테이징에 담아 target 으로 복사하는 명령을 기록합니다. 스테이징의 배치는 대상과 같습니다.
        /// 실패하면 아무것도 기록하지 않습니다. dst 와 스테이징은 제출 때 번호가 찍힙니다.
        HRESULT recordUpload(BufferObject* dst, ID3D12Resource* target, const UploadRegion* regions, size_t count) {
            uint64_t total = 0;
            for(size_t i = 0; i < count; ++i) total = yr::max(total, regions[i].offset + regions[i].size);
            if(total == 0) return S_OK;

            auto staging = makeUnique<StagingObject>();
            uint8_t* mapped = nullptr;
            HRESULT hr = createD3D12Buffer(total, true, &staging->alloc, &mapped);
            if(FAILED(hr)) return hr;
            hr = openUploadList();
            if(FAILED(hr)) return hr;   // 스테이징은 staging 의 소멸자가 놓음

            ID3D12Resource* src = staging->alloc->GetResource();
            for(size_t i = 0; i < count; ++i) {
                std::memcpy(mapped + regions[i].offset, regions[i].data, static_cast<size_t>(regions[i].size));
                ctx->upload.list->CopyBufferRegion(target, regions[i].offset, src, regions[i].offset, regions[i].size);
            }
            stampUpload(dst, std::move(staging));
            return S_OK;
        }

        /// 열린 업로드 명령 목록을 닫아 COPY 큐에 제출하고, 그래픽스 큐가 그 펜스 값을 기다리게 한 뒤 모은 것에 그래픽스 큐 번호를 찍습니다.
        /// 열린 것이 없으면 S_OK. 직렬 노드가 기록 중이면(G4d-2) 그래픽스 큐에 신호를 따로 걸지 않고 그 노드의 예약 번호를 찍습니다.
        /// 닫기에 실패하면 기록한 전송은 실행되지 않으므로 번호 0(기다릴 것 없음)을 찍습니다.
        HRESULT submitUploads() {
            UploadRecorder& u = ctx->upload;
            if(!u.allocator) return S_OK;
            // 노드 밖이면 먼저 돈 노드 중 아직 내지 않은 것을 먼저 내 번호 순서를 지킵니다(그래프 실행 밖이면 쌓인 것이 없음).
            // 기록 중이면 그래픽스 큐의 COPY 기다림이 쌓인 노드보다 앞에 걸리지만, 그 노드들도 함께 기다릴 뿐입니다.
            if(!ctx->recording) submitPending();
            QueueTimeline& c = ctx->cq;
            QueueTimeline& g = ctx->gq;
            const HRESULT hr = u.list->Close();
            uint64_t serial = 0;
            if(SUCCEEDED(hr)) {
                ID3D12CommandList* lists[] = { u.list };
                c.queue->ExecuteCommandLists(1, lists);
                const uint64_t copySerial = c.signal();
                c.pending.back().allocators.pushBack(u.allocator);
                g.queue->Wait(c.fence, copySerial);   // 이 뒤의 그래픽스 큐 제출은 복사가 끝난 뒤에 실행됨
                if(!u.mipChains.empty()) {
                    // 밉 생성(spec-38 GB②): COPY 큐는 그리지 못하므로 복사를 기다린 그래픽스 큐에 DIRECT 목록을 따로 냅니다. 할당자는 이 업로드의
                    // 번호가 끝나면 돌아옵니다(껍데기를 stamps 에 넣어 번호를 찍음). 실패하면 밉이 정해지지 않은 채 남고 로그만 남깁니다
                    // (복사는 이미 냈으므로 텍스처 생성은 되돌리지 않음).
                    auto holder = makeUnique<AllocatorObject>();
                    HRESULT mh = S_OK;
                    if(!g.freeAllocators.empty()) {
                        holder->allocator = g.freeAllocators.back();
                        g.freeAllocators.popBack();
                        mh = holder->allocator->Reset();
                    }
                    else {
                        mh = ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&holder->allocator));
                    }
                    if(SUCCEEDED(mh)) {
                        if(ctx->mipList) mh = ctx->mipList->Reset(holder->allocator, nullptr);
                        else mh = ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, holder->allocator, nullptr, IID_PPV_ARGS(&ctx->mipList));
                    }
                    if(SUCCEEDED(mh)) {
                        for(const MipChain& m : u.mipChains) m.record(ctx->mipList);
                        mh = ctx->mipList->Close();
                    }
                    if(SUCCEEDED(mh)) {
                        ID3D12CommandList* mipLists[] = { ctx->mipList };
                        g.queue->ExecuteCommandLists(1, mipLists);
                    }
                    else {
                        LOGWITH("Failed to record mip generation after an upload; those mips stay undefined", static_cast<long>(mh));
                    }
                    holder->generation = ctx->generation;
                    holder->uploadSerial = UNSUBMITTED;
                    u.stamps.pushBack(holder.get());
                    ctx->releaseWhenDone(holder.release());
                }
                serial = ctx->recording ? ctx->recordingSerial : signal();
            }
            else {
                c.freeAllocators.pushBack(u.allocator);   // 실행하지 않았으니 바로 다시 씀
            }
            for(D3D12Object* o : u.stamps) o->uploadSerial = serial;
            u.stamps.clear();
            u.mipChains.clear();
            u.allocator = nullptr;
            g.onSubmitted();   // 실패했어도 번호 0 으로 다시 판정하면 바로 놓임(기록 중이면 아직 nextRelease 에 남음)
            collectRetired();
            return hr;
        }

        /// 생성 하나의 업로드를 마칩니다. 묶음 밖이면 바로 제출합니다.
        HRESULT finishCreationUpload() {
            return ctx->upload.depth ? S_OK : submitUploads();
        }

        // ---- 링 사본 ------------------------------------------------------------------------------

        /// GPU 가 다 읽은 사본을 고릅니다(지금 사본이 그렇다면 그대로). 모두 쓰이는 중이면 상한까지 늘리고, 그다음엔
        /// 가장 먼저 끝날 사본을 기다립니다. 고른 사본이 지금 사본과 다르면 *switched = true.
        /// 아직 제출하지 않은 기록이 쓰는 사본뿐이라 기다릴 수 없으면 false.
        bool acquireWritableCopy(BufferObject* b, uint32_t* out, bool* switched) {
            QueueTimeline& g = ctx->gq;
            if(g.isDone(b->copies[b->current].graphicsUse)) {
                *out = b->current;
                *switched = false;
                return true;
            }
            for(uint32_t i = 0; i < b->copyCount; ++i) {
                if(i != b->current && g.isDone(b->copies[i].graphicsUse)) {
                    *out = i;
                    *switched = true;
                    return true;
                }
            }
            if(b->copyCount < Graphics::MAX_RING_COPIES) {
                BufferCopy& c = b->copies[b->copyCount];
                if(SUCCEEDED(createBufferCopy(b->size, true, &c))) {
                    *out = b->copyCount++;
#if YR_GPU_PROFILE
                    if(!b->debugName.empty()) b->applyDebugName(b->debugName.cStr());   // 늘어난 링 사본에도 이름(③b)
#endif
                    *switched = true;
                    return true;
                }
                c = BufferCopy{};   // 늘리지 못하면 기다립니다
            }
            uint32_t oldest = 0;
            for(uint32_t i = 1; i < b->copyCount; ++i) {
                if(b->copies[i].graphicsUse < b->copies[oldest].graphicsUse) oldest = i;
            }
            if(!g.waitFor(b->copies[oldest].graphicsUse)) {
                YR_DEBUG_ALERT("every ring copy is used by command lists not yet submitted");
                return false;
            }
            *out = oldest;
            *switched = oldest != b->current;
            return true;
        }

        /// UPLOAD 힙은 쓰기 결합 메모리라 플러시가 필요 없습니다(Vulkan 의 vmaFlushAllocation 자리가 비어 있음).
        void writeCopy(BufferCopy& c, uint64_t offset, const void* data, uint64_t size) {
            if(size == 0) return;
            std::memcpy(c.mapped + offset, data, static_cast<size_t>(size));
        }

        bool bufferUploaded(const BufferObject* b) {
            if(!b->fixed) return true;
            if(!b->isCurrent()) return false;
            return ctx->gq.isDone(b->uploadSerial);
        }

        /// 빈 핸들이면 알리고, 잃은 디바이스의 핸들이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        BufferObject* liveBuffer(detail::GfxObject* o) {
            auto b = static_cast<BufferObject*>(o);
            if(!b || !b->isCurrent()) {
                if(b) {
                    detail::logStaleHandle(b, "Buffer");
                    if(detail::onGfxTickThread()) detail::setGfxResult(GfxResult::DEVICE_LOST);   // 그리기는 기록 스레드에서도 부름
                }
                else YR_DEBUG_ALERT("buffer handle is empty");
                return nullptr;
            }
            return b;
        }

        /// 만든 객체를 핸들에 넘길 준비.
        template<class T>
        T* adopt(UniquePtr<T> o) {
            o->generation = ctx->generation;
            ctx->live.link(o.get());
            detail::setGfxResult(GfxResult::OK);
            return o.release();
        }
    }

    void Graphics::beginUploadBatch() {
        YR_GFX_TICK_ONLY();
        if(!ctx || !ctx->device) return;
        ++ctx->upload.depth;
    }

    void Graphics::endUploadBatch() {
        YR_GFX_TICK_ONLY();
        if(!ctx || !ctx->device || ctx->upload.depth == 0) return;
        if(--ctx->upload.depth) return;
        const HRESULT hr = submitUploads();
        if(SUCCEEDED(hr)) detail::setGfxResult(GfxResult::OK);
        else detail::setGfxResult(toResult(hr), hr);
    }

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        const bool indexed = o.indices || ((!o.fixed || o.gpuWritable) && o.indexCount > 0);   // gpuWritable 은 컴퓨트가 인덱스를 써도 됨
        if(o.vertexStride == 0 || o.vertexCount == 0 || (o.fixed && !o.vertices && !o.gpuWritable)
            || (o.indices && o.indexCount == 0)
            || (indexed && o.indexSize != 2 && o.indexSize != 4)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.gpuWritable && !o.fixed) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::WRITABLE_UPDATE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->vertexStride = o.vertexStride;
        b->vertexCapacity = o.vertexCount;
        b->indexSize = indexed ? o.indexSize : 0;
        b->indexCapacity = indexed ? o.indexCount : 0;
        const uint64_t vertexBytes = uint64_t(o.vertexStride) * o.vertexCount;
        b->indexOffset = alignUp(vertexBytes, 4);
        b->size = indexed ? b->indexOffset + uint64_t(b->indexSize) * b->indexCapacity : vertexBytes;
        b->positionOffset = o.positionOffset;
        b->positionFormat = o.positionFormat;
        if(o.gpuWritable) {
            // 컴퓨트가 쓰는 메시(spec-58 AN4): 같은 버퍼가 쓰는 저장 칸 하나(Graphics::meshStorage, UAV 허용 — 노드 사이 COMMON 이고
            // 컴퓨트 노드가 UAV 로 전이했다 되돌림, 그리기는 COMMON 에서 정점·인덱스로 암묵 승격). 크기는 4 의 배수로 올림.
            b->size = alignUp(b->size, 4);
            if(b->size > ctx->gfxLimits.maxStorageBufferBinding) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
                return {};
            }
            b->writable = true;
            b->elementSize = b->elementStride = uint32_t(b->size);
            b->elementCount = 1;
        }

        BufferCopy& c = b->copies[0];
        HRESULT hr = createBufferCopy(b->size, !o.fixed, &c, o.gpuWritable);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        b->copyCount = 1;
        c.vertexCount = o.vertices || o.gpuWritable ? o.vertexCount : 0;
        c.indexCount = o.indices || (o.gpuWritable && indexed) ? o.indexCount : 0;   // gpuWritable 은 컴퓨트가 쓰니 가득으로 셈

        if(o.fixed) {
            b->zeroed = !o.vertices && !o.indices;
            Array<uint8_t> zeros;   // gpuWritable 이고 vertices 가 없으면 정점 자리는 0(인덱스도 없으면 버퍼 전체)
            if(!o.vertices) zeros.assign(size_t(o.indices ? vertexBytes : b->size), 0);
            UploadRegion regions[2] = { { o.vertices ? o.vertices : zeros.data(), 0, o.vertices || o.indices ? vertexBytes : b->size },
                                        { o.indices, b->indexOffset, uint64_t(b->indexSize) * o.indexCount } };
            hr = recordUpload(b.get(), c.resource, regions, o.indices ? 2 : 1);
            if(SUCCEEDED(hr)) hr = finishCreationUpload();
            if(FAILED(hr)) {   // 기록하지 못했거나 실행되지 않음(번호 0). 만든 것은 b 의 소멸자가 놓음
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
        }
        else {
            b->shadow.assign(static_cast<size_t>(b->size), 0);   // updateRange 가 사본을 바꿀 때 옮길 내용
            if(o.vertices) std::memcpy(b->shadow.data(), o.vertices, static_cast<size_t>(vertexBytes));
            if(o.indices) std::memcpy(b->shadow.data() + b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
            if(o.vertices) writeCopy(c, 0, o.vertices, vertexBytes);
            if(o.indices) writeCopy(c, b->indexOffset, o.indices, uint64_t(b->indexSize) * o.indexCount);
        }
        Mesh created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Mesh::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("vertexCount", vertexCount).uintArg("indexCount", indexCount);)
        waitRecording();   // 진행 중인 병렬 기록은 이 갱신 전의 값을 봄(사본 고르기도 그 기록이 쓴 번호를 본 뒤)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        if(vertexCount) std::memcpy(b->shadow.data(), vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(b->shadow.data() + b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        BufferCopy& c = b->copies[ci];
        writeCopy(c, 0, vertices, uint64_t(b->vertexStride) * vertexCount);
        writeCopy(c, b->indexOffset, indices, uint64_t(b->indexSize) * indexCount);
        c.vertexCount = vertexCount;
        c.indexCount = indexCount;
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        waitRecording();   // Mesh::update 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        const uint32_t drawVertices = b->copies[b->current].vertexCount, drawIndices = b->copies[b->current].indexCount;
        if((vertexCount && (vertexCount > drawVertices || firstVertex > drawVertices - vertexCount))
            || (indexCount && (indexCount > drawIndices || firstIndex > drawIndices - indexCount))) return false;
        if(!vertexCount && !indexCount) return true;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const uint64_t vertexAt = uint64_t(b->vertexStride) * firstVertex, vertexBytes = uint64_t(b->vertexStride) * vertexCount;
        const uint64_t indexAt = b->indexOffset + uint64_t(b->indexSize) * firstIndex, indexBytes = uint64_t(b->indexSize) * indexCount;
        if(vertexCount) std::memcpy(b->shadow.data() + vertexAt, vertices, static_cast<size_t>(vertexBytes));
        if(indexCount) std::memcpy(b->shadow.data() + indexAt, indices, static_cast<size_t>(indexBytes));
        BufferCopy& c = b->copies[ci];
        if(switched) {   // 다른 사본은 낡았을 수 있어 통째로, 그리기 개수도 지금 사본의 것
            writeCopy(c, 0, b->shadow.data(), b->size);
            c.vertexCount = drawVertices;
            c.indexCount = drawIndices;
        }
        else {
            writeCopy(c, vertexAt, vertices, vertexBytes);
            writeCopy(c, indexAt, indices, indexBytes);
        }
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    MeshByteLayout Mesh::byteLayout() const {
        MeshByteLayout l;
        const BufferObject* b = liveBuffer(get());
        if(!b) return l;
        l.vertexStride = b->vertexStride;
        l.vertexCount = b->vertexCapacity;
        l.indexOffset = b->indexSize ? static_cast<uint32_t>(b->indexOffset) : 0;
        l.indexSize = b->indexSize;
        l.indexCount = b->indexCapacity;
        l.positionOffset = b->positionOffset;
        l.positionFormat = b->positionFormat;
        l.size = static_cast<uint32_t>(alignUp(b->size, 4));
        return l;
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // CBV 하나가 볼 수 있는 크기는 4096 개의 16 바이트 상수(64 KiB)입니다.
        if(o.size > ctx->gfxLimits.maxUniformBufferBinding) {   // 상수 4096 개(64 KiB)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(alignUp(o.size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT));
        b->elementCount = o.count;
        b->size = uint64_t(b->elementStride) * o.count;

        // initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride.
        Array<UploadRegion> regions;
        if(o.initialData) {
            regions.reserve(o.count);
            for(uint32_t i = 0; i < o.count; ++i) {
                regions.pushBack({ static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, uint64_t(b->elementStride) * i, o.size });
            }
        }

        BufferCopy& c = b->copies[0];
        HRESULT hr = createBufferCopy(b->size, !o.fixed, &c);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        b->copyCount = 1;

        if(!o.fixed || detail::keepsForRestore()) {
            b->shadow.assign(static_cast<size_t>(b->size), 0);
            for(const UploadRegion& g : regions) std::memcpy(b->shadow.data() + g.offset, g.data, static_cast<size_t>(g.size));
        }
        if(o.fixed) {
            hr = recordUpload(b.get(), c.resource, regions.data(), regions.size());
            if(SUCCEEDED(hr)) hr = finishCreationUpload();
            if(FAILED(hr)) {
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
        }
        else { writeCopy(c, 0, b->shadow.data(), b->size); }
        UniformBuffer created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void UniformBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        waitRecording();   // Mesh::update 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, data, size);
        b->current = ci;
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool UniformBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        waitRecording();   // update 와 같음(검사·기다림·사본 고르기는 묶음에 한 번)
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, b->shadow.data() + at, uint64_t(b->elementStride) * (count - 1) + b->elementSize);   // 칸 사이 틈은 그림자 그대로
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    // ---- 저장 버퍼 (spec-04j G5d) -----------------------------------------------------------------
    // UniformBuffer 와 같은 꼴입니다. 셰이더에서는 원시 버퍼(ByteAddressBuffer·RWByteAddressBuffer)라 뷰가 R32_TYPELESS + RAW 이고,
    // 정적 자리는 테이블의 SRV·UAV, 동적 자리는 루트 SRV·UAV(버퍼 주소 + 칸 × 간격)입니다.

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        if(o.size == 0 || o.size % 4 || o.count == 0 || (!o.dynamic && o.count != 1)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.writable && !o.fixed) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::WRITABLE_UPDATE);
            return {};
        }
        // 원시 뷰 하나가 볼 수 있는 4 바이트 원소 수(2^27)
        if(o.size > ctx->gfxLimits.maxStorageBufferBinding) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }

        // 간접 인자: 명령 서명 셋을 처음 한 번 만듦(인자 버퍼 자체는 보통 버퍼 — 고정이면 COMMON 에서 INDIRECT_ARGUMENT 로 암묵 승격,
        // 갱신 가능이면 UPLOAD 힙이라 늘 GENERIC_READ 이고 이것이 INDIRECT_ARGUMENT 를 품음)
        if(o.indirect && !ctx->indirectSignatures[0]) {
            constexpr D3D12_INDIRECT_ARGUMENT_TYPE TYPES[3] = { D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED,
                D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH };
            constexpr UINT STRIDES[3] = { sizeof(DrawIndirectArgs), sizeof(DrawIndexedIndirectArgs), sizeof(DispatchIndirectArgs) };
            static_assert(sizeof(DrawIndirectArgs) == sizeof(D3D12_DRAW_ARGUMENTS) && sizeof(DrawIndexedIndirectArgs) == sizeof(D3D12_DRAW_INDEXED_ARGUMENTS)
                && sizeof(DispatchIndirectArgs) == sizeof(D3D12_DISPATCH_ARGUMENTS), "indirect argument layouts must match D3D12");
            ID3D12CommandSignature* made[3]{};
            HRESULT hr = S_OK;
            for(uint32_t i = 0; i < 3 && SUCCEEDED(hr); ++i) {
                D3D12_INDIRECT_ARGUMENT_DESC arg{};
                arg.Type = TYPES[i];
                D3D12_COMMAND_SIGNATURE_DESC desc{};
                desc.ByteStride = STRIDES[i];
                desc.NumArgumentDescs = 1;
                desc.pArgumentDescs = &arg;
                hr = ctx->device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&made[i]));
            }
            if(FAILED(hr)) {
                for(ID3D12CommandSignature*& sig : made) release(sig);
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
            for(uint32_t i = 0; i < 3; ++i) ctx->indirectSignatures[i] = made[i];
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->writable = o.writable;
        b->indirect = o.indirect;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(o.dynamic ? alignUp(o.size, D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT) : o.size);
        b->elementCount = o.count;
        b->size = uint64_t(b->elementStride) * o.count;
        if(b->size > ctx->gfxLimits.maxStorageBufferTotal) {   // 리소스 하나의 크기(VRAM 에 따른 식, 2 GiB 이하)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }

        // 처음 내용: initialData 는 칸 사이 틈 없이 size × count 바이트. 없으면 0(고정이면 0 을 올림).
        b->zeroed = !o.initialData && o.fixed;
        Array<uint8_t> zeros;
        if(!o.initialData && o.fixed) zeros.assign(size_t(o.size) * o.count, 0);
        const uint8_t* init = o.initialData ? static_cast<const uint8_t*>(o.initialData) : zeros.empty() ? nullptr : zeros.data();
        Array<UploadRegion> regions;
        if(init) {
            regions.reserve(o.count);
            for(uint32_t i = 0; i < o.count; ++i) {
                regions.pushBack({ init + size_t(o.size) * i, uint64_t(b->elementStride) * i, o.size });
            }
        }

        BufferCopy& c = b->copies[0];
        HRESULT hr = createBufferCopy(b->size, !o.fixed, &c, o.writable);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        b->copyCount = 1;

        if(o.fixed) {
            hr = recordUpload(b.get(), c.resource, regions.data(), regions.size());
            if(SUCCEEDED(hr)) hr = finishCreationUpload();
            if(FAILED(hr)) {
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
        }
        else {
            b->shadow.assign(static_cast<size_t>(b->size), 0);
            for(const UploadRegion& g : regions) std::memcpy(b->shadow.data() + g.offset, g.data, static_cast<size_t>(g.size));
            writeCopy(c, 0, b->shadow.data(), b->size);
        }
        StorageBuffer created(adopt(std::move(b)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void StorageBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    StorageBuffer Graphics::meshStorage(const Mesh& mesh) {
        YR_GFX_TICK_ONLY({});
        auto b = mesh ? static_cast<BufferObject*>(mesh.get()) : nullptr;
        if(!b || !b->isCurrent() || !b->writable) {   // 메시의 writable 은 gpuWritable 일 때만 섬
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        ++b->refs;   // 같은 객체를 두 핸들이 함께 듦(놓기는 마지막 핸들)
        detail::setGfxResult(GfxResult::OK);
        return StorageBuffer(b);
    }

    bool StorageBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        waitRecording();   // Mesh::update 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, data, size);
        b->current = ci;
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool StorageBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        waitRecording();   // UniformBuffer::updateRange 와 같음
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        BufferCopy& c = b->copies[ci];
        if(switched) writeCopy(c, 0, b->shadow.data(), b->size);   // 다른 사본은 낡았을 수 있어 통째로
        else writeCopy(c, at, b->shadow.data() + at, uint64_t(b->elementStride) * (count - 1) + b->elementSize);   // 칸 사이 틈은 그림자 그대로
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool StorageBuffer::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04g G4d-1, G2d 를 따라감)
    // =====================================================================
    //
    // 셰이더에 보이는 디스크립터는 세트가 갖습니다(CBV/SRV 는 세트를 만들 때 영구 자리, 샘플러는 그리기 때 링으로 복사 — 사용자 2026-10-24).
    // 그래서 텍스처와 샘플러는 셰이더에 안 보이는 힙에 원본 디스크립터 하나씩만 두고, 세트가 그것을 복사해 갑니다.

    namespace {
        struct SamplerObject : D3D12Object {
            DescriptorAllocator::Range descriptor;   // samplerCpu 의 칸 하나
            SamplerCreationOptions options;          // 같은 옵션이면 이 객체를 다시 씀

            SamplerObject& operator=(SamplerObject&&) = default;
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<SamplerObject*>(o);
                *this = std::move(*f);
                *f = SamplerObject{};
                return true;
            }
            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(descriptor.block) ctx->samplerCpu.free(&descriptor);
            }
        };

        /// 텍스처. 데이터로 만든 것은 늘 COMMON 이고 읽을 때 암묵 승격됩니다(위 머리 주석). 렌더 타깃(G4d-2)은 sampledAfter 일 때만 SRV 가 있습니다.
        /// 저장 텍스처(G5d)는 UAV 원본이 더 있고, 노드 사이 늘 COMMON 입니다(컴퓨트 노드가 쓰는 동안만 UAV — 컴퓨트 노드 절).
        struct TextureObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            D3D12MA::Allocation* alloc{};
            ID3D12Resource* resource{};              // alloc 의 것
            DescriptorAllocator::Range srv;          // srvCpu 의 칸 하나. 없으면 빈 묶음
            DescriptorAllocator::Range uav;          // 저장 텍스처: srvCpu 의 칸 밉 수만큼(밉 m 의 쓰는 자리 — 층·z 통째, spec-04r G10). 없으면 빈 묶음
            DescriptorAllocator::Range mipSrv;       // 저장 텍스처의 밉이 2 이상: 밉마다 SRV(읽기 전용 저장 자리). 없으면 빈 묶음(srv 를 씀)
            DescriptorAllocator::Range clearUav;     // 정수 색 타깃(spec-04r G10c): 지우기 UAV 의 셰이더에 보이는 칸(원본은 uav). 없으면 빈 묶음
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            TextureFormat engineFormat = TextureFormat::NONE;   // 저장 텍스처 자리의 포맷 한정자와 대조
            uint32_t width = 0, height = 0, mipLevels = 1, layers = 1;
            uint32_t depth = 1;       // TEXTURE_3D 의 z 칸 수(그 밖 1)
            bool storage = false;
            bool arrayType = false;   // TEXTURE_2D_ARRAY 로 만듦(저장 자리의 image2DArray 대조, spec-04r G10)
            bool volume = false;      // TEXTURE_3D 로 만듦(자원 표는 2D 만 받음, spec-34 IBc)
            bool target = false;      // 패스 타깃(상태는 아래 state 가 따라감 — 타깃 공유로 패스 여럿이 같은 리소스를 쓸 수 있음)
            D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;   // 패스 타깃: 기록 순서대로 따라가는 지금 상태
            bool keptSamples = false; // MSAA 본체를 keepSamples 로 만듦(LOAD·공유 가능)
            bool msRead = false;      // MSAA 본체를 셰이더가 읽을 수 있음(깊이는 TYPELESS·DENY_SHADER_RESOURCE 없음)
            bool shared = false;      // 다른 패스가 shareFrom 으로 빌렸음(이 리소스를 쓰는 노드는 직렬로 기록 — 상태 추적이 기록 순서를 따름)
            /// TextureCreationOptions::renderTarget(spec-38 GB①): 패스가 (layer, mip) 하나에 RTV·DSV 를 만들어 그립니다. 노드 밖 상태(state)는
            /// 색이면 COMMON(읽기는 암묵 승격, 노드 경계에서 쇠퇴 — 데이터 텍스처와 같음), 깊이면 SHADER_READ 고정(깊이 리소스는 암묵 승격이
            /// 없어 명시 상태로 둠)이고, 패스는 그 하위 자원만 state → 그리기 상태 → state 로 명시 전이합니다(state 는 바뀌지 않음).
            bool renderTarget = false;
            /// TextureCreationOptions::generateMips(spec-38 GB②): 밉 m 을 그리는 뷰(MipChain). 층 우선으로 (층, 밉 m = 1 ~) 마다 한 칸 —
            /// SRV 는 밉 m-1 의 층 하나 2D 배열 뷰(셰이더에 보이는 힙), RTV 는 밉 m. 밉이 1 이면 비어 있음.
            bool generateMips = false;
            DescriptorAllocator::Range mipGenSrv;    // cbvSrvGpu
            DescriptorAllocator::Range mipGenRtv;    // rtvCpu
            ID3D12PipelineState* mipPso{};           // ctx->resolve 의 MIP_BOX PSO(디바이스 수명 — 여기서 놓지 않음)
            bool updatable = false;   // TextureCreationOptions::updatable(spec-38 GB③) — Texture::updateRegion 을 받음
            bool stencilSampledAfter = false;   // TextureCreationOptions::stencilSampledAfter(spec-38 GB④) — Texture::stencil() 을 받음
            /// 스텐실 보기(spec-38 GB④): 리소스를 갖지 않고(resource 는 owner 의 것을 비추기만 — alloc 없음) 스텐실 면(평면 1) SRV 하나만
            /// 둡니다(X24_TYPELESS_G8_UINT, G → R 성분 매핑이라 셰이더의 .r 이 스텐실). owner 의 참조를 쥐어 원래 텍스처가 함께 삽니다.
            /// 상태는 owner 가 따라갑니다(이 객체의 state 는 쓰지 않음). 세트에는 정수(UINT) 텍스처로 들어갑니다.
            bool stencilOnly = false;
            Texture owner;
            /// 이 텍스처의 스텐실 보기(Texture::stencil 이 처음에 만들고 다시 돌려줌). 참조를 쥐지 않습니다(보기가 이것을 쥐므로 고리) —
            /// 보기의 마지막 참조가 놓일 때 Texture::disposeValue 가 비웁니다.
            TextureObject* stencilView = nullptr;
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠
            /// 되살린 렌더 타깃(spec-62): 아직 아무것도 그리지 않은 하위 자원(층 × 밉 수 + 밉)이 1. 처음 쓰는 패스가 LOAD 면 지움 값으로
            /// 시작합니다. 되살린 적이 없으면 비어 있음.
            Array<uint8_t> noContent;

            TextureObject& operator=(TextureObject&&) = default;
            /// 패스 타깃은 재료(TargetRecipe)가 되살리고, 스텐실 보기는 스텐실 보기끼리, 데이터 텍스처는 세트가 읽는 꼴이 같아야 합니다(큐브는 배열이 아닌 층 6).
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<TextureObject*>(o);
                if(stencilOnly != f->stencilOnly || arrayType != f->arrayType || (!stencilOnly && (target || f->target || volume != f->volume || storage != f->storage
                    || (!arrayType && layers != f->layers) || formatBaseType(engineFormat) != formatBaseType(f->engineFormat)))) return false;
                TextureObject* const view = stencilView;   // 스텐실 보기는 이것을 가리킨 채 따로 되살아남
                *this = std::move(*f);
                stencilView = view;
                *f = TextureObject{};
                return true;
            }
            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(mipGenSrv.block) ctx->cbvSrvGpu.free(&mipGenSrv);
                if(mipGenRtv.block) ctx->rtvCpu.free(&mipGenRtv);
                mipPso = nullptr;
                if(srv.block) ctx->srvCpu.free(&srv);
                if(uav.block) ctx->srvCpu.free(&uav);
                if(mipSrv.block) ctx->srvCpu.free(&mipSrv);
                if(clearUav.block) ctx->cbvSrvGpu.free(&clearUav);
                release(alloc);
                resource = nullptr;
            }
        };

        /// 패스·사슬이 만든 타깃 텍스처의 재료(spec-62 4단계). 텍스처마다 하나씩이라 여러 패스가 함께 쓰는(shareFrom) 것도 앱이 따로 쥔 것도 한 번에
        /// 됩니다. 뷰 중 RTV·DSV 는 패스가 자기 칸에 다시 만듭니다. 그린 내용은 돌아오지 않습니다(TextureObject::noContent).
        class TargetRecipe final : public detail::GfxRecipe {
        public:
            /// clear 는 최적 지울 값(정수 타깃은 nullptr), srv 는 셰이더가 읽지 않으면 nullptr.
            TargetRecipe(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, const D3D12_SHADER_RESOURCE_VIEW_DESC* srv)
                : GfxRecipe(0), desc(desc), state(state), hasClear(clear != nullptr), hasSrv(srv != nullptr) {
                if(clear) this->clear = *clear;
                if(srv) srvDesc = *srv;
            }
            bool remake(detail::GfxObject* o) const override {
                auto t = static_cast<TextureObject*>(o);
                D3D12MA::ALLOCATION_DESC ad{};
                ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
                ad.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;
                HRESULT hr = ctx->memory->CreateResource(&ad, &desc, state, hasClear ? &clear : nullptr, &t->alloc, IID_NULL, nullptr);
                if(SUCCEEDED(hr)) t->resource = t->alloc->GetResource();
                if(SUCCEEDED(hr) && hasSrv) hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
                const bool clearByUav = (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0;   // 정수 타깃(makeTarget)
                if(SUCCEEDED(hr) && clearByUav) hr = ctx->srvCpu.allocate(ctx->device, 1, &t->uav);
                if(SUCCEEDED(hr) && clearByUav) hr = ctx->cbvSrvGpu.allocate(ctx->device, 1, &t->clearUav);
                if(FAILED(hr)) {
                    t->releaseGpu();
                    detail::setGfxResult(toResult(hr), hr);
                    return false;
                }
                if(hasSrv) ctx->device->CreateShaderResourceView(t->resource, &srvDesc, ctx->srvCpu.cpu(t->srv, 0));
                if(clearByUav) {
                    ctx->device->CreateUnorderedAccessView(t->resource, nullptr, nullptr, ctx->srvCpu.cpu(t->uav, 0));
                    ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(t->clearUav, 0), ctx->srvCpu.cpu(t->uav, 0), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                }
                t->state = state;
                t->uploadSerial = t->graphicsUse = 0;
                ctx->live.revive(t, lost, ctx->generation);
                return true;
            }
        private:
            D3D12_RESOURCE_DESC desc;
            D3D12_RESOURCE_STATES state;
            D3D12_CLEAR_VALUE clear{};
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            bool hasClear, hasSrv;
        };

        /// owner(D24S8 TYPELESS, 표본 1 — 패스의 깊이 타깃이나 stencilSampledAfter 텍스처)의 스텐실 보기(spec-38 GB④). 모든 층·밉의 평면 1
        /// SRV 이고, 뷰 종류는 owner 가 2D 면 2D, 2D 배열·큐브면 2D 배열(큐브는 면 6 층 — 정수 텍스처는 HLSL 에서 큐브로 읽을 길이
        /// 없음). 기본 샘플러는 가장 가까운 점(정수). 참조 하나를 든 객체를 돌려주고
        /// (부르는 쪽이 Texture 로 감쌈), 실패하면 nullptr(결과는 남김).
        TextureObject* createStencilView(const Texture& owner) {
            auto ot = static_cast<const TextureObject*>(owner.get());
            auto t = makeUnique<TextureObject>();
            t->resource = ot->resource;   // 놓지 않음(alloc 이 비어 있어 releaseGpu 가 건드리지 않음)
            t->target = ot->target;
            t->format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
            t->engineFormat = ot->engineFormat;
            t->width = ot->width;
            t->height = ot->height;
            t->mipLevels = ot->mipLevels;
            t->layers = ot->layers;
            t->arrayType = ot->arrayType || ot->layers > 1;   // 큐브도 2D 배열
            t->uploadSerial = ot->uploadSerial;
            t->stencilOnly = true;
            t->owner = owner;
            SamplerCreationOptions so{};
            so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
            t->defaultSampler = Graphics::createSampler(so);
            if(!t->defaultSampler) return nullptr;   // 결과는 createSampler 가 남김
            const HRESULT hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
            if(FAILED(hr)) {
                detail::setGfxResult(toResult(hr), hr);
                return nullptr;
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
            vd.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
            vd.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
                D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1, D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
                D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
            if(t->arrayType) {
                vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                vd.Texture2DArray.MipLevels = ot->mipLevels;
                vd.Texture2DArray.ArraySize = ot->layers;
                vd.Texture2DArray.PlaneSlice = 1;
            }
            else {
                vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                vd.Texture2D.MipLevels = ot->mipLevels;
                vd.Texture2D.PlaneSlice = 1;
            }
            ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
            return adopt(std::move(t));
        }

        void MipChain::record(ID3D12GraphicsCommandList* list) const {
            auto t = static_cast<TextureObject*>(texture);
            const uint32_t mips = t->mipLevels;
            ID3D12DescriptorHeap* heaps[] = { ctx->cbvSrvGpu.blocks[0]->heap };
            list->SetDescriptorHeaps(1, heaps);
            list->SetGraphicsRootSignature(ctx->resolve.root);
            list->SetPipelineState(t->mipPso);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = t->resource;
            for(uint32_t layer = firstLayer; layer < firstLayer + layerCount; ++layer) {
                const UINT base = layer * mips;   // 서브리소스 = 밉 + 층 × 밉 수
                // 밉 0: 노드 밖 상태 → 셰이더 읽기
                b.Transition.Subresource = base;
                b.Transition.StateBefore = t->state;
                b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                list->ResourceBarrier(1, &b);
                for(uint32_t m = 1; m < mips; ++m) {
                    // 밉 m: 노드 밖 상태 → 그리기, 그린 뒤 셰이더 읽기(다음 밉의 원본)
                    b.Transition.Subresource = base + m;
                    b.Transition.StateBefore = t->state;
                    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                    list->ResourceBarrier(1, &b);
                    const uint32_t w = yr::max(1u, t->width >> m), h = yr::max(1u, t->height >> m);
                    const D3D12_VIEWPORT vp{ 0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f };
                    const D3D12_RECT sc{ 0, 0, LONG(w), LONG(h) };
                    list->RSSetViewports(1, &vp);
                    list->RSSetScissorRects(1, &sc);
                    const uint32_t i = layer * (mips - 1) + (m - 1);
                    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = ctx->rtvCpu.cpu(t->mipGenRtv, i);
                    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                    list->SetGraphicsRootDescriptorTable(0, ctx->cbvSrvGpu.gpu(t->mipGenSrv, i));
                    list->DrawInstanced(3, 1, 0, 0);
                    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    list->ResourceBarrier(1, &b);
                }
                // 끝: 그 층의 모든 밉을 셰이더 읽기 → 노드 밖 상태로
                for(uint32_t m = 0; m < mips; ++m) {
                    b.Transition.Subresource = base + m;
                    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    b.Transition.StateAfter = t->state;
                    list->ResourceBarrier(1, &b);
                }
            }
        }
    }

    // ---- 샘플러 --------------------------------------------------------------------------------

    Sampler Graphics::createSampler(const SamplerCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        if(o.maxAnisotropy == 0 || !(o.minLod <= o.maxLod)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 같은 옵션이면 있는 것을 돌려줍니다(샘플러 힙 한도 대비). 만드는 쪽이 카운터를 올려서 넘깁니다.
        for(D3D12Object* v : ctx->samplers) {
            auto s = static_cast<SamplerObject*>(v);
            if(s->options == o) {
                ++s->refs;
                detail::setGfxResult(GfxResult::OK);
                Sampler created(s);
                YR_CAPTURE(cap.resourceArg("resource", created).sent();)
                return created;
            }
        }

        // 열거형 → D3D12 값 표. 칸 수는 열거형의 마지막 값으로 맞춥니다.
        constexpr D3D12_FILTER_TYPE FILTERS[] = { D3D12_FILTER_TYPE_POINT, D3D12_FILTER_TYPE_LINEAR };
        constexpr D3D12_TEXTURE_ADDRESS_MODE ADDRESS_MODES[] = {
            D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_MIRROR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP };
        constexpr D3D12_COMPARISON_FUNC COMPARE_OPS[] = {
            D3D12_COMPARISON_FUNC_NEVER, D3D12_COMPARISON_FUNC_LESS, D3D12_COMPARISON_FUNC_EQUAL, D3D12_COMPARISON_FUNC_LESS_EQUAL,
            D3D12_COMPARISON_FUNC_GREATER, D3D12_COMPARISON_FUNC_NOT_EQUAL, D3D12_COMPARISON_FUNC_GREATER_EQUAL, D3D12_COMPARISON_FUNC_ALWAYS };
        static_assert(std::size(FILTERS) == static_cast<size_t>(Filter::LINEAR) + 1, "Filter");
        static_assert(std::size(ADDRESS_MODES) == static_cast<size_t>(AddressMode::CLAMP_TO_EDGE) + 1, "AddressMode");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        if(static_cast<size_t>(o.magFilter) >= std::size(FILTERS) || static_cast<size_t>(o.minFilter) >= std::size(FILTERS)
            || static_cast<size_t>(o.mipFilter) >= std::size(FILTERS)
            || static_cast<size_t>(o.addressU) >= std::size(ADDRESS_MODES) || static_cast<size_t>(o.addressV) >= std::size(ADDRESS_MODES)
            || static_cast<size_t>(o.addressW) >= std::size(ADDRESS_MODES)
            || (o.compare && static_cast<size_t>(o.compareOp) >= std::size(COMPARE_OPS))) {
            YR_DEBUG_ALERT("enum value out of range in SamplerCreationOptions");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // 이방성은 축소·확대·밉 거르기를 모두 이방성으로 바꿉니다(D3D11 과 같은 필터 조합). 상한 16 으로 줄입니다.
        D3D12_SAMPLER_DESC sd{};
        const D3D12_FILTER_REDUCTION_TYPE reduction = o.compare ? D3D12_FILTER_REDUCTION_TYPE_COMPARISON : D3D12_FILTER_REDUCTION_TYPE_STANDARD;
        if(o.maxAnisotropy > 1) {
            sd.Filter = static_cast<D3D12_FILTER>(D3D12_ENCODE_ANISOTROPIC_FILTER(reduction));
            sd.MaxAnisotropy = yr::min<UINT>(o.maxAnisotropy, ctx->gfxLimits.maxAnisotropy);
        }
        else {
            sd.Filter = static_cast<D3D12_FILTER>(D3D12_ENCODE_BASIC_FILTER(FILTERS[static_cast<size_t>(o.minFilter)],
                FILTERS[static_cast<size_t>(o.magFilter)], FILTERS[static_cast<size_t>(o.mipFilter)], reduction));
            sd.MaxAnisotropy = 1;
        }
        sd.AddressU = ADDRESS_MODES[static_cast<size_t>(o.addressU)];
        sd.AddressV = ADDRESS_MODES[static_cast<size_t>(o.addressV)];
        sd.AddressW = ADDRESS_MODES[static_cast<size_t>(o.addressW)];
        sd.ComparisonFunc = o.compare ? COMPARE_OPS[static_cast<size_t>(o.compareOp)] : D3D12_COMPARISON_FUNC_NEVER;
        sd.MinLOD = o.minLod;
        sd.MaxLOD = o.maxLod;   // 경계 색 자르기는 두지 않으므로 BorderColor 는 쓰이지 않음

        auto s = makeUnique<SamplerObject>();
        s->options = o;
        const HRESULT hr = ctx->samplerCpu.allocate(ctx->device, 1, &s->descriptor);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        ctx->device->CreateSampler(&sd, ctx->samplerCpu.cpu(s->descriptor, 0));
        ctx->samplers.pushBack(s.get());
        Sampler created(adopt(std::move(s)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Sampler::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        YR_GFX_TICK_ONLY();
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        auto s = static_cast<D3D12Object*>(get());
        if(s->isCurrent()) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(yr::find(v.begin(), v.end(), s));
        }
        s->dispose();
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        const DXGI_FORMAT format = toDxgiFormat(o.format);
        const uint32_t blockW = formatBlockWidth(o.format), blockH = formatBlockHeight(o.format);
        const bool cube = o.type == TextureType::CUBE;
        const bool array = o.type == TextureType::TEXTURE_2D_ARRAY;
        const bool volume = o.type == TextureType::TEXTURE_3D;
        if(o.type != TextureType::TEXTURE_2D && !cube && !array && !volume) {
            YR_DEBUG_ALERT("unknown TextureType", static_cast<uint32_t>(o.type));
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t maxMips = 1;
        for(uint32_t d = yr::max({ o.width, o.height, volume ? o.depth : 1u }); d > 1; d >>= 1) ++maxMips;
        // D3D 에 없는 압축 포맷(ETC2·EAC·ASTC)은 열거형 안이라 인자 오류가 아니라 아래에서 UNSUPPORTED 입니다.
        if((format == DXGI_FORMAT_UNKNOWN && !isCompressedFormat(o.format)) || o.width == 0 || o.height == 0 || (!o.data && !o.storage && !o.renderTarget && !o.updatable)
            || o.mipLevels == 0 || o.mipLevels > maxMips || (cube && o.width != o.height)
            || (array ? o.arrayLayers == 0 : o.arrayLayers != 1) || (volume ? o.depth == 0 : o.depth != 1)
            || o.width % blockW != 0 || o.height % blockH != 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 깊이 텍스처는 패스 타깃(renderTarget, spec-38 GB①)으로만 생깁니다. 데이터에서 올리는 길·부분 갱신(GB③)은 두지 않습니다.
        const bool depthFormat = isDepthFormat(o.format);
        if(depthFormat && (!o.renderTarget || o.updatable)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEPTH_TEXTURE);
            return {};
        }
        if(o.renderTarget && (o.storage || (depthFormat && o.data))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        if(o.renderTarget && volume) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_TARGET);
            return {};
        }
        // 스텐실 읽기(spec-38 GB④): renderTarget 인 D24S8 만(평면 1 SRV)
        if(o.stencilSampledAfter && (!o.renderTarget || o.format != TextureFormat::D24_UNORM_S8_UINT)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.renderTarget && !supportsFormat(o.format, depthFormat ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, depthFormat ? GfxReason::FORMAT_DEPTH_TARGET : GfxReason::FORMAT_COLOR_TARGET);
            return {};
        }
        // 밉 생성(spec-38 GB②): 2D·큐브·2D 배열, 그릴 수 있는 포맷만(그리기 길 — MipChain)
        if(o.generateMips && (volume || !supportsFormat(o.format, FormatUsage::GENERATE_MIPS))) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MIP_GENERATION);
            return {};
        }
        // 깊이(renderTarget)는 TYPELESS 로 만들고 색 포맷 뷰로 읽음(패스의 sampledAfter 깊이와 같은 짝 — makeTarget). 지원 검사는 그 뷰 포맷으로
        DXGI_FORMAT resourceFormat = format, srvFormat = format;
        if(o.format == TextureFormat::D24_UNORM_S8_UINT) { resourceFormat = DXGI_FORMAT_R24G8_TYPELESS; srvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; }
        else if(o.format == TextureFormat::D32_FLOAT) { resourceFormat = DXGI_FORMAT_R32_TYPELESS; srvFormat = DXGI_FORMAT_R32_FLOAT; }
        if(volume && isCompressedFormat(o.format)) {   // 3D 압축은 받지 않음(yr_gfx_resource.h TEXTURE_3D)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        const uint32_t maxDim = cube ? ctx->gfxLimits.maxTextureCube : volume ? ctx->gfxLimits.maxTexture3D : ctx->gfxLimits.maxTexture2D;
        if(o.width > maxDim || o.height > maxDim || (volume && o.depth > maxDim)
            || (array && o.arrayLayers > ctx->gfxLimits.maxTextureArrayLayers)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_SIZE);
            return {};
        }
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{ srvFormat };
        const D3D12_FORMAT_SUPPORT1 need = (cube ? D3D12_FORMAT_SUPPORT1_TEXTURECUBE : volume ? D3D12_FORMAT_SUPPORT1_TEXTURE3D
            : D3D12_FORMAT_SUPPORT1_TEXTURE2D)
            | (formatBaseType(o.format) != ShaderBaseType::FLOAT ? D3D12_FORMAT_SUPPORT1_SHADER_LOAD : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);   // 정수는 읽기만(G10c)
        if(format == DXGI_FORMAT_UNKNOWN || FAILED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs)))
            || (fs.Support1 & need) != need) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(o.storage && cube) {   // 2D 배열·밉은 spec-04r G10
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_TEXTURE_TYPE);
            return {};
        }
        if(o.storage && !supportsFormat(o.format, FormatUsage::STORAGE)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_STORAGE);
            return {};
        }

        auto t = makeUnique<TextureObject>();
        t->format = format;
        t->engineFormat = o.format;
        t->storage = o.storage;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->stencilSampledAfter = o.stencilSampledAfter;
        t->arrayType = array;
        t->width = o.width;
        t->height = o.height;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : array ? o.arrayLayers : 1;
        t->depth = volume ? o.depth : 1;
        t->volume = volume;
        // 정수 포맷(spec-04r G10c)은 거를 수 없어 기본 샘플러가 가장 가까운 점이고, 거르는 기본 샘플러를 주면 MISMATCH 입니다
        // (GL 계열은 거르는 샘플러가 붙으면 정수 텍스처가 불완전해 texelFetch 가 0 을 읽음).
        SamplerCreationOptions intSampler{};
        if(formatBaseType(o.format) != ShaderBaseType::FLOAT) {
            intSampler.magFilter = intSampler.minFilter = intSampler.mipFilter = Filter::NEAREST;
            if(o.defaultSampler) {
                const SamplerCreationOptions& so = static_cast<const SamplerObject*>(o.defaultSampler.get())->options;
                if(so.magFilter != Filter::NEAREST || so.minFilter != Filter::NEAREST || so.mipFilter != Filter::NEAREST || so.maxAnisotropy > 1 || so.compare) {
                    LOGWITH("Texture: an integer format texture got a filtering default sampler");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SAMPLE_TYPE);
                    return {};
                }
            }
        }
        t->defaultSampler = o.defaultSampler ? o.defaultSampler : Graphics::createSampler(intSampler);
        if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김

        // 텍스처(DEFAULT 힙, COMMON)와 SRV 원본. 실패하면 만든 것까지 t 의 소멸자가 놓습니다.
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = volume ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = o.width;
        rd.Height = o.height;
        rd.DepthOrArraySize = static_cast<UINT16>(volume ? t->depth : t->layers);
        rd.MipLevels = static_cast<UINT16>(o.mipLevels);
        rd.Format = resourceFormat;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags = o.storage ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        // 패스 타깃(spec-38 GB①): 그리기 허용 표시, 정수 색은 지우기 UAV 허용도(makeTarget 의 정수 타깃과 같음). 전용 할당(makeTarget 과 같은 선택 —
        // 전용 할당의 타깃 리소스는 첫 사용 전 초기화(Clear·Discard)가 필요 없음). 노드 밖 상태는 TextureObject::renderTarget 주석
        const bool integerTarget = o.renderTarget && !depthFormat && formatBaseType(o.format) != ShaderBaseType::FLOAT;
        if(o.renderTarget) rd.Flags = depthFormat ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if(integerTarget) rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if(o.generateMips) rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;   // 밉 m 에 그림(MipChain) — 할당도 전용(아래, 첫 그리기 전 초기화 불요)
        t->state = depthFormat ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON;
        D3D12MA::ALLOCATION_DESC ad{};
        ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        if(o.renderTarget || o.generateMips) ad.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;
        HRESULT hr = ctx->memory->CreateResource(&ad, &rd, t->state, nullptr, &t->alloc, IID_NULL, nullptr);
        if(SUCCEEDED(hr)) {
            t->resource = t->alloc->GetResource();
            hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
        }
        if(SUCCEEDED(hr) && o.storage) hr = ctx->srvCpu.allocate(ctx->device, o.mipLevels, &t->uav);
        if(SUCCEEDED(hr) && o.storage && o.mipLevels > 1) hr = ctx->srvCpu.allocate(ctx->device, o.mipLevels, &t->mipSrv);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.Format = srvFormat;
        vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(cube) {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            vd.TextureCube.MipLevels = o.mipLevels;
        }
        else if(array) {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            vd.Texture2DArray.MipLevels = o.mipLevels;
            vd.Texture2DArray.ArraySize = t->layers;
        }
        else if(volume) {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            vd.Texture3D.MipLevels = o.mipLevels;
        }
        else {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            vd.Texture2D.MipLevels = o.mipLevels;
        }
        ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
        // 정수 색 패스 타깃의 지우기 UAV 는 패스가 (layer, mip) 하나로 만들어 쥠(RenderPassObject::texClearUav)
        // 저장 텍스처: 밉마다 UAV(층·z 통째), 밉이 2 이상이면 읽기 전용 저장 자리용 밉 SRV 도(spec-04r G10)
        for(uint32_t m = 0; o.storage && m < o.mipLevels; ++m) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
            ud.Format = format;
            if(volume) {
                ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                ud.Texture3D.MipSlice = m;
                ud.Texture3D.WSize = yr::max(1u, t->depth >> m);
            }
            else if(array) {
                ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                ud.Texture2DArray.MipSlice = m;
                ud.Texture2DArray.ArraySize = t->layers;
            }
            else {
                ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                ud.Texture2D.MipSlice = m;
            }
            ctx->device->CreateUnorderedAccessView(t->resource, nullptr, &ud, ctx->srvCpu.cpu(t->uav, m));
            if(o.mipLevels > 1) {
                D3D12_SHADER_RESOURCE_VIEW_DESC md = vd;
                if(volume) { md.Texture3D.MostDetailedMip = m; md.Texture3D.MipLevels = 1; }
                else if(array) { md.Texture2DArray.MostDetailedMip = m; md.Texture2DArray.MipLevels = 1; }
                else { md.Texture2D.MostDetailedMip = m; md.Texture2D.MipLevels = 1; }
                ctx->device->CreateShaderResourceView(t->resource, &md, ctx->srvCpu.cpu(t->mipSrv, m));
            }
        }

        // 밉 생성(spec-38 GB②)의 뷰: (층, 밉 m = 1 ~) 마다 원본 SRV(밉 m-1, 층 하나의 2D 배열 — mipgen.frag)와 RTV(밉 m). PSO 는 포맷마다 하나
        if(o.generateMips && o.mipLevels > 1) {
            const uint32_t n = t->layers * (o.mipLevels - 1);
            hr = ctx->rtvCpu.allocate(ctx->device, n, &t->mipGenRtv);
            if(SUCCEEDED(hr)) {
                std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 힙에서 세트 변형을 만들 수 있음
                if(ctx->pool) lock.lock();
                hr = ctx->cbvSrvGpu.allocate(ctx->device, n, &t->mipGenSrv);
            }
            if(SUCCEEDED(hr)) t->mipPso = ctx->resolve.get(ctx->device, format, ResolveKit::MIP_BOX, &hr);
            if(FAILED(hr)) {
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
            for(uint32_t layer = 0; layer < t->layers; ++layer) {
                for(uint32_t m = 1; m < o.mipLevels; ++m) {
                    const uint32_t i = layer * (o.mipLevels - 1) + (m - 1);
                    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
                    sd.Format = srvFormat;
                    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    sd.Texture2DArray.MostDetailedMip = m - 1;
                    sd.Texture2DArray.MipLevels = 1;
                    sd.Texture2DArray.FirstArraySlice = layer;
                    sd.Texture2DArray.ArraySize = 1;
                    ctx->device->CreateShaderResourceView(t->resource, &sd, ctx->cbvSrvGpu.cpu(t->mipGenSrv, i));
                    D3D12_RENDER_TARGET_VIEW_DESC rv{};
                    rv.Format = format;
                    rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                    rv.Texture2DArray = { m, layer, 1, 0 };
                    ctx->device->CreateRenderTargetView(t->resource, &rv, ctx->rtvCpu.cpu(t->mipGenRtv, i));
                }
            }
        }

        // 데이터 없는 패스 타깃(spec-38 GB①): 내용은 정해지지 않고 처음 상태를 생성 때 골랐으니 올릴 것이 없습니다(업로드 번호 0 — 바로 씀).
        // 갱신 가능(GB③)이면 데이터 없이도 0 으로 시작합니다(아래 업로드가 0 을 씀).
        if(o.renderTarget && !o.data && !o.updatable) {
            if(detail::keepsForRestore()) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
            return Texture(adopt(std::move(t)));
        }

        // 스테이징 배치: 서브리소스(= 밉 + 면 × 밉 수, 원본의 면마다 밉 0, 1, … 순서와 같음)마다 행 피치를 256 바이트로 맞춘 자리를
        // 디바이스가 알려 줍니다(GetCopyableFootprints — 서브리소스 시작은 512 바이트 정렬). 원본은 행 사이 패딩이 없으므로 행마다 옮깁니다.
        // 압축 포맷은 행 = 블록 한 행이고 행 수·행 바이트도 블록 단위로 돌려줍니다(4 보다 작은 밉도 블록 하나).
        const uint32_t subresources = t->layers * o.mipLevels;
        Array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresources);
        Array<UINT> rows(subresources);
        Array<UINT64> rowSizes(subresources);
        UINT64 stagingSize = 0;
        ctx->device->GetCopyableFootprints(&rd, 0, subresources, 0, footprints.data(), rows.data(), rowSizes.data(), &stagingSize);
        auto staging = makeUnique<StagingObject>();
        uint8_t* mapped = nullptr;
        hr = createD3D12Buffer(stagingSize, true, &staging->alloc, &mapped);
        if(SUCCEEDED(hr)) hr = openUploadList();
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        // 데이터 없는 저장 텍스처는 0 으로 시작합니다(밉 1 이라 서브리소스 하나).
        // 밉 생성(generateMips)이면 원본은 층마다 밉 0 만이라 밉 0 서브리소스만 옮기고, 나머지는 복사 뒤 그래픽스 큐가 그립니다(upload.mipChains).
        const uint8_t* src = static_cast<const uint8_t*>(o.data);
        ID3D12Resource* stagingResource = staging->alloc->GetResource();
        for(uint32_t i = 0; i < subresources; ++i) {
            if(o.generateMips && i % o.mipLevels != 0) continue;
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp = footprints[i];
            const size_t rowBytes = static_cast<size_t>(rowSizes[i]);
            const size_t slicePitch = size_t(fp.Footprint.RowPitch) * rows[i];   // 3D 는 z 조각마다(그 밖은 조각 하나)
            for(UINT z = 0; z < fp.Footprint.Depth; ++z) {
                for(UINT y = 0; y < rows[i]; ++y) {
                    uint8_t* row = mapped + fp.Offset + z * slicePitch + size_t(y) * fp.Footprint.RowPitch;
                    if(src) {
                        std::memcpy(row, src, rowBytes);
                        src += rowBytes;
                    }
                    else {
                        std::memset(row, 0, rowBytes);
                    }
                }
            }
            D3D12_TEXTURE_COPY_LOCATION dst{};
            dst.pResource = t->resource;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = i;
            D3D12_TEXTURE_COPY_LOCATION from{};
            from.pResource = stagingResource;
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint = fp;
            ctx->upload.list->CopyTextureRegion(&dst, 0, 0, 0, &from, nullptr);
        }
        stampUpload(t.get(), std::move(staging));
        if(o.generateMips && o.mipLevels > 1) ctx->upload.mipChains.pushBack({ t.get(), 0, t->layers });

        hr = finishCreationUpload();
        if(FAILED(hr)) {   // 실행되지 않음(번호 0)
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(detail::keepsForRestore()) {
            if(!o.data) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
            else if(detail::SmallTextureRecipe::fits(o)) t->recipe = makeUnique<detail::SmallTextureRecipe>(o);
        }
        Texture created(adopt(std::move(t)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Texture::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        auto t = static_cast<TextureObject*>(get());
        if(t->stencilOnly) {   // 원래 텍스처가 이 보기를 다시 돌려주지 않게(spec-38 GB④)
            auto o = static_cast<TextureObject*>(t->owner.get());
            if(o->stencilView == t) o->stencilView = nullptr;
        }
        t->dispose();
    }

    Texture Texture::stencil() const {
        YR_GFX_TICK_ONLY({});
        auto t = static_cast<TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return {};
        }
        if(!t->stencilSampledAfter) return {};
        if(t->stencilView) {
            ++t->stencilView->refs;
            return Texture(t->stencilView);
        }
        t->stencilView = createStencilView(*this);
        return t->stencilView ? Texture(t->stencilView) : Texture{};
    }

    uint32_t Texture::width() const {
        auto t = static_cast<const TextureObject*>(get());
        if(!t) { YR_DEBUG_ALERT("empty Texture handle"); return 0; }
        return t->width;
    }

    uint32_t Texture::height() const {
        auto t = static_cast<const TextureObject*>(get());
        if(!t) { YR_DEBUG_ALERT("empty Texture handle"); return 0; }
        return t->height;
    }

    bool Texture::isUploaded() const {
        YR_GFX_TICK_ONLY(false);
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return false;
        }
        return ctx->gq.isDone(t->uploadSerial);
    }

    // 부분 갱신(spec-38 GB③): 그래픽스 큐(DIRECT)에 복사 목록 하나를 냅니다. COPY 큐로 내면 앞서 낸 노드가 아직 읽는 중에 쓸 수 있어(큐 사이
    // 순서가 없음) 읽기(Graphics::readback)와 같은 자리로 냅니다 — 직렬 노드 기록 중이면 앞의 병렬 노드를 먼저 낸 뒤 그 노드 앞에(번호는 그
    // 노드의 것), 아니면 쌓인 노드를 먼저 낸 뒤 바로(신호 하나). 텍스처는 노드 밖에서 COMMON 이고, DIRECT 의 COPY_DEST 승격은 쓰기라 쇠퇴하지
    // 않으므로 그 하위 자원만 COMMON → COPY_DEST → COMMON 으로 명시 전이합니다.
    bool Texture::updateRegion(const void* data, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_REGION); cap.resourceArg("resource", *this).uintArg("layer", layer).uintArg("mip", mip).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        auto t = static_cast<TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return false;
        }
        uint32_t rowSize = 0, rows = 0;   // 거절은 다른 백엔드와 같이 false 만(경고 없음)
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, t->volume, layer, mip, x, y, width, height,
                                           rowBytes, &rowSize, &rows)) {
            return false;
        }
        if(!t->noContent.empty() && !t->volume) t->noContent[size_t(layer) * t->mipLevels + mip] = 0;
        if(ctx->upload.allocator) {   // 아직 내지 않은 생성 업로드(이 텍스처의 처음 내용일 수 있음)를 먼저
            const HRESULT uh = submitUploads();
            if(FAILED(uh)) { detail::setGfxResult(toResult(uh), uh); return false; }
        }
        submitPending();   // 앞서 돈 노드를 먼저(기록 중인 직렬 노드는 아직 쌓이지 않았으므로 그 앞까지만)

        // 중간 버퍼: 행 간격 256 정렬, 블록 압축은 행 = 블록 한 행. 자리 크기는 블록 배수로 올림(밉 끝의 조각 블록)
        const uint32_t bw = formatBlockWidth(t->engineFormat), bh = formatBlockHeight(t->engineFormat);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        fp.Footprint.Format = t->format;
        fp.Footprint.Width = static_cast<UINT>(alignUp(width, bw));
        fp.Footprint.Height = static_cast<UINT>(alignUp(height, bh));
        fp.Footprint.Depth = 1;
        fp.Footprint.RowPitch = static_cast<UINT>(alignUp(rowSize, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT));
        auto staging = makeUnique<StagingObject>();
        uint8_t* mapped = nullptr;
        HRESULT hr = createD3D12Buffer(uint64_t(fp.Footprint.RowPitch) * rows, true, &staging->alloc, &mapped);
        if(FAILED(hr)) { detail::setGfxResult(toResult(hr), hr); return false; }
        const uint8_t* src = static_cast<const uint8_t*>(data);
        const size_t srcPitch = rowBytes ? rowBytes : rowSize;
        for(uint32_t r = 0; r < rows; ++r) std::memcpy(mapped + size_t(r) * fp.Footprint.RowPitch, src + size_t(r) * srcPitch, rowSize);

        auto holder = makeUnique<AllocatorObject>();
        QueueTimeline& g = ctx->gq;
        if(!g.freeAllocators.empty()) {
            holder->allocator = g.freeAllocators.back();
            g.freeAllocators.popBack();
            hr = holder->allocator->Reset();
        }
        else {
            hr = ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&holder->allocator));
        }
        if(SUCCEEDED(hr)) {
            if(ctx->updateList) hr = ctx->updateList->Reset(holder->allocator, nullptr);
            else hr = ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, holder->allocator, nullptr, IID_PPV_ARGS(&ctx->updateList));
        }
        if(FAILED(hr)) { detail::setGfxResult(toResult(hr), hr); return false; }   // 할당자는 holder 가 돌려놓음(실행 전)
        ID3D12GraphicsCommandList* list = ctx->updateList;
        const UINT subresource = mip + (t->volume ? 0 : layer) * t->mipLevels;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = t->resource;
        b.Transition.Subresource = subresource;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{}, from{};
        dst.pResource = t->resource;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = subresource;
        from.pResource = staging->alloc->GetResource();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint = fp;
        list->CopyTextureRegion(&dst, x, y, t->volume ? layer : 0, &from, nullptr);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        list->ResourceBarrier(1, &b);
        hr = list->Close();
        if(FAILED(hr)) { detail::setGfxResult(toResult(hr), hr); return false; }
        ID3D12CommandList* lists[] = { list };
        g.queue->ExecuteCommandLists(1, lists);
        const uint64_t serial = ctx->recording ? ctx->recordingSerial : signal();   // 기록 중이면 그 노드의 묶음 신호가 끝냄
        for(D3D12Object* o : { static_cast<D3D12Object*>(staging.get()), static_cast<D3D12Object*>(holder.get()) }) {
            o->generation = ctx->generation;
            o->uploadSerial = serial;
        }
        t->graphicsUse = yr::max(t->graphicsUse, serial);
        ctx->releaseWhenDone(staging.release());
        ctx->releaseWhenDone(holder.release());
        collectRetired();
        drainDebugMessages();
        detail::setGfxResult(GfxResult::OK);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx || !ctx->device) return false;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{ toDxgiFormat(format) };
        if(fs.Format == DXGI_FORMAT_UNKNOWN) return false;
        // 표본 수 1 밖은 타깃 둘만(다중 표본 텍스처를 샘플링·저장하는 길은 없음). 그 수의 품질 수준이 하나 이상이어야 하고(표준 패턴을 씀),
        // 색은 MSAA 렌더 타깃·resolve 능력도 봅니다(D3D11 과 같음).
        D3D12_FORMAT_SUPPORT1 msNeed = D3D12_FORMAT_SUPPORT1_NONE;
        // 정수 포맷(spec-04r G10c)은 거르기(SHADER_SAMPLE)가 없어 읽기(SHADER_LOAD)를 보고, MSAA 는 없습니다(resolve 가 평균).
        const bool integer = formatBaseType(format) != ShaderBaseType::FLOAT;
        if(samples != 1) {
            if(samples != 2 && samples != 4 && samples != 8) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(integer) return false;
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS ql{};
            ql.Format = fs.Format;
            ql.SampleCount = samples;
            if(FAILED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &ql, sizeof(ql))) || ql.NumQualityLevels == 0) return false;
            if(usage == FormatUsage::COLOR_TARGET) msNeed = D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET | D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE;
        }
        D3D12_FORMAT_SUPPORT1 need = msNeed;
        switch(usage) {
            case FormatUsage::SAMPLED:
                need = D3D12_FORMAT_SUPPORT1_TEXTURE2D | (integer ? D3D12_FORMAT_SUPPORT1_SHADER_LOAD : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);
                // 깊이는 TYPELESS 로 만들고 색 포맷 뷰로 읽으므로 그 뷰 포맷을 봅니다(D3D11 과 같은 짝)
                if(format == TextureFormat::D24_UNORM_S8_UINT) fs.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                else if(format == TextureFormat::D32_FLOAT) fs.Format = DXGI_FORMAT_R32_FLOAT;
                break;
            case FormatUsage::COLOR_TARGET: need |= D3D12_FORMAT_SUPPORT1_RENDER_TARGET; break;
            case FormatUsage::DEPTH_TARGET: need |= D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL; break;
            // 쓰기만은 형식 있는 UAV 저장, 읽고 쓰기는 형식 있는 UAV 읽기까지(RGBA8 등은 장치의 추가 포맷 지원에 달림).
            // 저장 텍스처도 늘 샘플링할 수 있게 만드므로 SAMPLED 도 봅니다(Vulkan 과 같음).
            case FormatUsage::STORAGE:
            case FormatUsage::STORAGE_READ_WRITE: {
                // 셰이더 이미지 포맷(ShaderImageFormat)에 있는 것만. 장치가 되더라도 나머지(BGRA8·D32 등)는 엔진 셰이더로 묶을 수 없어 저수준 몫(G6)
                if(format != TextureFormat::RGBA8_UNORM && format != TextureFormat::R8_UNORM && format != TextureFormat::RG8_UNORM
                    && format != TextureFormat::RGBA16_FLOAT && format != TextureFormat::R32_FLOAT && format != TextureFormat::R32_UINT
                    && format != TextureFormat::R32_SINT && format != TextureFormat::RG32_UINT) return false;
                if(FAILED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs)))) return false;
                const D3D12_FORMAT_SUPPORT1 need1 = D3D12_FORMAT_SUPPORT1_TEXTURE2D
                    | (integer ? D3D12_FORMAT_SUPPORT1_SHADER_LOAD : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) | D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW;
                const D3D12_FORMAT_SUPPORT2 need2 = usage == FormatUsage::STORAGE_READ_WRITE
                    ? D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE | D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD : D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE;
                return (fs.Support1 & need1) == need1 && (fs.Support2 & need2) == need2;
            }
            // 밉 생성(spec-38 GB②)은 그리기 길(MipChain): 원본을 읽고(texelFetch) 밉에 그림. 압축·정수·깊이는 늘 거짓
            case FormatUsage::GENERATE_MIPS:
                if(isCompressedFormat(format) || isDepthFormat(format) || integer) return false;
                need = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_RENDER_TARGET;
                break;
        }
        if(need == D3D12_FORMAT_SUPPORT1_NONE) {
            YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
            return false;
        }
        return SUCCEEDED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs))) && (fs.Support1 & need) == need;
    }

    // =====================================================================
    // 셰이더 모듈 (spec-04g G4d-1, G2e 를 따라감)
    // =====================================================================
    //
    // D3D12 에는 셰이더 객체가 없습니다. 바이트코드(DXIL)를 들고 있다가 PSO 를 만들 때 넘깁니다.

    namespace {
        struct ShaderModuleObject : D3D12Object {
            Array<uint8_t> bytecode;
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            Array<ShaderVertexInput> vertexInputs;
            uint32_t inputAttachmentMask = 0;   // YR_INPUT_ATTACHMENTS 의 마스크(조각 셰이더, 없으면 0)
            bool inputMultisample = false;        // #pragma yr_input_multisample 판(spec-04q G9c — 표본 > 1 사슬 전용)

            ShaderModuleObject& operator=(ShaderModuleObject&&) = default;
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<ShaderModuleObject*>(o);
                *this = std::move(*f);
                *f = ShaderModuleObject{};
                return true;
            }
            void releaseGpu() override {}   // GPU 쪽이 없음
        };

        /// 파이프라인의 단계들이 선언한 세트를 합쳐 루트 서명을 얻습니다(Vulkan StageLayoutMerger 와 같은 자리).
        /// 한 세트를 여러 단계가 선언하면 단계마다 같은 레이아웃이어야 하고, push 크기는 단계 중 큰 쪽입니다. 가시성이 ALL 이라
        /// 장치 한도(리소스 바인딩 티어)는 모든 세트의 합을 단계당 한도에 대어 봅니다.
        struct StageLayoutMerger {
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            bool declared[SHADER_SET_COUNT]{};
            uint32_t pushSize = 0;

            /// 단계 하나를 더합니다. 이미 다른 단계가 선언한 세트와 다르면 MISMATCH.
            GfxResult add(const ShaderModuleObject& m) {
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    const ShaderSetLayout& l = m.sets[s];
                    bool any = false;
                    for(uint16_t c : l.count) any |= c != 0;
                    if(!any) continue;
                    if(!declared[s]) {
                        sets[s] = l;
                        declared[s] = true;
                    }
                    else if(std::memcmp(sets[s].count, l.count, sizeof(l.count)) != 0 || sets[s].readonlyStorage != l.readonlyStorage
                        || sets[s].storageTextureFormat != l.storageTextureFormat || sets[s].storageTextureAccess != l.storageTextureAccess || sets[s].storageArray != l.storageArray || sets[s].sampleType != l.sampleType
                    || sets[s].textureSplits != l.textureSplits || sets[s].samplerSplits != l.samplerSplits) {
                        return GfxResult::MISMATCH;
                    }
                }
                pushSize = yr::max(pushSize, m.pushSize);
                return GfxResult::OK;
            }

            /// 합친 결과의 루트 서명. 한도를 넘으면 UNSUPPORTED, D3D12 실패면 *hr 에 그 값.
            /// 단계당 한도(바인딩 티어): CBV 는 티어 1·2 가 14, SRV 는 티어 1 이 128, 샘플러는 티어 1 이 16, UAV 는 티어 1 이 8(기능 수준
            /// 11_0 기준으로 좁게)·티어 2 가 64 이고 그 위는 힙 크기까지입니다. 동적 UBO·저장 버퍼의 루트 서술자도 CBV·SRV·UAV 수에 듭니다.
            /// 루트 서명은 64 DWORD 까지입니다.
            GfxResult acquire(const RootSignatureEntry** out, HRESULT* hr) const {
                *hr = S_OK;
                uint32_t total[SHADER_RESOURCE_TYPE_COUNT]{};
                uint32_t srv = 0, uav = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    const ShaderSetLayout& l = sets[s];
                    for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) total[t] += l.count[t];
                    srv += uint32_t(l.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)]) + l.count[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)]
                        + l.count[static_cast<uint32_t>(ShaderResourceType::ACCELERATION_STRUCTURE)];
                    const uint32_t staticStorage = l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)];
                    const uint32_t dynamicStorage = l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)];
                    const uint32_t storageTextures = l.count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)];
                    ((l.readonlyStorage & 1u) ? srv : uav) += staticStorage;
                    ((l.readonlyStorage & 2u) ? srv : uav) += dynamicStorage;
                    (l.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY) ? srv : uav) += storageTextures;
                }
                auto n = [&](ShaderResourceType t) { return total[static_cast<uint32_t>(t)]; };
                const uint32_t cbv = n(ShaderResourceType::STATIC_UBO) + n(ShaderResourceType::DYNAMIC_UBO);
                const D3D12_RESOURCE_BINDING_TIER tier = ctx->bindingTier;
                if((tier <= D3D12_RESOURCE_BINDING_TIER_2 && cbv > D3D12_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_1 && srv > D3D12_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_1 && n(ShaderResourceType::SAMPLER) > D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_1 && uav > D3D12_PS_CS_UAV_REGISTER_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_2 && uav > D3D12_UAV_SLOT_COUNT)
                    || pushSize > SHADER_PUSH_CONSTANT_MAX
                    || RootSignatureTable::cost(sets, declared, pushSize) > D3D12_MAX_ROOT_COST) {
                    return GfxResult::UNSUPPORTED;
                }
                *hr = ctx->rootSignatures.acquire(ctx->device, sets, declared, pushSize, out);
                return SUCCEEDED(*hr) ? GfxResult::OK : toResult(*hr);
            }
        };
    }

    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        ShaderBlob blob;
        const ShaderBlob::Result br = o.data ? ShaderBlob::open(o.data, o.size, &blob) : ShaderBlob::Result::TRUNCATED;
        if(br != ShaderBlob::Result::OK) {
            // 백엔드 고유 값 자리에 어느 검사에서 걸렸는지(ShaderBlob::Result)를 둡니다. ORDER_MISMATCH·BAD_VERSION 은 다시 구울 것.
            detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(br));
            return {};
        }
        // 지오메트리·테셀레이션: 장치에는 있지만 셰이더 도구가 그 단계의 D3D 블롭을 만들지 못합니다(SPIRV-Cross HLSL).
        const ShaderStage stage = blob.stage();
        if(stage != ShaderStage::VERTEX && stage != ShaderStage::FRAGMENT && stage != ShaderStage::COMPUTE) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SHADER_STAGE);
            return {};
        }
        // ray query 셰이더(SM 6.5)는 ray query 장치에서만(아니면 그 원인)
        if(blob.rayQuery() && !ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        // 자원 표 셰이더(#pragma yr_texture_table, spec-34 IBc)는 바인딩 티어 2 이상에서만
        bool usesTable = false;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) usesTable = usesTable || blob.setLayout(s)->count[uint32_t(ShaderResourceType::TEXTURE_TABLE)];
        if(usesTable && !ctx->textureTable()) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEVICE_FEATURE);
            return {};
        }
        size_t codeSize = 0;
        const void* code = blob.code(ShaderTarget::DXIL, &codeSize);
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::DXIL)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): dxil");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB, GfxReason::BLOB_STRIPPED);
            }
            else { detail::setGfxResult(GfxResult::NO_SHADER_BLOB); }
            return {};
        }
        // 루트 서명의 범위가 이 레지스터를 그대로 씁니다. 개수가 있는데 레지스터가 없으면 컨테이너가 손상된 것입니다.
        auto m = makeUnique<ShaderModuleObject>();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            m->sets[s] = *blob.setLayout(s);
            const ShaderSetLayout& l = m->sets[s];
            for(ShaderResourceType type : { ShaderResourceType::STATIC_UBO, ShaderResourceType::DYNAMIC_UBO,
                                            ShaderResourceType::SAMPLED_TEXTURE, ShaderResourceType::SAMPLER,
                                            ShaderResourceType::STATIC_STORAGE, ShaderResourceType::DYNAMIC_STORAGE,
                                            ShaderResourceType::STORAGE_TEXTURE, ShaderResourceType::INPUT_ATTACHMENT,
                                            ShaderResourceType::ACCELERATION_STRUCTURE }) {
                const uint32_t t = static_cast<uint32_t>(type);
                if(l.count[t] && (l.d3d12Register[t] == SHADER_NO_REGISTER || uint32_t(l.d3d12Register[t]) + l.count[t] > SHADER_NO_REGISTER)) {
                    detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(ShaderBlob::Result::CORRUPT));
                    return {};
                }
            }
        }
        const uint8_t* bytes = static_cast<const uint8_t*>(code);
        m->bytecode.assign(bytes, codeSize);
        m->stage = stage;
        m->pushSize = blob.pushConstantSize();
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();
        uint32_t inputCount = 0;
        const ShaderVertexInput* inputs = blob.vertexInputs(&inputCount);
        m->vertexInputs.assign(inputs, inputCount);
        if(detail::keepsForRestore()) m->recipe = makeUnique<detail::ShaderRecipe>(o);
        ShaderModule created(adopt(std::move(m)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    // 파이프라인은 모듈을 쥐지 않으므로(PSO 를 만든 뒤 바이트코드는 필요 없음) 쓰인 번호 없이 곧바로 놓입니다.
    void ShaderModule::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    ShaderStage ShaderModule::stage() const {
        auto m = static_cast<const ShaderModuleObject*>(get());
        if(!m) {
            YR_DEBUG_ALERT("empty ShaderModule handle");
            return ShaderStage::VERTEX;
        }
        return m->stage;
    }

    // =====================================================================
    // 그래픽스 파이프라인 (spec-04g G4d-1, G2f 를 따라감)
    // =====================================================================
    //
    // PSO 는 Vulkan 의 VkPipeline 과 같이 셰이더·정점 입력·고정 상태를 한 객체로 굽고, 렌더 패스 대신 타깃 포맷(RTV·DSV)과 표본 수를
    // 받습니다(우리 TargetLayout 그대로). 파이프라인 레이아웃 자리는 루트 서명입니다. 상태 표는 D3D11 과 거의 같습니다(D3D12 의
    // 상태 기술자는 D3D11 의 것을 이어받음). 가위는 D3D12 에서 늘 켜져 있습니다.

    namespace {
        struct PipelineObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D12PipelineState* pso{};
            const RootSignatureEntry* root = nullptr;   // 세트 바인딩·push 에 씀(G4d-2)
            D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;   // 그리기 때 IASetPrimitiveTopology
            UINT stencilRef = 0;                        // 그리기 때 OMSetStencilRef
            float blendFactor[4]{};                     // 그리기 때 OMSetBlendFactor
            bool cullAll = false;                       // Culling::ALL: D3D 에 없어 이 파이프라인의 그리기를 건너뜀
            TargetLayout targets;                       // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)

            PipelineObject& operator=(PipelineObject&&) = default;
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<PipelineObject*>(o);
                *this = std::move(*f);
                *f = PipelineObject{};
                return true;
            }
            ~PipelineObject() override { releaseGpu(); }
            void releaseGpu() override { release(pso); }
        };
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};

        // ---- 셰이더: 정점 필수, 프래그먼트는 생략 가능(깊이만 그리기) ----
        const auto vsm = o.vertexShader ? static_cast<const ShaderModuleObject*>(o.vertexShader->get()) : nullptr;
        const auto fsm = o.fragmentShader ? static_cast<const ShaderModuleObject*>(o.fragmentShader->get()) : nullptr;
        if(!vsm || !vsm->isCurrent() || vsm->stage != ShaderStage::VERTEX
            || (o.fragmentShader && (!fsm || !fsm->isCurrent() || fsm->stage != ShaderStage::FRAGMENT))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 타깃 배치: 색은 앞에서부터 빈칸 없이(사슬 서브패스는 칸 = 첨부 번호라 빈칸 허용), 깊이는 깊이 포맷. MSAA 는 아직 ----
        const TargetLayout& tl = o.targets;
        const detail::ChainLayout* chain = tl.chain ? detail::ChainLayout::find(tl.chain) : nullptr;
        if((tl.chain == 0 && tl.subpass != 0) || (tl.chain != 0 && (!chain || tl != chain->targetLayout(tl.chain, tl.subpass)))) {
            LOGWITH("Pipeline target layout does not match a subpass of a render pass chain (chain", tl.chain, ", subpass", tl.subpass, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SUBPASS);
            return {};
        }
        if(chain && chain->subpasses[tl.subpass].depth == SubpassDepth::READ_ONLY && o.depthStencil.depthWrite) {
            LOGWITH("Pipeline writes depth in a subpass that uses depth read-only (subpass", tl.subpass, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SUBPASS);
            return {};
        }
        // 입력 첨부: 조각 셰이더의 마스크가 그 서브패스의 inputMask 와 같아야 배열 칸이 맞습니다(사슬이 아니면 입력 첨부를 쓸 수 없음).
        if(fsm && fsm->inputAttachmentMask && (!chain || fsm->inputAttachmentMask != chain->subpasses[tl.subpass].inputMask)) {
            LOGWITH("Fragment shader input attachments (mask", fsm->inputAttachmentMask, ") do not match the subpass inputs (mask",
                chain ? chain->subpasses[tl.subpass].inputMask : 0u, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 다중 표본 입력 판(spec-04q G9c): 입력을 읽는 서브패스는 사슬 표본 수 > 1 이면 #pragma yr_input_multisample 판, 1 이면 보통 판
        if(fsm && fsm->inputAttachmentMask && chain && fsm->inputMultisample != (chain->samples > 1)) {
            LOGWITH("Fragment shader input multisample variant (", fsm->inputMultisample, ") does not match the chain samples (", chain->samples, ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 표본 수: 1·2·4·8 만, 사슬 서브패스는 1 만(G9c). 포맷마다의 지원은 아래 포맷 검사에서(D3D11 과 같은 규칙)
        if(tl.samples != 1 && tl.samples != 2 && tl.samples != 4 && tl.samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        DXGI_FORMAT colorFormats[TargetLayout::MAX_COLOR_TARGETS]{};   // 빈칸은 UNKNOWN(사슬 서브패스)
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1
        uint32_t realColors = 0;
        bool gap = false;
        for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const TextureFormat f = tl.color[i];
            if(f == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if((gap && !chain) || isDepthFormat(f) || (toDxgiFormat(f) == DXGI_FORMAT_UNKNOWN && !isCompressedFormat(f))) {   // 압축은 아래에서 UNSUPPORTED
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & tl.samples)
                    ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
            colorFormats[i] = toDxgiFormat(f);
            colorCount = i + 1;
            ++realColors;
        }
        DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
        if(tl.depthStencil != TextureFormat::NONE) {
            if(!isDepthFormat(tl.depthStencil)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(tl.depthStencil, FormatUsage::DEPTH_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
                return {};
            }
            if(!supportsFormat(tl.depthStencil, FormatUsage::DEPTH_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.depthSampleCounts & tl.samples)
                    ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
            depthFormat = toDxgiFormat(tl.depthStencil);
        }

        // ---- 정점 입력: 흐름 0 = 정점(입력 슬롯 0), 흐름 1 = 인스턴스(입력 슬롯 1). 시맨틱은 TEXCOORD<location> ----
        // [VertexType][성분 수 - 1][정규화]. 8·16비트 3성분과 정규화 32비트 정수는 없음(UNKNOWN).
        constexpr DXGI_FORMAT VERTEX_FORMATS[7][4][2] = {
            { { DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT }, { DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32_FLOAT },
              { DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT }, { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT } },   // F32
            { { DXGI_FORMAT_R8_SINT, DXGI_FORMAT_R8_SNORM }, { DXGI_FORMAT_R8G8_SINT, DXGI_FORMAT_R8G8_SNORM },
              { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R8G8B8A8_SINT, DXGI_FORMAT_R8G8B8A8_SNORM } },   // I8
            { { DXGI_FORMAT_R16_SINT, DXGI_FORMAT_R16_SNORM }, { DXGI_FORMAT_R16G16_SINT, DXGI_FORMAT_R16G16_SNORM },
              { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R16G16B16A16_SINT, DXGI_FORMAT_R16G16B16A16_SNORM } },   // I16
            { { DXGI_FORMAT_R32_SINT, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R32G32_SINT, DXGI_FORMAT_UNKNOWN },
              { DXGI_FORMAT_R32G32B32_SINT, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R32G32B32A32_SINT, DXGI_FORMAT_UNKNOWN } },   // I32
            { { DXGI_FORMAT_R8_UINT, DXGI_FORMAT_R8_UNORM }, { DXGI_FORMAT_R8G8_UINT, DXGI_FORMAT_R8G8_UNORM },
              { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R8G8B8A8_UINT, DXGI_FORMAT_R8G8B8A8_UNORM } },   // U8
            { { DXGI_FORMAT_R16_UINT, DXGI_FORMAT_R16_UNORM }, { DXGI_FORMAT_R16G16_UINT, DXGI_FORMAT_R16G16_UNORM },
              { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R16G16B16A16_UINT, DXGI_FORMAT_R16G16B16A16_UNORM } },   // U16
            { { DXGI_FORMAT_R32_UINT, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R32G32_UINT, DXGI_FORMAT_UNKNOWN },
              { DXGI_FORMAT_R32G32B32_UINT, DXGI_FORMAT_UNKNOWN }, { DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_UNKNOWN } },   // U32
        };
        constexpr uint32_t COMPONENT_BYTES[7] = { 4, 1, 2, 4, 1, 2, 4 };
        static_assert(std::size(VERTEX_FORMATS) == static_cast<size_t>(VertexType::U32) + 1, "VertexType");

        constexpr uint32_t MAX_ATTRS = D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
        const VertexAttribute* byLocation[MAX_ATTRS]{};   // 셰이더 입력 대조용
        D3D12_INPUT_ELEMENT_DESC elements[MAX_ATTRS]{};
        uint32_t elementCount = 0;
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = stream == 0 ? o.vertexAttributes : o.instanceAttributes;
            const uint32_t count = stream == 0 ? o.vertexAttributeCount : o.instanceAttributeCount;
            const uint32_t stride = stream == 0 ? o.vertexStride : o.instanceStride;
            if(count == 0) continue;
            if(!list || stride == 0) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(stride > ctx->gfxLimits.maxVertexStride || elementCount + count > ctx->gfxLimits.maxVertexAttributes || elementCount + count > MAX_ATTRS) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                return {};
            }
            for(uint32_t i = 0; i < count; ++i) {
                const VertexAttribute& a = list[i];
                const uint32_t type = static_cast<uint32_t>(a.type);
                if(type >= std::size(VERTEX_FORMATS) || a.components < 1 || a.components > 4 || a.location >= MAX_ATTRS
                    || byLocation[a.location] || a.offset + a.components * COMPONENT_BYTES[type] > stride) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{ VERTEX_FORMATS[type][a.components - 1][a.normalized ? 1 : 0] };
                if(fs.Format == DXGI_FORMAT_UNKNOWN || FAILED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs)))
                    || !(fs.Support1 & D3D12_FORMAT_SUPPORT1_IA_VERTEX_BUFFER)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
                    return {};
                }
                byLocation[a.location] = &a;
                D3D12_INPUT_ELEMENT_DESC& e = elements[elementCount++];
                e.SemanticName = "TEXCOORD";
                e.SemanticIndex = a.location;
                e.Format = fs.Format;
                e.InputSlot = stream;
                e.AlignedByteOffset = a.offset;
                e.InputSlotClass = stream == 0 ? D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA : D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
                e.InstanceDataStepRate = stream == 0 ? 0 : 1;
            }
        }
        // 셰이더가 읽는 입력마다 같은 location 의 속성이 있어야 하고 성분 수가 셰이더가 읽는 수 이상이고(남는 성분은 API 가 버림 — 양자화 법선 I16×4 를 vec3 로 읽기 등) 기본 타입이 맞아야 합니다. 남는 속성은 둡니다.
        for(const ShaderVertexInput& in : vsm->vertexInputs) {
            const VertexAttribute* a = in.location < MAX_ATTRS ? byLocation[in.location] : nullptr;
            if(!a) {
                LOGWITH("Pipeline vertex input mismatch: no attribute for shader input location", uint32_t(in.location));
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_MISSING);
                return {};
            }
            if(a->components < in.components) {
                LOGWITH("Pipeline vertex input mismatch at location", uint32_t(in.location), ": attribute has", a->components,
                    "components, shader reads", uint32_t(in.components));
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_COMPONENTS);
                return {};
            }
            const bool signedInt = a->type == VertexType::I8 || a->type == VertexType::I16 || a->type == VertexType::I32;
            const bool unsignedInt = a->type == VertexType::U8 || a->type == VertexType::U16 || a->type == VertexType::U32;
            bool ok = false;
            if(in.baseType == static_cast<uint8_t>(ShaderBaseType::FLOAT)) ok = a->type == VertexType::F32 || a->normalized;
            else if(in.baseType == static_cast<uint8_t>(ShaderBaseType::INT)) ok = signedInt && !a->normalized;
            else if(in.baseType == static_cast<uint8_t>(ShaderBaseType::UINT)) ok = unsignedInt && !a->normalized;
            if(!ok) {
                LOGWITH("Pipeline vertex input mismatch at location", uint32_t(in.location),
                    ": attribute type/normalization does not match shader base type", uint32_t(in.baseType), "(0 float, 1 int, 2 uint)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_TYPE);
                return {};
            }
        }

        // ---- 고정 상태: 열거형 → D3D12 값 표(칸 수는 열거형의 마지막 값으로 맞춤) ----
        constexpr D3D_PRIMITIVE_TOPOLOGY TOPOLOGIES[] = { D3D_PRIMITIVE_TOPOLOGY_POINTLIST, D3D_PRIMITIVE_TOPOLOGY_LINELIST,
            D3D_PRIMITIVE_TOPOLOGY_LINESTRIP, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP };
        constexpr D3D12_PRIMITIVE_TOPOLOGY_TYPE TOPOLOGY_TYPES[] = { D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT, D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE,
            D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE };
        constexpr D3D12_CULL_MODE CULL_MODES[] = { D3D12_CULL_MODE_NONE, D3D12_CULL_MODE_BACK, D3D12_CULL_MODE_FRONT, D3D12_CULL_MODE_NONE };   // ALL 은 그리기를 건너뜀
        constexpr D3D12_COMPARISON_FUNC COMPARE_OPS[] = { D3D12_COMPARISON_FUNC_NEVER, D3D12_COMPARISON_FUNC_LESS, D3D12_COMPARISON_FUNC_EQUAL,
            D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_COMPARISON_FUNC_GREATER, D3D12_COMPARISON_FUNC_NOT_EQUAL, D3D12_COMPARISON_FUNC_GREATER_EQUAL,
            D3D12_COMPARISON_FUNC_ALWAYS };
        constexpr D3D12_STENCIL_OP STENCIL_OPS[] = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_ZERO, D3D12_STENCIL_OP_REPLACE, D3D12_STENCIL_OP_INCR_SAT,
            D3D12_STENCIL_OP_DECR_SAT, D3D12_STENCIL_OP_INVERT, D3D12_STENCIL_OP_INCR, D3D12_STENCIL_OP_DECR };
        constexpr D3D12_BLEND_OP BLEND_OPS[] = { D3D12_BLEND_OP_ADD, D3D12_BLEND_OP_SUBTRACT, D3D12_BLEND_OP_REV_SUBTRACT, D3D12_BLEND_OP_MIN, D3D12_BLEND_OP_MAX };
        // 색 인자. CONSTANT_ALPHA 계열은 D3D12_BLEND_ALPHA_FACTOR(상수의 알파를 세 성분에 펼침)인데 OPTIONS13 이 있는 장치만 받으므로
        // 없으면 아래에서 UNSUPPORTED 로 거릅니다(D3D11 은 늘 거름).
        constexpr D3D12_BLEND COLOR_FACTORS[] = { D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_SRC_COLOR,
            D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_DEST_COLOR, D3D12_BLEND_INV_DEST_COLOR, D3D12_BLEND_SRC_ALPHA,
            D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_BLEND_FACTOR,
            D3D12_BLEND_INV_BLEND_FACTOR, D3D12_BLEND_ALPHA_FACTOR, D3D12_BLEND_INV_ALPHA_FACTOR,
            D3D12_BLEND_SRC_ALPHA_SAT, D3D12_BLEND_SRC1_COLOR, D3D12_BLEND_INV_SRC1_COLOR, D3D12_BLEND_SRC1_ALPHA,
            D3D12_BLEND_INV_SRC1_ALPHA };
        // 알파 인자. D3D 는 알파 자리에 _COLOR 인자를 받지 않으므로 같은 값이 되는 _ALPHA 로 바꿉니다(알파 성분에서 색 = 알파).
        // 상수도 알파 자리에서는 BLEND_FACTOR 의 알파가 곧 상수 알파입니다.
        constexpr D3D12_BLEND ALPHA_FACTORS[] = { D3D12_BLEND_ZERO, D3D12_BLEND_ONE, D3D12_BLEND_SRC_ALPHA,
            D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_SRC_ALPHA,
            D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_INV_DEST_ALPHA, D3D12_BLEND_BLEND_FACTOR,
            D3D12_BLEND_INV_BLEND_FACTOR, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_INV_BLEND_FACTOR,
            D3D12_BLEND_SRC_ALPHA_SAT, D3D12_BLEND_SRC1_ALPHA, D3D12_BLEND_INV_SRC1_ALPHA, D3D12_BLEND_SRC1_ALPHA,
            D3D12_BLEND_INV_SRC1_ALPHA };
        static_assert(std::size(TOPOLOGIES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
        static_assert(std::size(TOPOLOGY_TYPES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
        static_assert(std::size(CULL_MODES) == static_cast<size_t>(Culling::ALL) + 1, "Culling");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        static_assert(std::size(STENCIL_OPS) == static_cast<size_t>(StencilOp::MINUS1_WRAP) + 1, "StencilOp");
        static_assert(std::size(BLEND_OPS) == static_cast<size_t>(BlendOperator::MAXIMUM) + 1, "BlendOperator");
        static_assert(std::size(COLOR_FACTORS) == static_cast<size_t>(BlendFactor::ONE_MINUS_SRC1_ALPHA) + 1, "BlendFactor");
        static_assert(std::size(ALPHA_FACTORS) == static_cast<size_t>(BlendFactor::ONE_MINUS_SRC1_ALPHA) + 1, "BlendFactor");

        const DepthStencilTesting& ds = o.depthStencil;
        bool enumsValid = static_cast<size_t>(o.topology) < std::size(TOPOLOGIES) && static_cast<size_t>(o.cullMode) < std::size(CULL_MODES)
            && static_cast<size_t>(ds.comparison) < std::size(COMPARE_OPS)
            && (o.frontFace == FrontFace::CLOCKWISE || o.frontFace == FrontFace::COUNTER_CLOCKWISE);
        for(const DepthStencilTesting::StencilWorks* w : { &ds.stencilFront, &ds.stencilBack }) {
            enumsValid = enumsValid && static_cast<size_t>(w->onFail) < std::size(STENCIL_OPS) && static_cast<size_t>(w->onDepthFail) < std::size(STENCIL_OPS)
                && static_cast<size_t>(w->onPass) < std::size(STENCIL_OPS) && static_cast<size_t>(w->compare) < std::size(COMPARE_OPS);
        }
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) continue;
            const AlphaBlend& b = o.alphaBlend[i];
            enumsValid = enumsValid && static_cast<size_t>(b.colorOp) < std::size(BLEND_OPS) && static_cast<size_t>(b.alphaOp) < std::size(BLEND_OPS)
                && static_cast<size_t>(b.srcColorFactor) < std::size(COLOR_FACTORS) && static_cast<size_t>(b.dstColorFactor) < std::size(COLOR_FACTORS)
                && static_cast<size_t>(b.srcAlphaFactor) < std::size(ALPHA_FACTORS) && static_cast<size_t>(b.dstAlphaFactor) < std::size(ALPHA_FACTORS);
        }
        if(!enumsValid) {
            YR_DEBUG_ALERT("enum value out of range in PipelineCreationOptions");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!std::isfinite(ds.depthBiasConstant) || !std::isfinite(ds.depthBiasSlope) || !std::isfinite(ds.depthBiasClamp)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 점 그리기는 준고급(GfxFeature::POINT_LIST)이고 아직 어느 백엔드에도 없습니다(gl_PointSize 요구 — yr_gfx_resource.h).
        if(o.topology == Topology::POINT_LIST) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::POINT_LIST);
            return {};
        }
        // 스텐실 기준값·마스크는 앞·뒷면 하나씩입니다(D3D11 과 같음). 면마다 따로 두는 길(OPTIONS14 + DEPTH_STENCIL_DESC2)은
        // Agility SDK 런타임이 있어야 해서 쓰지 않습니다.
        if(ds.stencilTest && (ds.stencilFront.reference != ds.stencilBack.reference || ds.stencilFront.writeMask != ds.stencilBack.writeMask
            || ds.stencilFront.compareMask != ds.stencilBack.compareMask)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_FACES_DIFFER);
            return {};
        }

        // 블렌드: 덮어쓰기면 끔. 색 타깃마다 다르면 독립 블렌드(늘 있음), SRC1 인자(이중 소스)는 색 타깃 0 하나일 때만 됩니다.
        D3D12_BLEND_DESC bd{};
        bd.AlphaToCoverageEnable = o.alphaToCoverage && tl.samples > 1 ? TRUE : FALSE;   // 표본 1 에서는 무시(spec-04q Q5)
        bool dualSource = false;
        uint32_t firstColor = UINT32_MAX;   // 사슬 서브패스의 빈칸(RTV 없음)은 블렌드 상태를 보지 않으므로 건너뜀
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) continue;
            if(firstColor == UINT32_MAX) firstColor = i;
            const AlphaBlend& b = o.alphaBlend[i];
            if(b != AlphaBlend::overwrite() && formatBaseType(tl.color[i]) != ShaderBaseType::FLOAT) {   // 정수 타깃은 블렌딩 없음(spec-04r G10c)
                LOGWITH("Pipeline: color target", i, "has an integer format; blending must be off");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::INTEGER_BLEND);
                return {};
            }
            for(BlendFactor f : { b.srcColorFactor, b.dstColorFactor, b.srcAlphaFactor, b.dstAlphaFactor }) {
                dualSource |= f == BlendFactor::SRC1_COLOR || f == BlendFactor::ONE_MINUS_SRC1_COLOR
                    || f == BlendFactor::SRC1_ALPHA || f == BlendFactor::ONE_MINUS_SRC1_ALPHA;
            }
            for(BlendFactor f : { b.srcColorFactor, b.dstColorFactor }) {
                if((f == BlendFactor::CONSTANT_ALPHA || f == BlendFactor::ONE_MINUS_CONSTANT_ALPHA) && !ctx->alphaBlendFactor) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CONSTANT_ALPHA_COLOR_FACTOR);
                    return {};
                }
            }
            if(o.colorWriteMask[i] & ~COLOR_WRITE_ALL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            bd.IndependentBlendEnable |= i > firstColor && (b != o.alphaBlend[firstColor] || o.colorWriteMask[i] != o.colorWriteMask[firstColor]);
            D3D12_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[i];
            rt.BlendEnable = b != AlphaBlend::overwrite() ? TRUE : FALSE;
            rt.SrcBlend = COLOR_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            rt.DestBlend = COLOR_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            rt.BlendOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            rt.SrcBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            rt.DestBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            rt.BlendOpAlpha = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            rt.LogicOp = D3D12_LOGIC_OP_NOOP;
            rt.RenderTargetWriteMask = o.colorWriteMask[i];   // COLOR_WRITE_* 와 비트가 같음
        }
        if(firstColor > 0 && firstColor != UINT32_MAX) bd.IndependentBlendEnable = TRUE;   // 칸 0 이 비면 칸마다(비독립이면 칸 0 의 것을 씀)
        if(dualSource && (realColors > 1 || firstColor != 0)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
        }

        // ---- 저장 리소스: 그래픽스 단계는 읽기만(정점·조각 셰이더의 쓰기는 범위 밖 — 노드 사이 넘김이 컴퓨트 노드에만 있음) ----
        for(const ShaderModuleObject* m : { vsm, fsm }) {
            if(!m) continue;
            for(const ShaderSetLayout& l : m->sets) {
                const bool writes = (l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] && !(l.readonlyStorage & 1u))
                    || (l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] && !(l.readonlyStorage & 2u))
                    || (l.count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)]
                        && l.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY));
                if(writes) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::GRAPHICS_STORAGE_WRITE);
                    return {};
                }
            }
        }

        // ---- 루트 서명(단계 병합·한도) ----
        StageLayoutMerger merger;
        if(merger.add(*vsm) != GfxResult::OK || (fsm && merger.add(*fsm) != GfxResult::OK)) {
            LOGWITH("Pipeline layout mismatch: a descriptor set is declared differently between the vertex and fragment shaders");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STAGE_SET_LAYOUT);
            return {};
        }
        const RootSignatureEntry* root = nullptr;
        HRESULT hr = S_OK;
        const GfxResult lr = merger.acquire(&root, &hr);
        if(lr == GfxResult::UNSUPPORTED) {   // acquire 의 UNSUPPORTED 는 한도 초과뿐
            detail::setGfxResult(lr, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        if(lr != GfxResult::OK) {
            detail::setGfxResult(lr, hr);
            return {};
        }

        // ---- 생성 ----
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root->rootSignature;
        pd.VS = { vsm->bytecode.data(), vsm->bytecode.size() };
        if(fsm) pd.PS = { fsm->bytecode.data(), fsm->bytecode.size() };
        pd.BlendState = bd;
        pd.SampleMask = UINT_MAX;
        // 감김은 그대로 넣습니다(yr_gfx_resource.h 머리 주석).
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = CULL_MODES[static_cast<size_t>(o.cullMode)];
        pd.RasterizerState.FrontCounterClockwise = o.frontFace == FrontFace::COUNTER_CLOCKWISE ? TRUE : FALSE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.RasterizerState.DepthBias = static_cast<INT>(std::lround(ds.depthBiasConstant));
        pd.RasterizerState.SlopeScaledDepthBias = ds.depthBiasSlope;
        pd.RasterizerState.DepthBiasClamp = ds.depthBiasClamp;
        // 깊이 타깃이 없는 배치에서는 깊이·스텐실 시험을 끈 채 넣습니다(DSV 포맷이 없는데 켜 두면 디버그 레이어가 알림).
        if(depthFormat != DXGI_FORMAT_UNKNOWN) {
            D3D12_DEPTH_STENCIL_DESC& dd = pd.DepthStencilState;
            dd.DepthEnable = ds.depthTest ? TRUE : FALSE;
            dd.DepthWriteMask = ds.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            dd.DepthFunc = COMPARE_OPS[static_cast<size_t>(ds.comparison)];
            dd.StencilEnable = ds.stencilTest ? TRUE : FALSE;
            dd.StencilReadMask = static_cast<UINT8>(ds.stencilFront.compareMask);
            dd.StencilWriteMask = static_cast<UINT8>(ds.stencilFront.writeMask);
            D3D12_DEPTH_STENCILOP_DESC* sides[2] = { &dd.FrontFace, &dd.BackFace };
            const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
            for(int i = 0; i < 2; ++i) {
                sides[i]->StencilFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
                sides[i]->StencilDepthFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
                sides[i]->StencilPassOp = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
                sides[i]->StencilFunc = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
            }
        }
        pd.InputLayout = { elements, elementCount };
        pd.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
        pd.PrimitiveTopologyType = TOPOLOGY_TYPES[static_cast<size_t>(o.topology)];
        pd.NumRenderTargets = colorCount;
        for(uint32_t i = 0; i < colorCount; ++i) pd.RTVFormats[i] = colorFormats[i];
        pd.DSVFormat = depthFormat;
        pd.SampleDesc.Count = tl.samples;
        pd.SampleDesc.Quality = tl.samples > 1 ? D3D12_STANDARD_MULTISAMPLE_PATTERN : 0;   // 타깃과 같은 표준 패턴(Vulkan 표준 표본 위치와 같음)
        pd.RasterizerState.MultisampleEnable = tl.samples > 1 ? TRUE : FALSE;   // 삼각형은 타깃 표본 수를 따르고, 이 칸은 선 그리기에만 듦

        auto p = makeUnique<PipelineObject>();
        hr = ctx->device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&p->pso));
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        p->root = root;
        p->topology = TOPOLOGIES[static_cast<size_t>(o.topology)];
        p->stencilRef = ds.stencilFront.reference;
        for(int i = 0; i < 4; ++i) p->blendFactor[i] = o.blendConstant[i];
        p->cullAll = o.cullMode == Culling::ALL;
        p->targets = tl;
        p->vertexStride = o.vertexAttributeCount ? o.vertexStride : 0;
        p->instanceStride = o.instanceAttributeCount ? o.instanceStride : 0;
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::PipelineRecipe>(o);
        Pipeline created(adopt(std::move(p)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Pipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    // =====================================================================
    // 컴퓨트 파이프라인 (spec-04j G5d)
    // =====================================================================
    //
    // 루트 서명은 그래픽스와 같은 표에서 얻습니다(가시성 ALL 이라 같은 세트 배치면 그래픽스 파이프라인과 같은 루트 서명).

    namespace {
        struct ComputePipelineObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D12PipelineState* pso{};
            const RootSignatureEntry* root = nullptr;

            ComputePipelineObject& operator=(ComputePipelineObject&&) = default;
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<ComputePipelineObject*>(o);
                *this = std::move(*f);
                *f = ComputePipelineObject{};
                return true;
            }
            ~ComputePipelineObject() override { releaseGpu(); }
            void releaseGpu() override { release(pso); }
        };
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        const auto cs = o.computeShader ? static_cast<const ShaderModuleObject*>(o.computeShader->get()) : nullptr;
        if(!cs || !cs->isCurrent() || cs->stage != ShaderStage::COMPUTE) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        StageLayoutMerger merger;
        merger.add(*cs);   // 단계 하나라 어긋날 일이 없음
        const RootSignatureEntry* root = nullptr;
        HRESULT hr = S_OK;
        const GfxResult lr = merger.acquire(&root, &hr);
        if(lr == GfxResult::UNSUPPORTED) {   // acquire 의 UNSUPPORTED 는 한도 초과뿐
            detail::setGfxResult(lr, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        if(lr != GfxResult::OK) {
            detail::setGfxResult(lr, hr);
            return {};
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root->rootSignature;
        pd.CS = { cs->bytecode.data(), cs->bytecode.size() };
        auto p = makeUnique<ComputePipelineObject>();
        hr = ctx->device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&p->pso));
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        p->root = root;
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::ComputePipelineRecipe>(o);
        ComputePipeline created(adopt(std::move(p)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ComputePipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    // =====================================================================
    // 가속 구조 (spec-09a RT2)
    // =====================================================================
    //
    // Vulkan 과 같은 꼴입니다(그쪽 머리말). 결과 버퍼는 DEFAULT 힙(UAV 허용)이고 처음부터 끝까지 RAYTRACING_ACCELERATION_STRUCTURE 상태라
    // 전이가 없습니다. 빌드 입력(메시 버퍼)은 COMMON 에서 암묵 승격으로 읽히고, 스크래치는 UAV 를 허용한 버퍼(COMMON 에서 암묵 승격)입니다. 인스턴스 버퍼는
    // UPLOAD 힙의 링 사본입니다. 빌드끼리(BLAS → TLAS)는 콜백의 memoryBarrier(전역 UAV 배리어)가, 뒤 노드로는 노드 끝의 UAV 배리어와
    // 노드 경계(ExecuteCommandLists)가 넘깁니다.

    namespace {
        struct AccelObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            AccelerationStructureKind kind = AccelerationStructureKind::BOTTOM_LEVEL;
            D3D12MA::Allocation* alloc{};          // 결과 버퍼(리소스를 함께 쥠)
            D3D12_GPU_VIRTUAL_ADDRESS address = 0;
            uint64_t size = 0;                     // 결과 버퍼
            uint64_t buildScratch = 0;             // 빌드 스크래치
            bool built = false;                    // 빌드를 기록함
            uint64_t builtBatch = 0;               // 그 빌드의 묶음 번호(같은 묶음의 TLAS 가 읽으면 memoryBarrier 가 빠진 것)
            // 갱신 허용 BLAS(spec-58 AN4): refit 이 묶음에 넣을 때 updateMode(갱신 — 아니면 처음부터)
            bool allowUpdate = false;
            bool updateMode = false;
            uint64_t updateScratch = 0;
            bool rebuild = false;                  // 되살린 BLAS(spec-62): 잃기 전에 빌드했으므로, 이것을 든 TLAS 의 빌드가 먼저 다시 빌드함
            bool relink = false;                   // 되살린 TLAS: 인스턴스가 가리키는 BLAS 의 주소를 다시 읽어야 함
            // BLAS
            BottomLevelCreationOptions options;
            Mesh mesh;
            D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC triangles{};
            // TLAS
            uint32_t capacity = 0;
            bool fastTrace = false;
            bool dirty = false;                    // 그림자가 지난 빌드 뒤에 바뀜
            Array<D3D12_RAYTRACING_INSTANCE_DESC> shadow;   // 지금 인스턴스(개수 = shadow.size())
            CowArray<AccelerationStructure> refs;           // shadow[i] 의 BLAS(쓰기는 바뀐 칸만 edit())
            CowArray<AccelerationStructure> builtRefs;      // 지금 GPU 구조가 가리키는 BLAS(빌드 때 refs 를 공유, spec-25 CW)
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};       // 인스턴스 버퍼 링 사본(UPLOAD 힙, 용량 × 64B)
            uint32_t copyCount = 0;

            AccelObject& operator=(AccelObject&&) = default;
            /// 빌드는 다시 해야 합니다. TLAS 의 인스턴스는 CPU 에 있으므로 남기고, 다음 ComputePass::build 가 BLAS 의 새 주소로 잇습니다.
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<AccelObject*>(o);
                const bool again = built || rebuild;
                Array<D3D12_RAYTRACING_INSTANCE_DESC> instances = std::move(shadow);
                CowArray<AccelerationStructure> instanceRefs;
                instanceRefs.swap(refs);
                *this = std::move(*f);
                *f = AccelObject{};
                if(kind == AccelerationStructureKind::BOTTOM_LEVEL) rebuild = again;
                else {
                    shadow = std::move(instances);
                    refs.swap(instanceRefs);
                    relink = !refs.empty();
                }
                return true;
            }
            ~AccelObject() override { releaseGpu(); }
            void releaseGpu() override {
                release(alloc);
                for(uint32_t i = 0; i < copyCount; ++i) release(copies[i].alloc);
                copyCount = 0;
            }
        };

        /// 다시 빌드한 TLAS 가 더는 가리키지 않는 BLAS 참조 묶음. 그 빌드 노드의 번호가 끝나면 놓입니다.
        struct AccelRefsObject : D3D12Object {
            CowArray<AccelerationStructure> refs;
            void releaseGpu() override {}   // GPU 쪽이 없음
        };

        /// 빈 핸들이면 알리고, 잃은 디바이스의 것이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        AccelObject* liveAccel(detail::GfxObject* o) {
            auto a = static_cast<AccelObject*>(o);
            if(!a || !a->isCurrent()) {
                if(a) {
                    detail::logStaleHandle(a, "AccelerationStructure");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT("acceleration structure handle is empty");
                return nullptr;
            }
            return a;
        }
    }

    AccelerationStructure Graphics::createBottomLevel(const Mesh& mesh, const BottomLevelCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "bottomLevel").resourceArg("mesh", mesh);)
        if(!deviceReady()) return {};
        if(!ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        collectRetired();
        const auto m = static_cast<const BufferObject*>(mesh.get());
        if(!m || !m->isCurrent() || m->vertexStride == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!m->fixed) {   // 모양이 바뀌는 메시의 다시 빌드·refit 은 아직 없음
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }
        // 위치 형식(spec-09a 보충 1): 오프셋 + 형식 크기 ≤ 정점 간격, 주소·간격은 성분 크기의 배수
        constexpr DXGI_FORMAT FORMATS[] = { DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R16G16B16A16_SNORM, DXGI_FORMAT_R16G16_SNORM };
        constexpr uint32_t BYTES[] = { 12, 8, 8, 4 };
        constexpr uint32_t COMPONENT[] = { 4, 4, 2, 2 };
        const uint32_t f = static_cast<uint32_t>(m->positionFormat);
        if(f >= std::size(FORMATS) || m->positionOffset + BYTES[f] > m->vertexStride || m->positionOffset % COMPONENT[f] || m->vertexStride % COMPONENT[f]) {
            LOGWITH("createBottomLevel: position offset", m->positionOffset, "/ format", f, "does not fit the vertex stride", m->vertexStride);
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const bool indexed = m->indexSize != 0;
        const uint32_t total = indexed ? m->copies[0].indexCount : m->copies[0].vertexCount;
        const uint32_t count = o.count ? o.count : (o.first <= total ? total - o.first : 0);
        if(o.first > total || count > total - o.first || count == 0 || count % 3) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(count / 3 > ctx->gfxLimits.maxAccelPrimitives) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::ACCEL_SIZE);
            return {};
        }

        auto a = makeUnique<AccelObject>();
        a->kind = AccelerationStructureKind::BOTTOM_LEVEL;
        const D3D12_GPU_VIRTUAL_ADDRESS base = m->copies[0].resource->GetGPUVirtualAddress();
        D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC& t = a->triangles;
        t.VertexFormat = FORMATS[f];
        t.VertexBuffer.StartAddress = base + m->positionOffset + (indexed ? 0 : uint64_t(o.first) * m->vertexStride);
        t.VertexBuffer.StrideInBytes = m->vertexStride;
        t.VertexCount = indexed ? m->copies[0].vertexCount : count;
        t.IndexFormat = indexed ? (m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT) : DXGI_FORMAT_UNKNOWN;
        t.IndexCount = indexed ? count : 0;
        t.IndexBuffer = indexed ? base + m->indexOffset + uint64_t(o.first) * m->indexSize : 0;
        a->options = o;
        a->mesh = mesh;

        D3D12_RAYTRACING_GEOMETRY_DESC g{};
        g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        g.Triangles = t;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = o.allowUpdate ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE
                                 : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        in.NumDescs = 1;
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.pGeometryDescs = &g;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        ctx->rq.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);

        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = info.ResultDataMaxSizeInBytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12MA::ALLOCATION_DESC ad{};
        ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        const HRESULT hr = ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, nullptr, &a->alloc, IID_NULL, nullptr);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        a->address = a->alloc->GetResource()->GetGPUVirtualAddress();
        a->size = info.ResultDataMaxSizeInBytes;
        a->buildScratch = info.ScratchDataSizeInBytes;
        a->updateScratch = info.UpdateScratchDataSizeInBytes;
        a->allowUpdate = o.allowUpdate;
        AccelerationStructure created(adopt(std::move(a)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    AccelerationStructure Graphics::createTopLevel(uint32_t capacity, const TopLevelCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "topLevel").uintArg("capacity", capacity);)
        if(!deviceReady()) return {};
        if(!ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        collectRetired();
        if(capacity == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(capacity > ctx->gfxLimits.maxAccelInstances) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::ACCEL_SIZE);
            return {};
        }
        auto a = makeUnique<AccelObject>();
        a->kind = AccelerationStructureKind::TOP_LEVEL;
        a->capacity = capacity;
        a->fastTrace = o.preferFastTrace;

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        in.Flags = a->fastTrace ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE
                                : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        in.NumDescs = capacity;
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        ctx->rq.device5->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);

        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = info.ResultDataMaxSizeInBytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12MA::ALLOCATION_DESC ad{};
        ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        const HRESULT hr = ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, nullptr, &a->alloc, IID_NULL, nullptr);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        a->address = a->alloc->GetResource()->GetGPUVirtualAddress();
        a->size = info.ResultDataMaxSizeInBytes;
        a->buildScratch = info.ScratchDataSizeInBytes;
        a->dirty = true;   // 인스턴스 0 개로도 한 번은 빌드해야 셰이더가 읽을 수 있음
        AccelerationStructure created(adopt(std::move(a)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void AccelerationStructure::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    AccelerationStructureKind AccelerationStructure::kind() const {
        auto a = static_cast<const AccelObject*>(get());
        if(!a) {
            YR_DEBUG_ALERT("empty AccelerationStructure handle");
            return AccelerationStructureKind::BOTTOM_LEVEL;
        }
        return a->kind;
    }

    bool AccelerationStructure::update(const AccelerationInstance* instances, uint32_t count) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("count", count);)
        AccelObject* a = liveAccel(get());
        if(!a || a->kind != AccelerationStructureKind::TOP_LEVEL || count > a->capacity || (count && !instances)) return false;
        for(uint32_t i = 0; i < count; ++i) {
            const auto b = instances[i].bottomLevel ? static_cast<const AccelObject*>(instances[i].bottomLevel->get()) : nullptr;
            if(!b || !b->isCurrent() || b->kind != AccelerationStructureKind::BOTTOM_LEVEL || instances[i].customIndex >= (1u << 24)) {
                YR_DEBUG_ALERT("AccelerationStructure::update: instance", i, "has no live bottom level or a custom index over 24 bits");
                return false;
            }
        }
        a->shadow.resize(count);
        if(a->refs.size() != count) a->refs.edit()->resize(count);   // 공유 중이면(지난 빌드) 바뀔 때만 떼어 냄
        for(uint32_t i = 0; i < count; ++i) {
            const AccelerationInstance& s = instances[i];
            D3D12_RAYTRACING_INSTANCE_DESC& v = a->shadow[i];
            std::memcpy(v.Transform, s.transform, sizeof(v.Transform));
            v.InstanceID = s.customIndex;
            v.InstanceMask = s.mask;
            v.InstanceContributionToHitGroupIndex = 0;
            v.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE | D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
            v.AccelerationStructure = static_cast<const AccelObject*>(s.bottomLevel->get())->address;
            if(a->refs[i].get() != s.bottomLevel->get()) (*a->refs.edit())[i] = *s.bottomLevel;
        }
        a->dirty = true;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool AccelerationStructure::updateRange(const AccelerationInstance* instances, uint32_t first, uint32_t count) {
        YR_GFX_TICK_ONLY(false);
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        AccelObject* a = liveAccel(get());
        if(!a || a->kind != AccelerationStructureKind::TOP_LEVEL || first > a->shadow.size() || count > a->shadow.size() - first
            || (count && !instances)) return false;
        for(uint32_t i = 0; i < count; ++i) {
            const auto b = instances[i].bottomLevel ? static_cast<const AccelObject*>(instances[i].bottomLevel->get()) : nullptr;
            if(!b || !b->isCurrent() || b->kind != AccelerationStructureKind::BOTTOM_LEVEL || instances[i].customIndex >= (1u << 24)) {
                YR_DEBUG_ALERT("AccelerationStructure::updateRange: instance", first + i, "has no live bottom level or a custom index over 24 bits");
                return false;
            }
        }
        for(uint32_t i = 0; i < count; ++i) {
            const AccelerationInstance& s = instances[i];
            D3D12_RAYTRACING_INSTANCE_DESC& v = a->shadow[first + i];
            std::memcpy(v.Transform, s.transform, sizeof(v.Transform));
            v.InstanceID = s.customIndex;
            v.InstanceMask = s.mask;
            v.InstanceContributionToHitGroupIndex = 0;
            v.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE | D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
            v.AccelerationStructure = static_cast<const AccelObject*>(s.bottomLevel->get())->address;
            if(a->refs[first + i].get() != s.bottomLevel->get()) (*a->refs.edit())[first + i] = *s.bottomLevel;
        }
        if(count) a->dirty = true;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    uint32_t AccelerationStructure::capacity() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && a->kind == AccelerationStructureKind::TOP_LEVEL ? a->capacity : 0;
    }

    uint32_t AccelerationStructure::instanceCount() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && a->kind == AccelerationStructureKind::TOP_LEVEL ? static_cast<uint32_t>(a->shadow.size()) : 0;
    }

    uint64_t AccelerationStructure::memorySize() const {
        auto a = static_cast<const AccelObject*>(get());
        return a ? a->size : 0;
    }

    bool AccelerationStructure::isBuilt() const {
        auto a = static_cast<const AccelObject*>(get());
        return a && a->isCurrent() && a->built;
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04g G4d-1, G2g 를 따라감)
    // =====================================================================
    //
    // 세트 = 디스크립터 테이블입니다. 정적 UBO(CBV)와 텍스처(SRV)는 셰이더에 보이는 힙에 연속 칸을 영구로 잡아 써 두고(그리기 때
    // 복사 없음), 그리기 때는 그 칸의 GPU 주소를 테이블로 묶기만 합니다. 동적 UBO 는 테이블이 아니라 루트 CBV(그리기마다 버퍼 주소 +
    // 칸 × 간격)이고, 샘플러는 샘플러 힙 한도(2048) 때문에 그리기 때 원본을 링으로 복사합니다(G4d-2).

    namespace {
        /// 사슬 서브패스 하나를 도는 내부 패스 노드(폴백: 서브패스마다 패스 하나). 패스 노드의 실행을 그대로 씁니다(병렬 표시도).
        class ChainPassGraph final : public PassGraph {
        public:
            using PassGraph::PassGraph;
            void run(PassRecorder* r, bool parallel) {
                setRecorder(r);
                setParallel(parallel);
                execute();
            }
        };

        /// 렌더 패스 사슬(spec-06f S7a, 정의는 아래 사슬 절 — 세트가 첨부를 꺼내므로 여기 둠). 폴백이라 첨부는 텍스처 객체이고, 서브패스마다
        /// 그 서브패스가 쓰는 첨부만 RTV·DSV 로 든 RenderPassObject(passes[k], 칸 = 첨부 번호, 빈칸은 null RTV)와 그것을 도는 내부 노드(nodes[k])를
        /// 둡니다. 입력으로 읽는 첨부는 SRV 로 같은 픽셀을 읽습니다(셰이더의 텍스처 판). 첨부 상태는 사슬이 늘 처음부터 끝까지 도는 것이라
        /// 서브패스마다 정적으로 정해 둡니다(RenderPassObject::chainBefore·chainReadAfter — 사슬 절).
        struct ChainObject : D3D12Object {
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];   // 첨부(표본 > 1 이면 다중 표본 본체 — 입력은 Texture2DMS SRV)
            Texture results[TargetLayout::MAX_COLOR_TARGETS];  // 표본 > 1: resolve 결과(layout.resolveMask — 마지막으로 쓰는 서브패스가 닫을 때)
            Texture depth;
            RenderPass passes[MAX_SUB];
            UniquePtr<ChainPassGraph> nodes[MAX_SUB];
            uint32_t next = 0;   // 다음에 돌 서브패스 번호(0 이면 열려 있지 않음)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 내용을 담는 마지막 서브패스의 캡처 노드(닫을 때 남은 첨부를 여기에 적음)
            uint32_t captureEpoch = 0;     // 그 노드가 속한 캡처(gpuCaptureEpoch)
#endif

            /// 서브패스 k 를 기록 콜백 r 로 돕니다(r 이 nullptr 이면 지우기·저장만).
            void runSubpass(uint32_t k, PassRecorder* r, bool parallel);
            /// 남은 서브패스를 빈 채로 돌려 닫습니다. 열려 있지 않으면 아무것도 안 함.
            void close();
            ChainObject& operator=(ChainObject&&) = default;
            bool takeBody(D3D12Object* o) override;   // 사슬 절
            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };

        /// 불변 세트. 묶은 리소스의 참조를 쥐고, 세트가 놓일 때(그 세트를 쓴 제출이 끝난 뒤) 함께 놓습니다. 그래서 세트로 쓴
        /// 리소스는 세트의 graphicsUse 만 찍으면 수명이 맞습니다.
        ///
        /// 갱신 가능한 정적 UBO·저장 버퍼는 링 사본마다 주소가 달라, 사본 조합마다 테이블 칸 묶음 변형을 그때그때 만들어 둡니다(Vulkan 과 같은
        /// 규칙, 조합 수는 3^(갱신 가능 버퍼 수) 이하이고 변형은 세트와 함께 놓임). G4d-2 는 묶은 변형이 가리키는 사본의 graphicsUse 도 찍어야 합니다.
        ///
        /// 저장 리소스(G5d): 쓰는 저장 버퍼(writable)와 저장 텍스처는 노드 사이 늘 COMMON 이고, 컴퓨트 노드가 디스패치 직전에 이 세트가
        /// 원하는 상태(storageUses)로 명시 전이합니다(컴퓨트 노드 절). 다른 자리(읽기만 하는 저장 버퍼, 그래픽스 패스)는 암묵 승격으로 읽습니다.
        /// 자원 표(spec-34 IBc)의 백엔드 상태. 표는 SetObject 이고(묶기·그리기 검사·피드백 검사·번호 찍기를 세트 길 그대로 탐) 이것을 table 로 듭니다.
        /// 칸 텍스처는 SetObject::textures(칸 수만큼, 빈 칸은 empty)이고, 테이블 칸은 링 사본(cbvSrvGpu 의 연속 칸 수만큼)입니다. 칸을 바꾸면
        /// GPU 가 다 읽은 사본에 바뀐 칸만 복사합니다(Vulkan 과 같은 규칙 — 칸마다 바뀐 판 slotVersion, 사본마다 써 둔 판 version).
        struct TableState {
            struct Copy {
                DescriptorAllocator::Range range;
                uint64_t lastUse = 0;   // 지금 사본이 아닐 때만 뜻이 있음(떠날 때의 표 graphicsUse)
                uint64_t version = 0;
            };
            Copy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            Array<uint64_t> slotVersion;
            uint64_t version = 1;
            Texture empty;                 // 빈 칸이 읽는 1×1 검정 불투명(표마다 하나)
            detail::TextureTableSlots slots;
        };

        struct SetObject : D3D12Object {
            struct Variant {
                uint64_t key;                       // 갱신 가능 정적 버퍼마다 지금 사본 번호 2비트
                DescriptorAllocator::Range range;   // cbvSrvGpu 의 칸: 정적 UBO, 텍스처, 정적 저장 버퍼, 저장 텍스처 칸 순
            };
            /// 컴퓨트 디스패치가 맞춰 둘 상태 하나(UAV 또는 NON_PIXEL_SHADER_RESOURCE).
            struct StorageUse {
                ID3D12Resource* resource;
                D3D12_RESOURCE_STATES state;
            };
            ShaderSetLayout layout{};                           // 타입별 개수(파이프라인과 대조)
            Array<UniformBuffer> uniformBuffers;          // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers;   // DYNAMIC_UBO 자리
            Array<Texture> textures;                      // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                      // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<StorageBuffer> storageBuffers;          // STATIC_STORAGE 자리
            Array<StorageBuffer> dynamicStorageBuffers;   // DYNAMIC_STORAGE 자리(루트 SRV·UAV)
            Array<Texture> storageTextures;               // STORAGE_TEXTURE 자리
            Array<uint32_t> storageMips;                  // 위와 나란한 밉(storageTextureMips, spec-04r G10)
            Array<Texture> inputAttachments;              // INPUT_ATTACHMENT 자리(사슬 첨부 — 폴백은 같은 픽셀 텍스처 읽기)
            Array<AccelerationStructure> accels;          // ACCELERATION_STRUCTURE 자리(TLAS SRV, 테이블 끝)
            Array<AccelObject*> accelObjects;             // 위와 같은 것(묶을 때 번호를 찍음)
            Array<StorageUse> storageUses;                // 쓸 수 있는 저장 리소스마다(쓰는 버퍼·저장 텍스처, 샘플링 자리의 저장 텍스처 포함)
            /// 변형 목록 한 판. 늘 때마다 새 판을 만들어 게시하고(쓰기 시 복사), 지난 판은 읽던 스레드가 아직 볼 수 있으므로
            /// Published 가 들고 있다가 세트가 놓일 때 함께 지웁니다(판 수 = 변형 수 ≤ 3^(갱신 가능 버퍼 수)).
            struct VariantList {
                Array<Variant> items;
            };
            Array<const BufferObject*> updatable;         // 갱신 가능 정적 UBO·저장 버퍼(변형 열쇠의 순서)
            Published<VariantList> variants;      // 지금 판. 읽기는 잠그지 않음, 게시는 variantMutex 아래(기록 풀이 있을 때)
            UniquePtr<TableState> table;                        // 자원 표(TextureTable, spec-34 IBc)면 있음 — 변형 대신 표의 지금 사본

            ~SetObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(table) {   // 자원 표: 사본 칸을 돌려줌(tick 만 바꾸므로 잠그지 않음)
                    for(TableState::Copy& c : table->copies) ctx->cbvSrvGpu.free(&c.range);
                    table->copyCount = 0;
                    return;
                }
                std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 힙에서 변형을 만들 수 있음
                if(ctx->pool) lock.lock();
                if(const VariantList* list = variants.load()) {
                    for(const Variant& v : list->items) {
                        auto range = v.range;   // 판은 읽기 전용(Published) — 곧 reset 으로 지우므로 칸 값만 복사해 돌려줌
                        ctx->cbvSrvGpu.free(&range);
                    }
                }
                variants.reset();
            }

            /// 지금 사본 조합의 변형(값). 없으면 만들어 씁니다. 실패하면 *out 을 건드리지 않습니다.
            /// 병렬 기록 노드의 작업 스레드도 부릅니다. 찾기는 내보낸 판을 잠금 없이 읽고(그리기마다 불려 잠그면 스레드끼리 다툼 —
            /// G5 측정), 없어서 만들 때만 기록 풀이 있으면 힙·판 교체를 잠급니다.
            HRESULT current(Variant* out) {
                if(table) {   // 자원 표: 칸을 바꿀 때(tick) 이미 지금 사본에 복사했음
                    *out = Variant{ 0, table->copies[table->current].range };
                    return S_OK;
                }
                uint64_t key = 0;
                for(size_t k = 0; k < updatable.size(); ++k) key |= uint64_t(updatable[k]->current) << (2 * k);
                const VariantList* list = variants.load();
                if(list) {
                    for(const Variant& v : list->items) {
                        if(v.key == key) {
                            *out = v;
                            return S_OK;
                        }
                    }
                }

                std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);
                if(ctx->pool) lock.lock();
                const VariantList* head = variants.load();   // 잠그는 동안 다른 스레드가 같은 변형을 만들었을 수 있음
                if(head != list) {
                    for(const Variant& v : head->items) {
                        if(v.key == key) {
                            *out = v;
                            return S_OK;
                        }
                    }
                }

                Variant v{ key, {} };
                const uint32_t count = static_cast<uint32_t>(uniformBuffers.size() + textures.size() + storageBuffers.size() + storageTextures.size()
                    + inputAttachments.size() + accelObjects.size());
                const HRESULT hr = ctx->cbvSrvGpu.allocate(ctx->device, count, &v.range);
                if(FAILED(hr)) return hr;
                uint32_t i = 0;
                for(const UniformBuffer& u : uniformBuffers) {
                    auto b = static_cast<const BufferObject*>(u.get());
                    D3D12_CONSTANT_BUFFER_VIEW_DESC cd{};
                    cd.BufferLocation = b->copies[b->fixed ? 0 : b->current].resource->GetGPUVirtualAddress();
                    cd.SizeInBytes = b->elementStride;
                    ctx->device->CreateConstantBufferView(&cd, ctx->cbvSrvGpu.cpu(v.range, i++));
                }
                for(const Texture& t : textures) {
                    auto to = static_cast<const TextureObject*>(t.get());
                    ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(v.range, i++), ctx->srvCpu.cpu(to->srv, 0),
                        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                }
                // 저장 버퍼: 원시 뷰(R32_TYPELESS, 4 바이트 원소). 셰이더가 읽기만 하면 SRV, 아니면 UAV
                const bool storageWrites = !(layout.readonlyStorage & 1u);
                for(const StorageBuffer& u : storageBuffers) {
                    auto b = static_cast<const BufferObject*>(u.get());
                    ID3D12Resource* r = b->copies[b->fixed ? 0 : b->current].resource;
                    if(storageWrites) {
                        D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
                        ud.Format = DXGI_FORMAT_R32_TYPELESS;
                        ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                        ud.Buffer.NumElements = b->elementSize / 4;
                        ud.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
                        ctx->device->CreateUnorderedAccessView(r, nullptr, &ud, ctx->cbvSrvGpu.cpu(v.range, i++));
                    }
                    else {
                        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
                        sd.Format = DXGI_FORMAT_R32_TYPELESS;
                        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        sd.Buffer.NumElements = b->elementSize / 4;
                        sd.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
                        ctx->device->CreateShaderResourceView(r, &sd, ctx->cbvSrvGpu.cpu(v.range, i++));
                    }
                }
                // 저장 텍스처: 셰이더가 읽기만 하면 SRV(샘플링 원본과 같음), 아니면 UAV 원본
                const bool textureWrites = layout.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY);
                for(size_t k = 0; k < storageTextures.size(); ++k) {   // 밉 하나(spec-04r G10)
                    auto to = static_cast<const TextureObject*>(storageTextures[k].get());
                    const uint32_t m = storageMips[k];
                    const D3D12_CPU_DESCRIPTOR_HANDLE from = textureWrites ? ctx->srvCpu.cpu(to->uav, m)
                        : to->mipSrv.block ? ctx->srvCpu.cpu(to->mipSrv, m) : ctx->srvCpu.cpu(to->srv, 0);
                    ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(v.range, i++), from, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                }
                for(const Texture& t : inputAttachments) {
                    auto to = static_cast<const TextureObject*>(t.get());
                    ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(v.range, i++), ctx->srvCpu.cpu(to->srv, 0),
                        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                }
                for(const AccelObject* a : accelObjects) {   // 가속 구조 SRV 는 리소스 없이 GPU 주소로
                    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
                    sd.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
                    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    sd.RaytracingAccelerationStructure.Location = a->address;
                    ctx->device->CreateShaderResourceView(nullptr, &sd, ctx->cbvSrvGpu.cpu(v.range, i++));
                }
                auto next = makeUnique<VariantList>();
                if(head) next->items = head->items.clone();
                next->items.pushBack(v);
                variants.publish(std::move(next));
                *out = v;
                return S_OK;
            }
        };
    }

    namespace {
        /// 자원 표 사본 하나에 바뀐 칸(slotVersion > 사본의 판)만 복사합니다(spec-34 IBc).
        void writeTableCopy(SetObject* s, TableState::Copy& c) {
            TableState& t = *s->table;
            for(uint32_t i = 0; i < t.slotVersion.size(); ++i) {
                if(t.slotVersion[i] <= c.version) continue;
                auto to = static_cast<const TextureObject*>(s->textures[i].get());
                ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(c.range, i), ctx->srvCpu.cpu(to->srv, 0), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            c.version = t.version;
        }

        /// 칸을 바꾼 뒤(tick): 지금 사본이 GPU 에 쓰이는 중이면 다 읽은 사본(없으면 늘리고, 상한이면 가장 먼저 끝날 것을 기다림)으로 옮기고
        /// 그 사본에 바뀐 칸을 복사합니다. 기다릴 수 없으면 false(이번 바꿈은 다음 바꿈 때 함께 씀).
        bool refreshTable(SetObject* s) {
            TableState& t = *s->table;
            QueueTimeline& g = ctx->gq;
            if(t.copyCount == 0) return false;
            if(!g.isDone(s->graphicsUse)) {
                t.copies[t.current].lastUse = s->graphicsUse;
                uint32_t next = UINT32_MAX;
                for(uint32_t i = 0; i < t.copyCount && next == UINT32_MAX; ++i) {
                    if(i != t.current && g.isDone(t.copies[i].lastUse)) next = i;
                }
                if(next == UINT32_MAX && t.copyCount < Graphics::MAX_RING_COPIES) {
                    TableState::Copy& c = t.copies[t.copyCount];
                    if(SUCCEEDED(ctx->cbvSrvGpu.allocate(ctx->device, static_cast<uint32_t>(s->textures.size()), &c.range))) {
                        c.version = 0;
                        c.lastUse = 0;
                        next = t.copyCount++;
                    }
                    else LOGWITH("TextureTable: shader-visible descriptor heap is full; waiting for an older copy");
                }
                if(next == UINT32_MAX) {
                    uint32_t oldest = UINT32_MAX;
                    for(uint32_t i = 0; i < t.copyCount; ++i) {
                        if(i != t.current && (oldest == UINT32_MAX || t.copies[i].lastUse < t.copies[oldest].lastUse)) oldest = i;
                    }
                    if(oldest == UINT32_MAX || !g.waitFor(t.copies[oldest].lastUse)) {
                        YR_DEBUG_ALERT("TextureTable: every copy is used by command lists not yet submitted; the change shows after the next change");
                        return false;
                    }
                    next = oldest;
                }
                t.current = next;
            }
            writeTableCopy(s, t.copies[t.current]);
            return true;
        }

        /// 표에 넣을 수 있는 텍스처인가(지금 디바이스의 샘플링할 수 있는 float 2D). 아니면 알리고 nullptr.
        TextureObject* tableTexture(const Texture& texture, const char* what) {
            auto to = static_cast<TextureObject*>(texture.get());
            if(!to || !to->isCurrent()) {
                if(to) {
                    detail::logStaleHandle(to, "Texture");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT(what, ": empty Texture handle");
                return nullptr;
            }
            if(to->arrayType || to->volume || to->layers != 1 || !to->srv.block || to->stencilOnly || formatBaseType(to->engineFormat) != ShaderBaseType::FLOAT) {
                YR_DEBUG_ALERT(what, ": a texture table takes float 2D textures (not array, cube, 3D, integer formats or stencil views)");
                return nullptr;
            }
            return to;
        }

        /// 칸 slot 의 텍스처를 바꿉니다(tick, 검사 뒤). 옛 텍스처는 그때까지 표를 쓴 제출이 끝난 뒤 놓이게 번호를 옮겨 둡니다.
        void setTableSlot(SetObject* s, uint32_t slot, const Texture& texture) {
            auto old = static_cast<TextureObject*>(s->textures[slot].get());
            if(old) old->graphicsUse = yr::max(old->graphicsUse, s->graphicsUse);
            s->textures[slot] = texture;
            s->table->slotVersion[slot] = ++s->table->version;
            refreshTable(s);
        }

        /// 표를 바꾸기 전에(tick): 병렬 기록이 찍을 번호를 거두고, 끝난 제출이 쓰던 비운 칸을 돌려받습니다.
        SetObject* tableForChange(detail::GfxObject* o, const char* what) {
            YR_GFX_TICK_ONLY(nullptr);
            auto s = static_cast<SetObject*>(o);
            if(!s || !s->isCurrent() || !s->table) {
                if(s && !s->isCurrent()) {
                    detail::logStaleHandle(s, "TextureTable");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT(what, ": empty TextureTable handle");
                return nullptr;
            }
            waitRecording();
            ctx->gq.poll();
            s->table->slots.reclaim(ctx->gq.completed);
            return s;
        }
    }

    TextureTable Graphics::createTextureTable(const TextureTableCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();
        if(!ctx->textureTable()) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEVICE_FEATURE);
            return {};
        }
        if(o.slotCount == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.slotCount > TABLE_SLOT_CAP) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        auto s = makeUnique<SetObject>();
        s->table = makeUnique<TableState>();
        TableState& t = *s->table;
        s->layout.count[uint32_t(ShaderResourceType::TEXTURE_TABLE)] = 1;
        // 빈 칸이 읽는 1×1 검정 불투명(엔진 기본 텍스처)
        const uint8_t black[4] = { 0, 0, 0, 255 };
        TextureCreationOptions eo;
        eo.width = 1;
        eo.height = 1;
        eo.data = black;
        t.empty = createTexture(eo);
        if(!t.empty) return {};   // createTexture 가 결과를 남김
        s->textures.assign(o.slotCount, t.empty);
        t.slotVersion.assign(o.slotCount, 1);
        t.slots.init(o.slotCount);
        const HRESULT hr = ctx->cbvSrvGpu.allocate(ctx->device, o.slotCount, &t.copies[0].range);
        if(FAILED(hr)) {
            if(hr == E_OUTOFMEMORY) LOGWITH("Shader-visible descriptor heap is full (", GPU_DESCRIPTOR_CAPACITY, "descriptors)");
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        t.copyCount = 1;
        writeTableCopy(s.get(), t.copies[0]);
        TextureTable created(adopt(std::move(s)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void TextureTable::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    uint32_t TextureTable::slotCount() const {
        auto s = static_cast<const SetObject*>(get());
        return s && s->table ? static_cast<uint32_t>(s->textures.size()) : 0u;
    }

    uint32_t TextureTable::add(const Texture& texture) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_ADD); cap.resourceArg("table", *this).resourceArg("texture", texture);)
        SetObject* s = tableForChange(get(), "TextureTable::add");
        if(!s || !tableTexture(texture, "TextureTable::add")) return NO_SLOT;
        const uint32_t slot = s->table->slots.acquire();
        if(slot == detail::TextureTableSlots::NONE) {
            YR_DEBUG_ALERT("TextureTable::add: no free slot (", s->table->slots.pendingCount(), "slots are waiting for the GPU)");
            return NO_SLOT;
        }
        setTableSlot(s, slot, texture);
        YR_CAPTURE(cap.uintArg("slot", slot).sent();)
        return slot;
    }

    void TextureTable::replace(uint32_t slot, const Texture& texture) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_REPLACE); cap.resourceArg("table", *this).uintArg("slot", slot).resourceArg("texture", texture);)
        SetObject* s = tableForChange(get(), "TextureTable::replace");
        if(!s || !tableTexture(texture, "TextureTable::replace")) return;
        if(!s->table->slots.used(slot)) {
            YR_DEBUG_ALERT("TextureTable::replace: slot", slot, "is not in use (add it first)");
            return;
        }
        setTableSlot(s, slot, texture);
        YR_CAPTURE(cap.sent();)
    }

    void TextureTable::remove(uint32_t slot) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::TABLE_REMOVE); cap.resourceArg("table", *this).uintArg("slot", slot);)
        SetObject* s = tableForChange(get(), "TextureTable::remove");
        if(!s) return;
        if(!s->table->slots.release(slot, s->graphicsUse)) {
            YR_DEBUG_ALERT("TextureTable::remove: slot", slot, "is not in use");
            return;
        }
        setTableSlot(s, slot, s->table->empty);
        YR_CAPTURE(cap.sent();)
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();

        // ---- 레이아웃: 기술자 직접 또는 셰이더의 세트 번호 ----
        ShaderSetLayout desc{};
        if(o.layout) {
            desc = *o.layout;
        }
        else {
            const auto m = o.shader ? static_cast<const ShaderModuleObject*>(o.shader->get()) : nullptr;
            if(!m || !m->isCurrent() || o.set >= SHADER_SET_COUNT) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            desc = m->sets[o.set];
        }
        auto count = [&](ShaderResourceType t) { return uint32_t(desc.count[static_cast<uint32_t>(t)]); };
        // 입력 첨부: 사슬의 서브패스 입력 수와 개수가 같아야 함(배열 칸 j = inputMask 의 j 번째 비트)
        const auto chain = o.inputChain ? static_cast<const ChainObject*>(o.inputChain->get()) : nullptr;
        if(o.inputChain && (!chain || !chain->isCurrent() || o.inputSubpass >= chain->layout.subpassCount)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const uint32_t inputMask = chain ? chain->layout.subpasses[o.inputSubpass].inputMask : 0;   // 비트 MAX_COLOR = 깊이 입력(마지막 칸)
        uint32_t inputCount = 0;
        for(uint32_t a = 0; a <= TargetLayout::MAX_COLOR_TARGETS; ++a) inputCount += (inputMask >> a) & 1u;
        if(count(ShaderResourceType::INPUT_ATTACHMENT) != (chain ? inputCount : 0) || (chain && inputCount == 0)) {
            LOGWITH("Shader resource set mismatch: input attachment slots", count(ShaderResourceType::INPUT_ATTACHMENT), "/ subpass inputs", inputCount,
                chain ? "" : "(no inputChain given)");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 채울 배열이 아직 없는 타입(결합 샘플러 — 준고급)
        if(count(ShaderResourceType::COMBINED_SAMPLER)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }
        // 가속 구조 자리는 ray query 장치에서만(아니면 그 원인)
        if(count(ShaderResourceType::ACCELERATION_STRUCTURE) && !ctx->rq.enabled) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, ctx->rq.reason);
            return {};
        }
        // 자원 표 자리(spec-34 IBc)는 세트가 아니라 TextureTable 로 채웁니다(Graphics::createTextureTable + bindTable)
        if(count(ShaderResourceType::TEXTURE_TABLE)) {
            LOGWITH("createShaderResourceSet: set", o.set, "is a texture table (YR_TEXTURE_TABLE) — use Graphics::createTextureTable and bindTable");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 개수: 레이아웃의 타입별 개수와 같아야 함. 샘플러를 생략하면 텍스처마다 기본 샘플러(개수가 같을 때만) ----
        const bool defaultSamplers = o.samplerCount == 0 && count(ShaderResourceType::SAMPLER) > 0;
        if(o.uniformBufferCount != count(ShaderResourceType::STATIC_UBO) || o.dynamicUniformBufferCount != count(ShaderResourceType::DYNAMIC_UBO)
            || o.textureCount != count(ShaderResourceType::SAMPLED_TEXTURE)
            || (defaultSamplers ? count(ShaderResourceType::SAMPLER) != o.textureCount : o.samplerCount != count(ShaderResourceType::SAMPLER))
            || o.storageBufferCount != count(ShaderResourceType::STATIC_STORAGE)
            || o.dynamicStorageBufferCount != count(ShaderResourceType::DYNAMIC_STORAGE)
            || o.storageTextureCount != count(ShaderResourceType::STORAGE_TEXTURE)
            || o.accelerationStructureCount != count(ShaderResourceType::ACCELERATION_STRUCTURE)) {
            LOGWITH("Shader resource set mismatch: resource counts differ from the set layout (UBO", o.uniformBufferCount, "/",
                count(ShaderResourceType::STATIC_UBO), ", dynamic UBO", o.dynamicUniformBufferCount, "/", count(ShaderResourceType::DYNAMIC_UBO),
                ", texture", o.textureCount, "/", count(ShaderResourceType::SAMPLED_TEXTURE), ", sampler", o.samplerCount, "/",
                count(ShaderResourceType::SAMPLER), ", storage buffer", o.storageBufferCount, "/", count(ShaderResourceType::STATIC_STORAGE),
                ", dynamic storage buffer", o.dynamicStorageBufferCount, "/", count(ShaderResourceType::DYNAMIC_STORAGE),
                ", storage texture", o.storageTextureCount, "/", count(ShaderResourceType::STORAGE_TEXTURE), ", acceleration structure",
                o.accelerationStructureCount, "/", count(ShaderResourceType::ACCELERATION_STRUCTURE), ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SET_RESOURCE_COUNT);
            return {};
        }
        if((o.uniformBufferCount && !o.uniformBuffers) || (o.dynamicUniformBufferCount && !o.dynamicUniformBuffers)
            || (o.textureCount && !o.textures) || (o.samplerCount && !o.samplers)
            || (o.storageBufferCount && !o.storageBuffers) || (o.dynamicStorageBufferCount && !o.dynamicStorageBuffers)
            || (o.storageTextureCount && !o.storageTextures) || (o.accelerationStructureCount && !o.accelerationStructures)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto s = makeUnique<SetObject>();
        s->layout = desc;
        // 가속 구조: 지금 디바이스의 TLAS
        for(uint32_t i = 0; i < o.accelerationStructureCount; ++i) {
            const auto a = o.accelerationStructures[i] ? static_cast<AccelObject*>(o.accelerationStructures[i]->get()) : nullptr;
            if(!a || !a->isCurrent() || a->kind != AccelerationStructureKind::TOP_LEVEL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->accels.pushBack(*o.accelerationStructures[i]);
            s->accelObjects.pushBack(a);
        }
        // ---- 리소스: 비어 있지 않고 지금 디바이스의 것. 정적 자리는 dynamic = false, 동적 자리는 dynamic = true 버퍼 ----
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const UniformBuffer* const* list = dynamicSlot ? o.dynamicUniformBuffers : o.uniformBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicUniformBufferCount : o.uniformBufferCount;
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent()) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "UBO slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::UBO_DYNAMIC_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).pushBack(*list[i]);
                if(!dynamicSlot && !b->fixed) s->updatable.pushBack(b);   // 동적 UBO 는 루트 CBV 라 그리기 때 사본 주소를 씀
            }
        }
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !t->isCurrent() || !t->srv.block) {   // SRV 가 없으면 sampledAfter 가 아닌 렌더 타깃(그런 핸들은 꺼낼 길이 없음)
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            // 샘플 타입(spec-04r G10c). 스텐실 보기(spec-38 GB④)는 정수(UINT)
            const ShaderBaseType baseType = t->stencilOnly ? ShaderBaseType::UINT : formatBaseType(t->engineFormat);
            if(static_cast<uint8_t>(baseType) != desc.sampleType) {
                LOGWITH("Shader resource set mismatch: texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat), t->stencilOnly ? "(stencil view)" : "",
                    "but the shader's sample type is", uint32_t(desc.sampleType), "(0 float, 1 int, 2 uint)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SAMPLE_TYPE);
                return {};
            }
            s->textures.pushBack(*o.textures[i]);
            if(defaultSamplers) s->samplers.pushBack(t->defaultSampler);
            if(t->storage) s->storageUses.pushBack({ t->resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE });   // 같은 노드에서 쓴 뒤 샘플링할 수 있음
        }
        for(uint32_t i = 0; i < o.samplerCount; ++i) {
            const auto sm = o.samplers[i] ? static_cast<const SamplerObject*>(o.samplers[i]->get()) : nullptr;
            if(!sm || !sm->isCurrent()) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->samplers.pushBack(*o.samplers[i]);
        }
        // 저장 버퍼: 정적·동적 자리는 dynamic 표시와, 셰이더가 쓰는(readonly 가 아닌) 자리는 writable 버퍼와 맞아야 함
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const StorageBuffer* const* list = dynamicSlot ? o.dynamicStorageBuffers : o.storageBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicStorageBufferCount : o.storageBufferCount;
            const bool slotWrites = !(desc.readonlyStorage & (dynamicSlot ? 2u : 1u));
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent()) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "storage buffer slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_DYNAMIC_FLAG);
                    return {};
                }
                if(slotWrites && !b->writable) {
                    LOGWITH("Shader resource set mismatch: the shader writes storage buffer slot", i, "but the buffer was created with writable = false");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_WRITABLE_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicStorageBuffers : s->storageBuffers).pushBack(*list[i]);
                if(!dynamicSlot && !b->fixed) s->updatable.pushBack(b);   // 동적 자리는 루트 서술자라 그리기 때 사본 주소를 씀
                // 쓰는 버퍼만 UAV 가 될 수 있어 상태를 맞춤(읽기만 하는 버퍼는 늘 승격으로 읽힘 — 갱신 가능이면 UPLOAD 힙 GENERIC_READ)
                if(b->writable) {
                    s->storageUses.pushBack({ b->copies[0].resource,
                        slotWrites ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE });
                }
            }
        }
        // 저장 텍스처: storage 로 만든 것이고 포맷이 셰이더의 포맷 한정자와 같아야 함(ShaderImageFormat 순서의 엔진 포맷)
        constexpr TextureFormat IMAGE_FORMATS[] = { TextureFormat::NONE, TextureFormat::RGBA8_UNORM, TextureFormat::R8_UNORM,
            TextureFormat::RG8_UNORM, TextureFormat::RGBA16_FLOAT, TextureFormat::R32_FLOAT, TextureFormat::R32_UINT, TextureFormat::R32_SINT,
            TextureFormat::RG32_UINT };
        static_assert(std::size(IMAGE_FORMATS) == static_cast<size_t>(ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
        const TextureFormat imageFormat = desc.storageTextureFormat < std::size(IMAGE_FORMATS) ? IMAGE_FORMATS[desc.storageTextureFormat] : TextureFormat::NONE;
        const bool readOnly = desc.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY);
        const bool readWrite = desc.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_WRITE);
        for(uint32_t i = 0; i < o.storageTextureCount; ++i) {
            const auto t = o.storageTextures[i] ? static_cast<const TextureObject*>(o.storageTextures[i]->get()) : nullptr;
            if(!t || !t->isCurrent()) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!t->storage) {
                LOGWITH("Shader resource set mismatch: storage texture slot", i, "got a texture created with storage = false");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_FLAG);
                return {};
            }
            if(t->engineFormat != imageFormat) {
                LOGWITH("Shader resource set mismatch: storage texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat),
                    "but the shader's format qualifier is", static_cast<uint32_t>(imageFormat), "(TextureFormat values)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_FORMAT);
                return {};
            }
            if(t->arrayType != (desc.storageArray != 0)) {   // image2DArray ↔ 2D 배열(spec-04r G10)
                LOGWITH("Shader resource set mismatch: storage texture slot", i, t->arrayType ? "is a 2D array" : "is not a 2D array",
                    "but the shader declares", desc.storageArray ? "image2DArray" : "a non-array image");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STORAGE_TEXTURE_TYPE);
                return {};
            }
            const uint32_t mip = o.storageTextureMips ? o.storageTextureMips[i] : 0u;
            if(mip >= t->mipLevels) {
                LOGWITH("Shader resource set: storage texture slot", i, "mip", mip, "is out of range (mip levels", t->mipLevels, ")");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(readWrite && !supportsFormat(t->engineFormat, FormatUsage::STORAGE_READ_WRITE)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_STORAGE);
                return {};
            }
            s->storageTextures.pushBack(*o.storageTextures[i]);
            s->storageMips.pushBack(mip);
            s->storageUses.pushBack({ t->resource, readOnly ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS });
        }
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            if((inputMask >> a) & 1u) s->inputAttachments.pushBack(chain->colors[a]);
        }
        if(inputMask & detail::CHAIN_INPUT_DEPTH_BIT) {   // 깊이 입력: 사슬이 깊이를 TYPELESS + SRV 로 만듦
            s->inputAttachments.pushBack(chain->depth);
        }
        if(s->updatable.size() > 32) {   // 변형 열쇠 64비트 = 버퍼마다 2비트
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UPDATABLE_BUFFER_COUNT);
            return {};
        }

        SetObject::Variant first{};
        const HRESULT hr = s->current(&first);   // 지금 조합의 변형을 미리 만들어 실패를 여기서 알림
        if(FAILED(hr)) {
            if(hr == E_OUTOFMEMORY) LOGWITH("Shader-visible descriptor heap is full (", GPU_DESCRIPTOR_CAPACITY, "descriptors)");
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        ShaderResourceSet created(adopt(std::move(s)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ShaderResourceSet::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다. 컴퓨트·저장 리소스는 기능 수준 11_0 이면 늘 있습니다(CS 5.0).
    bool Graphics::isDeviceReady() { return ctx && ctx->device && !detail::deviceLostPending(); }

    const GfxLimits& Graphics::limits() {
        static const GfxLimits NONE{};
        if(!ctx || !ctx->device) return NONE;
        return ctx->gfxLimits;
    }

    bool Graphics::supports(GfxFeature feature) {
        if(!ctx || !ctx->device) return false;
        switch(feature) {
            case GfxFeature::SUBPASS: return false;
            case GfxFeature::GEOMETRY_SHADER: return false;
            case GfxFeature::TESSELLATION: return false;
            case GfxFeature::COMPUTE: return true;
            case GfxFeature::COMBINED_SAMPLER: return false;
            case GfxFeature::STORAGE_BUFFER: return true;
            case GfxFeature::LAYERED_RENDERING: return false;
            case GfxFeature::CUBE_ARRAY: return false;
            case GfxFeature::POINT_LIST: return false;
            case GfxFeature::STORAGE_TEXTURE: return true;
            case GfxFeature::PARALLEL_RECORDING: return ctx->pool != nullptr;
            case GfxFeature::RAY_QUERY: return ctx->rq.enabled;
            // 깊이는 늘 셰이더 resolve, 색 표본 0 도 셰이더(Texture2DMS 읽기)
            case GfxFeature::DEPTH_RESOLVE_MODES: return true;
            case GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO: return true;
            case GfxFeature::STORAGE_TEXTURE_3D: return true;
            case GfxFeature::CHAIN_MULTISAMPLE: return true;   // spec-04q G9c-b: Texture2DMS 를 표본마다(SV_SampleIndex) 읽는 셰이더 + ResolveSubresource
            case GfxFeature::MULTI_DRAW_INDIRECT: return !ctx->indirectFallback;   // ExecuteIndirect 의 MaxCommandCount
            case GfxFeature::DRAW_INDIRECT_COUNT: return !ctx->indirectFallback;   // ExecuteIndirect 의 개수 버퍼
            case GfxFeature::INDIRECT_FIRST_INSTANCE: return true;                  // StartInstanceLocation
            case GfxFeature::TEXTURE_TABLE: return ctx->textureTable();              // 바인딩 티어 2 이상(spec-34 IBc)
            case GfxFeature::STENCIL_SAMPLING: return true;                           // 평면 1 SRV(spec-38 GB④)
        }
        YR_DEBUG_ALERT("unknown GfxFeature", static_cast<uint32_t>(feature));
        return false;
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04g G4d-2, G3b 를 따라감)
    // =====================================================================
    //
    // 렌더 패스는 ID3D12GraphicsCommandList4::BeginRenderPass 입니다(사용자 2026-10-24). Vulkan 의 vkCmdBeginRenderPass 처럼 타깃마다
    // 시작 접근(CLEAR·PRESERVE·DISCARD = LoadOp)과 끝 접근(PRESERVE·DISCARD = StoreOp)을 받습니다. 렌더 패스 객체·프레임버퍼는 없고
    // 타깃은 RTV·DSV 디스크립터(셰이더에 안 보이는 힙의 칸)로 넘깁니다. 배리어는 패스 안에서 칠 수 없어 패스 밖에서 칩니다.
    //   시작 전: 타깃을 RENDER_TARGET·DEPTH_WRITE 로(이전 사용 = 앞선 패스의 셰이더 읽기 상태 등에서). D3D12 의 전이는 내용을
    //            지키므로, LOAD 가 아닐 때 내용을 버리는 것은 시작 접근(DISCARD)이 맡습니다.
    //   끝난 뒤: sampledAfter 타깃을 셰이더 읽기 상태(PIXEL | NON_PIXEL_SHADER_RESOURCE)로.
    // 같은 그래픽스 큐라 뒤 제출은 이 전이 뒤에 실행되므로, 받는 노드는 할 일이 없습니다(선행 연결은 순서만 정함).
    //
    // 기록 중에는 쓴 리소스에 이 노드의 예약 번호를 찍습니다(병렬 노드는 모았다가 거둘 때 — G5d). 그동안 생기는 업로드는 그래픽스 큐에
    // COPY 큐 기다림만 걸고 신호는 걸지 않으므로(submitUploads) 이 노드가 든 묶음의 신호가 그 번호를 끝냅니다.

    namespace {
        /// 셰이더 읽기 상태. 정점·조각 단계 어디서든 읽을 수 있게 둘 다 켭니다(Vulkan 의 SHADER_READ_ONLY_OPTIMAL 자리).
        constexpr D3D12_RESOURCE_STATES SHADER_READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

        /// 한 기록 안에서 샘플러 링에 이미 복사한 샘플러 목록과 그 칸(spec-08a P6 R6). 세트가 바뀔 때마다 샘플러를 링으로 복사하면
        /// 같은 샘플러를 쓰는 세트가 번갈아 묶일 때(UI 의 흰 텍스처·아틀라스 등) 한 기록에서 2048 칸을 넘기므로, 목록(순서·객체)이 같으면
        /// 그 칸을 다시 씁니다. 칸은 이 기록의 번호로 떼었으므로 기록이 끝나 그 제출이 끝날 때까지 돌려받히지 않습니다.
        /// 기록을 열 때 비웁니다. 세트는 기록 동안 번호가 찍혀 살아 있으므로(markUsed) 그 샘플러 목록을 그대로 비교합니다.
        struct SamplerTableCache {
            static constexpr uint32_t CAPACITY = 8;   // 서로 다른 목록 수. 넘치면 가장 오래된 것을 덮음
            struct Entry {
                const SetObject* set = nullptr;   // 목록을 읽을 세트(같은 목록의 다른 세트일 수 있음)
                uint32_t start = 0;               // 링 칸
            };
            Entry entries[CAPACITY];
            uint32_t count = 0;   // 찬 칸 수
            uint32_t next = 0;    // 다음에 덮을 칸

            /// 이 기록에서 set 과 같은 샘플러 목록을 복사했으면 그 칸을 *start 에 두고 true.
            bool find(const SetObject* set, uint32_t* start) const {
                const size_t n = set->samplers.size();
                for(uint32_t i = 0; i < count; ++i) {
                    const SetObject* e = entries[i].set;
                    if(e != set) {
                        if(e->samplers.size() != n) continue;
                        size_t k = 0;
                        while(k < n && e->samplers[k].get() == set->samplers[k].get()) ++k;
                        if(k != n) continue;
                    }
                    *start = entries[i].start;
                    return true;
                }
                return false;
            }

            void remember(const SetObject* set, uint32_t start) {
                entries[next] = Entry{ set, start };
                next = (next + 1) % CAPACITY;
                if(count < CAPACITY) ++count;
            }

            void clear() {
                count = 0;
                next = 0;
            }
        };

        /// 렌더 패스(오프스크린·화면). 타깃 이미지는 텍스처 객체로 만들어 Texture 핸들로 쥡니다(sampledAfter 면 colorTarget 이 그대로 돌려줌).
        /// 화면 패스(PresentGraph)는 색 타깃 0 이 스왑체인 백버퍼라 colors 가 비고, 그 리소스와 RTV 를 present 노드가 프레임마다 넣습니다
        /// (그 상태 전이 PRESENT ↔ RENDER_TARGET 도 present 노드가 침).
        struct RenderPassObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            Texture stencil;                           // stencilSampledAfter(spec-38 GB④): depth 의 스텐실 보기(텍스처 타깃이면 그 텍스처의 stencil())
            /// 표본 수 > 1(spec-04q G9a·G9b): 타깃마다 MSAA 본체(RTV·DSV 칸 0~)와 단일 표본 결과. colors·depth 는 결과(깊이는 store STORE·
            /// sampledAfter·copySource 일 때만)이고 msaaColors·msaaDepth 가 본체입니다. 평균 색은 패스의 끝 접근 RESOLVE 가(결과는 열 때
            /// RESOLVE_DEST), 색 SAMPLE_ZERO·깊이 결과는 패스 뒤 셰이더 resolve 가(결과의 RTV 는 rtv 칸 colorCount + i, DSV 는 dsv 칸 1) 받습니다.
            /// 표본 1 이면 colors·depth 가 첨부 그대로입니다. 화면 패스는 본체 칸 0 만 있고 결과는 백버퍼이며, 깊이는 depth 가 MSAA 리소스(G9a).
            /// 타깃 공유(shareFrom)면 빌린 리소스의 참조를 쥐고 뷰는 이 패스 것입니다. 상태는 리소스(TextureObject::state)가 따라갑니다.
            static constexpr uint32_t DEPTH_TARGET = TargetLayout::MAX_COLOR_TARGETS;
            static constexpr uint32_t NO_SHADER_RESOLVE = UINT32_MAX;
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            DescriptorAllocator::Range rtv;            // rtvCpu 의 colorCount 칸(MSAA 면 2 × colorCount — 뒤는 셰이더 resolve 결과, 화면 패스는 빔·MSAA 면 본체 1 칸)
            DescriptorAllocator::Range dsv;            // dsvCpu 의 1 칸(깊이가 없으면 빔, 깊이 결과가 있으면 2 칸)
            DescriptorAllocator::Range bodySrvs;       // cbvSrvGpu: 셰이더 resolve 대상마다 본체 SRV 한 칸(Texture2DMS), shaderKind 순
            uint32_t shaderKind[TargetLayout::MAX_COLOR_TARGETS + 1]{ NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE,
                NO_SHADER_RESOLVE };
            static_assert(TargetLayout::MAX_COLOR_TARGETS + 1 == 5, "shaderKind initializer");
            ID3D12PipelineState* shaderPso[TargetLayout::MAX_COLOR_TARGETS + 1]{};   // ResolveKit 의 것(디바이스 수명 — 기록 스레드가 표를 찾지 않게)
            bool screen = false;
            D3D12_CPU_DESCRIPTOR_HANDLE screenRtv{};   // 화면 패스: 이번 프레임 백버퍼의 RTV
            ID3D12Resource* screenResource{};          // 화면 패스: record 동안 이번 프레임 백버퍼(저수준 접근이 읽음)
            /// 사슬 서브패스의 패스(사슬 절): 칸 = 첨부 번호이고 RTV 칸은 그 서브패스가 쓰는 것만 실제 뷰(나머지는 null RTV), 깊이는 chainDepth 일 때만.
            /// 열 때 상태는 chainBefore 에서 시작하고(정적), 닫을 때 chainReadAfter 인 첨부(뒤 서브패스가 입력으로 읽거나 사슬 뒤에 읽음)를
            /// 셰이더 읽기로 넘깁니다. 사슬의 내부 노드만 돌립니다(chainRun).
            const ChainObject* chain = nullptr;
            uint32_t chainWrites = 0;
            bool chainDepth = false;
            uint32_t chainReadAfter = 0;
            uint32_t chainInputs = 0;                  // 이 서브패스가 입력으로 읽는 첨부(번호만 찍음 — 세트가 SRV 로 읽음)
            bool chainDepthReadAfter = false;
            D3D12_RESOURCE_STATES chainBefore[TargetLayout::MAX_COLOR_TARGETS]{};
            D3D12_RESOURCE_STATES chainDepthBefore = D3D12_RESOURCE_STATE_COMMON;
            /// 사슬 MSAA(spec-04q G9c-b): 이 서브패스가 마지막으로 쓰는 resolve 첨부의 결과(칸 = 첨부 번호). 닫을 때 본체 colors[a] 를
            /// ResolveSubresource 로 넣습니다(패스의 표본 수 칸은 1 — 본체에 그리는 길은 표본 1 과 같고 뷰만 다중 표본).
            Texture chainResolve[TargetLayout::MAX_COLOR_TARGETS];
            bool chainRun = false;
            /// 되살린 사슬(spec-62)의 첫 실행: 이어 그릴(LOAD) 내용이 없는 첨부(비트 = 첨부 번호, 깊이는 DEPTH_TARGET)를 지움 값으로 시작합니다.
            /// 이 서브패스가 처음 쓰면 시작 접근으로(chainRestart), 입력으로 먼저 읽으면 패스 앞에서 지움(chainRestartRead). open 이 비웁니다.
            uint32_t chainRestart = 0;
            uint32_t chainRestartRead = 0;
            /// 텍스처 타깃(spec-38 GB①): 칸(색 번호, 깊이는 DEPTH_TARGET)이 사용자 renderTarget 텍스처의 하위 자원 하나(colors[i]·depth 가 그
            /// 텍스처, 뷰는 이 패스 칸)입니다. 열 때 그 하위 자원만 텍스처의 노드 밖 상태(TextureObject::state) → 그리기 상태, 닫을 때 되돌림.
            /// 정수 색이면 지우기 UAV 도 이 패스가 쥠(원본 srvCpu·셰이더에 보이는 cbvSrvGpu 한 칸씩 — 같은 텍스처의 다른 하위 자원 패스와 따로).
            bool textureTarget[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            UINT targetSubresource[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            DescriptorAllocator::Range texClearUav[TargetLayout::MAX_COLOR_TARGETS];
            DescriptorAllocator::Range texClearUavGpu[TargetLayout::MAX_COLOR_TARGETS];
#if YR_GPU_PROFILE
            // GPU 측정(spec-29 GT ②a): 구간, 사슬 서브패스면 바깥 SubpassGraph 의 이름(안쪽 PassGraph 가 서브패스로 잼)
            detail::GpuProfileScopes profile;
            const char* profileChainName = "";
#endif
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 기록의 목록 자리. 안 잡으면 nullptr — 노드가 기록 전에 넣고 끝에 비움
#endif
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_OFFSETS = 32;   // 세트 하나의 동적 버퍼 수 상한(루트 서명 64 DWORD 라 실제로는 더 작음)
            /// bindSet 이 정한 것. 그리기 직전에 지금 파이프라인이 선언한 자리만 묶습니다(파이프라인보다 먼저 정해도 됨).
            struct WantedSet {
                SetObject* set = nullptr;
                uint32_t offsetCount = 0;
                uint32_t offsets[MAX_DYNAMIC_OFFSETS]{};   // 바이트(칸 번호 × 칸 간격). 동적 UBO 다음 동적 저장 버퍼
            };
            /// 명령 목록에 실제로 묶인 것. 루트 서명을 바꾸면 D3D12 가 루트 인자를 모두 풀므로 그때 통째로 비웁니다.
            struct BoundSet {
                const SetObject* set = nullptr;                    // 샘플러 테이블은 세트가 같으면 그대로
                const DescriptorAllocator::Block* tableBlock = nullptr;   // CBV/SRV/UAV 테이블의 변형
                uint32_t tableStart = 0;
                uint32_t dynamicCount = 0;
                D3D12_GPU_VIRTUAL_ADDRESS dynamic[MAX_DYNAMIC_OFFSETS]{};   // 루트 CBV·SRV·UAV 주소(사본 + 칸), WantedSet::offsets 순
            };
            ID3D12GraphicsCommandList4* list{};
            uint64_t serial = 0;                       // 이 기록이 들어갈 제출의 예약 번호
            /// 병렬 노드가 작업 스레드에서 기록하는 중이면 그 노드의 "쓴 것 목록"(아니면 nullptr). 여러 스레드가 같은 리소스를 쓸 수 있어
            /// 번호를 바로 찍지 않고 모았다가 tick 이 거둘 때 찍습니다(waitRecording). 이 패스와 타깃은 이 노드만 쓰므로 바로 찍습니다.
            Array<uint64_t*>* used = nullptr;
            bool parallelBusy = false;                 // 병렬 노드가 이 패스를 기록 중(거두기 전). 같은 패스를 든 둘째 병렬 노드는 직렬로
            const PipelineObject* pipeline = nullptr;
            const RootSignatureEntry* root = nullptr;  // 명령 목록에 묶인 루트 서명
            WantedSet wanted[SHADER_SET_COUNT];
            BoundSet bound[SHADER_SET_COUNT];
            SamplerTableCache samplerTables;           // 이 기록에서 링에 복사한 샘플러 목록(open 이 비움)
            D3D12_GPU_VIRTUAL_ADDRESS boundVertex = 0, boundInstance = 0, boundIndex = 0;   // 같은 버퍼(사본)면 다시 묶지 않음

            RenderPassObject& operator=(RenderPassObject&&) = default;
            bool takeBody(D3D12Object* o) override {
                auto f = static_cast<RenderPassObject*>(o);
                *this = std::move(*f);
                *f = RenderPassObject{};
                return true;
            }
            ~RenderPassObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(rtv.block) ctx->rtvCpu.free(&rtv);
                if(dsv.block) ctx->dsvCpu.free(&dsv);
                for(DescriptorAllocator::Range& r : texClearUav) if(r.block) ctx->srvCpu.free(&r);
                bool gpuRanges = bodySrvs.block != nullptr;
                for(const DescriptorAllocator::Range& r : texClearUavGpu) gpuRanges = gpuRanges || r.block;
                if(gpuRanges) {
                    std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 힙에서 세트 변형을 만들 수 있음
                    if(ctx->pool) lock.lock();
                    if(bodySrvs.block) ctx->cbvSrvGpu.free(&bodySrvs);
                    for(DescriptorAllocator::Range& r : texClearUavGpu) if(r.block) ctx->cbvSrvGpu.free(&r);
                }
            }

            /// 타깃 텍스처의 상태(타깃 공유로 패스 여럿이 같은 리소스를 쓰므로 리소스가 따라감).
            static D3D12_RESOURCE_STATES& stateOf(const Texture& t) { return static_cast<TextureObject*>(t.get())->state; }
            /// 깊이 첨부(표본 > 1 인 오프스크린 패스면 MSAA 본체).
            const Texture& depthAttachment() const { return msaaDepth ? msaaDepth : depth; }
            /// 다른 패스와 함께 쓰는 리소스가 있는가(병렬 기록 안 함).
            bool sharesImages() const {
                for(bool b : textureTarget) if(b) return true;   // 텍스처 타깃(spec-38 GB①): 다른 패스·세트가 같은 텍스처를 씀
                for(uint32_t i = 0; i < colorCount; ++i) {
                    if(colors[i] && static_cast<const TextureObject*>(colors[i].get())->shared) return true;
                    if(msaaColors[i] && static_cast<const TextureObject*>(msaaColors[i].get())->shared) return true;
                }
                return (depth && static_cast<const TextureObject*>(depth.get())->shared)
                    || (msaaDepth && static_cast<const TextureObject*>(msaaDepth.get())->shared);
            }

            /// 리소스의 graphicsUse 에 이 기록의 번호를 찍습니다(병렬이면 목록에 모음).
            void markUsed(uint64_t& use) {
                if(used) used->pushBack(&use);
                else use = serial;
            }

            /// 타깃 하나(색 i 또는 깊이)를 만들어 *out 에 줍니다(핸들 생성자가 Graphics·PresentGraph 에만 열려 있어 그쪽이 colors[i]·depth 에
            /// 핸들로 넣음). 이 패스의 RTV·DSV 칸은 미리 잡아 둬야 합니다. 실패하면 *out 을 건드리지 않습니다.
            /// 셰이더로 읽는 깊이는 TYPELESS 리소스 + DSV·SRV 포맷 나눔(D3D11 과 같음). 상태는 만들 때부터 sampledAfter 면 셰이더 읽기
            /// (패스 노드가 아직 돌지 않았어도 읽을 수 있음), 아니면 그리기 상태입니다 — Vulkan 은 이 첫 전이를 업로드로 쳤지만 D3D12 는
            /// 생성 때 처음 상태를 고를 수 있습니다. 지울 값은 패스의 지울 값을 최적 지울 값으로 줍니다(어긋나면 디버그 레이어가 알림).
            /// 표본 수는 options.sampleCount 를 따르고 result(MSAA 패스의 단일 표본 결과)만 1 입니다. 뷰: body·표본 1 은 RTV 칸 i·DSV 칸 0,
            /// 결과는 resultView 일 때만(셰이더 resolve 가 씀) RTV 칸 colorCount + i·DSV 칸 1(평균 색 결과는 뷰 없이 resolve 만 받음).
            /// msRead 면 본체를 셰이더가 읽을 수 있게(깊이는 TYPELESS, DENY_SHADER_RESOURCE 없음 — SRV 는 패스가 따로 만듦), keep 은 keptSamples.
            HRESULT makeTarget(uint32_t i, bool isDepth, TextureFormat format, uint32_t width, uint32_t height, bool sampled, bool body, TextureObject** out,
                               bool result = false, bool resultView = false, bool keep = false, bool msRead = false) {
                const uint32_t samples = result ? 1 : options.sampleCount;
                const bool resultOnly = !isDepth && result;
                const DXGI_FORMAT viewFormat = toDxgiFormat(format);
                DXGI_FORMAT resourceFormat = viewFormat, srvFormat = viewFormat;
                if(isDepth && (sampled || msRead)) {
                    resourceFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32_TYPELESS;
                    srvFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT;
                }
                D3D12_RESOURCE_DESC rd{};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                rd.Width = width;
                rd.Height = height;
                rd.DepthOrArraySize = 1;
                rd.MipLevels = 1;
                rd.Format = resourceFormat;
                rd.SampleDesc.Count = samples;
                rd.SampleDesc.Quality = samples > 1 ? D3D12_STANDARD_MULTISAMPLE_PATTERN : 0;
                rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                rd.Flags = isDepth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                if(isDepth && !sampled && !msRead) rd.Flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
                // 정수 색 타깃(spec-04r G10c, 표본 1 만): RTV 지우기는 float 값을 정수로 바꿔 2^24 위가 깨지므로 UAV 로 지웁니다(open).
                const bool integer = !isDepth && formatBaseType(format) != ShaderBaseType::FLOAT;
                if(integer) rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                D3D12_CLEAR_VALUE clear{};
                clear.Format = viewFormat;
                if(isDepth) clear.DepthStencil = { options.depth.clearDepth, static_cast<UINT8>(options.depth.clearStencil) };
                else for(int k = 0; k < 4; ++k) clear.Color[k] = options.color[i].clear[k];
                const D3D12_RESOURCE_STATES state = sampled ? SHADER_READ
                    : (isDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET);
                D3D12MA::ALLOCATION_DESC ad{};
                ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
                ad.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;   // 렌더 타깃은 전용 할당이 유리한 장치가 많음(Vulkan 과 같은 선택)

                auto t = makeUnique<TextureObject>();
                t->format = viewFormat;
                t->width = width;
                t->height = height;
                t->target = true;
                t->keptSamples = keep;
                t->msRead = msRead;
                t->state = state;
                t->engineFormat = format;
                HRESULT hr = ctx->memory->CreateResource(&ad, &rd, state, integer ? nullptr : &clear, &t->alloc, IID_NULL, nullptr);
                if(FAILED(hr)) return hr;
                t->resource = t->alloc->GetResource();
                if(integer) {   // 지우기 UAV: 원본(CPU 칸)과 셰이더에 보이는 칸(ClearUnorderedAccessViewUint 가 둘 다 받음)
                    hr = ctx->srvCpu.allocate(ctx->device, 1, &t->uav);
                    if(SUCCEEDED(hr)) hr = ctx->cbvSrvGpu.allocate(ctx->device, 1, &t->clearUav);
                    if(FAILED(hr)) return hr;
                    ctx->device->CreateUnorderedAccessView(t->resource, nullptr, nullptr, ctx->srvCpu.cpu(t->uav, 0));
                    ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(t->clearUav, 0), ctx->srvCpu.cpu(t->uav, 0),
                        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                }
                D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
                if(sampled) {
                    hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
                    if(FAILED(hr)) return hr;
                    vd.Format = srvFormat;
                    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    vd.Texture2D.MipLevels = 1;
                    ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
                    t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    if(!t->defaultSampler) return E_OUTOFMEMORY;
                }
                if(isDepth && (!result || resultView)) {
                    D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
                    dd.Format = viewFormat;
                    dd.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                    ctx->device->CreateDepthStencilView(t->resource, &dd, ctx->dsvCpu.cpu(dsv, result ? 1 : 0));
                }
                else if(!isDepth && (!resultOnly || resultView)) {
                    ctx->device->CreateRenderTargetView(t->resource, nullptr, ctx->rtvCpu.cpu(rtv, resultOnly ? colorCount + i : i));
                }
                // 화면 패스의 것은 화면 노드가 패스째 새로 만듦
                if(!screen && detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(rd, state, integer ? nullptr : &clear, sampled ? &vd : nullptr);
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *out = t.release();
                return S_OK;
            }

            /// 노드가 명령 목록을 연 뒤: 시작 전이, 패스 시작, 셰이더에 보이는 힙, 타깃 전체 뷰포트·가위. 이 제출의 번호를 패스와 타깃에
            /// 찍고 기록 상태를 비웁니다. 화면 패스의 색 타깃 0 은 present 노드가 이미 RENDER_TARGET 으로 넘겨 두었습니다.
            void open(ID3D12GraphicsCommandList4* l, uint64_t s) {
                list = l;
                serial = s;
                graphicsUse = s;
                pipeline = nullptr;
                root = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
                for(BoundSet& b : bound) b = BoundSet{};
                samplerTables.clear();
                boundVertex = boundInstance = boundIndex = 0;

                const bool hasDepth = options.depth.format != TextureFormat::NONE && (!chain || chainDepth);
                if(chain) {   // 사슬 서브패스: 첨부를 여러 패스가 나눠 쓰므로 상태는 정적으로 정한 것에서 시작
                    for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) if(colors[i]) stateOf(colors[i]) = chainBefore[i];
                    if(depth) stateOf(depth) = chainDepthBefore;
                }
                D3D12_RESOURCE_BARRIER barriers[TargetLayout::MAX_COLOR_TARGETS * 2 + 2]{};
                uint32_t barrierCount = 0;
                if(chain) {   // 사슬 첨부는 여러 서브패스 노드(병렬이면 여러 스레드)가 함께 쓰므로 번호를 모아 찍음
                    for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                        if(((chainWrites | chainInputs) >> i) & 1u) markUsed(static_cast<TextureObject*>(colors[i].get())->graphicsUse);
                    }
                    if(hasDepth || (chainInputs & detail::CHAIN_INPUT_DEPTH_BIT)) markUsed(static_cast<TextureObject*>(depth.get())->graphicsUse);
                }
                // 색: 본체(MSAA)·이미지는 RENDER_TARGET, 평균 resolve 를 받는 결과는 RESOLVE_DEST(셰이더 resolve 결과는 패스 뒤에 넘김).
                // 화면 패스의 백버퍼는 present 노드가 넘기고, 화면 패스의 본체는 늘 RENDER_TARGET 입니다.
                const bool msaa = options.sampleCount > 1;
                for(uint32_t i = 0; i < colorCount; ++i) {
                    if(chain && !((chainWrites >> i) & 1u)) continue;
                    for(uint32_t k = 0; k < 2; ++k) {   // 0 = 그리는 면, 1 = 평균 resolve 결과
                        if(k == 1 && (!msaa || shaderKind[i] != NO_SHADER_RESOLVE)) continue;
                        const Texture& tx = k == 0 && msaa ? msaaColors[i] : colors[i];
                        if(!tx) continue;   // 화면 패스의 색 0(백버퍼)
                        auto t = static_cast<TextureObject*>(tx.get());
                        if(!chain) t->graphicsUse = s;
                        const D3D12_RESOURCE_STATES to = k == 1 ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_RENDER_TARGET;
                        if(textureTarget[i]) {   // 하위 자원 하나만, 텍스처의 노드 밖 상태는 그대로(닫을 때 되돌림)
                            barriers[barrierCount] = layoutTransitionBarrier(t->resource, t->state, to);
                            barriers[barrierCount++].Transition.Subresource = targetSubresource[i];
                            continue;
                        }
                        if(t->state != to) {
                            barriers[barrierCount++] = layoutTransitionBarrier(t->resource, t->state, to);
                            t->state = to;
                        }
                    }
                }
                if(hasDepth) {
                    auto t = static_cast<TextureObject*>(depthAttachment().get());
                    if(!chain) t->graphicsUse = s;
                    if(depth && depth.get() != t && !chain) static_cast<TextureObject*>(depth.get())->graphicsUse = s;   // MSAA 깊이 결과
                    if(textureTarget[DEPTH_TARGET]) {   // 하위 자원 하나만(D24S8 은 깊이·스텐실 두 평면 모두)
                        for(UINT plane = 0; plane < (hasStencil(options.depth.format) ? 2u : 1u); ++plane) {
                            barriers[barrierCount] = layoutTransitionBarrier(t->resource, t->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                            barriers[barrierCount++].Transition.Subresource = targetSubresource[DEPTH_TARGET] + plane * t->mipLevels * t->layers;
                        }
                    }
                    else if(t->state != D3D12_RESOURCE_STATE_DEPTH_WRITE) {
                        barriers[barrierCount++] = layoutTransitionBarrier(t->resource, t->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                        t->state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
                    }
                }
                if(barrierCount) l->ResourceBarrier(barrierCount, barriers);

                // 디바이스를 되살린 뒤(spec-62) 아직 그리지 않은 타깃을 이어 그리면(LOAD) 내용이 없으므로 지움 값으로 시작
                uint32_t restart = chainRestart;   // 비트 = 타깃 칸
                for(uint32_t t = 0; !chain && t <= DEPTH_TARGET; ++t) {
                    const bool isDepth = t == DEPTH_TARGET;
                    if(isDepth ? !hasDepth : t >= colorCount) continue;
                    auto ti = static_cast<TextureObject*>((isDepth ? depthAttachment() : msaa ? msaaColors[t] : colors[t]).get());
                    if(!ti || ti->noContent.empty()) continue;   // 화면 패스의 색 0 은 텍스처가 없음
                    const size_t at = textureTarget[t] ? targetSubresource[t] : 0;   // 하위 자원 번호 = 층 × 밉 수 + 밉
                    if(ti->noContent[at] && (isDepth ? options.depth.load : options.color[t].load) == LoadOp::LOAD) restart |= 1u << t;
                    ti->noContent[at] = 0;
                }
                for(uint32_t t = 0; chainRestartRead && t <= DEPTH_TARGET; ++t) {   // 입력으로 먼저 읽는 첨부: 그것을 쓰는 서브패스의 뷰로 지움
                    if(!((chainRestartRead >> t) & 1u)) continue;
                    const bool isDepth = t == DEPTH_TARGET;
                    for(uint32_t k = 0; k < chain->layout.subpassCount; ++k) {
                        auto w = static_cast<const RenderPassObject*>(chain->passes[k].get());
                        if(!(isDepth ? w->chainDepth : ((w->chainWrites >> t) & 1u) != 0)) continue;
                        const D3D12_RESOURCE_STATES to = isDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
                        ID3D12Resource* const r = static_cast<const TextureObject*>((isDepth ? depth : colors[t]).get())->resource;
                        D3D12_RESOURCE_BARRIER b = layoutTransitionBarrier(r, SHADER_READ, to);   // 읽는 첨부의 쉼 상태
                        l->ResourceBarrier(1, &b);
                        if(isDepth) {
                            l->ClearDepthStencilView(ctx->dsvCpu.cpu(w->dsv, 0), hasStencil(options.depth.format) ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAG_DEPTH,
                                options.depth.clearDepth, static_cast<UINT8>(options.depth.clearStencil), 0, nullptr);
                        }
                        else l->ClearRenderTargetView(ctx->rtvCpu.cpu(w->rtv, t), options.color[t].clear, 0, nullptr);
                        b = layoutTransitionBarrier(r, to, SHADER_READ);
                        l->ResourceBarrier(1, &b);
                        break;
                    }
                }
                chainRestart = chainRestartRead = 0;

                // 정수 색 타깃의 CLEAR(spec-04r G10c): UAV 로 정수 그대로 지우고(RTV 지우기는 float 를 바꿈) 패스는 PRESERVE 로 시작합니다.
                uint32_t integerClears = 0;
                for(uint32_t i = 0; i < colorCount; ++i) {
                    if(chain || (screen && i == 0) || (options.color[i].load != LoadOp::CLEAR && !((restart >> i) & 1u)) || formatBaseType(options.color[i].format) == ShaderBaseType::FLOAT) continue;
                    if(!integerClears++) {
                        ID3D12DescriptorHeap* clearHeaps[] = { ctx->cbvSrvGpu.blocks[0]->heap, ctx->samplerRing.heap };
                        l->SetDescriptorHeaps(2, clearHeaps);
                    }
                    auto t = static_cast<TextureObject*>(colors[i].get());
                    // 텍스처 타깃(spec-38 GB①)은 하위 자원 하나와 이 패스의 UAV
                    const UINT sub = textureTarget[i] ? targetSubresource[i] : D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    const DescriptorAllocator::Range& gpuUav = textureTarget[i] ? texClearUavGpu[i] : t->clearUav;
                    const DescriptorAllocator::Range& cpuUav = textureTarget[i] ? texClearUav[i] : t->uav;
                    D3D12_RESOURCE_BARRIER b = layoutTransitionBarrier(t->resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    b.Transition.Subresource = sub;
                    l->ResourceBarrier(1, &b);
                    l->ClearUnorderedAccessViewUint(ctx->cbvSrvGpu.gpu(gpuUav, 0), ctx->srvCpu.cpu(cpuUav, 0), t->resource,
                        options.color[i].clearUint, 0, nullptr);
                    b = layoutTransitionBarrier(t->resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    b.Transition.Subresource = sub;
                    l->ResourceBarrier(1, &b);
                }

                // LoadOp → 시작 접근, StoreOp → 끝 접근(1:1)
                constexpr D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE BEGIN[] = { D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR,
                    D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE, D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD };
                constexpr D3D12_RENDER_PASS_ENDING_ACCESS_TYPE END[] = { D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE,
                    D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD };
                static_assert(std::size(BEGIN) == static_cast<size_t>(LoadOp::DONT_CARE) + 1, "LoadOp");
                static_assert(std::size(END) == static_cast<size_t>(StoreOp::DISCARD) + 1, "StoreOp");
                D3D12_RENDER_PASS_RENDER_TARGET_DESC rts[TargetLayout::MAX_COLOR_TARGETS]{};
                D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_SUBRESOURCE_PARAMETERS resolves[TargetLayout::MAX_COLOR_TARGETS]{};
                uint32_t rtCount = colorCount;
                if(chain) {   // 사슬 서브패스: 마지막으로 쓰는 칸까지(빈칸은 null RTV, 접근 없음)
                    rtCount = 0;
                    for(uint32_t i = 0; i < colorCount; ++i) if((chainWrites >> i) & 1u) rtCount = i + 1;
                }
                for(uint32_t i = 0; i < rtCount; ++i) {
                    const RenderPassCreationOptions::ColorTarget& c = options.color[i];
                    rts[i].cpuDescriptor = screen && i == 0 && !msaa ? screenRtv : ctx->rtvCpu.cpu(rtv, i);
                    if(chain && !((chainWrites >> i) & 1u)) {   // null RTV(쓰기는 버려짐). 디버그 레이어가 null 표면의 NO_ACCESS 끝을 거절해 PRESERVE
                        rts[i].BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
                        rts[i].EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
                        continue;
                    }
                    const LoadOp load = (restart >> i) & 1u ? LoadOp::CLEAR : c.load;
                    rts[i].BeginningAccess.Type = BEGIN[static_cast<size_t>(load)];
                    if(!(screen && i == 0) && load == LoadOp::CLEAR && formatBaseType(c.format) != ShaderBaseType::FLOAT) {   // 위에서 UAV 로 지움
                        rts[i].BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
                    }
                    rts[i].BeginningAccess.Clear.ClearValue.Format = screen && i == 0 ? FORMAT : toDxgiFormat(c.format);
                    for(int k = 0; k < 4; ++k) rts[i].BeginningAccess.Clear.ClearValue.Color[k] = c.clear[k];
                    rts[i].EndingAccess.Type = END[static_cast<size_t>(c.store)];
                    // MSAA: 평균이면 STORE 는 본체 → 결과(화면 패스는 백버퍼) resolve, 본체는 keepSamples 면 남기고 아니면 버림. SAMPLE_ZERO 는
                    // 본체를 남겨 패스 뒤 셰이더 resolve 가 읽음
                    const bool keepBody = msaa && (c.keepSamples || shaderKind[i] != NO_SHADER_RESOLVE);
                    if(msaa) rts[i].EndingAccess.Type = keepBody ? D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE : D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD;
                    if(msaa && c.store == StoreOp::STORE && shaderKind[i] == NO_SHADER_RESOLVE) {
                        resolves[i].SrcRect = { 0, 0, LONG(options.width), LONG(options.height) };
                        D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_PARAMETERS& rp = rts[i].EndingAccess.Resolve;
                        rts[i].EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE;
                        rp.pSrcResource = static_cast<TextureObject*>(msaaColors[i].get())->resource;
                        rp.pDstResource = screen && i == 0 ? screenResource : static_cast<TextureObject*>(colors[i].get())->resource;
                        rp.SubresourceCount = 1;
                        rp.pSubresourceParameters = &resolves[i];
                        rp.Format = rts[i].BeginningAccess.Clear.ClearValue.Format;
                        rp.ResolveMode = D3D12_RESOLVE_MODE_AVERAGE;
                        rp.PreserveResolveSource = keepBody ? TRUE : FALSE;
                    }
                }
                D3D12_RENDER_PASS_DEPTH_STENCIL_DESC ds{};
                if(hasDepth) {
                    const RenderPassCreationOptions::DepthTarget& d = options.depth;
                    ds.cpuDescriptor = ctx->dsvCpu.cpu(dsv, 0);
                    ds.DepthBeginningAccess.Type = BEGIN[static_cast<size_t>((restart >> DEPTH_TARGET) & 1u ? LoadOp::CLEAR : d.load)];
                    ds.DepthBeginningAccess.Clear.ClearValue.Format = toDxgiFormat(d.format);
                    ds.DepthBeginningAccess.Clear.ClearValue.DepthStencil = { d.clearDepth, static_cast<UINT8>(d.clearStencil) };
                    ds.DepthEndingAccess.Type = END[static_cast<size_t>(d.store)];
                    // MSAA 본체: keepSamples 나 셰이더 resolve(깊이 결과) 면 남김, 아니면 버림
                    if(msaa && !screen) ds.DepthEndingAccess.Type = d.keepSamples || shaderKind[DEPTH_TARGET] != NO_SHADER_RESOLVE
                        ? D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE : D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD;
                    if(hasStencil(d.format)) {
                        ds.StencilBeginningAccess = ds.DepthBeginningAccess;
                        ds.StencilEndingAccess = ds.DepthEndingAccess;
                        // 스텐실 읽기(spec-38 GB④, 표본 1 만)면 스텐실은 늘 남김(깊이 store 가 DISCARD 여도)
                        if(d.stencilSampledAfter) ds.StencilEndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
                    }
                    else {
                        ds.StencilBeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_NO_ACCESS;
                        ds.StencilEndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_NO_ACCESS;
                    }
                }
                l->BeginRenderPass(rtCount, rts, hasDepth ? &ds : nullptr, D3D12_RENDER_PASS_FLAG_NONE);

                ID3D12DescriptorHeap* heaps[] = { ctx->cbvSrvGpu.blocks[0]->heap, ctx->samplerRing.heap };
                l->SetDescriptorHeaps(2, heaps);
                const D3D12_VIEWPORT vp{ 0.0f, 0.0f, float(options.width), float(options.height), 0.0f, 1.0f };
                const D3D12_RECT sc{ 0, 0, LONG(options.width), LONG(options.height) };
                l->RSSetViewports(1, &vp);
                l->RSSetScissorRects(1, &sc);
            }

            /// record 가 끝난 뒤: 패스 끝, sampledAfter 타깃을 셰이더 읽기 상태로. 밖에서 원시 함수를 부르면 알리도록 명령 목록을 비웁니다.
            void close() {
                list->EndRenderPass();
                D3D12_RESOURCE_BARRIER barriers[TargetLayout::MAX_COLOR_TARGETS * 2 + 3]{};
                uint32_t barrierCount = 0;
                // 셰이더 resolve(spec-04q G9b): 본체 → 픽셀 셰이더 읽기, 결과 → 그리기 상태. 대상마다 결과를 묶고 전체 화면 삼각형 하나
                // (본체 SRV 는 bodySrvs 의 칸, 루트 서명·PSO 는 ResolveKit). 뷰포트·가위는 open 의 것(타깃 전체)이 남아 있음
                uint32_t srvSlot = 0;
                for(uint32_t t = 0; t <= DEPTH_TARGET; ++t) {
                    if(shaderKind[t] == NO_SHADER_RESOLVE) continue;
                    const bool isDepth = t == DEPTH_TARGET;
                    auto body = static_cast<TextureObject*>((isDepth ? msaaDepth : msaaColors[t]).get());
                    auto result = static_cast<TextureObject*>((isDepth ? depth : colors[t]).get());
                    const D3D12_RESOURCE_STATES to = isDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
                    if(body->state != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) {
                        barriers[barrierCount++] = layoutTransitionBarrier(body->resource, body->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                        body->state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    }
                    if(result->state != to) {
                        barriers[barrierCount++] = layoutTransitionBarrier(result->resource, result->state, to);
                        result->state = to;
                    }
                }
                if(barrierCount) list->ResourceBarrier(barrierCount, barriers);
                barrierCount = 0;
                for(uint32_t t = 0; t <= DEPTH_TARGET; ++t) {
                    if(shaderKind[t] == NO_SHADER_RESOLVE) continue;
                    const bool isDepth = t == DEPTH_TARGET;
                    // 손잡이는 쓰는 쪽만 셈: 색 타깃이 없는 패스(깊이만)는 RTV 칸이 0 개라 rtv 가 빈 범위(블록 없음)입니다
                    if(isDepth) {
                        const D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = ctx->dsvCpu.cpu(dsv, 1);
                        list->OMSetRenderTargets(0, nullptr, FALSE, &dsvHandle);
                    }
                    else {
                        const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = ctx->rtvCpu.cpu(rtv, colorCount + t);
                        list->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
                    }
                    list->SetGraphicsRootSignature(ctx->resolve.root);
                    list->SetPipelineState(shaderPso[t]);
                    list->SetGraphicsRootDescriptorTable(0, ctx->cbvSrvGpu.gpu(bodySrvs, srvSlot++));
                    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    list->DrawInstanced(3, 1, 0, 0);
                }
                // 사슬 MSAA(spec-04q G9c-b): 이 서브패스가 마지막으로 쓴 resolve 첨부 — 본체 → 결과(평균), 본체는 RENDER_TARGET 으로 되돌림
                // (뒤의 넘기기가 그 상태에서 시작), 결과는 sampledAfter 면 셰이더 읽기
                if(chain) {
                    for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                        if(!chainResolve[i]) continue;
                        if(barrierCount) { list->ResourceBarrier(barrierCount, barriers); barrierCount = 0; }
                        auto body = static_cast<TextureObject*>(colors[i].get());
                        auto res = static_cast<TextureObject*>(chainResolve[i].get());
                        D3D12_RESOURCE_BARRIER rb[2]{};
                        uint32_t rn = 0;
                        rb[rn++] = layoutTransitionBarrier(body->resource, body->state, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
                        if(res->state != D3D12_RESOURCE_STATE_RESOLVE_DEST) rb[rn++] = layoutTransitionBarrier(res->resource, res->state, D3D12_RESOURCE_STATE_RESOLVE_DEST);
                        list->ResourceBarrier(rn, rb);
                        list->ResolveSubresource(res->resource, 0, body->resource, 0, res->format);
                        rn = 0;
                        rb[rn++] = layoutTransitionBarrier(body->resource, D3D12_RESOURCE_STATE_RESOLVE_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        body->state = D3D12_RESOURCE_STATE_RENDER_TARGET;
                        res->state = D3D12_RESOURCE_STATE_RESOLVE_DEST;
                        if(options.color[i].sampledAfter) {
                            rb[rn++] = layoutTransitionBarrier(res->resource, D3D12_RESOURCE_STATE_RESOLVE_DEST, SHADER_READ);
                            res->state = SHADER_READ;
                        }
                        list->ResourceBarrier(rn, rb);
                        markUsed(res->graphicsUse);
                    }
                }
                // 텍스처 타깃(spec-38 GB①): 하위 자원을 텍스처의 노드 밖 상태로 되돌림(sampledAfter 와 무관)
                for(uint32_t i = 0; i < colorCount; ++i) {
                    if(!textureTarget[i]) continue;
                    auto t = static_cast<TextureObject*>(colors[i].get());
                    barriers[barrierCount] = layoutTransitionBarrier(t->resource, D3D12_RESOURCE_STATE_RENDER_TARGET, t->state);
                    barriers[barrierCount++].Transition.Subresource = targetSubresource[i];
                }
                if(textureTarget[DEPTH_TARGET]) {
                    auto t = static_cast<TextureObject*>(depth.get());
                    for(UINT plane = 0; plane < (hasStencil(options.depth.format) ? 2u : 1u); ++plane) {
                        barriers[barrierCount] = layoutTransitionBarrier(t->resource, D3D12_RESOURCE_STATE_DEPTH_WRITE, t->state);
                        barriers[barrierCount++].Transition.Subresource = targetSubresource[DEPTH_TARGET] + plane * t->mipLevels * t->layers;
                    }
                }
                // sampledAfter 타깃(이미지·결과)을 셰이더 읽기 상태로(지금 상태에서 — RENDER_TARGET, 평균 resolve 결과면 RESOLVE_DEST, 깊이는 DEPTH_WRITE)
                for(uint32_t i = screen ? 1 : 0; i < colorCount; ++i) {
                    if(textureTarget[i]) continue;
                    if(chain ? !((chainWrites & chainReadAfter) >> i & 1u) : !options.color[i].sampledAfter) continue;
                    auto t = static_cast<TextureObject*>(colors[i].get());
                    barriers[barrierCount++] = layoutTransitionBarrier(t->resource, t->state, SHADER_READ);
                    t->state = SHADER_READ;
                }
                if(options.depth.format != TextureFormat::NONE && !textureTarget[DEPTH_TARGET]
                    && (chain ? chainDepth && chainDepthReadAfter : options.depth.sampledAfter || options.depth.stencilSampledAfter)) {
                    auto t = static_cast<TextureObject*>(depth.get());
                    barriers[barrierCount++] = layoutTransitionBarrier(t->resource, t->state, SHADER_READ);
                    t->state = SHADER_READ;
                }
                if(barrierCount) list->ResourceBarrier(barrierCount, barriers);
                list = nullptr;
                pipeline = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
            }
        };

        /// 되살리는 중인 패스·사슬(spec-62, reviveResourceSets). 있으면 createRenderPass·createRenderPassChain 이 타깃을 새로 만들지 않고 그것의
        /// 텍스처(이미 제자리에서 살아났음)를 씁니다. tick 스레드 전용.
        const RenderPassObject* revivingPass = nullptr;
        const ChainObject* revivingChain = nullptr;

        /// 패스 노드의 백엔드 상태: 프레임 슬롯(명령 할당자·마지막 예약 번호)과 명령 목록 하나. 명령 목록은 내기(ExecuteCommandLists) 전에는
        /// 다시 열 수 없어, 같은 프레임에 다시 돌면 쌓인 것을 먼저 냅니다(lastSerial).
        struct PassData : NodeData {
            uint32_t deviceGeneration = 0;
            Slot slots[SLOTS]{};
            uint32_t slot = 0;
            ID3D12GraphicsCommandList4* list{};
            uint64_t lastSerial = 0;        // 마지막 기록의 예약 번호

            // ---- 기록 일감: execute 가 tick 에서 채우고, 기록 몸통(작업 스레드 또는 tick)이 읽음 ----
            ID3D12GraphicsCommandList4* cmd{};   // 지금 기록하는 명령 목록(기록 중에만, 컴퓨트 원시 함수가 기록 중인지 봄)
            uint64_t serial = 0;            // 그 예약 번호
            HRESULT closed = S_OK;          // 기록 몸통의 Close 결과(PendingNode 가 봄)
            RenderPass passRef;             // 패스 노드: 기록 동안 패스를 살려 둠(tick 이 복사해 넘기고, 거둘 때 놓음)
#if YR_GPU_PROFILE
            const char* profileName = "";   // GPU 측정 이름(노드의 debugName — 기록 동안 노드가 살아 있음, spec-29 GT ②a)
            GpuProfileKind profileKind = GpuProfileKind::PASS;
#endif
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;    // 프레임 캡처(spec-65 FC): 이 실행의 목록 자리(컴퓨트·복사 패스의 원시 함수가 봄). 안 잡으면 nullptr
#endif
            PassRecorder* recorder = nullptr;
            Array<uint64_t*> used;    // 병렬 기록이 쓴 리소스의 graphicsUse(waitRecording 이 serial 로 찍음)
            Array<detail::PassCopyRequest> copies;   // 패스 노드: 이번 기록 끝의 일회성 복사(tick 이 옮겨 넣고, 거둘 때 놓음)
            bool parallelJob = false;       // 풀에 던졌고 아직 거두지 않음

            bool valid() const { return ctx && ctx->device && list && deviceGeneration == ctx->generation; }

            void destroy() {
                if(valid()) {
                    if(!ctx->pendingNodes.empty()) submitPending();   // 이 노드의 기록이 아직 쌓여 있을 수 있음
                    uint64_t last = 0;
                    for(const Slot& s : slots) last = yr::max(last, s.fenceValue);
                    waitFence(last);   // 할당자를 놓기 전에
                }
                release(list);
                for(Slot& s : slots) { release(s.allocator); s.fenceValue = 0; }
                slot = 0;
            }

            void releaseDeviceObjects() override {
                // 버린 기록이 쥐던 것(spec-62). 사용 번호는 디바이스와 함께 뜻을 잃음
                used.clear();
                copies.clear();
                parallelJob = false;
                cmd = nullptr;
                passRef = RenderPass{};
                destroy();
            }

            ~PassData() override { destroy(); }
        };
    }

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();

        // ---- 검사: 크기, 색 칸은 앞에서부터 빈칸 없이, 포맷과 용도 지원, 타깃 하나 이상 ----
        if(o.width == 0 || o.height == 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.width > ctx->gfxLimits.maxTargetWidth || o.height > ctx->gfxLimits.maxTargetHeight) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TARGET_SIZE);
            return {};
        }
        uint32_t colorCount = 0;
        bool gap = false;
        for(const RenderPassCreationOptions::ColorTarget& c : o.color) {
            if(c.format == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if(gap || isDepthFormat(c.format) || (toDxgiFormat(c.format) == DXGI_FORMAT_UNKNOWN && !isCompressedFormat(c.format))   // 압축은 아래에서 UNSUPPORTED

                || static_cast<uint32_t>(c.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(c.store) > static_cast<uint32_t>(StoreOp::DISCARD)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(c.sampledAfter && !supportsFormat(c.format, FormatUsage::SAMPLED)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
                return {};
            }
            ++colorCount;
        }
        const RenderPassCreationOptions::DepthTarget& dt = o.depth;
        const bool hasDepth = dt.format != TextureFormat::NONE;
        if(hasDepth && (!isDepthFormat(dt.format) || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
            || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
            return {};
        }
        if(hasDepth && dt.sampledAfter && !supportsFormat(dt.format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(dt.stencilSampledAfter && dt.format != TextureFormat::D24_UNORM_S8_UINT) {   // 스텐실 읽기(spec-38 GB④)는 D24S8 만
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorCount == 0 && !hasDepth) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // ---- 표본 수(spec-04q G9a): 1·2·4·8. 포맷마다 그 표본 수의 타깃이 되는가 ----
        const uint32_t samples = o.sampleCount;
        if(samples != 1 && samples != 2 && samples != 4 && samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const bool msaa = samples > 1;
        if(msaa && dt.stencilSampledAfter) {   // 스텐실은 resolve 하지 않으므로 읽을 단일 표본 면이 없음(spec-38 GB④)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
            return {};
        }
        if(msaa) {
            for(uint32_t i = 0; i < colorCount; ++i) {
                if(!supportsFormat(o.color[i].format, FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & samples)
                        ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                    return {};
                }
            }
            if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.depthSampleCounts & samples)
                    ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
        }
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(static_cast<uint32_t>(o.color[i].resolve) > static_cast<uint32_t>(ColorResolve::SAMPLE_ZERO)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
        }
        if(hasDepth && static_cast<uint32_t>(dt.resolve) > static_cast<uint32_t>(DepthResolve::FARTHEST)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        constexpr uint32_t DEPTH_T = RenderPassObject::DEPTH_TARGET;   // 타깃 칸: 색 번호, 깊이는 이것

        // ---- 텍스처 타깃(spec-38 GB①): renderTarget 텍스처의 (layer, mip) 하나. 포맷은 칸과 같고, 크기는 그 밉, 표본 1, 함께 못 쓰는 표시 없음 ----
        bool texTarget[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            const Texture& tex = isDepth ? dt.texture : o.color[t].texture;
            if(!tex) continue;
            if(isDepth ? !hasDepth : t >= colorCount) {   // 빈 칸에 준 텍스처
                LOGWITH("A texture was given to an empty target slot", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                return {};
            }
            auto ti = static_cast<const TextureObject*>(tex.get());
            const uint32_t layer = isDepth ? dt.layer : o.color[t].layer;
            const uint32_t mip = isDepth ? dt.mip : o.color[t].mip;
            const bool exclusive = isDepth ? dt.copySource || dt.keepSamples || dt.shareFrom
                : o.color[t].copySource || o.color[t].keepSamples || o.color[t].shareFrom;
            if(!ti->isCurrent() || !ti->renderTarget || ti->engineFormat != (isDepth ? dt.format : o.color[t].format)
                || layer >= ti->layers || mip >= ti->mipLevels || exclusive || msaa || (isDepth && dt.stencilSampledAfter && !ti->stencilSampledAfter)) {
                LOGWITH("Texture target", t, "does not match: a current renderTarget texture of the slot's format, layer and mip in range, one sample,"
                    " no copySource, keepSamples or shareFrom (and made with stencilSampledAfter for a stencilSampledAfter depth target)");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
                return {};
            }
            if(yr::max(1u, ti->width >> mip) != o.width || yr::max(1u, ti->height >> mip) != o.height) {
                LOGWITH("Texture target", t, "mip", mip, "is not the pass size");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TARGET_SIZE);
                return {};
            }
            texTarget[t] = true;
        }

        // ---- 타깃 공유(spec-04q G9b): 원본 패스의 그리는 면(표본 1 이면 리소스, MSAA 면 keepSamples 로 만든 본체)을 빌림 ----
        Texture borrowed[TargetLayout::MAX_COLOR_TARGETS + 1];
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const RenderPass& from = isDepth ? dt.shareFrom : o.color[t].shareFrom;
            if(!from) continue;
            auto src = static_cast<const RenderPassObject*>(from.get());
            const uint32_t k = isDepth ? 0 : o.color[t].shareIndex;
            bool ok = src->isCurrent() && !src->screen && !src->chain && src->options.width == o.width && src->options.height == o.height
                && src->layout.samples == samples
                && (isDepth ? src->layout.depthStencil == dt.format : k < src->colorCount && src->layout.color[k] == o.color[t].format);
            const Texture* image = !ok ? nullptr : msaa ? (isDepth ? &src->msaaDepth : &src->msaaColors[k]) : (isDepth ? &src->depth : &src->colors[k]);
            auto ti = image && *image ? static_cast<const TextureObject*>(image->get()) : nullptr;
            ok = ti != nullptr;
            if(ok && msaa) ok = ti->keptSamples;
            if(ok && !msaa) ok = !(isDepth ? dt.sampledAfter : o.color[t].sampledAfter) || ti->srv.block;   // 복사 원본은 따로 할 일이 없음
            // 스텐실 읽기(spec-38 GB④): 원본도 그 표시로 만들었어야 함(TYPELESS 리소스)
            if(ok && isDepth && dt.stencilSampledAfter) ok = src->options.depth.stencilSampledAfter;
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            borrowed[t] = *image;
        }
        const RenderPassObject* const revived = revivingPass;
        for(uint32_t t = 0; revived && t <= DEPTH_T; ++t) {   // 되살리는 패스: 그리는 면은 모두 있던 것(공유한 원본이 이미 놓였어도 됨)
            const bool isDepth = t == DEPTH_T;
            if((isDepth ? !hasDepth : t >= colorCount) || texTarget[t]) continue;
            borrowed[t] = isDepth ? revived->depthAttachment() : msaa ? revived->msaaColors[t] : revived->colors[t];
        }

        // ---- MSAA 의 LOAD·resolve(spec-04q G9b): LOAD 는 본체가 남아 있을 때만(자기 본체 keepSamples, 빌린 본체는 위에서 봄).
        //      깊이 결과는 늘 셰이더 resolve, 색은 평균이면 끝 접근 RESOLVE·표본 0 이면 셰이더 ----
        const bool depthResult = msaa && hasDepth && (dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource);
        if(msaa) {
            bool misuse = hasDepth && dt.load == LoadOp::LOAD && !dt.keepSamples && !borrowed[DEPTH_T];
            for(uint32_t i = 0; i < colorCount; ++i) misuse = misuse || (o.color[i].load == LoadOp::LOAD && !o.color[i].keepSamples && !borrowed[i]);
            if(misuse) {
                LOGWITH("A multisampled target takes LOAD only when its body is kept (keepSamples, or shareFrom of a kept body)");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                return {};
            }
        }

        auto p = makeUnique<RenderPassObject>();
        p->options = o;
        for(RenderPassCreationOptions::ColorTarget& c : p->options.color) c.shareFrom = RenderPass{};   // 원본은 만들 때만 읽음
        p->options.depth.shareFrom = RenderPass{};
        p->colorCount = colorCount;
        p->layout.color[0] = TextureFormat::NONE;
        for(uint32_t i = 0; i < colorCount; ++i) p->layout.color[i] = o.color[i].format;
        p->layout.depthStencil = dt.format;
        p->layout.samples = samples;
        uint32_t shaderCount = 0;
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(!msaa || (isDepth ? !depthResult : t >= colorCount || o.color[t].resolve != ColorResolve::SAMPLE_ZERO)) continue;
            p->shaderKind[t] = !isDepth ? ResolveKit::COLOR_SAMPLE_ZERO : dt.resolve == DepthResolve::NEAREST ? ResolveKit::DEPTH_NEAREST
                : dt.resolve == DepthResolve::FARTHEST ? ResolveKit::DEPTH_FARTHEST : ResolveKit::DEPTH_SAMPLE_ZERO;
            ++shaderCount;
        }

        // ---- 타깃: RTV·DSV 칸(MSAA 면 셰이더 resolve 결과 칸도), 텍스처 객체(용도는 sampledAfter 로 정함), MSAA 면 본체도. 빌린 것은 참조만
        //      늘리고 뷰는 이 패스 칸에. 셰이더 resolve 면 본체 SRV(Texture2DMS)를 셰이더에 보이는 힙에 둠. 실패하면 p 의 소멸자가 놓습니다 ----
        HRESULT hr = ctx->rtvCpu.allocate(ctx->device, msaa ? colorCount * 2 : colorCount, &p->rtv);
        if(SUCCEEDED(hr) && hasDepth) hr = ctx->dsvCpu.allocate(ctx->device, depthResult ? 2 : 1, &p->dsv);
        if(SUCCEEDED(hr) && shaderCount) {
            std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 힙에서 세트 변형을 만들 수 있음
            if(ctx->pool) lock.lock();
            hr = ctx->cbvSrvGpu.allocate(ctx->device, shaderCount, &p->bodySrvs);
        }
        uint32_t srvSlot = 0;
        for(uint32_t t = 0; t <= DEPTH_T && SUCCEEDED(hr); ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const TextureFormat format = isDepth ? dt.format : o.color[t].format;
            const bool shaderResolve = p->shaderKind[t] != RenderPassObject::NO_SHADER_RESOLVE;
            // 스텐실 읽기(spec-38 GB④, 표본 1 만)도 셰이더가 읽는 깊이(TYPELESS·처음부터 셰이더 읽기 상태 — 깊이 SRV 도 생기지만 꺼내지 않음)
            const bool sampled = isDepth ? dt.sampledAfter || dt.stencilSampledAfter : o.color[t].sampledAfter;
            // 그리는 면: 빌림(뷰만 만듦) 또는 새로(본체는 keepSamples 면 남기고, 셰이더 resolve 하거나 남기면 셰이더 읽기 용도)
            Texture& face = isDepth ? (msaa ? p->msaaDepth : p->depth) : (msaa ? p->msaaColors[t] : p->colors[t]);
            if(texTarget[t]) {   // 텍스처 타깃(spec-38 GB①, 표본 1): 사용자 텍스처의 참조를 쥐고 뷰는 그 (layer, mip) 하나(2D 배열 뷰의 층 하나)
                face = isDepth ? dt.texture : o.color[t].texture;
                auto ti = static_cast<TextureObject*>(face.get());
                const uint32_t layer = isDepth ? dt.layer : o.color[t].layer;
                const uint32_t mip = isDepth ? dt.mip : o.color[t].mip;
                p->textureTarget[t] = true;
                p->targetSubresource[t] = mip + layer * ti->mipLevels;   // D3D12CalcSubresource(mip, layer, 평면 0, 밉 수, 층 수)
                if(isDepth) {
                    D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
                    dd.Format = toDxgiFormat(format);
                    dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
                    dd.Texture2DArray = { mip, layer, 1 };
                    ctx->device->CreateDepthStencilView(ti->resource, &dd, ctx->dsvCpu.cpu(p->dsv, 0));
                }
                else {
                    D3D12_RENDER_TARGET_VIEW_DESC rd{};
                    rd.Format = toDxgiFormat(format);
                    rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                    rd.Texture2DArray = { mip, layer, 1, 0 };
                    ctx->device->CreateRenderTargetView(ti->resource, &rd, ctx->rtvCpu.cpu(p->rtv, t));
                    if(formatBaseType(format) != ShaderBaseType::FLOAT) {   // 정수 색의 지우기 UAV(open)
                        hr = ctx->srvCpu.allocate(ctx->device, 1, &p->texClearUav[t]);
                        if(SUCCEEDED(hr)) {
                            std::unique_lock<std::mutex> lock(ctx->variantMutex, std::defer_lock);   // 작업 스레드가 같은 힙에서 세트 변형을 만들 수 있음
                            if(ctx->pool) lock.lock();
                            hr = ctx->cbvSrvGpu.allocate(ctx->device, 1, &p->texClearUavGpu[t]);
                        }
                        if(SUCCEEDED(hr)) {
                            D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
                            ud.Format = toDxgiFormat(format);
                            ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                            ud.Texture2DArray = { mip, layer, 1, 0 };
                            ctx->device->CreateUnorderedAccessView(ti->resource, nullptr, &ud, ctx->srvCpu.cpu(p->texClearUav[t], 0));
                            ctx->device->CopyDescriptorsSimple(1, ctx->cbvSrvGpu.cpu(p->texClearUavGpu[t], 0), ctx->srvCpu.cpu(p->texClearUav[t], 0),
                                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                        }
                    }
                }
            }
            else if(borrowed[t]) {
                face = borrowed[t];
                auto ti = static_cast<TextureObject*>(face.get());
                if(isDepth) {
                    D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
                    dd.Format = toDxgiFormat(format);
                    dd.ViewDimension = msaa ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                    ctx->device->CreateDepthStencilView(ti->resource, &dd, ctx->dsvCpu.cpu(p->dsv, 0));
                }
                else ctx->device->CreateRenderTargetView(ti->resource, nullptr, ctx->rtvCpu.cpu(p->rtv, t));
                if(shaderResolve && !ti->msRead) {   // 원본이 셰이더 읽기 용도로 만들지 않음(keepSamples 본체는 늘 그 용도라 닿지 않음)
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
                    return {};
                }
            }
            else {
                const bool keep = msaa && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                TextureObject* made = nullptr;
                hr = p->makeTarget(t == DEPTH_T ? colorCount : t, isDepth, format, o.width, o.height, msaa ? false : sampled, msaa, &made,
                    false, false, keep, msaa && (shaderResolve || keep));
                if(SUCCEEDED(hr)) face = Texture(made);
            }
            // MSAA 결과(색은 늘, 깊이는 depthResult 일 때). 셰이더 resolve 면 결과에 뷰를 둠
            if(SUCCEEDED(hr) && msaa && (!isDepth || depthResult) && revived) {   // 결과도 있던 텍스처, 뷰만 이 패스 칸에(makeTarget 과 같음)
                const Texture& result = isDepth ? revived->depth : revived->colors[t];
                (isDepth ? p->depth : p->colors[t]) = result;
                ID3D12Resource* const r = static_cast<const TextureObject*>(result.get())->resource;
                if(shaderResolve && isDepth) {
                    D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
                    dd.Format = toDxgiFormat(format);
                    dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                    ctx->device->CreateDepthStencilView(r, &dd, ctx->dsvCpu.cpu(p->dsv, 1));
                }
                else if(shaderResolve) ctx->device->CreateRenderTargetView(r, nullptr, ctx->rtvCpu.cpu(p->rtv, colorCount + t));
            }
            else if(SUCCEEDED(hr) && msaa && (!isDepth || depthResult)) {
                TextureObject* made = nullptr;
                hr = p->makeTarget(t == DEPTH_T ? colorCount : t, isDepth, format, o.width, o.height, sampled, false, &made, true, shaderResolve);
                if(SUCCEEDED(hr)) (isDepth ? p->depth : p->colors[t]) = Texture(made);
            }
            // 셰이더 resolve 가 읽는 본체 SRV
            if(SUCCEEDED(hr) && shaderResolve) {
                D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
                vd.Format = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS
                    : format == TextureFormat::D32_FLOAT ? DXGI_FORMAT_R32_FLOAT : toDxgiFormat(format);
                vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
                vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                ctx->device->CreateShaderResourceView(static_cast<TextureObject*>(face.get())->resource, &vd, ctx->cbvSrvGpu.cpu(p->bodySrvs, srvSlot++));
                p->shaderPso[t] = ctx->resolve.get(ctx->device, toDxgiFormat(format), p->shaderKind[t], &hr);
            }
        }
        // 스텐실 보기(spec-38 GB④): 텍스처 타깃이면 그 텍스처의 것(층·밉 통째), 아니면 깊이 리소스(빌린 것 포함)의 것
        if(SUCCEEDED(hr) && dt.stencilSampledAfter) {
            if(revived) p->stencil = revived->stencil;
            else if(texTarget[DEPTH_T]) p->stencil = dt.texture.stencil();
            else if(TextureObject* sv = createStencilView(p->depth)) p->stencil = Texture(sv);
            if(!p->stencil) return {};   // 결과는 만드는 쪽이 남김
        }
        if(SUCCEEDED(hr) && !revived) {   // 되살린 텍스처는 표시가 그대로 남아 있음
            for(const Texture& b : borrowed) if(b) static_cast<TextureObject*>(const_cast<Texture&>(b).get())->shared = true;
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        RenderPass created(adopt(std::move(p)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPass::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    uint32_t RenderPass::width() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return 0; }
        return p->options.width;
    }

    uint32_t RenderPass::height() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return 0; }
        return p->options.height;
    }

    TargetLayout RenderPass::targetLayout() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return TargetLayout{}; }
        return p->layout;
    }

    // 프리로테이션 없음(DXGI flip 스왑체인은 합성기가 돌림).
    uint32_t RenderPass::rotationQuarters() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPass handle"); }
        return 0;
    }

    // 화면·오프스크린 패스 모두 빌드된 백엔드의 규약입니다.
    ClipConvention RenderPass::clipConvention() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPass handle"); }
        return NATIVE_CLIP_CONVENTION;
    }

    Texture RenderPass::colorTarget(uint32_t i) const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || p->screen || i >= p->colorCount || !(p->options.color[i].sampledAfter || p->options.color[i].texture)) return {};   // 텍스처 타깃(spec-38 GB①)은 늘
        return p->colors[i];
    }

    Texture RenderPass::depthTarget() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || !(p->options.depth.sampledAfter || p->options.depth.texture)) return {};
        return p->depth;
    }

    Texture RenderPass::stencilTarget() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || p->chain) return {};
        return p->stencil;   // stencilSampledAfter 가 아니면 빈 핸들
    }

    // ---- 원시 함수 ----
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 묶습니다(Vulkan 과 같은 규칙). 지금 루트 서명이 선언한 자리만 묶습니다.
    //   CBV/SRV 테이블: 세트의 지금 사본 조합 변형(영구 칸)의 GPU 주소를 SetGraphicsRootDescriptorTable 로.
    //   샘플러 테이블: 세트가 바뀔 때마다 샘플러 원본을 샘플러 링으로 CopyDescriptors 해서 그 칸을 테이블로.
    //   동적 UBO: 칸마다 SetGraphicsRootConstantBufferView(버퍼 지금 사본 주소 + 칸 × 256) — Vulkan 의 동적 오프셋 자리.
    //   동적 저장 버퍼: 같은 꼴로 SetGraphicsRootShaderResourceView(그래픽스 단계는 읽기만).
    //   병렬 기록(G5d): 샘플러 링 떼기는 잠그고, 거두기·기다리기는 tick 에서만(큐 상태를 바꿈). 작업 스레드에서 링이 차면 알리고 건너뜀.
    // 상태 생략: 같은 파이프라인, 같은 변형·주소의 세트, 같은 정점·인스턴스·인덱스 버퍼(사본)는 다시 묶지 않습니다. 루트 서명이 바뀌면
    // D3D12 가 루트 인자를 모두 풀므로 세트를 전부 다시 묶습니다(Vulkan 의 레이아웃 호환 규칙보다 단순 — 늘 다시).
    // 리소스에는 쓴 순간 이 제출의 번호를 찍습니다(세트는 묶은 리소스를 쥐므로 세트와 그 갱신 사본만).

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        const D3D12_VIEWPORT vp{ x, y, width, height, 0.0f, 1.0f };
        p->list->RSSetViewports(1, &vp);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_SCISSOR); cap.intArg("x", x).intArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::setScissor outside recording"); return; }
        // 화면 밖(음수 쪽)은 잘라 냄(Vulkan 과 같은 결과)
        const D3D12_RECT sc{ yr::max<LONG>(0, x), yr::max<LONG>(0, y),
            yr::max<LONG>(0, LONG(int64_t(x) + width)), yr::max<LONG>(0, LONG(int64_t(y) + height)) };
        p->list->RSSetScissorRects(1, &sc);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
        auto po = static_cast<const PipelineObject*>(pipeline.get());
        if(!po || !po->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(po, "Pipeline");
            YR_DEBUG_ALERT("empty or stale Pipeline handle");
            p->pipeline = nullptr;
            return;
        }
        if(po->targets != p->layout) {   // 타깃 배치가 다른 파이프라인: 알리고 이후 그리기를 건너뜀
            YR_DEBUG_ALERT("pipeline target layout does not match the pass");
            p->pipeline = nullptr;
            return;
        }
        if(p->pipeline == po) {
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;   // 같은 파이프라인은 생략
        }
        if(p->root != po->root) {   // 루트 서명을 바꾸면 루트 인자가 모두 풀림
            p->list->SetGraphicsRootSignature(po->root->rootSignature);
            p->root = po->root;
            for(RenderPassObject::BoundSet& b : p->bound) b = RenderPassObject::BoundSet{};
        }
        p->list->SetPipelineState(po->pso);
        p->list->IASetPrimitiveTopology(po->topology);
        p->list->OMSetStencilRef(po->stencilRef);
        p->list->OMSetBlendFactor(po->blendFactor);
        p->markUsed(const_cast<PipelineObject*>(po)->graphicsUse);
        p->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

#if YR_GPU_CAPTURE
    namespace {
        /// 묶은 세트의 내용(spec-65 FC2): 유니폼 칸의 바이트는 지금, 고른 텍스처·저장 버퍼는 노드 끝에 뜨게 적어 둠.
        void captureSet(detail::GpuCaptureCommand& cap, const SetObject* s, const uint32_t* dynamicIndices) {
            if(!cap.wantsContents()) return;
            for(const Texture& t : s->textures) cap.touch(t);
            for(const Texture& t : s->storageTextures) cap.touch(t);
            for(const StorageBuffer& b : s->storageBuffers) cap.touch(b);
            for(const StorageBuffer& b : s->dynamicStorageBuffers) cap.touch(b);
            const uint32_t fixedCount = static_cast<uint32_t>(s->uniformBuffers.size());
            for(uint32_t i = 0; i < fixedCount + s->dynamicUniformBuffers.size(); ++i) {
                const UniformBuffer& h = i < fixedCount ? s->uniformBuffers[i] : s->dynamicUniformBuffers[i - fixedCount];
                auto b = static_cast<const BufferObject*>(h.get());
                GpuCaptureResource r;
                detail::gpuCaptureDescribe(h, &r);
                GpuCaptureContent c;
                c.kind = GpuCaptureContentKind::UNIFORM;
                c.resource = &r;
                c.slot = i;
                c.element = i < fixedCount ? 0 : dynamicIndices[i - fixedCount];
                c.size = b->elementSize;
                const size_t at = size_t(b->elementStride) * c.element;
                if(b->shadow.size() < at + b->elementSize) c.missing = "a fixed buffer keeps no CPU copy";
                detail::gpuCaptureContentAdd(cap.at(), c, c.missing ? nullptr : b->shadow.data() + at);
            }
        }
    }
#endif

    void RenderPass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // 동적 UBO, 이어서 동적 저장 버퍼마다 칸 번호 하나(바인딩 순 = 세트를 만들 때의 순서). 칸 범위를 넘으면 알리고 이 바인딩을 버림(직전 것 유지)
        const uint32_t nu = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        const uint32_t n = nu + static_cast<uint32_t>(s->dynamicStorageBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("RenderPass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_OFFSETS) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.offsetCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.offsets[i] = dynamicIndices[i] * b->elementStride;
        }
        p->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    // 자원 표(spec-34 IBc): 표는 SetObject 라 그리기의 세트 길(레이아웃 대조·지금 사본·피드백 검사·번호 찍기)을 그대로 탐.
    void RenderPass::bindTable(uint32_t slot, const TextureTable& table) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_TABLE); cap.uintArg("slot", slot).resourceArg("table", table);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::bindTable outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindTable slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(table.get());
        if(!s || !s->isCurrent() || !s->table) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s && !s->isCurrent() ? s : nullptr, "TextureTable");
            YR_DEBUG_ALERT("empty or stale TextureTable handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        RenderPassObject::WantedSet w;
        w.set = s;
        p->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, nullptr); cap.sent();)
    }

    void RenderPass::push(const void* data, uint32_t size, uint32_t offset) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::push outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::push without a (matching) pipeline"); return; }
        const RootSignatureEntry* r = p->pipeline->root;
        // 루트 상수는 4 바이트 단위입니다
        if(!data || size == 0 || offset % 4 || size % 4 || offset > r->pushSize || size > r->pushSize - offset) {
            YR_DEBUG_ALERT("RenderPass::push range", offset, "+", size, "does not fit the pipeline's push size", r->pushSize, "(or not 4-byte aligned)");
            return;
        }
        p->list->SetGraphicsRoot32BitConstants(static_cast<UINT>(r->pushParam), size / 4, data, offset / 4);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::draw(const Mesh* mesh, uint32_t first, uint32_t count, const Mesh* instances, uint32_t firstInstance, uint32_t instanceCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.uintArg("first", first).uintArg("count", count).uintArg("firstInstance", firstInstance).uintArg("instanceCount", instanceCount);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::draw outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::draw without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: D3D 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::draw got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 범위: count 0 은 메시 전체(first 부터), 인스턴스 메시가 있으면 instanceCount 0 은 그 전체 ----
        BufferCopy* mc = m ? &m->copies[m->fixed ? 0 : m->current] : nullptr;
        BufferCopy* ic = inst ? &inst->copies[inst->fixed ? 0 : inst->current] : nullptr;
        const bool indexed = m && m->indexSize;
        if(!m && count == 0) { YR_DEBUG_ALERT("RenderPass::draw with a null mesh and count 0 — is this a mistake?"); return; }
        if(m) {
            const uint32_t avail = indexed ? mc->indexCount : mc->vertexCount;
            if(count == 0) count = avail > first ? avail - first : 0;
            if(first > avail || count > avail - first) {
                YR_DEBUG_ALERT("draw range", first, "+", count, "exceeds the mesh's", avail, indexed ? "indices" : "vertices");
                return;
            }
        }
        if(inst) {
            const uint32_t avail = ic->vertexCount;
            if(instanceCount == 0) instanceCount = avail > firstInstance ? avail - firstInstance : 0;
            if(firstInstance > avail || instanceCount > avail - firstInstance) {
                YR_DEBUG_ALERT("instance range", firstInstance, "+", instanceCount, "exceeds the instance mesh's", avail);
                return;
            }
        }
        else if(instanceCount == 0) { YR_DEBUG_ALERT("RenderPass::draw with instanceCount 0 and no instance mesh — is this a mistake?"); return; }
        if(count == 0 || instanceCount == 0) return;   // 비어 있는 갱신 가능 메시: 그릴 것 없음

        // ---- 세트: 루트 서명이 선언한 자리마다 정해 둔 세트를 묶음 ----
        const RootSignatureEntry* r = po->root;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const ShaderSetLayout& want = r->sets[s];
            if(std::memcmp(w.set->layout.count, want.count, sizeof(want.count)) != 0 || w.set->layout.readonlyStorage != want.readonlyStorage
                || w.set->layout.storageTextureFormat != want.storageTextureFormat || w.set->layout.storageTextureAccess != want.storageTextureAccess || w.set->layout.storageArray != want.storageArray || w.set->layout.sampleType != want.sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            SetObject::Variant variant{};
            const SetObject::Variant* v = &variant;
            const HRESULT hr = w.set->current(&variant);
            if(FAILED(hr)) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<long>(hr));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            const RootSignatureEntry::SetParams& rp = r->params[s];
            const bool sameSet = b.set == w.set;
            if(!sameSet) {
                // 이 패스의 타깃을 읽는 세트(피드백 루프)는 상태가 맞지 않으므로 알리고 건너뜀. 묶을 때만 보면 됨(생략은 이미 본 것)
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 묶는 것은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) {
                            own = p->colors[i] && (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        }
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
            }
            if(rp.table >= 0 && (!sameSet || b.tableBlock != v->range.block || b.tableStart != v->range.start)) {
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.table), ctx->cbvSrvGpu.gpu(v->range, 0));
                b.tableBlock = v->range.block;
                b.tableStart = v->range.start;
            }
            if(rp.samplerTable >= 0 && !sameSet) {
                // 샘플러 원본을 링의 연속 칸으로 복사. 모자라면 오래된 제출을 기다려 돌려받고(tick 만), 기다릴 수 없으면 알리고 건너뜀
                // 이 기록에서 같은 샘플러 목록을 이미 복사했으면 그 칸을 다시 씀(R6)
                DescriptorRing& ring = ctx->samplerRing;
                uint32_t start = 0;
                if(!p->samplerTables.find(w.set, &start)) {
                    const uint32_t n = static_cast<uint32_t>(w.set->samplers.size());
                    std::unique_lock<std::mutex> lock(ctx->samplerMutex, std::defer_lock);
                    if(ctx->pool) lock.lock();
                    if(!p->used) ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    while(!ring.allocate(n, p->serial, &start)) {
                        if(p->used || ring.spans.empty() || ring.spans.front().serial == p->serial || !ctx->gq.waitFor(ring.spans.front().serial)) {
                            YR_DEBUG_ALERT("sampler descriptor ring is full", p->used ? "during parallel recording" : "within one recording");
                            return;
                        }
                        ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    }
                    if(lock.owns_lock()) lock.unlock();
                    D3D12_CPU_DESCRIPTOR_HANDLE sources[D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT * SHADER_SET_COUNT]{};
                    UINT ones[std::size(sources)]{};
                    if(n > std::size(sources)) { YR_DEBUG_ALERT("too many samplers in a set:", n); return; }
                    for(uint32_t i = 0; i < n; ++i) {
                        sources[i] = ctx->samplerCpu.cpu(static_cast<const SamplerObject*>(w.set->samplers[i].get())->descriptor, 0);
                        ones[i] = 1;
                    }
                    const D3D12_CPU_DESCRIPTOR_HANDLE dst = ring.cpuAt(start);
                    const UINT dstCount = n;
                    ctx->device->CopyDescriptors(1, &dst, &dstCount, n, sources, ones, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    p->samplerTables.remember(w.set, start);
                }
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.samplerTable), ring.gpuAt(start));
            }
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.offsetCount; ++i) {
                auto u = static_cast<BufferObject*>(i < nu ? w.set->dynamicUniformBuffers[i].get() : w.set->dynamicStorageBuffers[i - nu].get());
                BufferCopy& c = u->copies[u->fixed ? 0 : u->current];
                const D3D12_GPU_VIRTUAL_ADDRESS address = c.resource->GetGPUVirtualAddress() + w.offsets[i];
                if(!sameSet || b.dynamicCount <= i || b.dynamic[i] != address) {
                    if(i < nu) p->list->SetGraphicsRootConstantBufferView(static_cast<UINT>(rp.firstDynamic) + i, address);
                    else p->list->SetGraphicsRootShaderResourceView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    b.dynamic[i] = address;
                }
                p->markUsed(c.graphicsUse);   // 링 사본 재사용 판정
            }
            b.dynamicCount = w.offsetCount;
            b.set = w.set;
            p->markUsed(w.set->graphicsUse);
            for(AccelObject* a : w.set->accelObjects) p->markUsed(a->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
        }

        // ---- 버퍼: 같은 사본이면 생략. 쓴 버퍼와 사본에 번호를 찍음 ----
        if(m) {
            const D3D12_GPU_VIRTUAL_ADDRESS address = mc->resource->GetGPUVirtualAddress();
            if(address != p->boundVertex) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, m->vertexStride * m->vertexCapacity, m->vertexStride };
                p->list->IASetVertexBuffers(0, 1, &view);
                p->boundVertex = address;
            }
            if(indexed && address != p->boundIndex) {
                const D3D12_INDEX_BUFFER_VIEW view{ address + m->indexOffset, m->indexSize * m->indexCapacity,
                    m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
                p->list->IASetIndexBuffer(&view);
                p->boundIndex = address;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            const D3D12_GPU_VIRTUAL_ADDRESS address = ic->resource->GetGPUVirtualAddress();
            if(address != p->boundInstance) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, inst->vertexStride * inst->vertexCapacity, inst->vertexStride };
                p->list->IASetVertexBuffers(1, 1, &view);
                p->boundInstance = address;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) p->list->DrawIndexedInstanced(count, instanceCount, first, 0, firstInstance);
        else p->list->DrawInstanced(count, instanceCount, first, firstInstance);
    }

    // 간접 그리기(spec-34 IBa): ExecuteIndirect(명령 서명 = 인자 꼴, 최대 수 = drawCount). 인자 버퍼 상태는 패스 노드가 따로 옮기지 않습니다 —
    // 노드 사이 버퍼는 COMMON 이고(컴퓨트 노드가 끝에서 되돌림·목록 끝 쇠퇴) 첫 간접 읽기가 INDIRECT_ARGUMENT 로 암묵 승격합니다.
    // 그래서 같은 노드에서 같은 버퍼를 세트(셰이더 읽기)로도 먼저 읽으면 승격된 읽기 상태와 맞지 않습니다(yr_gfx_pass.h 계약).
    void RenderPass::drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, uint32_t drawCount, uint32_t stride, const Mesh* instances) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).uintArg("drawCount", drawCount).uintArg("stride", stride);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::drawIndirect outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirect without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: draw 와 같음

        // ---- 메시: draw 와 같은 대조 ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::drawIndirect got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 인자: 간접 용도 저장 버퍼, 4 바이트 정렬, 읽을 범위가 버퍼 안(값은 보지 않음) ----
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirect: args is not an indirect storage buffer"); return; }
        const bool indexed = m && m->indexSize;
        const uint32_t argSize = indexed ? uint32_t(sizeof(DrawIndexedIndirectArgs)) : uint32_t(sizeof(DrawIndirectArgs));
        if(stride == 0) stride = argSize;
        if(drawCount == 0) return;
        if(offset % 4 || stride % 4 || stride < argSize || offset > a->size || a->size - offset < uint64_t(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirect: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", a->size,
                "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: draw 와 같음 ----
        const RootSignatureEntry* r = po->root;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const ShaderSetLayout& want = r->sets[s];
            if(std::memcmp(w.set->layout.count, want.count, sizeof(want.count)) != 0 || w.set->layout.readonlyStorage != want.readonlyStorage
                || w.set->layout.storageTextureFormat != want.storageTextureFormat || w.set->layout.storageTextureAccess != want.storageTextureAccess || w.set->layout.storageArray != want.storageArray || w.set->layout.sampleType != want.sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            SetObject::Variant variant{};
            const SetObject::Variant* v = &variant;
            const HRESULT hr = w.set->current(&variant);
            if(FAILED(hr)) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<long>(hr));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            const RootSignatureEntry::SetParams& rp = r->params[s];
            const bool sameSet = b.set == w.set;
            if(!sameSet) {
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) {
                            own = p->colors[i] && (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        }
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
            }
            if(rp.table >= 0 && (!sameSet || b.tableBlock != v->range.block || b.tableStart != v->range.start)) {
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.table), ctx->cbvSrvGpu.gpu(v->range, 0));
                b.tableBlock = v->range.block;
                b.tableStart = v->range.start;
            }
            if(rp.samplerTable >= 0 && !sameSet) {
                DescriptorRing& ring = ctx->samplerRing;
                uint32_t start = 0;
                if(!p->samplerTables.find(w.set, &start)) {
                    const uint32_t n = static_cast<uint32_t>(w.set->samplers.size());
                    std::unique_lock<std::mutex> lock(ctx->samplerMutex, std::defer_lock);
                    if(ctx->pool) lock.lock();
                    if(!p->used) ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    while(!ring.allocate(n, p->serial, &start)) {
                        if(p->used || ring.spans.empty() || ring.spans.front().serial == p->serial || !ctx->gq.waitFor(ring.spans.front().serial)) {
                            YR_DEBUG_ALERT("sampler descriptor ring is full", p->used ? "during parallel recording" : "within one recording");
                            return;
                        }
                        ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    }
                    if(lock.owns_lock()) lock.unlock();
                    D3D12_CPU_DESCRIPTOR_HANDLE sources[D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT * SHADER_SET_COUNT]{};
                    UINT ones[std::size(sources)]{};
                    if(n > std::size(sources)) { YR_DEBUG_ALERT("too many samplers in a set:", n); return; }
                    for(uint32_t i = 0; i < n; ++i) {
                        sources[i] = ctx->samplerCpu.cpu(static_cast<const SamplerObject*>(w.set->samplers[i].get())->descriptor, 0);
                        ones[i] = 1;
                    }
                    const D3D12_CPU_DESCRIPTOR_HANDLE dst = ring.cpuAt(start);
                    const UINT dstCount = n;
                    ctx->device->CopyDescriptors(1, &dst, &dstCount, n, sources, ones, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    p->samplerTables.remember(w.set, start);
                }
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.samplerTable), ring.gpuAt(start));
            }
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.offsetCount; ++i) {
                auto u = static_cast<BufferObject*>(i < nu ? w.set->dynamicUniformBuffers[i].get() : w.set->dynamicStorageBuffers[i - nu].get());
                BufferCopy& c = u->copies[u->fixed ? 0 : u->current];
                const D3D12_GPU_VIRTUAL_ADDRESS address = c.resource->GetGPUVirtualAddress() + w.offsets[i];
                if(!sameSet || b.dynamicCount <= i || b.dynamic[i] != address) {
                    if(i < nu) p->list->SetGraphicsRootConstantBufferView(static_cast<UINT>(rp.firstDynamic) + i, address);
                    else p->list->SetGraphicsRootShaderResourceView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    b.dynamic[i] = address;
                }
                p->markUsed(c.graphicsUse);
            }
            b.dynamicCount = w.offsetCount;
            b.set = w.set;
            p->markUsed(w.set->graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) p->markUsed(ao->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
        }

        // ---- 버퍼: draw 와 같음 + 인자 버퍼(갱신 가능이면 지금 사본) ----
        if(m) {
            BufferCopy* mc = &m->copies[m->fixed ? 0 : m->current];
            const D3D12_GPU_VIRTUAL_ADDRESS address = mc->resource->GetGPUVirtualAddress();
            if(address != p->boundVertex) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, m->vertexStride * m->vertexCapacity, m->vertexStride };
                p->list->IASetVertexBuffers(0, 1, &view);
                p->boundVertex = address;
            }
            if(indexed && address != p->boundIndex) {
                const D3D12_INDEX_BUFFER_VIEW view{ address + m->indexOffset, m->indexSize * m->indexCapacity,
                    m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
                p->list->IASetIndexBuffer(&view);
                p->boundIndex = address;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            BufferCopy* ic = &inst->copies[inst->fixed ? 0 : inst->current];
            const D3D12_GPU_VIRTUAL_ADDRESS address = ic->resource->GetGPUVirtualAddress();
            if(address != p->boundInstance) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, inst->vertexStride * inst->vertexCapacity, inst->vertexStride };
                p->list->IASetVertexBuffers(1, 1, &view);
                p->boundInstance = address;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        p->markUsed(a->graphicsUse);
        p->markUsed(ac.graphicsUse);
        // 명령 서명: 간격이 구조체 크기면 기본 셋, 아니면 (꼴, 간격) 서명(처음 쓸 때 만듦). 하나씩이면 간격이 뜻이 없어 늘 기본
        ID3D12CommandSignature* signature = ctx->indirectSignatures[indexed ? 1 : 0];
        if(!ctx->indirectFallback && drawCount > 1 && stride != argSize) {
            const uint32_t kind = indexed ? 1 : 0;
            std::unique_lock<std::mutex> lock(ctx->signatureMutex, std::defer_lock);
            if(ctx->pool) lock.lock();
            signature = nullptr;
            for(const D3D12Context::StrideSignature& e : ctx->strideSignatures) {
                if(e.kind == kind && e.stride == stride) signature = e.signature;
            }
            if(!signature) {
                D3D12_INDIRECT_ARGUMENT_DESC arg{};
                arg.Type = indexed ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED : D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
                D3D12_COMMAND_SIGNATURE_DESC desc{};
                desc.ByteStride = stride;
                desc.NumArgumentDescs = 1;
                desc.pArgumentDescs = &arg;
                const HRESULT hr = ctx->device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature));
                if(FAILED(hr)) {
                    LOGWITH("Failed to create an indirect command signature for stride", stride, static_cast<long>(hr));
                    return;
                }
                ctx->strideSignatures.pushBack({ kind, stride, signature });
            }
        }
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); if(!cap.drawn()) return;)
        if(!ctx->indirectFallback) p->list->ExecuteIndirect(signature, drawCount, ac.resource, offset, nullptr, 0);
        else {   // 하나씩(시험 폴백)
            for(uint32_t i = 0; i < drawCount; ++i) p->list->ExecuteIndirect(signature, 1, ac.resource, offset + uint64_t(stride) * i, nullptr, 0);
        }
    }

    // 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같은 기록 + ExecuteIndirect 의 개수 버퍼(min(개수, maxDrawCount)). 개수 버퍼 상태도
    // 인자 버퍼와 같이 COMMON 에서 INDIRECT_ARGUMENT 로 암묵 승격합니다. 폴백(YR_INDIRECT_FALLBACK)이면 count 를 보지 않고 하나씩 maxDrawCount 개.
    void RenderPass::drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                                       uint32_t maxDrawCount, uint32_t stride, const Mesh* instances) {
        const uint32_t drawCount = maxDrawCount;
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT_COUNT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).resourceArg("count", count).uintArg("countOffset", countOffset).uintArg("maxDrawCount", maxDrawCount).uintArg("stride", stride);)
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: draw 와 같음

        // ---- 메시: draw 와 같은 대조 ----
        BufferObject* m = nullptr;
        BufferObject* inst = nullptr;
        if(mesh && !(m = liveBuffer(mesh->get()))) return;
        if(instances && !(inst = liveBuffer(instances->get()))) return;
        if((m && m->vertexStride == 0) || (inst && inst->vertexStride == 0)) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount got a buffer that is not a mesh"); return; }
        if(po->vertexStride && !m) { YR_DEBUG_ALERT("the pipeline reads vertices but the mesh is null"); return; }
        if(m && po->vertexStride && m->vertexStride != po->vertexStride) {
            YR_DEBUG_ALERT("mesh vertex stride", m->vertexStride, "differs from the pipeline's", po->vertexStride);
            return;
        }
        if(po->instanceStride && !inst) { YR_DEBUG_ALERT("the pipeline reads instance data but the instance mesh is null"); return; }
        if(inst && !po->instanceStride) { YR_DEBUG_ALERT("instance mesh given but the pipeline has no instance stream — is this a mistake?"); return; }
        if(inst && (inst->indexSize || inst->vertexStride != po->instanceStride)) {
            YR_DEBUG_ALERT("instance mesh must have no indices and the pipeline's instance stride", po->instanceStride);
            return;
        }

        // ---- 인자: 간접 용도 저장 버퍼, 4 바이트 정렬, 읽을 범위가 버퍼 안(값은 보지 않음) ----
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: args is not an indirect storage buffer"); return; }
        const bool indexed = m && m->indexSize;
        const uint32_t argSize = indexed ? uint32_t(sizeof(DrawIndexedIndirectArgs)) : uint32_t(sizeof(DrawIndirectArgs));
        if(stride == 0) stride = argSize;
        if(drawCount == 0) return;
        if(offset % 4 || stride % 4 || stride < argSize || offset > a->size || a->size - offset < uint64_t(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", a->size,
                "bytes (or not 4-byte aligned)");
            return;
        }
        BufferObject* cb = liveBuffer(count.get());
        if(!cb) return;
        if(!cb->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count is not an indirect storage buffer"); return; }
        if(countOffset % 4 || countOffset > cb->size || cb->size - countOffset < 4) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count offset", countOffset, "does not fit the buffer of", cb->size, "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: draw 와 같음 ----
        const RootSignatureEntry* r = po->root;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const ShaderSetLayout& want = r->sets[s];
            if(std::memcmp(w.set->layout.count, want.count, sizeof(want.count)) != 0 || w.set->layout.readonlyStorage != want.readonlyStorage
                || w.set->layout.storageTextureFormat != want.storageTextureFormat || w.set->layout.storageTextureAccess != want.storageTextureAccess || w.set->layout.storageArray != want.storageArray || w.set->layout.sampleType != want.sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            SetObject::Variant variant{};
            const SetObject::Variant* v = &variant;
            const HRESULT hr = w.set->current(&variant);
            if(FAILED(hr)) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<long>(hr));
                return;
            }
            RenderPassObject::BoundSet& b = p->bound[s];
            const RootSignatureEntry::SetParams& rp = r->params[s];
            const bool sameSet = b.set == w.set;
            if(!sameSet) {
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) {
                            own = p->colors[i] && (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        }
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
            }
            if(rp.table >= 0 && (!sameSet || b.tableBlock != v->range.block || b.tableStart != v->range.start)) {
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.table), ctx->cbvSrvGpu.gpu(v->range, 0));
                b.tableBlock = v->range.block;
                b.tableStart = v->range.start;
            }
            if(rp.samplerTable >= 0 && !sameSet) {
                DescriptorRing& ring = ctx->samplerRing;
                uint32_t start = 0;
                if(!p->samplerTables.find(w.set, &start)) {
                    const uint32_t n = static_cast<uint32_t>(w.set->samplers.size());
                    std::unique_lock<std::mutex> lock(ctx->samplerMutex, std::defer_lock);
                    if(ctx->pool) lock.lock();
                    if(!p->used) ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    while(!ring.allocate(n, p->serial, &start)) {
                        if(p->used || ring.spans.empty() || ring.spans.front().serial == p->serial || !ctx->gq.waitFor(ring.spans.front().serial)) {
                            YR_DEBUG_ALERT("sampler descriptor ring is full", p->used ? "during parallel recording" : "within one recording");
                            return;
                        }
                        ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    }
                    if(lock.owns_lock()) lock.unlock();
                    D3D12_CPU_DESCRIPTOR_HANDLE sources[D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT * SHADER_SET_COUNT]{};
                    UINT ones[std::size(sources)]{};
                    if(n > std::size(sources)) { YR_DEBUG_ALERT("too many samplers in a set:", n); return; }
                    for(uint32_t i = 0; i < n; ++i) {
                        sources[i] = ctx->samplerCpu.cpu(static_cast<const SamplerObject*>(w.set->samplers[i].get())->descriptor, 0);
                        ones[i] = 1;
                    }
                    const D3D12_CPU_DESCRIPTOR_HANDLE dst = ring.cpuAt(start);
                    const UINT dstCount = n;
                    ctx->device->CopyDescriptors(1, &dst, &dstCount, n, sources, ones, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    p->samplerTables.remember(w.set, start);
                }
                p->list->SetGraphicsRootDescriptorTable(static_cast<UINT>(rp.samplerTable), ring.gpuAt(start));
            }
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.offsetCount; ++i) {
                auto u = static_cast<BufferObject*>(i < nu ? w.set->dynamicUniformBuffers[i].get() : w.set->dynamicStorageBuffers[i - nu].get());
                BufferCopy& c = u->copies[u->fixed ? 0 : u->current];
                const D3D12_GPU_VIRTUAL_ADDRESS address = c.resource->GetGPUVirtualAddress() + w.offsets[i];
                if(!sameSet || b.dynamicCount <= i || b.dynamic[i] != address) {
                    if(i < nu) p->list->SetGraphicsRootConstantBufferView(static_cast<UINT>(rp.firstDynamic) + i, address);
                    else p->list->SetGraphicsRootShaderResourceView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    b.dynamic[i] = address;
                }
                p->markUsed(c.graphicsUse);
            }
            b.dynamicCount = w.offsetCount;
            b.set = w.set;
            p->markUsed(w.set->graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) p->markUsed(ao->graphicsUse);
            for(const BufferObject* u : w.set->updatable) p->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
        }

        // ---- 버퍼: draw 와 같음 + 인자 버퍼(갱신 가능이면 지금 사본) ----
        if(m) {
            BufferCopy* mc = &m->copies[m->fixed ? 0 : m->current];
            const D3D12_GPU_VIRTUAL_ADDRESS address = mc->resource->GetGPUVirtualAddress();
            if(address != p->boundVertex) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, m->vertexStride * m->vertexCapacity, m->vertexStride };
                p->list->IASetVertexBuffers(0, 1, &view);
                p->boundVertex = address;
            }
            if(indexed && address != p->boundIndex) {
                const D3D12_INDEX_BUFFER_VIEW view{ address + m->indexOffset, m->indexSize * m->indexCapacity,
                    m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
                p->list->IASetIndexBuffer(&view);
                p->boundIndex = address;
            }
            p->markUsed(m->graphicsUse);
            p->markUsed(mc->graphicsUse);
        }
        if(inst) {
            BufferCopy* ic = &inst->copies[inst->fixed ? 0 : inst->current];
            const D3D12_GPU_VIRTUAL_ADDRESS address = ic->resource->GetGPUVirtualAddress();
            if(address != p->boundInstance) {
                const D3D12_VERTEX_BUFFER_VIEW view{ address, inst->vertexStride * inst->vertexCapacity, inst->vertexStride };
                p->list->IASetVertexBuffers(1, 1, &view);
                p->boundInstance = address;
            }
            p->markUsed(inst->graphicsUse);
            p->markUsed(ic->graphicsUse);
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        p->markUsed(a->graphicsUse);
        p->markUsed(ac.graphicsUse);
        // 명령 서명: 간격이 구조체 크기면 기본 셋, 아니면 (꼴, 간격) 서명(처음 쓸 때 만듦). 하나씩이면 간격이 뜻이 없어 늘 기본
        ID3D12CommandSignature* signature = ctx->indirectSignatures[indexed ? 1 : 0];
        if(!ctx->indirectFallback && drawCount > 1 && stride != argSize) {
            const uint32_t kind = indexed ? 1 : 0;
            std::unique_lock<std::mutex> lock(ctx->signatureMutex, std::defer_lock);
            if(ctx->pool) lock.lock();
            signature = nullptr;
            for(const D3D12Context::StrideSignature& e : ctx->strideSignatures) {
                if(e.kind == kind && e.stride == stride) signature = e.signature;
            }
            if(!signature) {
                D3D12_INDIRECT_ARGUMENT_DESC arg{};
                arg.Type = indexed ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED : D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
                D3D12_COMMAND_SIGNATURE_DESC desc{};
                desc.ByteStride = stride;
                desc.NumArgumentDescs = 1;
                desc.pArgumentDescs = &arg;
                const HRESULT hr = ctx->device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature));
                if(FAILED(hr)) {
                    LOGWITH("Failed to create an indirect command signature for stride", stride, static_cast<long>(hr));
                    return;
                }
                ctx->strideSignatures.pushBack({ kind, stride, signature });
            }
        }
        BufferCopy& cc = cb->copies[cb->fixed ? 0 : cb->current];
        p->markUsed(cb->graphicsUse);
        p->markUsed(cc.graphicsUse);
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); cap.indirect(count, countOffset, 4); if(!cap.drawn()) return;)
        if(!ctx->indirectFallback) p->list->ExecuteIndirect(signature, maxDrawCount, ac.resource, offset, cc.resource, countOffset);
        else {   // 하나씩(시험 폴백)
            for(uint32_t i = 0; i < drawCount; ++i) p->list->ExecuteIndirect(signature, 1, ac.resource, offset + uint64_t(stride) * i, nullptr, 0);
        }
    }

#if YR_GPU_PROFILE
    // GPU 측정 구간(spec-29 GT ②a): 기록 중인 명령 목록에 시각 질의
    void RenderPass::beginGpuScope(const char* name) {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->list) rp->profile.begin(rp->list, name);
    }
    void RenderPass::endGpuScope() {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->list) rp->profile.end(rp->list);
    }
#endif

    void RenderPass::record(const DrawItem& item) {
        auto p = static_cast<RenderPassObject*>(get());
        if(!p || !p->list) { YR_DEBUG_ALERT("RenderPass::record outside recording"); return; }
        if(item.hook) {
            item.hook(*this, item.hookUser);
            return;
        }
        if(!item.pipeline) { YR_DEBUG_ALERT("DrawItem without a pipeline — is this a mistake?"); return; }
        // 동적 칸 번호는 주어진 세트들의 것을 세트 번호 순으로 이어 붙인 것. 개수가 맞지 않으면 알리고 이 요소를 건너뜀
        uint32_t need = 0;
        for(const ShaderResourceSet* set : item.sets) {
            if(!set) continue;
            auto s = static_cast<const SetObject*>(set->get());
            if(!s || !s->isCurrent()) {
                detail::logStaleHandle(s, "ShaderResourceSet");
                YR_DEBUG_ALERT("DrawItem has an empty or stale set");
                return;
            }
            need += static_cast<uint32_t>(s->dynamicUniformBuffers.size() + s->dynamicStorageBuffers.size());
        }
        if(need != item.dynamicIndexCount || (need && !item.dynamicIndices)) {
            YR_DEBUG_ALERT("DrawItem needs", need, "dynamic indices, got", item.dynamicIndexCount);
            return;
        }
        bindPipeline(*item.pipeline);
        if(!p->pipeline) return;   // bindPipeline 이 알림
        uint32_t used = 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!item.sets[s]) continue;
            auto so = static_cast<const SetObject*>(item.sets[s]->get());
            const uint32_t n = static_cast<uint32_t>(so->dynamicUniformBuffers.size() + so->dynamicStorageBuffers.size());
            bindSet(s, *item.sets[s], n ? item.dynamicIndices + used : nullptr, n);
            used += n;
        }
        if(item.push) push(item.push, item.pushSize, 0);
        draw(item.mesh, item.first, item.count, item.instances, item.firstInstance, item.instanceCount);
    }

    // =====================================================================
    // 복사·읽기 (spec-04n G8a)
    // =====================================================================
    //
    // 받는 쪽(CopyTarget)
    //   BUFFER : DEFAULT 힙 버퍼, 노드 사이 COMMON. 텍셀 원본은 배치 발자국(GetCopyableFootprints — 행 피치 256 정렬)대로 담고, 읽기가
    //            행 패딩을 풉니다. D24S8 의 깊이 면(평면 0)은 32비트 칸의 아래 24비트, D32F 는 float 그대로입니다.
    //   TEXTURE: 원본과 같은 포맷 계열의 DEFAULT 힙 텍스처(깊이는 TYPELESS + 깊이 허용, SRV 는 R32_FLOAT·R24_UNORM_X8). 복사 사이 늘 셰이더 읽기.
    //   AUTO   : 색·깊이 모두 버퍼로 직접 복사되므로 늘 BUFFER 입니다.
    // 복사 기록(TransferRecording): 복사마다 앞 전이(원본 → COPY_SOURCE, 받는 쪽 → COPY_DEST)와 뒤 전이(원래 상태로)를 칩니다. 패스 타깃의
    //   상태 추적(TextureObject::state)은 바뀌지 않고, 저장 리소스는 노드 사이 COMMON 규칙(컴퓨트 노드 절)을 지킵니다. 업로드 힙 버퍼(갱신
    //   가능 저장 버퍼)는 GENERIC_READ 고정이라 전이하지 않습니다. D3D12 의 전이는 Vulkan 의 레이아웃 전이와 실행·메모리 의존을 함께 맡습니다.
    // 읽기: 요청 때 원본 → READBACK 힙 버퍼(늘 COPY_DEST, Vulkan 의 HOST_CACHED 중간 버퍼 자리) 복사를 그래픽스 큐에 바로 냅니다.
    //   쌓인 노드(직렬 노드 기록 중이면 앞의 병렬 노드)를 먼저 낸 뒤 냅니다. 직렬 노드가 기록 중이면 번호를 그 노드의 것으로 씁니다(신호는
    //   그 노드의 묶음이 겖). 그 번호가 끝나면 펌프가 콜백.

    namespace {
        struct CopyTargetObject : D3D12Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            enum class Source : uint32_t { COLOR, DEPTH, TEXTURE, BUFFER };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;
            uint32_t width = 0, height = 0;
            uint32_t mip = 0;                                   // 저장 텍스처 원본의 밉(createCopyTarget, spec-04r G10b)
            uint64_t size = 0;                                  // BUFFER 의 바이트 수(텍셀 원본은 발자국 전체)
            DXGI_FORMAT sourceFormat = DXGI_FORMAT_UNKNOWN;     // 텍셀 원본 리소스의 포맷(발자국·텍스처 포맷 계열)
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};     // BUFFER + 텍셀 원본: 버퍼 안의 배치
            D3D12MA::Allocation* alloc{};
            ID3D12Resource* buffer{};                           // alloc 의 것
            Texture texture;

            ~CopyTargetObject() override { releaseGpu(); }
            void releaseGpu() override {
                release(alloc);
                buffer = nullptr;
            }

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 처음부터 셰이더 읽기 상태이고, 만든 텍스처 객체를 *made 로 돌려줍니다
            /// (핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            HRESULT allocate(TextureObject** made) {
                if(kind == CopyTargetKind::BUFFER) {
                    if(source != Source::BUFFER) {
                        D3D12_RESOURCE_DESC rd{};
                        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                        rd.Width = width;
                        rd.Height = height;
                        rd.DepthOrArraySize = 1;
                        rd.MipLevels = 1;
                        rd.Format = sourceFormat;
                        rd.SampleDesc.Count = 1;
                        UINT rows = 0;
                        UINT64 rowSize = 0, total = 0;
                        ctx->device->GetCopyableFootprints(&rd, 0, 1, 0, &footprint, &rows, &rowSize, &total);
                        size = total;
                    }
                    HRESULT hr = createD3D12Buffer(size, false, &alloc, nullptr);
                    if(SUCCEEDED(hr)) buffer = alloc->GetResource();
                    return hr;
                }
                const bool depth = isDepthFormat(format);
                DXGI_FORMAT resourceFormat = toDxgiFormat(format), srvFormat = resourceFormat;
                if(depth) {
                    resourceFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32_TYPELESS;
                    srvFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT;
                }
                D3D12_RESOURCE_DESC rd{};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                rd.Width = width;
                rd.Height = height;
                rd.DepthOrArraySize = 1;
                rd.MipLevels = 1;
                rd.Format = resourceFormat;
                rd.SampleDesc.Count = 1;
                rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                rd.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_NONE;
                D3D12MA::ALLOCATION_DESC ad{};
                ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
                auto t = makeUnique<TextureObject>();
                t->format = toDxgiFormat(format);
                t->engineFormat = format;
                t->state = SHADER_READ;
                t->width = width;
                t->height = height;
                HRESULT hr = ctx->memory->CreateResource(&ad, &rd, SHADER_READ, nullptr, &t->alloc, IID_NULL, nullptr);
                if(SUCCEEDED(hr)) {
                    t->resource = t->alloc->GetResource();
                    hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
                }
                if(FAILED(hr)) return hr;   // t 의 소멸자가 놓음
                D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
                vd.Format = srvFormat;
                vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                vd.Texture2D.MipLevels = 1;
                ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return E_OUTOFMEMORY;
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *made = t.release();
                return S_OK;
            }
        };

        /// 빈 핸들·옛 디바이스의 핸들이면 nullptr.
        CopyTargetObject* liveCopyTarget(detail::GfxObject* o) {
            auto c = static_cast<CopyTargetObject*>(o);
            return c && c->isCurrent() ? c : nullptr;
        }

        /// 텍스처 원본의 w × h 를 버퍼로 옮길 때의 발자국(행 피치 256 정렬). *rowBytes 는 꽉 찬 행 바이트.
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprintOf(DXGI_FORMAT format, uint32_t w, uint32_t h, uint64_t* total) {
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = w;
            rd.Height = h;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.Format = format;
            rd.SampleDesc.Count = 1;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            UINT rows = 0;
            UINT64 rowSize = 0;
            ctx->device->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &rowSize, total);
            return fp;
        }

        /// 복사를 기록하는 동안의 상태. 복사 노드·패스 노드의 일회성 복사·읽기가 함께 씁니다. 검사에 걸리면 알리고 false(기록 안 함).
        struct TransferRecording {
            ID3D12GraphicsCommandList* list{};
            uint64_t serial = 0;
            Array<uint64_t*>* used = nullptr;   // 병렬 패스 노드의 기록이면 모았다가 waitRecording 이 찍음

            void markUsed(uint64_t& use) {
                if(used) used->pushBack(&use);
                else use = serial;
            }

            /// 이미지 src(서브리소스 0)의 (x, y) 부터 w × h 를 버퍼(발자국 fp) 또는 받는 텍스처로 옮깁니다. *state 는 원본의 지금 상태이고
            /// 복사 뒤 그대로 되돌립니다. dstBufferCommon 이면 받는 버퍼를 COMMON ↔ COPY_DEST 로 전이합니다(READBACK 힙은 늘 COPY_DEST).
            /// 원본 서브리소스·z 조각은 subresource·z(저장 텍스처 원본의 (층, 밉)·3D 조각, spec-04r G10b — 그 밖은 0).
            void copyImage(ID3D12Resource* src, D3D12_RESOURCE_STATES state, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                ID3D12Resource* dstBuffer, bool dstBufferCommon, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* fp, TextureObject* dstTexture,
                UINT subresource = 0, uint32_t z = 0) {
                D3D12_RESOURCE_BARRIER barriers[2]{};
                UINT n = 0;
                if(state != D3D12_RESOURCE_STATE_COPY_SOURCE) barriers[n++] = layoutTransitionBarrier(src, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                if(dstTexture) barriers[n++] = layoutTransitionBarrier(dstTexture->resource, SHADER_READ, D3D12_RESOURCE_STATE_COPY_DEST);
                else if(dstBufferCommon) barriers[n++] = layoutTransitionBarrier(dstBuffer, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                if(n) list->ResourceBarrier(n, barriers);

                D3D12_TEXTURE_COPY_LOCATION from{};
                from.pResource = src;
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                from.SubresourceIndex = subresource;
                const D3D12_BOX box{ x, y, z, x + w, y + h, z + 1 };
                D3D12_TEXTURE_COPY_LOCATION to{};
                if(dstTexture) {
                    to.pResource = dstTexture->resource;
                    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    to.SubresourceIndex = 0;
                }
                else {
                    to.pResource = dstBuffer;
                    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    to.PlacedFootprint = *fp;
                }
                list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);

                n = 0;
                if(state != D3D12_RESOURCE_STATE_COPY_SOURCE) barriers[n++] = layoutTransitionBarrier(src, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
                if(dstTexture) barriers[n++] = layoutTransitionBarrier(dstTexture->resource, D3D12_RESOURCE_STATE_COPY_DEST, SHADER_READ);
                else if(dstBufferCommon) barriers[n++] = layoutTransitionBarrier(dstBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
                if(n) list->ResourceBarrier(n, barriers);
            }

            /// 버퍼 [offset, offset + size) → dst 의 0 부터. srcCommon 이면 원본을 COMMON ↔ COPY_SOURCE 로(업로드 힙은 GENERIC_READ 그대로),
            /// dstCommon 이면 받는 쪽을 COMMON ↔ COPY_DEST 로 전이합니다.
            void copyBuffer(ID3D12Resource* src, bool srcCommon, uint64_t offset, ID3D12Resource* dst, bool dstCommon, uint64_t size) {
                D3D12_RESOURCE_BARRIER barriers[2]{};
                UINT n = 0;
                if(srcCommon) barriers[n++] = layoutTransitionBarrier(src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
                if(dstCommon) barriers[n++] = layoutTransitionBarrier(dst, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                if(n) list->ResourceBarrier(n, barriers);
                list->CopyBufferRegion(dst, 0, src, offset, size);
                n = 0;
                if(srcCommon) barriers[n++] = layoutTransitionBarrier(src, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
                if(dstCommon) barriers[n++] = layoutTransitionBarrier(dst, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
                if(n) list->ResourceBarrier(n, barriers);
            }

            /// 받는 쪽으로의 텍셀 복사 하나. 받는 쪽의 출처·포맷·크기가 맞는지는 부르는 쪽이 봤습니다.
            void copyImageToTarget(ID3D12Resource* src, D3D12_RESOURCE_STATES state, uint32_t x, uint32_t y, CopyTargetObject* c,
                UINT subresource = 0, uint32_t z = 0) {
                auto t = static_cast<TextureObject*>(c->texture.get());
                copyImage(src, state, x, y, c->width, c->height, c->buffer, true, &c->footprint, t, subresource, z);
                markUsed(c->graphicsUse);
                if(t) markUsed(t->graphicsUse);
            }

            /// 패스 색 타깃 i → 받는 쪽.
            bool copyColor(RenderPassObject* rp, uint32_t i, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !rp->isCurrent()) { YR_DEBUG_ALERT("copyColor: empty or stale RenderPass handle"); return false; }
                if(i >= rp->colorCount || !rp->colors[i]) { YR_DEBUG_ALERT("copyColor: the pass has no off-screen color target", i); return false; }
                if(!rp->options.color[i].copySource) { YR_DEBUG_ALERT("copyColor: color target", i, "was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyColor: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::COLOR || c->format != rp->options.color[i].format) {
                    YR_DEBUG_ALERT("copyColor: the CopyTarget was not made for a color target of this format"); return false;
                }
                const uint32_t tw = rp->options.width, th = rp->options.height;
                if(x > tw || c->width > tw - x || y > th || c->height > th - y) {
                    YR_DEBUG_ALERT("copyColor: rectangle", x, y, c->width, c->height, "exceeds the target", tw, th); return false;
                }
                auto t = static_cast<TextureObject*>(rp->colors[i].get());
                copyImageToTarget(t->resource, t->state, x, y, c);
                markUsed(t->graphicsUse);
                markUsed(rp->graphicsUse);
                return true;
            }

            /// 패스 깊이 타깃 → 받는 쪽(깊이 면, 서브리소스 0).
            bool copyDepth(RenderPassObject* rp, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !rp->isCurrent()) { YR_DEBUG_ALERT("copyDepth: empty or stale RenderPass handle"); return false; }
                if(!rp->depth) { YR_DEBUG_ALERT("copyDepth: the pass has no depth target"); return false; }
                if(!rp->options.depth.copySource) { YR_DEBUG_ALERT("copyDepth: the depth target was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyDepth: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::DEPTH || c->format != rp->options.depth.format) {
                    YR_DEBUG_ALERT("copyDepth: the CopyTarget was not made for a depth target of this format"); return false;
                }
                const uint32_t tw = rp->options.width, th = rp->options.height;
                if(x > tw || c->width > tw - x || y > th || c->height > th - y) {
                    YR_DEBUG_ALERT("copyDepth: rectangle", x, y, c->width, c->height, "exceeds the target", tw, th); return false;
                }
                auto t = static_cast<TextureObject*>(rp->depth.get());
                copyImageToTarget(t->resource, t->state, x, y, c);
                markUsed(t->graphicsUse);
                markUsed(rp->graphicsUse);
                return true;
            }
        };

        // ---- 읽기 요청 하나(Graphics::readback 세 갈래가 함께 씀) ----
        struct ReadbackRequest {
            D3D12Context::ReadbackStaging staging;
            ID3D12CommandAllocator* allocator{};
            TransferRecording rec;

            /// need 바이트가 드는 중간 버퍼를 고르고(없으면 만듦) 그래픽스 큐 명령 목록을 엽니다. 실패하면 아무것도 남기지 않습니다.
            HRESULT open(uint64_t need) {
                Array<D3D12Context::ReadbackStaging>& pool = ctx->freeStaging;
                size_t best = pool.size();
                for(size_t i = 0; i < pool.size(); ++i) {
                    if(pool[i].capacity >= need && (best == pool.size() || pool[i].capacity < pool[best].capacity)) best = i;
                }
                HRESULT hr = S_OK;
                if(best < pool.size()) {
                    staging = pool[best];
                    pool.erase(pool.begin() + static_cast<ptrdiff_t>(best));
                }
                else {
                    D3D12_RESOURCE_DESC rd{};
                    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                    rd.Width = alignUp(yr::max<uint64_t>(need, 4), 4096);
                    rd.Height = 1;
                    rd.DepthOrArraySize = 1;
                    rd.MipLevels = 1;
                    rd.Format = DXGI_FORMAT_UNKNOWN;
                    rd.SampleDesc.Count = 1;
                    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                    D3D12MA::ALLOCATION_DESC ad{};
                    ad.HeapType = D3D12_HEAP_TYPE_READBACK;
                    hr = ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, &staging.alloc, IID_NULL, nullptr);
                    if(FAILED(hr)) return hr;
                    staging.resource = staging.alloc->GetResource();
                    staging.capacity = rd.Width;
                    void* p = nullptr;
                    hr = staging.resource->Map(0, nullptr, &p);   // READBACK 힙은 계속 매핑해 두고 펜스 뒤에 읽음
                    if(FAILED(hr)) {
                        release(staging.alloc);
                        return hr;
                    }
                    staging.mapped = static_cast<uint8_t*>(p);
                }
                QueueTimeline& g = ctx->gq;
                if(!g.freeAllocators.empty()) {
                    allocator = g.freeAllocators.back();
                    g.freeAllocators.popBack();
                    hr = allocator->Reset();
                }
                else {
                    hr = ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
                }
                if(SUCCEEDED(hr)) {
                    if(ctx->readbackList) hr = ctx->readbackList->Reset(allocator, nullptr);
                    else hr = ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&ctx->readbackList));
                }
                if(FAILED(hr)) {
                    if(allocator) g.freeAllocators.pushBack(allocator);
                    allocator = nullptr;
                    ctx->freeStaging.pushBack(staging);
                    return hr;
                }
                // 번호: 기록 중인 직렬 노드면 그 번호, 아니면 다음에 걸 신호(쌓인 노드를 먼저 내므로 reserved + 1)
                rec.list = ctx->readbackList;
                rec.serial = ctx->recording ? ctx->recordingSerial : g.reserved + 1;
                return S_OK;
            }

            /// 닫아 냅니다. 성공하면 기다리는 읽기로 쌓고 표를 돌려줍니다. 실패하면 되돌리고 실패 콜백을 예약합니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, bool depth24, uint32_t rowPitch) {
                HRESULT hr = ctx->readbackList->Close();
                uint64_t serial = 0;
                if(SUCCEEDED(hr)) {
                    submitPending();   // 먼저 돈 노드를 먼저 냄 — 직렬 노드 기록 중이면 앞의 병렬 노드까지(그 노드는 아직 쌓이지 않음), 그래프 실행 밖이면 쌓인 것이 없음
                    ID3D12CommandList* lists[] = { ctx->readbackList };
                    ctx->gq.queue->ExecuteCommandLists(1, lists);
                    serial = ctx->recording ? ctx->recordingSerial : signal();   // 기록 중이면 그 노드의 묶음 신호가 끝냄
                }
                if(FAILED(hr)) {
                    ctx->gq.freeAllocators.pushBack(allocator);   // 실행하지 않았으니 바로 다시 씀
                    ctx->freeStaging.pushBack(staging);
                    detail::setGfxResult(toResult(hr), hr);
                    return detail::failReadback(callback, user, toResult(hr));
                }
                D3D12Context::PendingReadback p;
                p.ticket = detail::issueReadbackTicket();
                p.callback = callback;
                p.user = user;
                p.serial = serial;
                p.staging = staging;
                p.allocator = allocator;
                p.depth24 = depth24;
                p.rowPitch = rowPitch;
                p.meta = meta;
                ctx->readbacks.pushBack(p);
                drainDebugMessages();
                detail::setGfxResult(GfxResult::OK);
                return { p.ticket };
            }
        };
    }

#if YR_GPU_CAPTURE
    // ---- 프레임 캡처의 내용(spec-65 FC3) ----
    // 노드의 명령 목록을 낸 바로 뒤에 복사만 든 명령 목록 하나를 따로 냅니다(노드 경계라 암묵 승격이 풀려 리소스마다 정해진 상태). 내용을 담는
    // 동안은 모든 노드가 직렬이라 tick 에서만 부릅니다. 원본의 상태는 되돌립니다.

    namespace {
        struct ContentCopier {
            ReadbackRequest q;
            bool opened = false;
            Array<D3D12Context::PendingReadback> items;   // 건 읽기(finish 가 번호를 찍어 ctx->readbacks 로)

            static void failed(void* user, GfxResult result) {
                ReadbackResult r;
                r.result = result;
                detail::gpuCaptureArrived(r, user);
            }

            /// 자리를 잡고 need 바이트를 받을 버퍼를 만듭니다. 담을 것이 없으면(까닭만·상한) nullptr.
            ID3D12Resource* add(GpuCaptureToken at, const GpuCaptureContent& c, uint64_t need, uint32_t rowBytes, uint32_t rowPitch, bool depth24) {
                const uint32_t id = detail::gpuCaptureContentAdd(at, c);
                if(!id) return nullptr;
                D3D12Context::PendingReadback p;
                p.callback = detail::gpuCaptureArrived;
                p.user = reinterpret_cast<void*>(uintptr_t(id));
                HRESULT hr = opened ? S_OK : q.open(4);
                opened = opened || SUCCEEDED(hr);
                if(SUCCEEDED(hr)) {
                    D3D12_RESOURCE_DESC rd{};
                    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                    rd.Width = alignUp(yr::max<uint64_t>(need, 4), 4096);
                    rd.Height = 1;
                    rd.DepthOrArraySize = 1;
                    rd.MipLevels = 1;
                    rd.Format = DXGI_FORMAT_UNKNOWN;
                    rd.SampleDesc.Count = 1;
                    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                    D3D12MA::ALLOCATION_DESC ad{};
                    ad.HeapType = D3D12_HEAP_TYPE_READBACK;
                    hr = ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, &p.staging.alloc, IID_NULL, nullptr);
                    void* mapped = nullptr;
                    if(SUCCEEDED(hr)) {
                        p.staging.resource = p.staging.alloc->GetResource();
                        p.staging.capacity = rd.Width;
                        hr = p.staging.resource->Map(0, nullptr, &mapped);
                        if(FAILED(hr)) release(p.staging.alloc);
                    }
                    p.staging.mapped = static_cast<uint8_t*>(mapped);
                }
                if(FAILED(hr)) {
                    failed(p.user, toResult(hr));
                    return nullptr;
                }
                p.depth24 = depth24;
                p.rowPitch = rowPitch;
                p.meta.width = c.width;
                p.meta.height = c.height;
                p.meta.rowBytes = rowBytes;
                p.meta.size = static_cast<size_t>(c.size);
                items.pushBack(p);
                return p.staging.resource;
            }

            /// 텍스처의 밉·층(3D 는 z 조각) 하나.
            void image(GpuCaptureToken at, GpuCaptureContent c, TextureObject* t, uint32_t mip, uint32_t layer) {
                const bool depth = isDepthFormat(t->engineFormat);
                c.mip = mip;
                c.layer = layer;
                c.width = yr::max(t->width >> mip, 1u);
                c.height = yr::max(t->height >> mip, 1u);
                c.format = detail::gpuCaptureFormatName(depth ? TextureFormat::D32_FLOAT : t->engineFormat);
                if(!c.missing) {
                    if(isCompressedFormat(t->engineFormat)) c.missing = "a compressed format";
                    else if(t->stencilOnly) c.missing = "a stencil view";
                    else if(t->keptSamples) c.missing = "a multisampled image";
                }
                const uint32_t rowBytes = c.missing ? 0 : c.width * formatBytes(t->engineFormat);
                c.size = uint64_t(rowBytes) * c.height;
                uint64_t need = 0;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
                if(!c.missing) fp = footprintOf(t->resource->GetDesc().Format, c.width, c.height, &need);
                ID3D12Resource* dst = add(at, c, need, rowBytes, fp.Footprint.RowPitch, t->engineFormat == TextureFormat::D24_UNORM_S8_UINT);
                if(!dst) return;
                q.rec.copyImage(t->resource, t->state, 0, 0, c.width, c.height, dst, false, &fp, nullptr,
                    t->volume ? mip : mip + layer * t->mipLevels, t->volume ? layer : 0);
                q.rec.markUsed(t->graphicsUse);
            }

            void buffer(GpuCaptureToken at, GpuCaptureContent c, BufferObject* b, uint64_t offset, uint64_t size) {
                c.offset = offset;
                c.size = size;
                ID3D12Resource* dst = size ? add(at, c, size, 0, 0, false) : nullptr;
                if(!dst) return;
                BufferCopy& src = b->copies[b->fixed ? 0 : b->current];
                q.rec.copyBuffer(src.resource, b->fixed, offset, dst, false, size);
                q.rec.markUsed(b->graphicsUse);
                q.rec.markUsed(src.graphicsUse);
            }

            /// 노드가 쓴 고른 자원과 간접 인자(gpuCaptureTouched)를 뜨고 비웁니다.
            void touched() {
                Array<detail::GpuCaptureTouch> list;
                list.swap(detail::gpuCaptureTouched());
                for(const detail::GpuCaptureTouch& q : list) {
                    GpuCaptureResource d;
                    GpuCaptureContent c;
                    c.resource = &d;
                    if(q.texture) {
                        auto t = static_cast<TextureObject*>(q.texture.get());
                        detail::gpuCaptureDescribe(q.texture, &d);
                        c.kind = GpuCaptureContentKind::TEXTURE;
                        if(!t->isCurrent()) c.missing = "the device was lost";
                        for(uint32_t m = 0; m < t->mipLevels; ++m) {
                            const uint32_t n = t->volume ? yr::max(t->depth >> m, 1u) : t->layers;
                            for(uint32_t l = 0; l < n; ++l) image(q.at, c, t, m, l);
                        }
                        continue;
                    }
                    if(q.mesh) detail::gpuCaptureDescribe(q.mesh, &d);
                    else detail::gpuCaptureDescribe(q.buffer, &d);
                    auto b = static_cast<BufferObject*>(q.mesh ? q.mesh.get() : q.buffer.get());
                    if(!b->isCurrent()) c.missing = "the device was lost";
                    if(q.mesh) {
                        c.kind = GpuCaptureContentKind::VERTICES;
                        buffer(q.at, c, b, 0, uint64_t(b->vertexStride) * b->vertexCapacity);
                        c.kind = GpuCaptureContentKind::INDICES;
                        c.format = b->indexSize == 2 ? "R16_UINT" : "R32_UINT";
                        buffer(q.at, c, b, b->indexOffset, uint64_t(b->indexSize) * b->indexCapacity);
                    }
                    else {
                        c.kind = q.indirect ? GpuCaptureContentKind::INDIRECT : GpuCaptureContentKind::BUFFER;
                        buffer(q.at, c, b, q.offset, q.indirect ? q.size : b->size);
                    }
                }
            }

            /// 패스 노드의 타깃. missing 이 이미 있으면(화면) 까닭만.
            void targets(void* node, RenderPassObject* rp) {
                const RenderPassCreationOptions& o = rp->options;
                for(uint32_t i = 0; i <= rp->colorCount; ++i) {
                    const bool isDepth = i == rp->colorCount;
                    if((isDepth ? o.depth.format : o.color[i].format) == TextureFormat::NONE) continue;
                    const Texture& h = isDepth ? rp->depth : rp->colors[i];
                    GpuCaptureResource d;
                    GpuCaptureContent c;
                    c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                    c.slot = isDepth ? 0 : i;
                    if((isDepth ? o.depth.store : o.color[i].store) == StoreOp::DISCARD) c.missing = "discarded at the end of the pass";
                    if(!h) {
                        c.missing = isDepth ? "a multisampled depth without a result" : "the screen image";
                        detail::gpuCaptureContentAdd({ node, GPU_CAPTURE_NODE_LEVEL }, c);
                        continue;
                    }
                    detail::gpuCaptureDescribe(h, &d);
                    c.resource = &d;
                    auto t = static_cast<TextureObject*>(h.get());
                    const bool texture = rp->textureTarget[isDepth ? RenderPassObject::DEPTH_TARGET : i];
                    image({ node, GPU_CAPTURE_NODE_LEVEL }, c, t,
                        !texture ? 0 : isDepth ? o.depth.mip : o.color[i].mip, !texture ? 0 : isDepth ? o.depth.layer : o.color[i].layer);
                }
            }

            /// 사슬이 끝난 뒤 남은 첨부(표본 > 1 이면 결과).
            void chainTargets(void* node, ChainObject* chain) {
                const RenderPassChainCreationOptions& o = chain->options;
                for(uint32_t i = 0; i <= TargetLayout::MAX_COLOR_TARGETS; ++i) {
                    const bool isDepth = i == TargetLayout::MAX_COLOR_TARGETS;
                    if((isDepth ? chain->layout.depth : chain->layout.color[i]) == TextureFormat::NONE) continue;
                    const Texture& h = isDepth ? chain->depth : chain->results[i] ? chain->results[i] : chain->colors[i];
                    GpuCaptureResource d;
                    detail::gpuCaptureDescribe(h, &d);
                    GpuCaptureContent c;
                    c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                    c.slot = isDepth ? 0 : i;
                    c.resource = &d;
                    const bool kept = isDepth ? o.depth.store == StoreOp::STORE || o.depth.sampledAfter
                        : chain->results[i] || o.color[i].store == StoreOp::STORE || o.color[i].sampledAfter;
                    if(!kept || (chain->layout.samples > 1 && (isDepth || !chain->results[i]))) c.missing = "discarded at the end of the chain";
                    auto t = static_cast<TextureObject*>(h.get());
                    image({ node, GPU_CAPTURE_NODE_LEVEL }, c, t, 0, 0);
                }
            }

            /// 모은 복사를 냅니다. 마지막에 한 번.
            void finish() {
                if(!opened) return;
                ctx->freeStaging.pushBack(q.staging);   // 여는 데만 쓴 것
                const HRESULT hr = ctx->readbackList->Close();
                if(FAILED(hr)) {
                    ctx->gq.freeAllocators.pushBack(q.allocator);
                    for(D3D12Context::PendingReadback& p : items) {
                        release(p.staging.alloc);
                        failed(p.user, toResult(hr));
                    }
                    return;
                }
                submitPending();
                ID3D12CommandList* lists[] = { ctx->readbackList };
                ctx->gq.queue->ExecuteCommandLists(1, lists);
                const uint64_t serial = ctx->recording ? ctx->recordingSerial : signal();   // 기록 중이면 그 노드의 묶음 신호가 끝냄
                for(size_t i = 0; i < items.size(); ++i) {
                    items[i].ticket = detail::issueReadbackTicket();
                    items[i].serial = serial;
                    if(i + 1 == items.size()) items[i].allocator = q.allocator;
                    ctx->readbacks.pushBack(items[i]);
                }
                if(items.empty()) ctx->gq.freeAllocators.pushBack(q.allocator);
            }
        };

        /// 노드를 낸 뒤. rp·chain 은 있는 쪽 하나(컴퓨트·복사 노드는 둘 다 없음).
        void captureNodeContents(void* node, RenderPassObject* rp, ChainObject* chain) {
            if(!ctx || !ctx->device || detail::deviceLostPending()) {
                detail::gpuCaptureTouched().clear();
                return;
            }
            ContentCopier c;
            if(rp) c.targets(node, rp);
            if(chain) c.chainTargets(node, chain);
            c.touched();
            c.finish();
        }

        void captureChainContents(ChainObject* chain) {
            void* const node = chain->captureNode;
            chain->captureNode = nullptr;
            if(node && chain->captureEpoch == detail::gpuCaptureEpoch()) captureNodeContents(node, nullptr, chain);
        }

        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]) {
            auto b = static_cast<const BufferObject*>(mesh.get());
            const uint32_t size[4] = { b->vertexCapacity, b->vertexStride, b->indexCapacity, b->indexSize };
            std::memcpy(out, size, sizeof(out));
        }

        /// GpuCapture::captureResource: 노드 밖에서.
        void captureReadNow() {
            if(ctx && ctx->device) collectRetired();
            captureNodeContents(nullptr, nullptr, nullptr);
        }
    }
#endif

    // ---- 받는 쪽 만들기 ----

    CopyTarget Graphics::createColorCopyTarget(const RenderPass& pass, uint32_t colorIndex, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("color", colorIndex).uintArg("width", width).uintArg("height", height);)
        if(!deviceReady()) return {};
        collectRetired();
        auto rp = static_cast<const RenderPassObject*>(pass.get());
        if(!rp || !rp->isCurrent() || colorIndex >= TargetLayout::MAX_COLOR_TARGETS || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorIndex >= rp->colorCount || !rp->colors[colorIndex] || !rp->options.color[colorIndex].copySource) {   // 화면 패스는 colors 가 빔
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        const TextureFormat format = rp->options.color[colorIndex].format;
        if(width == 0) width = rp->options.width;
        if(height == 0) height = rp->options.height;
        if(width > rp->options.width || height > rp->options.height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(kind == CopyTargetKind::TEXTURE && !supportsFormat(format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::COLOR;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 복사가 되므로 버퍼
        c->format = format;
        c->width = width;
        c->height = height;
        c->sourceFormat = static_cast<TextureObject*>(rp->colors[colorIndex].get())->resource->GetDesc().Format;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        CopyTarget created(adopt(std::move(c)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createDepthCopyTarget(const RenderPass& pass, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("width", width).uintArg("height", height);)
        if(!deviceReady()) return {};
        collectRetired();
        auto rp = static_cast<const RenderPassObject*>(pass.get());
        if(!rp || !rp->isCurrent() || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!rp->depth || !rp->options.depth.copySource) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        const TextureFormat format = rp->options.depth.format;
        if(width == 0) width = rp->options.width;
        if(height == 0) height = rp->options.height;
        if(width > rp->options.width || height > rp->options.height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(kind == CopyTargetKind::TEXTURE && !supportsFormat(format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::DEPTH;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 깊이 면도 버퍼로 직접 복사됨
        c->format = format;
        c->width = width;
        c->height = height;
        c->sourceFormat = static_cast<TextureObject*>(rp->depth.get())->resource->GetDesc().Format;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        CopyTarget created(adopt(std::move(c)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const Texture& texture, CopyTargetKind kind, uint32_t width, uint32_t height, uint32_t mip) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("texture", texture).uintArg("width", width).uintArg("height", height).uintArg("mip", mip);)
        if(!deviceReady()) return {};
        collectRetired();
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent() || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(!t->storage) {   // 저장 텍스처만(3D 는 z 조각 하나씩, spec-04r G10b)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }
        if(mip >= t->mipLevels) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        if(width == 0) width = mw;
        if(height == 0) height = mh;
        if(width > mw || height > mh) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::TEXTURE;
        c->mip = mip;
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 복사가 되므로 버퍼
        c->format = t->engineFormat;
        c->width = width;
        c->height = height;
        c->sourceFormat = t->format;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        CopyTarget created(adopt(std::move(c)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const StorageBuffer& buffer, uint64_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("buffer", buffer).uintArg("size", size);)
        if(!deviceReady()) return {};
        collectRetired();
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent() || size % 4 || size > b->size) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::BUFFER;
        c->kind = CopyTargetKind::BUFFER;
        c->size = size ? size : b->size;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        CopyTarget created(adopt(std::move(c)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void CopyTarget::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    CopyTargetKind CopyTarget::kind() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return CopyTargetKind::BUFFER; }
        return c->kind;
    }

    TextureFormat CopyTarget::format() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return TextureFormat::NONE; }
        return c->format;
    }

    uint32_t CopyTarget::width() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->width;
    }

    uint32_t CopyTarget::height() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->height;
    }

    uint64_t CopyTarget::size() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return c->source == CopyTargetObject::Source::BUFFER ? c->size : 0;
    }

    Texture CopyTarget::texture() const {
        auto c = static_cast<const CopyTargetObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty CopyTarget handle"); return {}; }
        return c->texture;
    }

    // ---- 읽기 ----

    ReadbackTicket Graphics::readback(const CopyTarget& target, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", target);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!c) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        const bool buffer = c->source == CopyTargetObject::Source::BUFFER;
        const bool depth = c->source == CopyTargetObject::Source::DEPTH;
        ReadbackResult meta;
        meta.format = buffer ? TextureFormat::NONE : depth ? TextureFormat::D32_FLOAT : c->format;
        meta.width = c->width;
        meta.height = c->height;
        meta.rowBytes = buffer ? 0 : c->width * formatBytes(meta.format);
        meta.size = buffer ? static_cast<size_t>(c->size) : size_t(meta.rowBytes) * c->height;

        // 텍셀 원본은 발자국(행 피치 256)대로: BUFFER 는 이미 그 배치, TEXTURE 는 같은 발자국으로 옮김
        uint64_t need = c->size;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = c->footprint;
        if(c->kind == CopyTargetKind::TEXTURE) fp = footprintOf(c->sourceFormat, c->width, c->height, &need);
        ReadbackRequest q;
        const HRESULT hr = q.open(need);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        if(c->kind == CopyTargetKind::BUFFER) {
            q.rec.copyBuffer(c->buffer, true, 0, q.staging.resource, false, c->size);
        }
        else {
            auto t = static_cast<TextureObject*>(c->texture.get());
            q.rec.copyImage(t->resource, SHADER_READ, 0, 0, c->width, c->height, q.staging.resource, false, &fp, nullptr);
            q.rec.markUsed(t->graphicsUse);
        }
        q.rec.markUsed(c->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, depth && c->format == TextureFormat::D24_UNORM_S8_UINT, buffer ? 0 : fp.Footprint.RowPitch);
    }

    ReadbackTicket Graphics::readback(const Texture& texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
        ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", texture).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(!t->storage || t->depth != 1) {   // 3D 는 직접 원본이 아님(TransferPass::copy 의 z 조각으로, spec-04r G10b)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return detail::failReadback(callback, user, GfxResult::UNSUPPORTED);
        }
        if(x >= t->width || y >= t->height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(width == 0) width = t->width - x;
        if(height == 0) height = t->height - y;
        if(width > t->width - x || height > t->height - y) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        ReadbackResult meta;
        meta.format = t->engineFormat;
        meta.width = width;
        meta.height = height;
        meta.rowBytes = width * formatBytes(t->engineFormat);
        meta.size = size_t(meta.rowBytes) * height;

        uint64_t need = 0;
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = footprintOf(t->format, width, height, &need);
        ReadbackRequest q;
        const HRESULT hr = q.open(need);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        q.rec.copyImage(t->resource, D3D12_RESOURCE_STATE_COMMON, x, y, width, height, q.staging.resource, false, &fp, nullptr);   // 저장 텍스처는 노드 사이 COMMON
        q.rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false, fp.Footprint.RowPitch);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", buffer).uintArg("offset", offset).uintArg("size", size);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        collectRetired();
        auto b = static_cast<BufferObject*>(buffer.get());
        if(!b || !b->isCurrent() || offset % 4 || size % 4 || offset >= b->size || size > b->size - offset) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(size == 0) size = b->size - offset;
        ReadbackResult meta;
        meta.size = static_cast<size_t>(size);

        ReadbackRequest q;
        const HRESULT hr = q.open(size);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        BufferCopy& src = b->copies[b->fixed ? 0 : b->current];   // 갱신 가능 버퍼는 지금 사본(업로드 힙, GENERIC_READ 그대로)
        q.rec.copyBuffer(src.resource, b->fixed, offset, q.staging.resource, false, size);
        q.rec.markUsed(src.graphicsUse);
        q.rec.markUsed(b->graphicsUse);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false, 0);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        if(ctx->device) collectRetired();
        // 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        Array<D3D12Context::PendingReadback> done;
        Array<D3D12Context::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            if(v[i].lost || (ctx->device && ctx->gq.isDone(v[i].serial))) {
                done.pushBack(v[i]);
                v.erase(v.begin() + static_cast<ptrdiff_t>(i));
            }
            else ++i;
        }
        const bool deviceLost = detail::deviceLostPending();   // 잃으면 펜스가 모두 끝난 것으로 보이지만 내용은 믿을 수 없음(spec-62)
        Array<uint8_t> packed;
        for(D3D12Context::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            if(p.lost || deviceLost) {
                res = ReadbackResult{};
                res.result = GfxResult::DEVICE_LOST;
            }
            else {
                const uint8_t* src = p.staging.mapped;
                const size_t texelBytes = p.depth24 ? 4 : (res.width ? res.rowBytes / res.width : 0);
                if(p.rowPitch && (p.rowPitch != res.width * texelBytes || p.depth24)) {   // 행 패딩을 풀고, D24 는 float 로
                    packed.resize(res.size);
                    for(uint32_t y = 0; y < res.height; ++y) {
                        const uint8_t* row = src + size_t(y) * p.rowPitch;
                        uint8_t* out = packed.data() + size_t(y) * res.rowBytes;
                        if(p.depth24) {
                            for(uint32_t x = 0; x < res.width; ++x) {
                                uint32_t bits;
                                std::memcpy(&bits, row + size_t(x) * 4, 4);
                                const float f = float(bits & 0xFFFFFFu) / 16777215.0f;
                                std::memcpy(out + size_t(x) * 4, &f, 4);
                            }
                        }
                        else std::memcpy(out, row, res.rowBytes);
                    }
                    src = packed.data();
                }
                res.data = src;
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(p.allocator) {
                if(ctx && ctx->device) ctx->gq.freeAllocators.pushBack(p.allocator);
                else p.allocator->Release();
            }
            if(p.staging.alloc) {
                if(ctx && ctx->device && ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack(p.staging);   // 링: 넷까지
                else release(p.staging.alloc);
            }
        }
    }

    // ---- 노드 제출(spec-04j G5c 조인 꼴, G5d) ----
    // 노드는 execute 때 제출 번호를 예약하고(gq.reserved), 기록을 마치면(병렬이면 풀에 던지면) pendingNodes 에 쌓습니다. 직렬 노드·화면
    // 노드·프레임 끝(flushGraphicsFrame)은 submitPending 으로 앞의 병렬 기록을 기다린 뒤 쌓인 것을 도는 순서대로 냅니다. 노드마다
    // ExecuteCommandLists 하고 묶음 끝에 신호 하나(끝 번호)라(사용자 2026-10-25), 노드 경계마다 쇠퇴가 일어나 저장 리소스가 노드 사이
    // COMMON 이라는 전제(컴퓨트 노드 절)가 섭니다. 제출 순서와 번호는 직렬로만 돌 때와 같습니다.

    namespace {
        void waitRecording() {
            if(!ctx || ctx->activeJobs.empty()) return;
            ctx->pool->wait();   // tick 도 남은 기록을 집어 함
            Array<PassData*> jobs;
            jobs.swap(ctx->activeJobs);   // 아래에서 패스를 놓다가 다시 불려도 할 일이 없게
            for(PassData* d : jobs) {
                // 번호는 도는 순서로 커지지만, 그사이 tick 의 직렬 노드가 더 큰 번호를 바로 찍었을 수 있어 큰 쪽을 남깁니다.
                for(uint64_t* g : d->used) *g = yr::max(*g, d->serial);
                d->used.clear();
                d->parallelJob = false;
                if(auto rp = static_cast<RenderPassObject*>(d->passRef.get())) {
                    rp->used = nullptr;
                    rp->parallelBusy = false;
                }
                d->passRef = RenderPass{};
                d->copies.clear();   // 받는 쪽 핸들은 tick 에서 놓음
            }
        }

        void submitPending() {
            if(!ctx) return;
            Array<D3D12Context::PendingNode>& nodes = ctx->pendingNodes;
            if(nodes.empty()) return;
            waitRecording();
            QueueTimeline& g = ctx->gq;
            // 닫지 못한 목록은 실행하지 않되 번호는 끝내, 찍은 예약 번호가 곧 끝난 것이 되게 함
            for(const D3D12Context::PendingNode& n : nodes) {
                if(SUCCEEDED(*n.closed)) {
                    ID3D12CommandList* lists[] = { n.list };
                    g.queue->ExecuteCommandLists(1, lists);
                }
                else {
                    LOGWITH("Node command list failed to close:", static_cast<long>(*n.closed));
                }
            }
            g.signalTo(nodes.back().serial);
            nodes.clear();
            g.onSubmitted();
            collectRetired();
        }
    }


    // ---- 패스 노드 ----

    void PassGraph::execute() {
        if(!ctx || !ctx->device) return;
        auto rp = static_cast<RenderPassObject*>(pass.get());
        if(rp && rp->chain && !rp->chainRun) {
            YR_DEBUG_ALERT("PassGraph holds a subpass pass of a render pass chain (use SubpassGraph)");
            return;
        }
        if(ctx->openChain && !(rp && rp->chain)) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절). 사슬의 내부 노드는 제외
            LOGWITH("a pass node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        if(!rp || !rp->isCurrent()) return;

        // 노드 상태(할당자·명령 목록). 디바이스를 다시 만들었으면 새로.
        auto d = data ? static_cast<PassData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new PassData;
            data = static_cast<NodeData*>(d);
        }
        if(d->parallelJob) waitRecording();   // 같은 프레임에 다시 돌면 앞 기록을 거둔 뒤에 일감을 다시 씀
        if(!d->valid()) {
            d->destroy();
            bool ok = true;
            for(Slot& s : d->slots) {
                ok = ok && SUCCEEDED(ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)));
            }
            ok = ok && SUCCEEDED(ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d->slots[0].allocator, nullptr, IID_PPV_ARGS(&d->list)));
            if(!ok) {
                LOGWITH("Failed to create per-frame objects of a pass node");
                d->destroy();
                return;
            }
            d->list->Close();   // 기록 상태로 만들어지므로 닫아 둠
            d->deviceGeneration = ctx->generation;
        }

        // 1. 이 슬롯의 앞선 제출이 끝나기를 기다리고(할당자를 다시 씀) 명령 목록을 열고 번호를 예약
        Slot& sl = d->slots[d->slot];
        if(d->lastSerial > ctx->gq.submitted) submitPending();   // 목록이 아직 쌓여 있으면 먼저 냄(내기 전에는 다시 열 수 없음)
        waitFence(sl.fenceValue);
        sl.allocator->Reset();
        d->list->Reset(sl.allocator, nullptr);
        const uint64_t serial = ++ctx->gq.reserved;
        sl.fenceValue = serial;
        d->lastSerial = serial;
        d->slot = (d->slot + 1) % SLOTS;
        d->cmd = d->list;
        d->serial = serial;
        d->closed = S_OK;

        // 2. 기록 일감. 같은 패스를 든 병렬 노드가 아직 기록 중이면(같은 타깃) 알리고 그것을 거둔 뒤 직렬로.
        d->recorder = recorder;
        d->passRef = pass;
#if YR_GPU_PROFILE
        d->profileName = rp->chainRun ? rp->profileChainName : debugName();
        d->profileKind = rp->chainRun ? GpuProfileKind::SUBPASS : GpuProfileKind::PASS;
#endif
        d->copies.swap(copyRequests);   // 일회성 복사는 이 실행이 소비(핸들은 거둘 때 tick 에서 놓음)
        copyRequests.clear();
        // 다른 패스와 함께 쓰는 리소스(타깃 공유)가 있으면 직렬: 상태 추적이 기록 순서를 따르므로(spec-04q G9b)
        bool parallel = isParallel() && ctx->pool && !rp->sharesImages();
        YR_CAPTURE(parallel = parallel && !detail::gpuCaptureContents();)   // 내용을 담는 동안은 직렬
        if(parallel && rp->parallelBusy) {
            LOGWITH("Two parallel pass nodes hold the same render pass; recording the second one serially");
            waitRecording();
            d->passRef = pass;   // waitRecording 이 놓았을 수 있음(같은 노드가 두 번 돈 경우)
            parallel = false;
        }

#if YR_GPU_CAPTURE
        // 사슬 서브패스로 돌면 SubpassGraph 가 연 자리(닫기가 빈 채로 돌리는 서브패스는 없음)
        d->captureNode = rp->chainRun ? ctx->captureSubpassNode : detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PASS, debugName(), parallel);
        void* const captureNode = d->captureNode;
        detail::gpuCaptureTargets(captureNode, pass, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif

        // 3. 기록 몸통: 시작 전이·패스 시작 → record → 패스 끝·sampledAfter 전이 → 닫기.
        //    병렬이면 작업 스레드(또는 기다리는 tick)가, 아니면 지금 tick 이 부릅니다. 쓰는 것은 d 와 그 패스(이 노드 것)뿐입니다.
        void (*body)(void*) = [](void* user) {
            auto d = static_cast<PassData*>(user);
            auto rp = static_cast<RenderPassObject*>(d->passRef.get());
#if YR_GPU_PROFILE
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            const uint32_t profileNode = gp && gp->open ? gp->open(d->cmd, d->profileKind, d->profileName) : GPU_PROFILE_NONE;
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, false);
            detail::gpuProfileLabelBegin(d->cmd, d->profileName, d->profileKind);   // 패스 표시(③b)
            rp->profile.start(profileNode);
#endif
            rp->open(d->cmd, d->serial);
            if(d->recorder) d->recorder->record(d->passRef);
            rp->close();
            YR_CAPTURE(rp->captureNode = nullptr;)
            // 일회성 복사(copyColorAfter·copyDepthAfter): 복사 노드와 같은 기록(복사마다 앞뒤 전이)
            if(!d->copies.empty()) {
                TransferRecording rec;
                rec.list = d->cmd;
                rec.serial = d->serial;
                rec.used = rp->used;
                for(const detail::PassCopyRequest& q : d->copies) {
                    CopyTargetObject* c = liveCopyTarget(q.target.get());
                    const bool isDepth = q.colorIndex == detail::PassCopyRequest::DEPTH;
                    YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, isDepth ? GpuCaptureOp::COPY_DEPTH : GpuCaptureOp::COPY_COLOR);
                               cap.resourceArg("pass", d->passRef); if(!isDepth) cap.uintArg("color", q.colorIndex);
                               cap.resourceArg("target", q.target).uintArg("x", q.x).uintArg("y", q.y);)
                    [[maybe_unused]] const bool copied = isDepth ? rec.copyDepth(rp, c, q.x, q.y) : rec.copyColor(rp, q.colorIndex, c, q.x, q.y);
                    YR_CAPTURE(if(copied) cap.sent();)
                }
            }
#if YR_GPU_PROFILE
            detail::gpuProfileLabelEnd(d->cmd);
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, true);
#endif
            d->closed = d->cmd->Close();
            d->cmd = nullptr;
            YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        };

        if(parallel) {
            // 작업 스레드로. 쓴 리소스는 목록에 모으고(rp->used), 제출은 뒤에 도는 노드나 프레임 끝이 함께 냄
            d->parallelJob = true;
            rp->used = &d->used;
            rp->parallelBusy = true;
            ctx->activeJobs.pushBack(d);
            ctx->pendingNodes.pushBack({ d->list, serial, &d->closed });
            {   // 작업 스레드는 샘플러 링을 거두지 못하므로 던지기 전에 끝난 칸을 거둬 둠
                std::lock_guard<std::mutex> lock(ctx->samplerMutex);
                ctx->samplerRing.reclaim([](uint64_t done) { return ctx->gq.isDone(done); });
            }
            ctx->pool->push(body, d);
            return;
        }

        // 직렬: tick 에서 기록하고(기록 중 업로드는 이 노드의 번호를 씀), 앞의 병렬 노드와 함께 바로 냄
        rp->used = nullptr;
        ctx->recording = true;
        ctx->recordingSerial = serial;
        body(d);
        ctx->recording = false;
        d->passRef = RenderPass{};
        d->copies.clear();
        ctx->pendingNodes.pushBack({ d->list, serial, &d->closed });
        submitPending();
        YR_CAPTURE(if(!rp->chainRun && detail::gpuCaptureWants(captureNode)) captureNodeContents(captureNode, rp, nullptr);)
        drainDebugMessages();
    }

    // =====================================================================
    // 컴퓨트 패스·노드 (spec-04j G5d)
    // =====================================================================
    //
    // 컴퓨트 노드는 패스 노드와 같은 그래픽스 큐에 같은 꼴(슬롯, 예약 번호, 묶음 제출)로 냅니다. 렌더 패스·타깃이 없습니다.
    // 저장 리소스 상태(사용자 2026-10-25): 쓰는 저장 버퍼·저장 텍스처는 노드 사이 늘 COMMON 입니다. 버퍼는 ExecuteCommandLists 가
    // 끝나면 어느 상태든 COMMON 으로 쇠퇴하고, 텍스처는 이 노드가 끝에서 명시로 되돌립니다. 그래서
    //   - 디스패치 직전: 묶을 세트들이 원하는 상태(쓰는 자리 UAV, 읽는 자리 NON_PIXEL_SHADER_RESOURCE — SetObject::storageUses)로
    //     이 노드 안에서 따라가는 지금 상태(states, 처음은 COMMON)에서 명시 전이합니다. 이 노드 안의 접근은 모두 이 전이를 거치므로
    //     암묵 승격이 섞이지 않습니다. 같은 리소스를 쓴 뒤 읽는 것은 이 전이가 넘깁니다.
    //   - 노드 끝: 옮긴 것을 모두 COMMON 으로. 쓰기를 뒤 노드에 넘기는 일도 이 전이와 노드 경계(ExecuteCommandLists)가 합니다.
    //   - 다른 노드(그래픽스 패스, 읽기만 하는 자리)는 COMMON 에서 암묵 승격으로 읽습니다.
    // 같은 상태 안 디스패치 사이(쓰기 뒤 쓰기·읽기 — UAV 그대로)는 콜백이 memoryBarrier(UAV 배리어)로 직접 칩니다(yr_gfx_pass.h).

    namespace {
        /// 컴퓨트 노드의 백엔드 상태: 패스 노드와 같은 할당자·명령 목록에 기록 상태를 더합니다. ComputePass 의 state 가 이것을 가리킵니다.
        /// 기록 중 여부·명령 목록·예약 번호는 기반(PassData)의 cmd·serial 을 씁니다.
        struct ComputeData : PassData {
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            ComputeRecorder* computeRecorder = nullptr;
            const ComputePipelineObject* pipeline = nullptr;
            const RootSignatureEntry* root = nullptr;                // 명령 목록에 묶인 루트 서명
            RenderPassObject::WantedSet wanted[SHADER_SET_COUNT];   // 패스와 같은 규칙(정해 두고 디스패치 직전에 묶음)
            RenderPassObject::BoundSet bound[SHADER_SET_COUNT];
            SamplerTableCache samplerTables;                         // 이 기록에서 링에 복사한 샘플러 목록(기록 몸통이 비움)
            Array<SetObject::StorageUse> states;              // 이 노드가 COMMON 에서 옮긴 저장 리소스의 지금 상태
            // ---- 가속 구조 빌드(spec-09a RT2, 직렬 노드만) ----
            Array<AccelObject*> builds;          // 모은 빌드(memoryBarrier·dispatch·기록 끝에서 냄)
            bool built = false;                        // 빌드를 기록함 → 노드 끝에서 UAV 배리어

            /// 리소스의 graphicsUse 에 이 기록의 번호를 찍습니다(병렬이면 목록에 모아 waitRecording 이 찍음 — RenderPassObject::markUsed 와 같음).
            void markUsed(uint64_t& use) {
                if(parallelJob) used.pushBack(&use);
                else use = serial;
            }

            /// 모은 빌드를 기록합니다(머리말 "가속 구조"). 없으면 아무것도 안 함.
            void flushBuilds() {
                if(builds.empty()) return;
                const size_t n = builds.size();
                // 스크래치: 묶음 하나(DEFAULT 힙, UAV 허용 — 버퍼라 COMMON 으로 만들고 빌드가 암묵 승격으로 씀), 칸마다 256 정렬
                Array<uint64_t> offsets(n);
                uint64_t total = 0;
                for(size_t i = 0; i < n; ++i) {
                    offsets[i] = alignUp(total, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
                    total = offsets[i] + yr::max<uint64_t>(builds[i]->updateMode ? builds[i]->updateScratch : builds[i]->buildScratch, 1);
                }
                auto scratch = makeUnique<StagingObject>();
                D3D12_RESOURCE_DESC rd{};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                rd.Width = total;
                rd.Height = 1;
                rd.DepthOrArraySize = 1;
                rd.MipLevels = 1;
                rd.Format = DXGI_FORMAT_UNKNOWN;
                rd.SampleDesc.Count = 1;
                rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                D3D12MA::ALLOCATION_DESC ad{};
                ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
                if(FAILED(ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, &scratch->alloc, IID_NULL, nullptr))) {
                    LOGWITH("Failed to allocate acceleration structure build scratch of", total, "bytes; builds skipped");
                    for(AccelObject* a : builds) a->built = false;
                    builds.clear();
                    return;
                }
                const D3D12_GPU_VIRTUAL_ADDRESS scratchAddress = scratch->alloc->GetResource()->GetGPUVirtualAddress();
                bool any = false;
                for(size_t i = 0; i < n; ++i) {
                    AccelObject* a = builds[i];
                    D3D12_RAYTRACING_GEOMETRY_DESC g{};
                    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
                    desc.DestAccelerationStructureData = a->address;
                    desc.ScratchAccelerationStructureData = scratchAddress + offsets[i];
                    desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                    if(a->kind == AccelerationStructureKind::BOTTOM_LEVEL) {
                        g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                        g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                        g.Triangles = a->triangles;
                        desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                        desc.Inputs.Flags = a->allowUpdate ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE
                                                           : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
                        if(a->updateMode) {   // 제자리 갱신(refit)
                            desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
                            desc.SourceAccelerationStructureData = a->address;
                        }
                        a->updateMode = false;
                        desc.Inputs.NumDescs = 1;
                        desc.Inputs.pGeometryDescs = &g;
                        markUsed(static_cast<BufferObject*>(a->mesh.get())->graphicsUse);
                    }
                    else {
                        // 인스턴스 버퍼: GPU 가 다 읽은 사본(없으면 상한까지 늘리고, 그다음엔 가장 먼저 끝날 것을 기다림)에 그림자를 통째로
                        QueueTimeline& gq = ctx->gq;
                        uint32_t pick = UINT32_MAX;
                        for(uint32_t c = 0; c < a->copyCount && pick == UINT32_MAX; ++c) {
                            if(gq.isDone(a->copies[c].graphicsUse)) pick = c;
                        }
                        if(pick == UINT32_MAX && a->copyCount < Graphics::MAX_RING_COPIES) {
                            BufferCopy& c = a->copies[a->copyCount];
                            if(SUCCEEDED(createBufferCopy(uint64_t(a->capacity) * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), true, &c))) {
                                pick = a->copyCount++;
#if YR_GPU_PROFILE
                                if(!a->debugName.empty()) a->applyDebugName(a->debugName.cStr());   // 늘어난 인스턴스 버퍼 사본(③b)
#endif
                            }
                            else c = BufferCopy{};
                        }
                        if(pick == UINT32_MAX && a->copyCount) {
                            uint32_t oldest = 0;
                            for(uint32_t c = 1; c < a->copyCount; ++c) {
                                if(a->copies[c].graphicsUse < a->copies[oldest].graphicsUse) oldest = c;
                            }
                            if(gq.waitFor(a->copies[oldest].graphicsUse)) pick = oldest;
                        }
                        if(pick == UINT32_MAX) {
                            YR_DEBUG_ALERT("no instance buffer copy for a top level build; skipped");
                            a->built = false;
                            continue;
                        }
                        BufferCopy& c = a->copies[pick];
                        const size_t bytes = a->shadow.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC);
                        if(bytes) std::memcpy(c.mapped, a->shadow.data(), bytes);   // UPLOAD 힙은 쓰기 결합(플러시 없음)
                        markUsed(c.graphicsUse);
                        desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
                        desc.Inputs.Flags = a->fastTrace ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE
                                                         : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
                        desc.Inputs.NumDescs = static_cast<UINT>(a->shadow.size());
                        desc.Inputs.InstanceDescs = c.resource->GetGPUVirtualAddress();
                        // 지난 구조가 가리키던 BLAS 는 이 빌드 노드가 끝난 뒤에 놓습니다(그 구조를 훑던 그리기는 모두 앞 번호).
                        if(!a->builtRefs.empty()) {
                            auto holder = makeUnique<AccelRefsObject>();
                            holder->refs.swap(a->builtRefs);
                            holder->generation = ctx->generation;
                            holder->graphicsUse = serial;
                            ctx->releaseWhenDone(holder.release());
                        }
                        a->builtRefs = a->refs;   // 공유(참조 수 올림 하나) — BLAS 가 바뀌어 refs 를 고칠 때 그쪽이 떼어 냄
                        a->dirty = false;
                    }
                    cmd->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
                    markUsed(a->graphicsUse);
                    any = true;
                }
                scratch->generation = ctx->generation;
                scratch->graphicsUse = serial;
                ctx->releaseWhenDone(scratch.release());   // 이 노드를 내고 끝나면 놓임
                built = built || any;
                builds.clear();
                ++ctx->rq.batch;
            }
        };
    }

    void ComputePass::bindPipeline(const ComputePipeline& pipeline) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindPipeline outside recording"); return; }
        auto po = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!po || !po->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(po, "ComputePipeline");
            YR_DEBUG_ALERT("empty or stale ComputePipeline handle");
            d->pipeline = nullptr;
            return;
        }
        if(d->pipeline == po) {
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;   // 같은 파이프라인은 생략
        }
        if(d->root != po->root) {   // 루트 서명을 바꾸면 루트 인자가 모두 풀림
            d->cmd->SetComputeRootSignature(po->root->rootSignature);
            d->root = po->root;
            for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
        }
        d->cmd->SetPipelineState(po->pso);
        d->markUsed(const_cast<ComputePipelineObject*>(po)->graphicsUse);
        d->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("ComputePass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            d->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // RenderPass::bindSet 과 같은 규칙: 동적 UBO 먼저, 이어서 동적 저장 버퍼마다 칸 번호 하나
        const uint32_t nu = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        const uint32_t n = nu + static_cast<uint32_t>(s->dynamicStorageBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("ComputePass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_OFFSETS) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.offsetCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.offsets[i] = dynamicIndices[i] * b->elementStride;
        }
        d->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    void ComputePass::bindTable(uint32_t slot, const TextureTable& table) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_TABLE); cap.uintArg("slot", slot).resourceArg("table", table);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::bindTable outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("ComputePass::bindTable slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(table.get());
        if(!s || !s->isCurrent() || !s->table) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s && !s->isCurrent() ? s : nullptr, "TextureTable");
            YR_DEBUG_ALERT("empty or stale TextureTable handle");
            d->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        RenderPassObject::WantedSet w;
        w.set = s;
        d->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, nullptr); cap.sent();)
    }

    void ComputePass::push(const void* data, uint32_t size, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::push outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::push without a pipeline"); return; }
        const RootSignatureEntry* r = d->pipeline->root;
        if(!data || size == 0 || offset % 4 || size % 4 || offset > r->pushSize || size > r->pushSize - offset) {
            YR_DEBUG_ALERT("ComputePass::push range", offset, "+", size, "does not fit the pipeline's push size", r->pushSize, "(or not 4-byte aligned)");
            return;
        }
        d->cmd->SetComputeRoot32BitConstants(static_cast<UINT>(r->pushParam), size / 4, data, offset / 4);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::dispatch(uint32_t x, uint32_t y, uint32_t z) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH); cap.uintArg("x", x).uintArg("y", y).uintArg("z", z);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::dispatch outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatch without a pipeline — is this a mistake?"); return; }
        const uint32_t* maxGroups = ctx->gfxLimits.maxDispatchGroups;
        if(x == 0 || y == 0 || z == 0 || x > maxGroups[0] || y > maxGroups[1] || z > maxGroups[2]) {
            YR_DEBUG_ALERT("ComputePass::dispatch group count", x, y, z, "is 0 or exceeds the device limit", maxGroups[0], maxGroups[1], maxGroups[2]);
            return;
        }

        // ---- 세트: RenderPass::draw 와 같은 규칙(선언한 자리마다 정해 둔 세트). 묶기 전에 저장 리소스 상태를 맞춤 ----
        const RootSignatureEntry* r = d->pipeline->root;
        Array<D3D12_RESOURCE_BARRIER> barriers;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const ShaderSetLayout& want = r->sets[s];
            if(std::memcmp(w.set->layout.count, want.count, sizeof(want.count)) != 0 || w.set->layout.readonlyStorage != want.readonlyStorage
                || w.set->layout.storageTextureFormat != want.storageTextureFormat || w.set->layout.storageTextureAccess != want.storageTextureAccess || w.set->layout.storageArray != want.storageArray || w.set->layout.sampleType != want.sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
        }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            for(const SetObject::StorageUse& u : d->wanted[s].set->storageUses) {
                auto it = yr::findIf(d->states.begin(), d->states.end(), [&](const SetObject::StorageUse& e) { return e.resource == u.resource; });
                const D3D12_RESOURCE_STATES now = it == d->states.end() ? D3D12_RESOURCE_STATE_COMMON : it->state;
                if(now == u.state) continue;
                barriers.pushBack(layoutTransitionBarrier(u.resource, now, u.state));
                if(it == d->states.end()) d->states.pushBack(u);
                else it->state = u.state;
            }
        }
        if(!barriers.empty()) d->cmd->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());

        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            SetObject::Variant v{};
            const HRESULT hr = w.set->current(&v);
            if(FAILED(hr)) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<long>(hr));
                return;
            }
            RenderPassObject::BoundSet& b = d->bound[s];
            const RootSignatureEntry::SetParams& rp = r->params[s];
            const bool sameSet = b.set == w.set;
            if(rp.table >= 0 && (!sameSet || b.tableBlock != v.range.block || b.tableStart != v.range.start)) {
                d->cmd->SetComputeRootDescriptorTable(static_cast<UINT>(rp.table), ctx->cbvSrvGpu.gpu(v.range, 0));
                b.tableBlock = v.range.block;
                b.tableStart = v.range.start;
            }
            if(rp.samplerTable >= 0 && !sameSet) {
                // RenderPass::draw 와 같음(잠그고 떼기, 거두기·기다리기는 tick 만)
                // 이 기록에서 같은 샘플러 목록을 이미 복사했으면 그 칸을 다시 씀(R6)
                DescriptorRing& ring = ctx->samplerRing;
                uint32_t start = 0;
                if(!d->samplerTables.find(w.set, &start)) {
                    const uint32_t n = static_cast<uint32_t>(w.set->samplers.size());
                    std::unique_lock<std::mutex> lock(ctx->samplerMutex, std::defer_lock);
                    if(ctx->pool) lock.lock();
                    if(!d->parallelJob) ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    while(!ring.allocate(n, d->serial, &start)) {
                        if(d->parallelJob || ring.spans.empty() || ring.spans.front().serial == d->serial || !ctx->gq.waitFor(ring.spans.front().serial)) {
                            YR_DEBUG_ALERT("sampler descriptor ring is full", d->parallelJob ? "during parallel recording" : "within one recording");
                            return;
                        }
                        ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    }
                    if(lock.owns_lock()) lock.unlock();
                    D3D12_CPU_DESCRIPTOR_HANDLE sources[D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT * SHADER_SET_COUNT]{};
                    UINT ones[std::size(sources)]{};
                    if(n > std::size(sources)) { YR_DEBUG_ALERT("too many samplers in a set:", n); return; }
                    for(uint32_t i = 0; i < n; ++i) {
                        sources[i] = ctx->samplerCpu.cpu(static_cast<const SamplerObject*>(w.set->samplers[i].get())->descriptor, 0);
                        ones[i] = 1;
                    }
                    const D3D12_CPU_DESCRIPTOR_HANDLE dst = ring.cpuAt(start);
                    const UINT dstCount = n;
                    ctx->device->CopyDescriptors(1, &dst, &dstCount, n, sources, ones, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    d->samplerTables.remember(w.set, start);
                }
                d->cmd->SetComputeRootDescriptorTable(static_cast<UINT>(rp.samplerTable), ring.gpuAt(start));
            }
            // 동적 UBO 는 루트 CBV, 동적 저장 버퍼는 셰이더가 읽기만 하면 루트 SRV, 아니면 루트 UAV
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            const bool storageReadOnly = (w.set->layout.readonlyStorage & 2u) != 0;
            for(uint32_t i = 0; i < w.offsetCount; ++i) {
                auto u = static_cast<BufferObject*>(i < nu ? w.set->dynamicUniformBuffers[i].get() : w.set->dynamicStorageBuffers[i - nu].get());
                BufferCopy& c = u->copies[u->fixed ? 0 : u->current];
                const D3D12_GPU_VIRTUAL_ADDRESS address = c.resource->GetGPUVirtualAddress() + w.offsets[i];
                if(!sameSet || b.dynamicCount <= i || b.dynamic[i] != address) {
                    if(i < nu) d->cmd->SetComputeRootConstantBufferView(static_cast<UINT>(rp.firstDynamic) + i, address);
                    else if(storageReadOnly) d->cmd->SetComputeRootShaderResourceView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    else d->cmd->SetComputeRootUnorderedAccessView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    b.dynamic[i] = address;
                }
                d->markUsed(c.graphicsUse);   // 링 사본 재사용 판정
            }
            b.dynamicCount = w.offsetCount;
            b.set = w.set;
            d->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) d->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* a : w.set->accelObjects) d->markUsed(a->graphicsUse);
        }
        d->flushBuilds();   // 모은 빌드는 이 디스패치 앞(도는 순서 = 부른 순서)
        d->cmd->Dispatch(x, y, z);
        YR_CAPTURE(cap.sent();)
    }

    // 간접 디스패치(spec-34 IBa): 고정 인자 버퍼는 이 노드가 따라가는 상태(states)에서 INDIRECT_ARGUMENT 로 명시 전이하고 노드 끝에 COMMON 으로
    // 되돌립니다(세트의 저장 리소스와 같은 길 — 같은 노드에서 세트로도 묶어도 상태가 맞음). 갱신 가능 인자는 UPLOAD 힙(늘 GENERIC_READ)이라 그대로.
    void ComputePass::dispatchIndirect(const StorageBuffer& args, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH_INDIRECT); cap.resourceArg("args", args).uintArg("offset", offset);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect without a pipeline — is this a mistake?"); return; }
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args is not an indirect storage buffer"); return; }
        if(offset % 4 || offset > a->size || a->size - offset < sizeof(DispatchIndirectArgs)) {
            YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args offset", offset, "does not fit the buffer of", a->size, "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: dispatch 와 같음(묶기 전에 저장 리소스 상태를 맞춤) + 인자 버퍼 상태 ----
        const RootSignatureEntry* r = d->pipeline->root;
        Array<D3D12_RESOURCE_BARRIER> barriers;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const ShaderSetLayout& want = r->sets[s];
            if(std::memcmp(w.set->layout.count, want.count, sizeof(want.count)) != 0 || w.set->layout.readonlyStorage != want.readonlyStorage
                || w.set->layout.storageTextureFormat != want.storageTextureFormat || w.set->layout.storageTextureAccess != want.storageTextureAccess || w.set->layout.storageArray != want.storageArray || w.set->layout.sampleType != want.sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            for(const SetObject::StorageUse& u : d->wanted[s].set->storageUses) {
                auto it = yr::findIf(d->states.begin(), d->states.end(), [&](const SetObject::StorageUse& e) { return e.resource == u.resource; });
                const D3D12_RESOURCE_STATES now = it == d->states.end() ? D3D12_RESOURCE_STATE_COMMON : it->state;
                if(now == u.state) continue;
                barriers.pushBack(layoutTransitionBarrier(u.resource, now, u.state));
                if(it == d->states.end()) d->states.pushBack(u);
                else it->state = u.state;
            }
        }
        if(a->fixed) {
            auto it = yr::findIf(d->states.begin(), d->states.end(), [&](const SetObject::StorageUse& e) { return e.resource == ac.resource; });
            const D3D12_RESOURCE_STATES now = it == d->states.end() ? D3D12_RESOURCE_STATE_COMMON : it->state;
            if(now != D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT) {
                barriers.pushBack(layoutTransitionBarrier(ac.resource, now, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT));
                if(it == d->states.end()) d->states.pushBack({ ac.resource, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT });
                else it->state = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
            }
        }
        if(!barriers.empty()) d->cmd->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());

        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!r->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            SetObject::Variant v{};
            const HRESULT hr = w.set->current(&v);
            if(FAILED(hr)) {
                LOGWITH("Failed to prepare a descriptor set variant:", static_cast<long>(hr));
                return;
            }
            RenderPassObject::BoundSet& b = d->bound[s];
            const RootSignatureEntry::SetParams& rp = r->params[s];
            const bool sameSet = b.set == w.set;
            if(rp.table >= 0 && (!sameSet || b.tableBlock != v.range.block || b.tableStart != v.range.start)) {
                d->cmd->SetComputeRootDescriptorTable(static_cast<UINT>(rp.table), ctx->cbvSrvGpu.gpu(v.range, 0));
                b.tableBlock = v.range.block;
                b.tableStart = v.range.start;
            }
            if(rp.samplerTable >= 0 && !sameSet) {
                DescriptorRing& ring = ctx->samplerRing;
                uint32_t start = 0;
                if(!d->samplerTables.find(w.set, &start)) {
                    const uint32_t n = static_cast<uint32_t>(w.set->samplers.size());
                    std::unique_lock<std::mutex> lock(ctx->samplerMutex, std::defer_lock);
                    if(ctx->pool) lock.lock();
                    if(!d->parallelJob) ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    while(!ring.allocate(n, d->serial, &start)) {
                        if(d->parallelJob || ring.spans.empty() || ring.spans.front().serial == d->serial || !ctx->gq.waitFor(ring.spans.front().serial)) {
                            YR_DEBUG_ALERT("sampler descriptor ring is full", d->parallelJob ? "during parallel recording" : "within one recording");
                            return;
                        }
                        ring.reclaim([](uint64_t serial) { return ctx->gq.isDone(serial); });
                    }
                    if(lock.owns_lock()) lock.unlock();
                    D3D12_CPU_DESCRIPTOR_HANDLE sources[D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT * SHADER_SET_COUNT]{};
                    UINT ones[std::size(sources)]{};
                    if(n > std::size(sources)) { YR_DEBUG_ALERT("too many samplers in a set:", n); return; }
                    for(uint32_t i = 0; i < n; ++i) {
                        sources[i] = ctx->samplerCpu.cpu(static_cast<const SamplerObject*>(w.set->samplers[i].get())->descriptor, 0);
                        ones[i] = 1;
                    }
                    const D3D12_CPU_DESCRIPTOR_HANDLE dst = ring.cpuAt(start);
                    const UINT dstCount = n;
                    ctx->device->CopyDescriptors(1, &dst, &dstCount, n, sources, ones, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    d->samplerTables.remember(w.set, start);
                }
                d->cmd->SetComputeRootDescriptorTable(static_cast<UINT>(rp.samplerTable), ring.gpuAt(start));
            }
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            const bool storageReadOnly = (w.set->layout.readonlyStorage & 2u) != 0;
            for(uint32_t i = 0; i < w.offsetCount; ++i) {
                auto u = static_cast<BufferObject*>(i < nu ? w.set->dynamicUniformBuffers[i].get() : w.set->dynamicStorageBuffers[i - nu].get());
                BufferCopy& c = u->copies[u->fixed ? 0 : u->current];
                const D3D12_GPU_VIRTUAL_ADDRESS address = c.resource->GetGPUVirtualAddress() + w.offsets[i];
                if(!sameSet || b.dynamicCount <= i || b.dynamic[i] != address) {
                    if(i < nu) d->cmd->SetComputeRootConstantBufferView(static_cast<UINT>(rp.firstDynamic) + i, address);
                    else if(storageReadOnly) d->cmd->SetComputeRootShaderResourceView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    else d->cmd->SetComputeRootUnorderedAccessView(static_cast<UINT>(rp.firstDynamicStorage) + (i - nu), address);
                    b.dynamic[i] = address;
                }
                d->markUsed(c.graphicsUse);
            }
            b.dynamicCount = w.offsetCount;
            b.set = w.set;
            d->markUsed(w.set->graphicsUse);
            for(const BufferObject* u : w.set->updatable) d->markUsed(const_cast<BufferObject*>(u)->copies[u->current].graphicsUse);
            for(AccelObject* ao : w.set->accelObjects) d->markUsed(ao->graphicsUse);
        }
        d->flushBuilds();   // 모은 빌드는 이 디스패치 앞(dispatch 와 같음)
        d->markUsed(a->graphicsUse);
        d->markUsed(ac.graphicsUse);
        d->cmd->ExecuteIndirect(ctx->indirectSignatures[2], 1, ac.resource, offset, nullptr, 0);
        YR_CAPTURE(cap.indirect(args, offset, sizeof(DispatchIndirectArgs)); cap.sent();)
    }

    void ComputePass::memoryBarrier() {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::MEMORY_BARRIER);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::memoryBarrier outside recording"); return; }
        d->flushBuilds();
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = nullptr;   // 모든 UAV 접근(가속 구조 빌드 쓰기 → 읽기 포함)
        d->cmd->ResourceBarrier(1, &b);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::copyMesh(const Mesh& mesh, const StorageBuffer& dst, uint64_t dstOffset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_MESH); cap.resourceArg("mesh", mesh).resourceArg("target", dst).uintArg("offset", dstOffset);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::copyMesh outside recording"); return; }
        BufferObject* m = liveBuffer(mesh.get());
        BufferObject* t = liveBuffer(dst.get());
        if(!m || !t) return;
        if(!m->fixed || m->vertexStride == 0) { YR_DEBUG_ALERT("ComputePass::copyMesh: the mesh is not a fixed mesh"); return; }
        if(!t->fixed || t->dynamic || t->elementStride == 0) { YR_DEBUG_ALERT("ComputePass::copyMesh: the target is not a fixed static storage buffer"); return; }
        const uint64_t size = alignUp(m->size, 4);
        if((dstOffset & 3u) != 0 || dstOffset + size > t->size) {
            YR_DEBUG_ALERT("ComputePass::copyMesh: range", dstOffset, "+", size, "does not fit the target of", t->size, "bytes (or not 4-byte aligned)");
            return;
        }
        d->flushBuilds();
        // 둘 다 노드 사이 COMMON(고정 메시는 읽기 승격, 저장 버퍼는 이 노드가 옮겼으면 그 상태) → 복사 → COMMON(뒤 읽기는 다시 승격·전이)
        ID3D12Resource* src = m->copies[0].resource;
        ID3D12Resource* to = t->copies[0].resource;
        auto it = yr::findIf(d->states.begin(), d->states.end(), [&](const SetObject::StorageUse& e) { return e.resource == to; });
        const D3D12_RESOURCE_STATES now = it == d->states.end() ? D3D12_RESOURCE_STATE_COMMON : it->state;
        D3D12_RESOURCE_BARRIER barriers[2] = { layoutTransitionBarrier(src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
            layoutTransitionBarrier(to, now, D3D12_RESOURCE_STATE_COPY_DEST) };
        d->cmd->ResourceBarrier(2, barriers);
        d->cmd->CopyBufferRegion(to, dstOffset, src, 0, m->size);
        barriers[0] = layoutTransitionBarrier(src, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        barriers[1] = layoutTransitionBarrier(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        d->cmd->ResourceBarrier(2, barriers);
        if(it != d->states.end()) it->state = D3D12_RESOURCE_STATE_COMMON;
        d->markUsed(m->copies[0].graphicsUse);
        d->markUsed(t->copies[0].graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::build(const AccelerationStructure& structure) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BUILD); cap.resourceArg("structure", structure);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::build outside recording"); return; }
        auto a = static_cast<AccelObject*>(structure.get());
        if(!a || !a->isCurrent()) { YR_DEBUG_ALERT("empty or stale AccelerationStructure handle"); return; }
        if(d->parallelJob) { YR_DEBUG_ALERT("ComputePass::build in a parallel compute node; build in a serial node"); return; }
        if(a->kind == AccelerationStructureKind::BOTTOM_LEVEL) {
            if(a->built) return;   // 모양이 바뀌지 않음(고정 메시)
        }
        else {
            if(a->relink) {   // 되살린 뒤(spec-62): 주소를 다시 읽고, 다시 채워지지 않은 메시의 인스턴스는 빼 둠(주소 0 = 쉬는 인스턴스)
                bool waiting = false, queued = false;
                for(size_t i = 0; i < a->refs.size(); ++i) {
                    auto b = static_cast<AccelObject*>(const_cast<detail::GfxObject*>(a->refs[i].get()));
                    const bool live = b->isCurrent();
                    const D3D12_GPU_VIRTUAL_ADDRESS address = live ? b->address : 0;
                    waiting = waiting || !live;
                    if(a->shadow[i].AccelerationStructure != address) {
                        a->shadow[i].AccelerationStructure = address;
                        a->dirty = true;
                    }
                    if(live && b->rebuild && !b->built) {
                        b->built = true;
                        b->builtBatch = ctx->rq.batch;
                        d->builds.pushBack(b);
                        queued = true;
                    }
                }
                a->relink = waiting;
                if(queued) memoryBarrier();
            }
            // 가리키는 BLAS 를 이 TLAS 빌드 뒤에 고쳤으면(refit, spec-58 AN4) 인스턴스가 그대로여도 다시 빌드
            bool refitted = false;
            for(const AccelerationStructure& r : a->refs) {
                auto b = static_cast<const AccelObject*>(r.get());
                refitted = refitted || (b->allowUpdate && b->builtBatch > a->builtBatch);
            }
            if(a->built && !a->dirty && !refitted) return;
            for(const AccelerationStructure& r : a->refs) {
                auto b = static_cast<const AccelObject*>(r.get());
                if(!b->isCurrent()) continue;   // 위에서 빼 둔 인스턴스
                if(!b->built) { YR_DEBUG_ALERT("ComputePass::build: a top level instance's bottom level is not built yet; skipped"); return; }
                if(b->builtBatch == ctx->rq.batch) {   // 아직 내지 않은 묶음(이 노드의 앞쪽 build, 배리어 없음)
                    YR_DEBUG_ALERT("ComputePass::build: a bottom level built in the same batch; call memoryBarrier between them. skipped");
                    return;
                }
            }
            for(AccelObject* p : d->builds) if(p == a) return;   // 같은 묶음에 이미 있음
        }
        a->built = true;
        a->builtBatch = ctx->rq.batch;
        d->builds.pushBack(a);
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::refit(const AccelerationStructure& bottomLevel, bool rebuild) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::REFIT); cap.resourceArg("structure", bottomLevel).uintArg("rebuild", rebuild);)
        if(!d->cmd) { YR_DEBUG_ALERT("ComputePass::refit outside recording"); return; }
        auto a = static_cast<AccelObject*>(bottomLevel.get());
        if(!a || !a->isCurrent()) { YR_DEBUG_ALERT("empty or stale AccelerationStructure handle"); return; }
        if(d->parallelJob) { YR_DEBUG_ALERT("ComputePass::refit in a parallel compute node; refit in a serial node"); return; }
        if(a->kind != AccelerationStructureKind::BOTTOM_LEVEL || !a->allowUpdate) {
            YR_DEBUG_ALERT("ComputePass::refit: not a bottom level created with allowUpdate; skipped");
            return;
        }
        for(AccelObject* p : d->builds) if(p == a) return;   // 같은 묶음에 이미 있음
        a->updateMode = a->built && !rebuild;
        a->built = true;
        a->builtBatch = ctx->rq.batch;
        d->builds.pushBack(a);
        YR_CAPTURE(cap.sent();)
    }

    void ComputeGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a compute node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        // 노드 상태(할당자·명령 목록). 디바이스를 다시 만들었으면 새로. PassGraph::execute 와 같습니다.
        auto d = data ? static_cast<ComputeData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new ComputeData;
            data = static_cast<NodeData*>(d);
        }
        if(d->parallelJob) waitRecording();   // 같은 프레임에 다시 돌면 앞 기록을 거둔 뒤에 일감을 다시 씀
        if(!d->valid()) {
            d->destroy();
            bool ok = true;
            for(Slot& s : d->slots) {
                ok = ok && SUCCEEDED(ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)));
            }
            ok = ok && SUCCEEDED(ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d->slots[0].allocator, nullptr, IID_PPV_ARGS(&d->list)));
            if(!ok) {
                LOGWITH("Failed to create per-frame objects of a compute node");
                d->destroy();
                return;
            }
            d->list->Close();   // 기록 상태로 만들어지므로 닫아 둠
            d->deviceGeneration = ctx->generation;
        }

        // 1. 슬롯 기다림·명령 목록 열기·번호 예약
        Slot& sl = d->slots[d->slot];
        if(d->lastSerial > ctx->gq.submitted) submitPending();   // 목록이 아직 쌓여 있으면 먼저 냄(내기 전에는 다시 열 수 없음)
        waitFence(sl.fenceValue);
        sl.allocator->Reset();
        d->list->Reset(sl.allocator, nullptr);
        const uint64_t serial = ++ctx->gq.reserved;
        sl.fenceValue = serial;
        d->lastSerial = serial;
        d->slot = (d->slot + 1) % SLOTS;
        d->cmd = d->list;
        d->serial = serial;
        d->closed = S_OK;

        // 2. 기록 일감
        d->computeRecorder = recorder;
#if YR_GPU_PROFILE
        d->profileName = debugName();
#endif
        bool parallel = isParallel() && ctx->pool;
        YR_CAPTURE(parallel = parallel && !detail::gpuCaptureContents();)   // 내용을 담는 동안은 직렬
        d->parallelJob = parallel;   // 기록 몸통의 markUsed 가 봄(던지기 전에 정함)
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::COMPUTE, debugName(), parallel);
        d->captureNode = captureNode;
#endif

        // 3. 기록 몸통: 힙 묶기 → record → 옮긴 저장 리소스를 COMMON 으로 → 닫기. 병렬이면 작업 스레드(또는 기다리는 tick)가 부릅니다.
        void (*body)(void*) = [](void* user) {
            auto d = static_cast<ComputeData*>(user);
            ID3D12DescriptorHeap* heaps[] = { ctx->cbvSrvGpu.blocks[0]->heap, ctx->samplerRing.heap };
            d->cmd->SetDescriptorHeaps(2, heaps);
#if YR_GPU_PROFILE
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            const uint32_t profileNode = gp && gp->open ? gp->open(d->cmd, GpuProfileKind::COMPUTE, d->profileName) : GPU_PROFILE_NONE;
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, false);
            detail::gpuProfileLabelBegin(d->cmd, d->profileName, GpuProfileKind::COMPUTE);
#endif
            d->pipeline = nullptr;
            d->root = nullptr;
            for(RenderPassObject::WantedSet& w : d->wanted) w = RenderPassObject::WantedSet{};
            for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
            d->samplerTables.clear();
            d->states.clear();
            d->builds.clear();
            d->built = false;
            if(d->computeRecorder) {
                ComputePass pass(d);
                d->computeRecorder->record(pass);
            }
            d->flushBuilds();
            d->pipeline = nullptr;
            for(RenderPassObject::WantedSet& w : d->wanted) w = RenderPassObject::WantedSet{};
            if(d->built) {   // 빌드 쓰기를 뒤 노드의 ray query·빌드 읽기에(노드 경계도 넘기지만 분명히)
                D3D12_RESOURCE_BARRIER ub{};
                ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                ub.UAV.pResource = nullptr;
                d->cmd->ResourceBarrier(1, &ub);
            }

            // 노드 끝: 옮긴 저장 리소스를 COMMON 으로(쓰기를 뒤 노드에 넘김, 위 머리 주석)
            Array<D3D12_RESOURCE_BARRIER> barriers;
            for(const SetObject::StorageUse& e : d->states) {
                if(e.state != D3D12_RESOURCE_STATE_COMMON) barriers.pushBack(layoutTransitionBarrier(e.resource, e.state, D3D12_RESOURCE_STATE_COMMON));
            }
            if(!barriers.empty()) d->cmd->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
            d->states.clear();
#if YR_GPU_PROFILE
            detail::gpuProfileLabelEnd(d->cmd);
            if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->cmd, profileNode, true);
#endif
            d->closed = d->cmd->Close();
            d->cmd = nullptr;   // 밖에서 원시 함수를 부르면 알림
            YR_CAPTURE(detail::gpuCaptureNodeClose(d->captureNode); d->captureNode = nullptr;)
        };

        if(parallel) {
            ctx->activeJobs.pushBack(d);
            ctx->pendingNodes.pushBack({ d->list, serial, &d->closed });
            {   // 작업 스레드는 샘플러 링을 거두지 못하므로 던지기 전에 끝난 칸을 거둬 둠
                std::lock_guard<std::mutex> lock(ctx->samplerMutex);
                ctx->samplerRing.reclaim([](uint64_t done) { return ctx->gq.isDone(done); });
            }
            ctx->pool->push(body, d);
            return;
        }
        ctx->recording = true;
        ctx->recordingSerial = serial;
        body(d);
        ctx->recording = false;
        ctx->pendingNodes.pushBack({ d->list, serial, &d->closed });
        submitPending();
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) captureNodeContents(captureNode, nullptr, nullptr);)
        drainDebugMessages();
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8a)
    // =====================================================================
    //
    // 컴퓨트 노드와 같은 꼴(슬롯, 예약 번호, 묶음 제출)이고 늘 직렬로 기록합니다. 전이는 복사·읽기 절의 TransferRecording 이 복사마다
    // 앞뒤로 쳐서 원래 상태로 되돌리므로, 노드 끝에 따로 할 일이 없습니다(저장 리소스는 COMMON 으로 돌아옴).

    namespace {
        /// 복사 노드의 백엔드 상태. TransferPass 의 state 가 이것을 가리킵니다. 기록 중 여부는 rec.list 로 봅니다.
        struct TransferData : PassData {
            TransferRecording rec;
        };
    }

    void TransferPass::copyColor(const RenderPass& pass, uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_COLOR); cap.resourceArg("pass", pass).uintArg("color", colorIndex).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->rec.list) { YR_DEBUG_ALERT("TransferPass::copyColor outside recording"); return; }
        [[maybe_unused]] const bool copied = d->rec.copyColor(static_cast<RenderPassObject*>(pass.get()), colorIndex, liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copyDepth(const RenderPass& pass, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_DEPTH); cap.resourceArg("pass", pass).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->rec.list) { YR_DEBUG_ALERT("TransferPass::copyDepth outside recording"); return; }
        [[maybe_unused]] const bool copied = d->rec.copyDepth(static_cast<RenderPassObject*>(pass.get()), liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copy(const Texture& texture, const CopyTarget& target, uint32_t x, uint32_t y, uint32_t layer, uint32_t mip) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_TEXTURE); cap.resourceArg("texture", texture).resourceArg("target", target).uintArg("x", x).uintArg("y", y).uintArg("layer", layer).uintArg("mip", mip);)
        if(!d->rec.list) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale Texture handle"); return; }
        if(!t->storage) { YR_DEBUG_ALERT("TransferPass::copy: the texture is not a storage texture"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::TEXTURE || c->format != t->engineFormat || c->mip != mip) {
            YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage texture of this format and mip", mip); return;
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        const bool volume = t->depth > 1;
        const uint32_t slices = volume ? yr::max(1u, t->depth >> mip) : t->layers;   // 3D 는 z 조각, 그 밖은 층(spec-04r G10b)
        if(mip >= t->mipLevels || layer >= slices) { YR_DEBUG_ALERT("TransferPass::copy: layer", layer, "mip", mip, "out of range"); return; }
        if(x > mw || c->width > mw - x || y > mh || c->height > mh - y) {
            YR_DEBUG_ALERT("TransferPass::copy: rectangle", x, y, c->width, c->height, "exceeds the mip", mw, mh); return;
        }
        // 서브리소스 = 밉 + 층 × 밉 수(3D 는 밉, z 는 상자), 저장 텍스처는 노드 사이 COMMON
        d->rec.copyImageToTarget(t->resource, D3D12_RESOURCE_STATE_COMMON, x, y, c, volume ? mip : mip + layer * t->mipLevels, volume ? layer : 0u);
        d->rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t layerCount) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer).uintArg("layerCount", layerCount);)
        if(!d->rec.list) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        if(t->mipLevels == 1) return;
        const MipChain chain{ t, firstLayer, yr::min(layerCount, t->layers - firstLayer) };
        chain.record(d->rec.list);
        for(uint32_t i = firstLayer; !t->noContent.empty() && i < firstLayer + chain.layerCount; ++i) {
            for(uint32_t mip = 1; mip < t->mipLevels; ++mip) t->noContent[size_t(i) * t->mipLevels + mip] = 0;
        }
        d->rec.markUsed(t->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::copy(const StorageBuffer& buffer, const CopyTarget& target, uint64_t offset) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_BUFFER); cap.resourceArg("buffer", buffer).resourceArg("target", target).uintArg("offset", offset);)
        if(!d->rec.list) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto b = static_cast<BufferObject*>(buffer.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale StorageBuffer handle"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::BUFFER) { YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage buffer"); return; }
        if(offset % 4 || offset > b->size || c->size > b->size - offset) {
            YR_DEBUG_ALERT("TransferPass::copy: range", offset, "+", c->size, "exceeds the buffer of", b->size, "bytes (or not 4-byte aligned)"); return;
        }
        BufferCopy& src = b->copies[b->fixed ? 0 : b->current];   // 갱신 가능 버퍼는 지금 사본(업로드 힙)
        d->rec.copyBuffer(src.resource, b->fixed, offset, c->buffer, true, c->size);
        d->rec.markUsed(src.graphicsUse);
        d->rec.markUsed(b->graphicsUse);
        d->rec.markUsed(c->graphicsUse);
        YR_CAPTURE(cap.sent();)
    }

    void TransferGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a transfer node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        // 노드 상태(할당자·명령 목록). 디바이스를 다시 만들었으면 새로. ComputeGraph::execute 와 같습니다.
        auto d = data ? static_cast<TransferData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!d) {
            d = new TransferData;
            data = static_cast<NodeData*>(d);
        }
        if(!d->valid()) {
            d->destroy();
            bool ok = true;
            for(Slot& s : d->slots) {
                ok = ok && SUCCEEDED(ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)));
            }
            ok = ok && SUCCEEDED(ctx->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d->slots[0].allocator, nullptr, IID_PPV_ARGS(&d->list)));
            if(!ok) {
                LOGWITH("Failed to create per-frame objects of a transfer node");
                d->destroy();
                return;
            }
            d->list->Close();   // 기록 상태로 만들어지므로 닫아 둠
            d->deviceGeneration = ctx->generation;
        }

        // 1. 슬롯 기다림·명령 목록 열기·번호 예약
        Slot& sl = d->slots[d->slot];
        if(d->lastSerial > ctx->gq.submitted) submitPending();   // 목록이 아직 쌓여 있으면 먼저 냄(내기 전에는 다시 열 수 없음)
        waitFence(sl.fenceValue);
        sl.allocator->Reset();
        d->list->Reset(sl.allocator, nullptr);
        const uint64_t serial = ++ctx->gq.reserved;
        sl.fenceValue = serial;
        d->lastSerial = serial;
        d->slot = (d->slot + 1) % SLOTS;

        // 2. 기록: record(복사마다 앞뒤 전이) → 닫기. 병렬 표시는 무시하고 tick 에서 기록합니다(헤더)
        ctx->recording = true;
        ctx->recordingSerial = serial;
        d->rec.list = d->list;
        d->rec.serial = serial;
#if YR_GPU_PROFILE
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(d->list, GpuProfileKind::TRANSFER, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->list, profileNode, false);
        detail::gpuProfileLabelBegin(d->list, debugName(), GpuProfileKind::TRANSFER);
#endif
        d->rec.used = nullptr;
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::TRANSFER, debugName(), false);
        d->captureNode = captureNode;
#endif
        if(recorder) {
            TransferPass pass(d);
            recorder->record(pass);
        }
        YR_CAPTURE(detail::gpuCaptureNodeClose(captureNode); d->captureNode = nullptr;)
        d->rec.list = nullptr;   // 밖에서 원시 함수를 부르면 알림
#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(d->list);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(d->list, profileNode, true);
#endif
        d->closed = d->list->Close();
        ctx->recording = false;
        ctx->pendingNodes.pushBack({ d->list, serial, &d->closed });
        submitPending();
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) captureNodeContents(captureNode, nullptr, nullptr);)
        drainDebugMessages();
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U11, spec-04g G4d-2)
    // =====================================================================
    //
    // PresentGraph 는 백버퍼를 색 타깃 0 으로 하는 렌더 패스 하나를 듭니다. 오프스크린 패스와 같은 RenderPassObject 라 원시 함수가
    // 같고, 다른 점은 셋입니다.
    //   - 색 타깃 0 의 리소스·RTV 는 프레임마다 얻은 백버퍼의 것이고, 그 PRESENT ↔ RENDER_TARGET 전이는 이 노드가 칩니다.
    //   - 구성(setPassOptions)의 색 타깃 0 은 불러오기·지울 값·저장만 쓰고(포맷은 스왑체인 BGRA8), 색 타깃 1~3 은 쓰지 않습니다.
    //   - 백버퍼를 다시 얻었거나(크기 바꾸기) 구성이 바뀌면 디바이스 유휴를 기다린 뒤 패스(깊이 타깃 포함)를 새로 만듭니다.
    // 스왑체인은 노드가 가집니다. 한 HWND 에 flip 모델 스왑체인은 하나뿐입니다.

    // 노드 초기화 때 스왑체인을 만듭니다. 메인 창이고 DEVICE_REMOVED 로 실패하면 어댑터를 바꿔 다시
    // 시도합니다(위 "디바이스" 주석). 그 밖의 실패나 최소화면 execute 가 다시 시도합니다.
    void PresentGraph::createSwapchain() {
        if(!ctx || !ctx->device || detail::deviceLostPending()) return;   // 잃었으면 되살린 뒤 execute 가 만듦
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        UINT width = 0, height = 0;
        if(!h.hwnd || !framebufferSize(h, &width, &height)) return;

        auto p = new PresentData;
        data = static_cast<NodeData*>(p);
        const bool isMain = detail::WindowInternal::value(w) == detail::WindowInternal::value(Window::getMainWindow());
        for(;;) {
            if(!ensureDeviceObjects(*p)) break;
            const HRESULT hr = buildSwapchain(*p, static_cast<HWND>(h.hwnd), width, height);
            if(SUCCEEDED(hr) || !isMain || !isDeviceLost(hr)) break;
            LOGWITH("Swapchain creation reported device removal. Trying the next adapter");
            p->releaseDeviceObjects();
            if(!switchAdapter()) break;
        }
        drainDebugMessages();
    }

    // 리사이즈는 프레임버퍼 크기(NativeHandle)를 매 프레임 비교해 잡고, 크기를 바꾼 프레임도 그대로 표시합니다(D3D11 과 같음).
    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = data ? static_cast<PresentData*>(static_cast<NodeData*>(data)) : nullptr;
        if(!ctx || !h.hwnd) {
            if(p) { delete p; data = nullptr; }   // 창이 사라졌으면 스왑체인도 놓음
            status = SurfaceStatus::LOST;
            return;
        }
        if(!ctx->device) { status = SurfaceStatus::DEVICE_LOST; return; }   // 쓸 어댑터가 남지 않음
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        const HWND hwnd = static_cast<HWND>(h.hwnd);
        UINT width = 0, height = 0;
        if(!framebufferSize(h, &width, &height)) { status = SurfaceStatus::MINIMIZED; return; }

        if(!p) {
            p = new PresentData;
            data = static_cast<NodeData*>(p);
        }
        if(!ensureDeviceObjects(*p)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        if(!p->swapchain || p->hwnd != hwnd) {
            if(FAILED(buildSwapchain(*p, hwnd, width, height))) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }
        else if(p->width != width || p->height != height) {
            if(!resize(*p, width, height)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }

        // ---- 화면 패스: 백버퍼를 다시 얻었거나 구성이 바뀌었으면 패스(깊이 타깃 포함)를 새로 ----
        // 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다. 타깃 생성은 Graphics::createRenderPass 와 같은 꼴입니다.
        if(!p->screen || p->screenSwapchainSerial != p->swapchainSerial || p->screenOptionsVersion != passOptionsVersion) {
            if(p->screen) waitIdle();   // 구성이 바뀌면 그때 디바이스 유휴를 기다림(yr_gfx.h)
            p->screen = RenderPass{};   // 지연 해제(유휴라 곧 놓임)
            p->screenSwapchainSerial = p->swapchainSerial;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 백버퍼 크기, 색 타깃 0 은 스왑체인, 1~3 은 없음. 잘못된 깊이 타깃은 알리고 깊이 없이 그림
            auto sp = makeUnique<RenderPassObject>();
            RenderPassCreationOptions& o = sp->options;
            o = *passOptions;
            o.width = p->width;
            o.height = p->height;
            o.color[0].format = SCREEN_FORMAT;
            o.color[0].sampledAfter = false;
            o.color[0].copySource = false;
            if(static_cast<uint32_t>(o.color[0].load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(o.color[0].store) > static_cast<uint32_t>(StoreOp::DISCARD)) {
                YR_DEBUG_ALERT("invalid load/store op for the screen color target; using CLEAR/STORE");
                o.color[0].load = LoadOp::CLEAR;
                o.color[0].store = StoreOp::STORE;
            }
            for(uint32_t i = 1; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                if(o.color[i].format != TextureFormat::NONE) YR_DEBUG_ALERT("the screen pass has color target 0 only; ignoring color target", i);
                o.color[i].format = TextureFormat::NONE;
            }
            RenderPassCreationOptions::DepthTarget& dt = o.depth;
            if(dt.format != TextureFormat::NONE && (!isDepthFormat(dt.format)
                || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
                YR_DEBUG_ALERT("invalid depth target for the screen pass; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            if(dt.format != TextureFormat::NONE && (!Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)
                || (dt.sampledAfter && !Graphics::supportsFormat(dt.format, FormatUsage::SAMPLED)))) {
                LOGWITH("The device does not support the depth target of the screen pass; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            // 표본 수(spec-04q G9a): MSAA 색 본체 → 백버퍼로 패스의 끝 접근 RESOLVE(flip 모델 스왑체인은 다중 표본이 될 수 없음).
            // 잘못된 구성은 위와 같이 알리고 고쳐 그리고, 장치가 그 표본 수를 못 하면 내리지 않고 지우기·표시만 합니다.
            if(o.sampleCount != 1 && o.sampleCount != 2 && o.sampleCount != 4 && o.sampleCount != 8) {
                YR_DEBUG_ALERT("invalid sample count for the screen pass; using 1", o.sampleCount);
                o.sampleCount = 1;
            }
            if(o.sampleCount > 1 && o.color[0].load == LoadOp::LOAD) {
                YR_DEBUG_ALERT("a multisampled screen pass takes no LOAD; using CLEAR");
                o.color[0].load = LoadOp::CLEAR;
            }
            // 화면 패스는 타깃 공유·본체 남기기·색 표본 0 resolve 를 받지 않음(spec-04q G9b)
            if(o.color[0].shareFrom || dt.shareFrom) YR_DEBUG_ALERT("the screen pass takes no shareFrom; ignoring it");
            for(RenderPassCreationOptions::ColorTarget& c : o.color) c.shareFrom = RenderPass{};
            dt.shareFrom = RenderPass{};
            // 텍스처 타깃(spec-38 GB①)도 받지 않음
            if(o.color[0].texture || dt.texture) YR_DEBUG_ALERT("the screen pass takes no texture target; ignoring it");
            for(RenderPassCreationOptions::ColorTarget& c : o.color) c.texture = Texture{};
            dt.texture = Texture{};
            // 스텐실 읽기(spec-38 GB④)도 받지 않음
            if(dt.stencilSampledAfter) YR_DEBUG_ALERT("the screen pass takes no stencilSampledAfter; ignoring it");
            dt.stencilSampledAfter = false;
            if(o.color[0].keepSamples || dt.keepSamples || o.color[0].resolve != ColorResolve::AVERAGE) {
                YR_DEBUG_ALERT("the screen pass takes no keepSamples or SAMPLE_ZERO color resolve; ignoring them");
                o.color[0].keepSamples = dt.keepSamples = false;
                o.color[0].resolve = ColorResolve::AVERAGE;
            }
            if(o.sampleCount > 1 && dt.format != TextureFormat::NONE
                && (dt.load == LoadOp::LOAD || dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource)) {
                YR_DEBUG_ALERT("the depth target of a multisampled screen pass must be DISCARD without LOAD/sampledAfter/copySource; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            sp->layout.samples = o.sampleCount;
            p->screenUnsupported = o.sampleCount > 1 && (!Graphics::supportsFormat(SCREEN_FORMAT, FormatUsage::COLOR_TARGET, o.sampleCount)
                || (dt.format != TextureFormat::NONE && !Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, o.sampleCount)));
            if(p->screenUnsupported) {
                LOGWITH("The device does not support", o.sampleCount, "samples for the screen pass; clearing and presenting without the recorder");
                o.sampleCount = 1;
            }
            const bool msaa = o.sampleCount > 1;
            const bool hasDepth = dt.format != TextureFormat::NONE;
            sp->screen = true;
            sp->colorCount = 1;
            sp->layout.color[0] = SCREEN_FORMAT;
            sp->layout.depthStencil = dt.format;
            HRESULT hr = S_OK;
            if(hasDepth) {
                hr = ctx->dsvCpu.allocate(ctx->device, 1, &sp->dsv);
                TextureObject* t = nullptr;
                if(SUCCEEDED(hr)) hr = sp->makeTarget(1, true, dt.format, p->width, p->height, dt.sampledAfter, false, &t);
                if(SUCCEEDED(hr)) sp->depth = Texture(t);
            }
            if(SUCCEEDED(hr) && msaa) {   // MSAA 색 본체(백버퍼 크기·포맷)와 그 RTV(이 패스의 rtv 칸 0)
                hr = ctx->rtvCpu.allocate(ctx->device, 1, &sp->rtv);
                TextureObject* t = nullptr;
                if(SUCCEEDED(hr)) hr = sp->makeTarget(0, false, SCREEN_FORMAT, p->width, p->height, false, true, &t);
                if(SUCCEEDED(hr)) sp->msaaColors[0] = Texture(t);
            }
            if(FAILED(hr)) {   // 다음 프레임에 다시 시도
                LOGWITH("Failed to create the screen pass:", static_cast<long>(hr));
                status = isDeviceLost(hr) ? SurfaceStatus::DEVICE_LOST : SurfaceStatus::LOST;
                drainDebugMessages();
                return;
            }
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        Slot& s = p->slots[p->slot];
        if(s.fenceValue > ctx->gq.submitted) submitPending();   // 화면 노드는 바로 내므로 보통은 없음
        {
            detail::FrameWait wait(detail::FrameWait::FENCE);   // 프레임 통계의 펜스 대기(yr_frame_stats.h)
            waitFence(s.fenceValue);   // 이 슬롯의 지난 제출이 끝나야 할당자를 다시 씀
        }
        s.allocator->Reset();
        p->list->Reset(s.allocator, nullptr);
        // 화면 노드는 늘 직렬(병렬 표시를 보지 않음 — 스왑체인 상태가 tick 것). 번호를 예약하고 기록 중 업로드는 이 번호를 씀
        const uint64_t serial = ++ctx->gq.reserved;
        s.fenceValue = serial;
        ctx->recording = true;
        ctx->recordingSerial = serial;

        // 백버퍼 PRESENT → RENDER_TARGET, 화면 패스(깊이 전이 포함)를 열고 기록 콜백, 패스를 닫고 RENDER_TARGET → PRESENT
        const UINT index = p->swapchain->GetCurrentBackBufferIndex();
        ID3D12Resource* back = p->buffers[index];
        auto rp = static_cast<RenderPassObject*>(p->screen.get());
        rp->used = nullptr;
#if YR_GPU_PROFILE
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(p->list, GpuProfileKind::PRESENT, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(p->list, profileNode, false);
        detail::gpuProfileLabelBegin(p->list, debugName(), GpuProfileKind::PRESENT);
        rp->profile.start(profileNode);
#endif
        // MSAA 면 백버퍼는 끝 접근 resolve 를 받으므로 PRESENT ↔ RESOLVE_DEST(본체는 늘 RENDER_TARGET)
        const D3D12_RESOURCE_STATES backState = rp->msaaColors[0] ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_RENDER_TARGET;
        const D3D12_RESOURCE_BARRIER toRT = layoutTransitionBarrier(back, D3D12_RESOURCE_STATE_PRESENT, backState);
        p->list->ResourceBarrier(1, &toRT);
        rp->screenRtv = rtvHandle(*p, index);
        rp->screenResource = back;
        rp->open(p->list, serial);
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->close();
        YR_CAPTURE(rp->captureNode = nullptr; detail::gpuCaptureNodeClose(captureNode);)
        rp->screenResource = nullptr;
        const D3D12_RESOURCE_BARRIER toPresent = layoutTransitionBarrier(back, backState, D3D12_RESOURCE_STATE_PRESENT);
        p->list->ResourceBarrier(1, &toPresent);

#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(p->list);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(p->list, profileNode, true);
#endif
        const HRESULT closed = p->list->Close();
        ctx->recording = false;
        // 앞의 병렬 노드를 먼저 내고(도는 순서), 이 노드를 내고 표시한 뒤 이 번호로 신호. 신호를 표시 뒤에 걸어 이 번호가 끝나면
        // 표시의 큐 작업도 끝난 것이 됩니다(스왑체인을 놓기 전 유휴 대기가 표시까지 덮음).
        submitPending();
        if(SUCCEEDED(closed)) {
            ID3D12CommandList* lists[] = { p->list };
            ctx->gq.queue->ExecuteCommandLists(1, lists);
        }
        else {
            LOGWITH("Present node command list failed to close:", static_cast<long>(closed));
        }

        const bool vsync = detail::windowGfx(w)->vsync;
        const UINT interval = vsync ? 1 : 0;
        const UINT presentFlags = (!vsync && ctx->tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
        HRESULT hr = closed;
        if(SUCCEEDED(closed)) {
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            hr = p->swapchain->Present(interval, presentFlags);
        }
        ctx->gq.signalTo(serial);
        ctx->gq.onSubmitted();
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode) && SUCCEEDED(hr)) captureNodeContents(captureNode, rp, nullptr);)
        collectRetired();
        p->slot = (p->slot + 1) % SLOTS;

        if(isDeviceLost(hr)) {
            detail::reportDeviceLost("Present", ctx->device->GetDeviceRemovedReason());
            status = SurfaceStatus::DEVICE_LOST;
        }
        else if(FAILED(hr)) {
            LOGWITH("Present failed:", static_cast<long>(hr));
            status = SurfaceStatus::LOST;
        }
        else {
            status = SurfaceStatus::READY;   // DXGI_STATUS_OCCLUDED 도 성공 코드라 여기에 듭니다
        }
        drainDebugMessages();
    }

    TargetLayout PresentGraph::targetLayout() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        TargetLayout t;
        t.color[0] = p && p->swapchain ? SCREEN_FORMAT : TextureFormat::NONE;
        t.depthStencil = passOptions->depth.format;
        t.samples = passOptions->sampleCount;
        return t;
    }

    uint32_t PresentGraph::passWidth() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.width() : 0;
    }

    uint32_t PresentGraph::passHeight() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.height() : 0;
    }

    uint32_t PresentGraph::passRotationQuarters() const {
        auto p = data ? static_cast<const PresentData*>(static_cast<const NodeData*>(data)) : nullptr;
        return p && p->screen ? p->screen.rotationQuarters() : 0;
    }

    // =====================================================================
    // 저수준 접근 (spec-04l G6a, yr_gfx_d3d12.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 것을 AddRef 없이 그대로 돌려줍니다(세트 변형만 없으면 만듦). 화면 패스는 색 타깃 0 이 백버퍼라 colors[0] 이 비어
    // 있고(screen), 지금 백버퍼·RTV 는 화면 노드가 record 동안 screenResource·screenRtv 에 둡니다.

    IDXGIFactory4* GfxLowLevel::getFactory() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->factory : nullptr;
    }

    LUID GfxLowLevel::getAdapterLuid() {
        YR_GFX_TICK_ONLY(LUID{});
        return ctx && ctx->device ? ctx->adapter : LUID{};
    }

    ID3D12Device* GfxLowLevel::getDevice() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->device : nullptr;
    }

    D3D12MA::Allocator* GfxLowLevel::getAllocator() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->memory : nullptr;
    }

    ID3D12CommandQueue* GfxLowLevel::getDirectQueue() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->gq.queue : nullptr;
    }

    ID3D12Fence* GfxLowLevel::getFence() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->gq.fence : nullptr;
    }

    uint64_t GfxLowLevel::lastSubmitted() {
        YR_GFX_TICK_ONLY(0);
        return ctx && ctx->device ? ctx->gq.submitted : 0;
    }

    uint64_t GfxLowLevel::lastCompleted() {
        YR_GFX_TICK_ONLY(0);
        if(!ctx || !ctx->device) return 0;
        ctx->gq.poll();   // 막지 않고 끝난 칸을 거둠(거둔 해제 대상은 다음 releaseFinished 가 판정)
        return ctx->gq.completed;
    }

    ID3D12DescriptorHeap* GfxLowLevel::getCbvSrvUavHeap() {
        return ctx && ctx->device ? ctx->cbvSrvGpu.blocks[0]->heap : nullptr;
    }

    ID3D12DescriptorHeap* GfxLowLevel::getSamplerHeap() {
        return ctx && ctx->device ? ctx->samplerRing.heap : nullptr;
    }

    void GfxLowLevel::forgetState() {}

    ID3D12GraphicsCommandList4* GfxLowLevel::getCommandList(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->list) { YR_DEBUG_ALERT("GfxLowLevel::getCommandList(RenderPass) outside recording"); return nullptr; }
        return p->list;
    }

    ID3D12GraphicsCommandList4* GfxLowLevel::getCommandList(const ComputePass& pass) {
        auto d = static_cast<const ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::getCommandList(ComputePass) outside recording"); return nullptr; }
        return d->cmd;
    }

    ID3D12Resource* GfxLowLevel::getColorResource(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorResource index", i, "out of range; the pass has", p->colorCount, "color targets"); return nullptr; }
        if(p->colors[i]) return static_cast<const TextureObject*>(p->colors[i].get())->resource;
        if(!p->screenResource) YR_DEBUG_ALERT("GfxLowLevel::getColorResource of the screen pass outside recording");
        return p->screenResource;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GfxLowLevel::getRtv(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return {}; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getRtv index", i, "out of range; the pass has", p->colorCount, "color targets"); return {}; }
        if(!(p->screen && i == 0)) return ctx->rtvCpu.cpu(p->rtv, i);
        if(!p->screenResource) { YR_DEBUG_ALERT("GfxLowLevel::getRtv of the screen pass outside recording"); return {}; }
        return p->screenRtv;
    }

    ID3D12Resource* GfxLowLevel::getDepthResource(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        // 깊이 첨부(표본 > 1 이면 MSAA 본체 — 결과는 패스 뒤에 resolve 됨)
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDepthResource: the pass has no depth target"); return nullptr; }
        return static_cast<const TextureObject*>(p->depthAttachment().get())->resource;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GfxLowLevel::getDsv(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return {}; }
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDsv: the pass has no depth target"); return {}; }
        return ctx->dsvCpu.cpu(p->dsv, 0);
    }

    D3D12_RESOURCE_STATES GfxLowLevel::getState(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return D3D12_RESOURCE_STATE_COMMON; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getState index", i, "out of range; the pass has", p->colorCount, "color targets"); return D3D12_RESOURCE_STATE_COMMON; }
        // 텍스처 타깃(spec-38 GB①): 그 하위 자원의 상태 — 기록 중이면 그리기 상태, 밖이면 텍스처의 노드 밖 상태
        if(p->textureTarget[i] && p->list) return D3D12_RESOURCE_STATE_RENDER_TARGET;
        if(!(p->screen && i == 0)) return static_cast<const TextureObject*>(p->colors[i].get())->state;
        // 화면 패스: 백버퍼는 record 동안만 RENDER_TARGET 이고, 그 밖은 화면 노드의 것(PRESENT)
        if(!p->screenResource) { YR_DEBUG_ALERT("GfxLowLevel::getState of the screen pass outside recording"); return D3D12_RESOURCE_STATE_COMMON; }
        return D3D12_RESOURCE_STATE_RENDER_TARGET;
    }

    D3D12_RESOURCE_STATES GfxLowLevel::getDepthState(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return D3D12_RESOURCE_STATE_COMMON; }
        if(!p->depthAttachment()) { YR_DEBUG_ALERT("GfxLowLevel::getDepthState: the pass has no depth target"); return D3D12_RESOURCE_STATE_COMMON; }
        if(p->textureTarget[RenderPassObject::DEPTH_TARGET] && p->list) return D3D12_RESOURCE_STATE_DEPTH_WRITE;   // 텍스처 타깃(spec-38 GB①)
        return static_cast<const TextureObject*>(p->depthAttachment().get())->state;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->list) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        p->root = nullptr;
        for(RenderPassObject::BoundSet& b : p->bound) b = RenderPassObject::BoundSet{};
        p->boundVertex = p->boundInstance = p->boundIndex = 0;
        // 힙은 엔진이 명령 목록을 열 때 한 번만 묶으므로(open) 여기서 다시 묶음
        ID3D12DescriptorHeap* heaps[] = { ctx->cbvSrvGpu.blocks[0]->heap, ctx->samplerRing.heap };
        p->list->SetDescriptorHeaps(2, heaps);
    }

    void GfxLowLevel::forgetState(ComputePass& pass) {
        auto d = static_cast<ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(ComputePass) outside recording"); return; }
        d->pipeline = nullptr;
        d->root = nullptr;
        for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
        ID3D12DescriptorHeap* heaps[] = { ctx->cbvSrvGpu.blocks[0]->heap, ctx->samplerRing.heap };
        d->cmd->SetDescriptorHeaps(2, heaps);
    }

    ID3D12Resource* GfxLowLevel::getResource(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return nullptr; }
        return b->copies[b->current].resource;
    }

    ID3D12Resource* GfxLowLevel::getResource(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return nullptr; }
        return b->copies[b->current].resource;
    }

    ID3D12Resource* GfxLowLevel::getResource(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->copies[b->current].resource;
    }

    D3D12MA::Allocation* GfxLowLevel::getAllocation(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return nullptr; }
        return b->copies[b->current].alloc;
    }

    D3D12MA::Allocation* GfxLowLevel::getAllocation(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return nullptr; }
        return b->copies[b->current].alloc;
    }

    D3D12MA::Allocation* GfxLowLevel::getAllocation(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->copies[b->current].alloc;
    }

    uint64_t GfxLowLevel::getIndexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexCapacity ? b->indexOffset : 0;
    }

    ID3D12Resource* GfxLowLevel::getResource(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->resource;
    }

    D3D12MA::Allocation* GfxLowLevel::getAllocation(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->alloc;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GfxLowLevel::getSrvDescriptor(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return {}; }
        return t->srv.block ? ctx->srvCpu.cpu(t->srv, 0) : D3D12_CPU_DESCRIPTOR_HANDLE{};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GfxLowLevel::getUavDescriptor(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return {}; }
        return t->uav.block ? ctx->srvCpu.cpu(t->uav, 0) : D3D12_CPU_DESCRIPTOR_HANDLE{};
    }

    D3D12_RESOURCE_STATES GfxLowLevel::getState(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return D3D12_RESOURCE_STATE_COMMON; }
        if(t->target) { YR_DEBUG_ALERT("GfxLowLevel::getState: a render pass target follows its pass; use getState(pass, i) or getDepthState(pass)"); return D3D12_RESOURCE_STATE_COMMON; }
        return t->state;   // renderTarget 깊이(spec-38 GB①)는 셰이더 읽기, 그 밖은 COMMON
    }

    D3D12_RESOURCE_STATES GfxLowLevel::getState(const ComputePass& pass, const Texture& texture) {
        auto d = static_cast<const ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::getState(ComputePass, Texture) outside recording"); return D3D12_RESOURCE_STATE_COMMON; }
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return D3D12_RESOURCE_STATE_COMMON; }
        if(t->target) { YR_DEBUG_ALERT("GfxLowLevel::getState: a render pass target follows its pass; use getState(pass, i) or getDepthState(pass)"); return D3D12_RESOURCE_STATE_COMMON; }
        for(const SetObject::StorageUse& u : d->states) {
            if(u.resource == t->resource) return u.state;
        }
        return D3D12_RESOURCE_STATE_COMMON;
    }

    D3D12_RESOURCE_STATES GfxLowLevel::getState(const ComputePass& pass, const StorageBuffer& buffer) {
        auto d = static_cast<const ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->cmd) { YR_DEBUG_ALERT("GfxLowLevel::getState(ComputePass, StorageBuffer) outside recording"); return D3D12_RESOURCE_STATE_COMMON; }
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return D3D12_RESOURCE_STATE_COMMON; }
        if(!b->fixed) return D3D12_RESOURCE_STATE_GENERIC_READ;   // 갱신 가능 사본은 UPLOAD 힙
        for(const SetObject::StorageUse& u : d->states) {
            if(u.resource == b->copies[0].resource) return u.state;
        }
        return D3D12_RESOURCE_STATE_COMMON;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GfxLowLevel::getSamplerDescriptor(const Sampler& sampler) {
        auto s = static_cast<const SamplerObject*>(sampler.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale Sampler handle"); return {}; }
        return ctx->samplerCpu.cpu(s->descriptor, 0);
    }

    ID3D12PipelineState* GfxLowLevel::getPipelineState(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->pso;
    }

    ID3D12RootSignature* GfxLowLevel::getRootSignature(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->root->rootSignature;
    }

    ID3D12PipelineState* GfxLowLevel::getPipelineState(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        return p->pso;
    }

    ID3D12RootSignature* GfxLowLevel::getRootSignature(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        return p->root->rootSignature;
    }

    GfxLowLevel::RootParameters GfxLowLevel::getRootParameters(const Pipeline& pipeline, uint32_t set) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return {}; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getRootParameters set out of range:", set); return {}; }
        const RootSignatureEntry::SetParams& sp = p->root->params[set];
        return { sp.table, sp.samplerTable, sp.firstDynamic, sp.firstDynamicStorage };
    }

    GfxLowLevel::RootParameters GfxLowLevel::getRootParameters(const ComputePipeline& pipeline, uint32_t set) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return {}; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getRootParameters set out of range:", set); return {}; }
        const RootSignatureEntry::SetParams& sp = p->root->params[set];
        return { sp.table, sp.samplerTable, sp.firstDynamic, sp.firstDynamicStorage };
    }

    int32_t GfxLowLevel::getPushParameter(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        return p->root->pushParam;
    }

    int32_t GfxLowLevel::getPushParameter(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return -1; }
        return p->root->pushParam;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GfxLowLevel::getDescriptorTable(const ShaderResourceSet& set) {
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return {}; }
        SetObject::Variant v{};
        const HRESULT hr = s->current(&v);
        if(FAILED(hr)) { YR_DEBUG_ALERT("GfxLowLevel::getDescriptorTable: failed to make the current variant:", static_cast<int64_t>(hr)); return {}; }
        return v.range.block ? ctx->cbvSrvGpu.gpu(v.range, 0) : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }
}

// =====================================================================
// 렌더 패스 사슬·서브패스 노드 (spec-06f S7a) — 폴백
// =====================================================================
//
// 엮지 않습니다(supports(SUBPASS) 거짓). 첨부는 텍스처이고, 서브패스마다 패스 하나(passes[k])를 사슬의 내부 노드(nodes[k])가 패스 노드
// 실행 그대로 돕니다(병렬 표시·제출 묶음도 같음). 서브패스 패스는 그 서브패스가 쓰는 첨부만 RTV·DSV 로 묶고(칸 = 첨부 번호, 빈칸은 null RTV
// 에 접근 없음), 불러오기·저장은
//   처음 쓰는(앞 서브패스가 쓰지도 읽지도 않은) 서브패스: 사슬의 load / 그 뒤: LOAD
//   뒤 서브패스가 쓰지도 읽지도 않는 마지막 서브패스: 사슬의 store(sampledAfter 면 STORE) / 그 앞: STORE
// 입니다. 입력으로 읽는 첨부는 SRV(셰이더의 텍스처 판 — 같은 픽셀 texelFetch)입니다.
// 상태: 패스 객체마다 상태를 따라가는 D3D12 패스와 달리 첨부를 여러 패스가 나눠 쓰므로, 사슬이 늘 처음부터 끝까지 도는 것(닫을 때 남은
// 서브패스도 돌림)에 기대 서브패스마다 정적으로 정합니다. 쓰는 서브패스는 닫을 때 뒤 서브패스가 읽는(마지막으로 쓰는 것이면 사슬 뒤에
// 읽거나 사슬 안 어디서든 읽는) 첨부를 셰이더 읽기로 넘기고(chainReadAfter), 그 밖은 RENDER_TARGET 으로 둡니다. 쓰는 서브패스가 열 때의
// 상태(chainBefore)는 앞에서 마지막으로 쓴 서브패스가 남긴 것, 없으면 사슬의 쉼 상태(마지막으로 쓴 서브패스가 남긴 것 = 만들 때 상태)입니다.
// 순서 알림은 엮인 백엔드와 같습니다(어긋나면 로그, 열린 사슬은 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫음).
namespace yr {
    namespace {
        void ChainObject::runSubpass(uint32_t k, PassRecorder* r, bool parallel) {
            auto rp = static_cast<RenderPassObject*>(passes[k].get());
            rp->chainRun = true;
            nodes[k]->run(r, parallel);
            rp->chainRun = false;
        }

        /// 앱이 쥔 서브패스 패스와 그것을 도는 내부 노드도 제자리에 둡니다.
        bool ChainObject::takeBody(D3D12Object* o) {
            auto f = static_cast<ChainObject*>(o);
            RenderPass keptPasses[MAX_SUB];
            UniquePtr<ChainPassGraph> keptNodes[MAX_SUB];
            for(uint32_t k = 0; k < MAX_SUB; ++k) {
                keptPasses[k] = std::move(passes[k]);
                keptNodes[k] = std::move(nodes[k]);
            }
            *this = std::move(*f);
            *f = ChainObject{};
            for(uint32_t k = 0; k < MAX_SUB; ++k) {
                if(!keptPasses[k]) continue;
                nodes[k].reset();   // 새 패스의 참조를 하나로
                detail::moveIntoLost(keptPasses[k].get(), passes[k].get());
                static_cast<RenderPassObject*>(keptPasses[k].get())->chain = this;
                passes[k] = std::move(keptPasses[k]);
                nodes[k] = std::move(keptNodes[k]);
            }
            return true;
        }

        void ChainObject::close() {
            if(next == 0) return;
            RenderPassChain keep;   // 닫는 동안 살려 둠(마지막 참조가 열린 사슬 표시였을 수 있음)
            if(ctx->openChain == this) {
                keep = std::move(ctx->openChainRef);
                ctx->openChainRef = RenderPassChain{};
                ctx->openChain = nullptr;
            }
            const uint32_t from = next;
            next = 0;
            if(!isCurrent()) return;
            for(uint32_t k = from; k < layout.subpassCount; ++k) runSubpass(k, nullptr, false);
            YR_CAPTURE(captureChainContents(this);)
        }
    }

    void detail::flushGraphicsFrame() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {
            LOGWITH("the frame ended while a render pass chain ran only part of its subpasses; closing the chain");
            ctx->openChain->close();
        }
        submitPending();
    }

    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!deviceReady()) return {};
        collectRetired();

        // ---- 검사: 구성(공용), 크기 한도, 포맷과 용도(입력으로 읽는 첨부는 텍스처로 읽음) ----
        // 사슬 첨부는 텍스처 타깃(spec-38 GB①)이 될 수 없음
        bool textureGiven = static_cast<bool>(o.depth.texture);
        for(const RenderPassCreationOptions::ColorTarget& c : o.color) textureGiven = textureGiven || c.texture;
        if(textureGiven) {
            LOGWITH("A render pass chain attachment cannot be a texture target");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        detail::ChainLayout layout;
        if(!detail::ChainLayout::build(o, &layout)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 사슬 MSAA(spec-04q G9c-b): 결과는 색 평균만, 본체를 남기거나 이어 쓰기(LOAD)·깊이 결과는 아직 없음(Vulkan·D3D11 과 같음)
        const uint32_t samples = layout.samples;
        if(samples > 1) {
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                const RenderPassCreationOptions::ColorTarget& c = o.color[a];
                if(c.format == TextureFormat::NONE) continue;
                if(((layout.resolveMask >> a) & 1u) && c.resolve != ColorResolve::AVERAGE) {
                    LOGWITH("Render pass chain: a multisampled chain resolves colors by AVERAGE only (attachment", a, ")");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
                    return {};
                }
                if(c.keepSamples || c.load == LoadOp::LOAD) {
                    LOGWITH("Render pass chain: a multisampled chain keeps no sample bodies (keepSamples/LOAD, attachment", a, ")");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                    return {};
                }
                if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
                    return {};
                }
            }
            const RenderPassCreationOptions::DepthTarget& d = o.depth;
            if(d.format != TextureFormat::NONE) {
                if(d.store == StoreOp::STORE || d.sampledAfter || d.copySource || d.keepSamples || d.load == LoadOp::LOAD) {
                    LOGWITH("Render pass chain: a multisampled chain has no depth result (store/sampledAfter/copySource/keepSamples/LOAD)");
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                    return {};
                }
                if(!supportsFormat(d.format, FormatUsage::DEPTH_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
                    return {};
                }
            }
        }
        if(o.width > ctx->gfxLimits.maxTargetWidth || o.height > ctx->gfxLimits.maxTargetHeight) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TARGET_SIZE);
            return {};
        }
        constexpr uint32_t MAX_COLOR = TargetLayout::MAX_COLOR_TARGETS;
        const uint32_t count = layout.subpassCount;
        uint32_t inputs = 0;   // 어느 서브패스든 입력으로 읽는 첨부(비트 MAX_COLOR = 깊이, CHAIN_INPUT_DEPTH_BIT)
        for(uint32_t k = 0; k < count; ++k) inputs |= layout.subpasses[k].inputMask;
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            const RenderPassCreationOptions::ColorTarget& c = o.color[a];
            if(c.format == TextureFormat::NONE) continue;
            if(isDepthFormat(c.format) || toDxgiFormat(c.format) == DXGI_FORMAT_UNKNOWN) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(formatBaseType(c.format) != ShaderBaseType::FLOAT) {   // 정수 포맷은 사슬에 아직 없음(spec-04r G10c — 단일 패스만)
                LOGWITH("Render pass chain: integer color formats are not supported in chains");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if((c.sampledAfter || ((inputs >> a) & 1u)) && !supportsFormat(c.format, FormatUsage::SAMPLED)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
                return {};
            }
            if(c.copySource) {   // 사슬 첨부의 복사·읽기는 아직 없음
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
                return {};
            }
        }
        const RenderPassCreationOptions::DepthTarget& dt = o.depth;
        const bool hasDepth = dt.format != TextureFormat::NONE;
        if(hasDepth && !isDepthFormat(dt.format)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(hasDepth && !supportsFormat(dt.format, FormatUsage::DEPTH_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_DEPTH_TARGET);
            return {};
        }
        if(hasDepth && (dt.sampledAfter || (inputs & detail::CHAIN_INPUT_DEPTH_BIT)) && !supportsFormat(dt.format, FormatUsage::SAMPLED)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        if(dt.stencilSampledAfter) {   // 사슬 첨부의 스텐실 읽기는 두지 않음(spec-38 GB④)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_SAMPLING);
            return {};
        }
        if(hasDepth && dt.copySource) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::COPY_SOURCE);
            return {};
        }

        // ---- 정적 상태(절 머리): 첨부마다 쓰는 서브패스가 닫을 때 셰이더 읽기로 넘길지, 열 때의 상태, 쉼 상태 ----
        uint32_t readAfter[RenderPassChainCreationOptions::MAX_SUBPASSES]{};   // [k] 비트 a: k 가 a 를 쓰고 닫을 때 셰이더 읽기로
        bool depthReadAfter[RenderPassChainCreationOptions::MAX_SUBPASSES]{};
        D3D12_RESOURCE_STATES rest[MAX_COLOR + 1]{};                           // 칸 MAX_COLOR = 깊이
        for(uint32_t a = 0; a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            const D3D12_RESOURCE_STATES drawState = isDepth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
            // 깊이: DSV 를 붙이는 서브패스(READ_WRITE·READ_ONLY)가 "쓰는" 쪽, 깊이 입력(INPUT — inputMask 의 비트 MAX_COLOR)이 읽는 쪽
            auto writes = [&](uint32_t k) {
                return isDepth ? layout.subpasses[k].depth == SubpassDepth::READ_WRITE || layout.subpasses[k].depth == SubpassDepth::READ_ONLY
                               : ((layout.subpasses[k].colorMask >> a) & 1u) != 0;
            };
            auto reads = [&](uint32_t k) { return ((layout.subpasses[k].inputMask >> a) & 1u) != 0; };
            const bool sampledAfter = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);   // 표본 > 1 이면 결과가 읽힘
            uint32_t last = UINT32_MAX;
            for(uint32_t k = 0; k < count; ++k) if(writes(k)) last = k;
            bool readAnywhere = false;
            for(uint32_t k = 0; k < count; ++k) readAnywhere = readAnywhere || reads(k);
            for(uint32_t k = 0; k < count; ++k) {
                if(!writes(k)) continue;
                bool readLater = false;
                for(uint32_t j = k + 1; j < count; ++j) readLater = readLater || reads(j);
                const bool toRead = readLater || (k == last && (sampledAfter || readAnywhere));
                if(isDepth) depthReadAfter[k] = toRead;
                else if(toRead) readAfter[k] |= 1u << a;
            }
            const bool restRead = last == UINT32_MAX ? (sampledAfter || readAnywhere)
                : (isDepth ? depthReadAfter[last] : ((readAfter[last] >> a) & 1u) != 0);
            rest[a] = restRead ? SHADER_READ : drawState;
        }

        auto c = makeUnique<ChainObject>();
        c->options = o;
        c->layout = layout;
        c->layoutId = detail::ChainLayout::intern(layout);

        // ---- 첨부 이미지: 텍스처 객체(쉼 상태로 만듦). sampledAfter·입력이면 SRV, 깊이를 읽으면 TYPELESS — RenderPassObject::makeTarget 과 같음 ----
        HRESULT hr = S_OK;
        const ChainObject* const revived = revivingChain;   // 되살리는 사슬(spec-62): 첨부 텍스처는 이미 제자리에서 살아났음
        for(uint32_t a = 0; a <= MAX_COLOR && SUCCEEDED(hr); ++a) {
            const bool isDepth = a == MAX_COLOR;
            const TextureFormat format = isDepth ? dt.format : o.color[a].format;
            if(format == TextureFormat::NONE) continue;
            if(revived) {
                (isDepth ? c->depth : c->colors[a]) = isDepth ? revived->depth : revived->colors[a];
                continue;
            }
            const bool sampledAfter = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);
            const bool sampled = sampledAfter || ((inputs >> a) & 1u);   // 깊이는 a = MAX_COLOR(깊이 입력)
            const DXGI_FORMAT viewFormat = toDxgiFormat(format);
            DXGI_FORMAT resourceFormat = viewFormat, srvFormat = viewFormat;
            if(isDepth && sampled) {
                resourceFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32_TYPELESS;
                srvFormat = format == TextureFormat::D24_UNORM_S8_UINT ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT;
            }
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = o.width;
            rd.Height = o.height;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.Format = resourceFormat;
            rd.SampleDesc.Count = samples;
            rd.SampleDesc.Quality = samples > 1 ? D3D12_STANDARD_MULTISAMPLE_PATTERN : 0;   // 파이프라인(createPipeline)·패스 타깃과 같은 표준 패턴
            rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            rd.Flags = isDepth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            if(isDepth && !sampled) rd.Flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = viewFormat;
            if(isDepth) clear.DepthStencil = { dt.clearDepth, static_cast<UINT8>(dt.clearStencil) };
            else for(int k = 0; k < 4; ++k) clear.Color[k] = o.color[a].clear[k];
            D3D12MA::ALLOCATION_DESC ad{};
            ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
            ad.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;
            auto t = makeUnique<TextureObject>();
            t->format = viewFormat;
            t->width = o.width;
            t->height = o.height;
            t->target = true;
            t->engineFormat = format;
            t->state = rest[a];   // 사슬이 끝난 뒤의 상태(캡처가 읽음 — 서브패스의 전이는 chainBefore 를 봄)
            hr = ctx->memory->CreateResource(&ad, &rd, rest[a], &clear, &t->alloc, IID_NULL, nullptr);
            if(FAILED(hr)) break;
            t->resource = t->alloc->GetResource();
            D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
            if(sampled) {
                hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
                if(FAILED(hr)) break;
                vd.Format = srvFormat;
                vd.ViewDimension = samples > 1 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
                vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                vd.Texture2D.MipLevels = 1;
                ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
            }
            if(sampledAfter) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) { hr = E_OUTOFMEMORY; break; }
            }
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(rd, rest[a], &clear, sampled ? &vd : nullptr);
            (isDepth ? c->depth : c->colors[a]) = Texture(adopt(std::move(t)));
        }
        // ---- resolve 결과(표본 > 1, layout.resolveMask): 단일 표본 색(sampledAfter 면 SRV·기본 샘플러, 셰이더 읽기 상태로 만듦) ----
        for(uint32_t a = 0; a < MAX_COLOR && SUCCEEDED(hr); ++a) {
            if(!((layout.resolveMask >> a) & 1u)) continue;
            if(revived) {
                c->results[a] = revived->results[a];
                continue;
            }
            const bool sampledAfter = o.color[a].sampledAfter;
            const DXGI_FORMAT viewFormat = toDxgiFormat(o.color[a].format);
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            rd.Width = o.width;
            rd.Height = o.height;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.Format = viewFormat;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = viewFormat;
            for(int k = 0; k < 4; ++k) clear.Color[k] = o.color[a].clear[k];
            D3D12MA::ALLOCATION_DESC ad{};
            ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
            ad.Flags = D3D12MA::ALLOCATION_FLAG_COMMITTED;
            auto t = makeUnique<TextureObject>();
            t->format = viewFormat;
            t->width = o.width;
            t->height = o.height;
            t->target = true;
            const D3D12_RESOURCE_STATES initial = sampledAfter ? SHADER_READ : D3D12_RESOURCE_STATE_RESOLVE_DEST;
            hr = ctx->memory->CreateResource(&ad, &rd, initial, &clear, &t->alloc, IID_NULL, nullptr);
            if(FAILED(hr)) break;
            t->resource = t->alloc->GetResource();
            t->state = initial;
            t->engineFormat = o.color[a].format;
            D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
            if(sampledAfter) {
                hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
                if(FAILED(hr)) break;
                vd.Format = viewFormat;
                vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                vd.Texture2D.MipLevels = 1;
                ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) { hr = E_OUTOFMEMORY; break; }
            }
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(rd, initial, &clear, sampledAfter ? &vd : nullptr);
            c->results[a] = Texture(adopt(std::move(t)));
        }
        uint32_t lastWrite[MAX_COLOR];   // 색 첨부 a 를 마지막으로 쓰는 서브패스(resolve 자리)
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            lastWrite[a] = UINT32_MAX;
            for(uint32_t k = 0; k < count; ++k) if((layout.subpasses[k].colorMask >> a) & 1u) lastWrite[a] = k;
        }

        // ---- 서브패스마다 패스: 그 서브패스가 쓰는 첨부의 RTV(빈칸 null RTV)·DSV, 불러오기·저장과 정적 상태는 절 머리의 규칙 ----
        for(uint32_t k = 0; k < count && SUCCEEDED(hr); ++k) {
            const detail::ChainLayout::Subpass& sp = layout.subpasses[k];
            uint32_t earlier = 0, later = 0;   // 앞·뒤 서브패스가 쓰거나 읽는 색 첨부
            bool depthEarlier = false, depthLater = false;
            for(uint32_t j = 0; j < count; ++j) {
                const uint32_t uses = layout.subpasses[j].colorMask | layout.subpasses[j].inputMask;
                const bool depthUse = layout.subpasses[j].depth != SubpassDepth::NONE;
                if(j < k) { earlier |= uses; depthEarlier = depthEarlier || depthUse; }
                if(j > k) { later |= uses; depthLater = depthLater || depthUse; }
            }
            auto p = makeUnique<RenderPassObject>();
            p->options.width = o.width;
            p->options.height = o.height;
            p->options.depth = dt;
            p->depth = c->depth;
            p->colorCount = MAX_COLOR;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->chain = c.get();
            p->chainWrites = sp.colorMask;
            p->chainInputs = sp.inputMask;
            p->chainDepth = sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY;   // 깊이 입력은 DSV 없이 SRV
            p->chainReadAfter = readAfter[k];
            p->chainDepthReadAfter = depthReadAfter[k];
            hr = ctx->rtvCpu.allocate(ctx->device, MAX_COLOR, &p->rtv);
            if(SUCCEEDED(hr) && p->chainDepth) hr = ctx->dsvCpu.allocate(ctx->device, 1, &p->dsv);
            if(FAILED(hr)) break;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                if(revived && ct.load == LoadOp::LOAD && !((earlier >> a) & 1u)) {   // 처음 쓰거나 읽는 서브패스가 지움 값으로 시작
                    if((sp.colorMask >> a) & 1u) p->chainRestart |= 1u << a;
                    else if((sp.inputMask >> a) & 1u) p->chainRestartRead |= 1u << a;
                }
                if(!((sp.colorMask >> a) & 1u)) {   // 쓰지 않는 칸: null RTV(열 때 접근 없음)
                    D3D12_RENDER_TARGET_VIEW_DESC nd{};
                    nd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    nd.ViewDimension = samples > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : D3D12_RTV_DIMENSION_TEXTURE2D;
                    ctx->device->CreateRenderTargetView(nullptr, &nd, ctx->rtvCpu.cpu(p->rtv, a));
                    continue;
                }
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                // 표본 > 1: 본체는 뒤가 쓰거나 읽거나 여기서 resolve 하면 남김, resolve 는 닫을 때(chainResolve)
                const bool resolveHere = samples > 1 && ((layout.resolveMask >> a) & 1u) && lastWrite[a] == k;
                if(resolveHere) p->chainResolve[a] = c->results[a];
                ct.store = ((later >> a) & 1u) || resolveHere || (samples == 1 && ct.sampledAfter) ? StoreOp::STORE
                         : samples > 1 ? StoreOp::DISCARD : o.color[a].store;
                ctx->device->CreateRenderTargetView(static_cast<TextureObject*>(c->colors[a].get())->resource, nullptr, ctx->rtvCpu.cpu(p->rtv, a));
                // 열 때의 상태: 앞에서 마지막으로 쓴 서브패스가 남긴 것, 없으면 쉼 상태
                p->chainBefore[a] = rest[a];
                for(uint32_t j = 0; j < k; ++j) {
                    if((layout.subpasses[j].colorMask >> a) & 1u) p->chainBefore[a] = ((readAfter[j] >> a) & 1u) ? SHADER_READ : D3D12_RESOURCE_STATE_RENDER_TARGET;
                }
            }
            if(revived && hasDepth && dt.load == LoadOp::LOAD && !depthEarlier && sp.depth != SubpassDepth::NONE) {
                (p->chainDepth ? p->chainRestart : p->chainRestartRead) |= 1u << MAX_COLOR;
            }
            if(p->chainDepth) {
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
                D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
                dd.Format = toDxgiFormat(dt.format);
                dd.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                ctx->device->CreateDepthStencilView(static_cast<TextureObject*>(c->depth.get())->resource, &dd, ctx->dsvCpu.cpu(p->dsv, 0));
                p->chainDepthBefore = rest[MAX_COLOR];
                for(uint32_t j = 0; j < k; ++j) {
                    const SubpassDepth dj = layout.subpasses[j].depth;
                    if(dj == SubpassDepth::READ_WRITE || dj == SubpassDepth::READ_ONLY) p->chainDepthBefore = depthReadAfter[j] ? SHADER_READ : D3D12_RESOURCE_STATE_DEPTH_WRITE;
                }
            }
            c->passes[k] = RenderPass(adopt(std::move(p)));
            c->nodes[k] = makeUnique<ChainPassGraph>(c->passes[k]);
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        RenderPassChain created(adopt(std::move(c)));
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPassChain::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D12Object*>(get())->dispose();
    }

    uint32_t RenderPassChain::width() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->options.width;
    }

    uint32_t RenderPassChain::height() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->options.height;
    }

    uint32_t RenderPassChain::subpassCount() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return 0; }
        return c->layout.subpassCount;
    }

    RenderPass RenderPassChain::pass(uint32_t subpass) const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || subpass >= c->layout.subpassCount) return {};
        return c->passes[subpass];
    }

    Texture RenderPassChain::colorTarget(uint32_t i) const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || i >= TargetLayout::MAX_COLOR_TARGETS || !c->options.color[i].sampledAfter) return {};
        return c->layout.samples > 1 ? c->results[i] : c->colors[i];   // 표본 > 1 이면 resolve 결과(spec-04q G9c)
    }

    Texture RenderPassChain::depthTarget() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || !c->options.depth.sampledAfter) return {};
        return c->depth;
    }

    bool RenderPassChain::merged() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPassChain handle"); }
        return false;
    }

    void SubpassGraph::execute() {
        if(!ctx || !ctx->device) return;
        auto c = static_cast<ChainObject*>(chain.get());
        if(!c || !c->isCurrent()) return;
        if(subpass >= c->layout.subpassCount) {
            YR_DEBUG_ALERT("SubpassGraph: subpass", subpass, "is outside its render pass chain");
            return;
        }
        // ---- 순서(yr_gfx_pass.h 사슬 절): 다른 사슬이 열려 있으면 닫고, 번호가 다음 것이 아니면 열린 사슬을 닫고 0 이 아니면 건너뜀 ----
        if(ctx->openChain && ctx->openChain != c) {
            LOGWITH("a subpass node of another chain ran inside an open render pass chain; closing that chain");
            ctx->openChain->close();
        }
        if(subpass != c->next) {
            if(c->next != 0) {
                LOGWITH("render pass chain: subpass", subpass, "ran while subpass", c->next, "was expected; closing the chain");
                c->close();
            }
            if(subpass != 0) {
                LOGWITH("render pass chain: subpass", subpass, "ran without the earlier subpasses; skipped");
                return;
            }
        }
        // ---- 열린 사슬 표시(마지막 서브패스면 닫힘) 뒤 서브패스 하나를 패스로(병렬 표시를 따름) ----
        c->next = subpass + 1 < c->layout.subpassCount ? subpass + 1 : 0;
        if(c->next != 0 && ctx->openChain != c) {
            ctx->openChain = c;
            ctx->openChainRef = chain;
        }
        else if(c->next == 0 && ctx->openChain == c) {
            ctx->openChain = nullptr;
            ctx->openChainRef = RenderPassChain{};   // 이 노드가 참조를 쥐므로 놓이지 않음
        }
#if YR_GPU_PROFILE
        if(auto sp = static_cast<RenderPassObject*>(c->passes[subpass].get())) sp->profileChainName = debugName();
#endif
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::SUBPASS, debugName(), isParallel() && ctx->pool);
        if(subpass == 0) c->captureNode = nullptr;
        if(detail::gpuCaptureWants(captureNode)) {
            c->captureNode = captureNode;
            c->captureEpoch = detail::gpuCaptureEpoch();
        }
        ctx->captureSubpassNode = captureNode;   // 안쪽 PassGraph 의 기록 몸통이 닫음
#endif
        c->runSubpass(subpass, recorder, isParallel());
        YR_CAPTURE(ctx->captureSubpassNode = nullptr; if(c->next == 0) captureChainContents(c);)
    }

    // =====================================================================
    // 되살리기 (spec-62 3·4단계)
    // =====================================================================
    //
    // Vulkan 과 같은 꼴입니다(그쪽 머리말). 잃은 객체(lost 목록)의 GPU 쪽을 제자리에 다시 만듭니다. 다른 자원 없이 만들 수 있는 것은
    // reviveGraphicsObjects 가, 다른 자원을 든 것은 그 자원이 모두 살아난 뒤 reviveResourceSets 가 합니다. GPU 가 쓴 내용은 돌아오지 않습니다.

    bool detail::isLostObject(const GfxObject* o) noexcept { return o && !static_cast<const D3D12Object*>(o)->isCurrent(); }

    bool detail::moveIntoLost(GfxObject* lostObject, GfxObject* freshObject) {
        auto l = static_cast<D3D12Object*>(lostObject), f = static_cast<D3D12Object*>(freshObject);
        if(!l || !f || !(ctx && ctx->device) || l->isCurrent() || !f->isCurrent() || f->refs != 1 || !l->takeBody(f)) return false;
        // 묶음 안에서 만든 것: 제출 번호를 받을 객체와 밉을 채울 텍스처도 바꿈
        for(D3D12Object*& o : ctx->upload.stamps) if(o == f) o = l;
        for(MipChain& m : ctx->upload.mipChains) if(m.texture == f) m.texture = l;
        l->uploadSerial = f->uploadSerial;
        l->graphicsUse = f->graphicsUse;
        f->uploadSerial = f->graphicsUse = 0;
        ctx->live.revive(l, lost, ctx->generation);
        return true;
    }

    void detail::reviveGraphicsObjects() {
        if(!ctx || !ctx->device || !lost.head) return;
        const UploadBatch batch;   // 올리기를 한 번에 제출
        Array<D3D12Object*> todo;   // 되살리면 목록에서 빠지므로 먼저 모음
        // 1. CPU 사본이 있는 버퍼와 0 으로 시작한 고정 버퍼. 옛 디바이스의 번호가 남지 않게 사본 칸을 새로 씁니다.
        bool indirect = false;
        for(D3D12Object* o = lost.head; o; o = o->liveNext) {
            auto b = dynamic_cast<BufferObject*>(o);
            if(!b || (b->shadow.empty() && !b->zeroed)) continue;
            todo.pushBack(o);
            indirect = indirect || b->indirect;
        }
        if(indirect) {   // 간접 그리기의 명령 서명은 createStorageBuffer 가 디바이스마다 처음 한 번 만듦
            StorageBufferCreationOptions io;
            io.size = sizeof(DrawIndexedIndirectArgs);
            io.fixed = false;
            io.indirect = true;
            const StorageBuffer once = Graphics::createStorageBuffer(io);
        }
        for(D3D12Object* o : todo) {
            auto b = static_cast<BufferObject*>(o);
            BufferCopy c{};
            c.vertexCount = b->copies[b->current].vertexCount;
            c.indexCount = b->copies[b->current].indexCount;
            o->uploadSerial = o->graphicsUse = 0;
            HRESULT hr = createBufferCopy(b->size, !b->fixed, &c, b->writable);
            if(SUCCEEDED(hr) && b->fixed) {
                Array<uint8_t> zeros;
                if(b->zeroed) zeros.assign(static_cast<size_t>(b->size), 0);
                const UploadRegion region{ b->zeroed ? zeros.data() : b->shadow.data(), 0, b->size };
                hr = recordUpload(b, c.resource, &region, 1);
                if(FAILED(hr)) release(c.alloc);
            }
            if(FAILED(hr)) {
                setGfxResult(toResult(hr), hr);
                continue;
            }
            if(!b->fixed) writeCopy(c, 0, b->shadow.data(), b->size);
            for(BufferCopy& old : b->copies) old = BufferCopy{};
            b->copies[0] = c;
            b->copyCount = 1;
            b->current = 0;
            ctx->live.revive(o, lost, ctx->generation);
        }
        // 2. 샘플러. 옵션이 같은 잃은 것이 여럿일 수 있어, 있는 것을 돌려받지 않게 합치기 표를 잠시 비웁니다.
        todo.clear();
        for(D3D12Object* o = lost.head; o; o = o->liveNext) if(dynamic_cast<SamplerObject*>(o)) todo.pushBack(o);
        Array<D3D12Object*> table;
        table.swap(ctx->samplers);
        for(D3D12Object* o : todo) {
            const Sampler fresh = Graphics::createSampler(static_cast<SamplerObject*>(o)->options);
            if(fresh && moveIntoLost(o, fresh.get())) table.pushBack(o);
        }   // fresh 는 놓이며 표에서 스스로 빠짐
        table.swap(ctx->samplers);
        // 3. 재료가 있는 것(패스의 타깃 포함 — TargetRecipe). 렌더 타깃은 아직 그린 것이 없음.
        for(int order = 0; order < GfxRecipe::ORDERS; ++order) {
            todo.clear();
            for(D3D12Object* o = lost.head; o; o = o->liveNext) if(o->recipe && o->recipe->order == order) todo.pushBack(o);
            for(D3D12Object* o : todo) {
                if(!o->recipe->remake(o)) continue;
                auto t = dynamic_cast<TextureObject*>(o);
                if(t && (t->target || t->renderTarget)) t->noContent.assign(size_t(t->layers) * t->mipLevels, 1);
            }
        }
    }

    void detail::reviveResourceSets() {
        if(!ctx || !ctx->device || !lost.head) return;
        const UploadBatch batch;
        Array<D3D12Object*> todo;
        // 1. 스텐실 보기(SRV 하나) — 원래 텍스처가 살아난 뒤
        for(D3D12Object* o = lost.head; o; o = o->liveNext) {
            auto t = dynamic_cast<TextureObject*>(o);
            if(t && t->stencilOnly && !isLostObject(t->owner.get())) todo.pushBack(o);
        }
        for(D3D12Object* o : todo) {
            const Texture owner = static_cast<TextureObject*>(o)->owner;
            TextureObject* const made = createStencilView(owner);
            if(!made) continue;   // 결과는 createStencilView 가 남김
            if(moveIntoLost(o, made) && o->uploadSerial == UNSUBMITTED) ctx->upload.stamps.pushBack(o);
            made->dispose();   // 옮겼으면 빈 껍데기
        }
        // 2. 렌더 패스(텍스처 타깃은 주인이 다시 채울 수 있음)·사슬. 화면 패스는 화면 노드가 스스로, 사슬의 서브패스는 사슬과 함께.
        todo.clear();
        for(D3D12Object* o = lost.head; o; o = o->liveNext) {
            if(auto p = dynamic_cast<RenderPassObject*>(o)) {
                bool ok = !p->screen && !p->chain && !isLostObject(p->depth.get()) && !isLostObject(p->msaaDepth.get());
                for(uint32_t i = 0; i < p->colorCount; ++i) ok = ok && !isLostObject(p->colors[i].get()) && !isLostObject(p->msaaColors[i].get());
                if(ok) todo.pushBack(o);
            }
            else if(auto c = dynamic_cast<ChainObject*>(o)) {
                bool ok = !isLostObject(c->depth.get());
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ok = ok && !isLostObject(c->colors[i].get()) && !isLostObject(c->results[i].get());
                if(ok) todo.pushBack(o);
            }
        }
        for(D3D12Object* o : todo) {
            if(auto c = dynamic_cast<ChainObject*>(o)) {
                revivingChain = c;
                const RenderPassChain fresh = Graphics::createRenderPassChain(c->options);
                revivingChain = nullptr;
                if(fresh) moveIntoLost(o, fresh.get());
                continue;
            }
            revivingPass = static_cast<RenderPassObject*>(o);
            const RenderPass fresh = Graphics::createRenderPass(revivingPass->options);
            revivingPass = nullptr;
            if(fresh) moveIntoLost(o, fresh.get());
        }
        // 3. 복사 받는 쪽(내용 없음). 원본과 무관하게 크기·포맷만으로.
        todo.clear();
        for(D3D12Object* o = lost.head; o; o = o->liveNext) if(dynamic_cast<CopyTargetObject*>(o)) todo.pushBack(o);
        for(D3D12Object* o : todo) {
            auto c = static_cast<CopyTargetObject*>(o);
            TextureObject* made = nullptr;
            const HRESULT hr = c->allocate(&made);
            if(FAILED(hr)) {
                setGfxResult(toResult(hr), hr);
                continue;
            }
            const bool ok = !made || moveIntoLost(c->texture.get(), made);
            if(made) made->dispose();   // 옮겼으면 빈 껍데기
            if(!ok) continue;
            c->uploadSerial = c->graphicsUse = 0;
            ctx->live.revive(c, lost, ctx->generation);
        }
        // 4. 가속 구조. BLAS 는 메시가 다시 채워진 뒤, TLAS 는 바로(잇는 것은 다음 빌드 — ComputePass::build).
        todo.clear();
        for(D3D12Object* o = lost.head; o; o = o->liveNext) {
            auto a = dynamic_cast<AccelObject*>(o);
            if(a && !isLostObject(a->mesh.get())) todo.pushBack(o);
        }
        for(D3D12Object* o : todo) {
            auto a = static_cast<AccelObject*>(o);
            const AccelerationStructure fresh = a->kind == AccelerationStructureKind::BOTTOM_LEVEL ? Graphics::createBottomLevel(a->mesh, a->options)
                : Graphics::createTopLevel(a->capacity, TopLevelCreationOptions{ a->fastTrace });
            if(fresh) moveIntoLost(o, fresh.get());
        }
        // 5. 자원 표와 세트.
        todo.clear();
        for(D3D12Object* o = lost.head; o; o = o->liveNext) {
            auto s = dynamic_cast<SetObject*>(o);
            if(!s) continue;
            bool ok = true;
            for(const Array<UniformBuffer>* list : { &s->uniformBuffers, &s->dynamicUniformBuffers }) {
                for(const UniformBuffer& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Array<StorageBuffer>* list : { &s->storageBuffers, &s->dynamicStorageBuffers }) {
                for(const StorageBuffer& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Array<Texture>* list : { &s->textures, &s->storageTextures, &s->inputAttachments }) {
                for(const Texture& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Sampler& h : s->samplers) ok = ok && !isLostObject(h.get());
            for(const AccelerationStructure& h : s->accels) ok = ok && !isLostObject(h.get());
            if(ok) todo.pushBack(o);
        }
        for(D3D12Object* o : todo) {
            auto s = static_cast<SetObject*>(o);
            if(s->table) {   // 사본 하나를 새로 잡고 칸을 모두 다시 씀
                TableState& t = *s->table;
                const HRESULT hr = ctx->cbvSrvGpu.allocate(ctx->device, static_cast<uint32_t>(s->textures.size()), &t.copies[0].range);
                if(FAILED(hr)) {
                    setGfxResult(toResult(hr), hr);
                    continue;
                }
                t.copies[0].lastUse = t.copies[0].version = 0;
                t.copyCount = 1;
                t.current = 0;
                t.slots.reclaim(UINT64_MAX);   // 옛 디바이스의 번호로 기다리던 비운 칸
                writeTableCopy(s, t.copies[0]);
            }
            // 변형은 처음 묶을 때 만듦(SetObject::current). 상태를 맞출 저장 리소스는 새 리소스로(createShaderResourceSet 과 같음)
            s->storageUses.clear();
            for(const Texture& h : s->textures) {
                auto t = static_cast<const TextureObject*>(h.get());
                if(!s->table && t->storage) s->storageUses.pushBack({ t->resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE });
            }
            for(uint32_t dynamicSlot = 0; dynamicSlot < 2; ++dynamicSlot) {
                const bool slotWrites = !(s->layout.readonlyStorage & (dynamicSlot ? 2u : 1u));
                for(const StorageBuffer& h : dynamicSlot ? s->dynamicStorageBuffers : s->storageBuffers) {
                    auto b = static_cast<const BufferObject*>(h.get());
                    if(!b->writable) continue;
                    s->storageUses.pushBack({ b->copies[0].resource,
                        slotWrites ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE });
                }
            }
            const bool readOnly = s->layout.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY);
            for(const Texture& h : s->storageTextures) {
                s->storageUses.pushBack({ static_cast<const TextureObject*>(h.get())->resource,
                    readOnly ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS });
            }
            s->graphicsUse = 0;
            ctx->live.revive(s, lost, ctx->generation);
        }
    }


#if YR_GPU_PROFILE
    // 디버그 이름(spec-29 GT ③b): 종류마다 지금 있는 원래 핸들. 패스가 만든 타깃 텍스처는 제 이름이 없으면 패스 이름으로.
    namespace {
        /// 원래 핸들 하나에 name(비었거나 모듈이 없으면 아무것도 안 함).
        template<class H> void nameObj(const char* name, GpuDebugObjectType type, H handle) {
            const GpuProfileHooks* gp = detail::gpuProfileHooks();
            if(gp && gp->objectName && handle && name && name[0]) gp->objectName(type, uint64_t(uintptr_t(handle)), name);
        }
        void nameTarget(const Texture& t, const char* n) {
            auto o = static_cast<TextureObject*>(t.get());
            if(o && o->debugName.empty()) o->applyDebugName(n);
        }
        void BufferObject::applyDebugName(const char* n) {
            for(uint32_t i = 0; i < copyCount; ++i) nameObj(n, GpuDebugObjectType::BUFFER, copies[i].resource);
        }
        void TextureObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::TEXTURE, resource);
        }
        void PipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, pso);
        }
        void ComputePipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, pso);
        }
        void AccelObject::applyDebugName(const char* n) {
            if(alloc) nameObj(n, GpuDebugObjectType::ACCELERATION_STRUCTURE, alloc->GetResource());
            for(uint32_t i = 0; i < copyCount; ++i) nameObj(n, GpuDebugObjectType::BUFFER, copies[i].resource);
        }
        void RenderPassObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
            for(const Texture& t : msaaColors) nameTarget(t, n);
            nameTarget(msaaDepth, n);
        }
        void CopyTargetObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::BUFFER, buffer);
            nameTarget(texture, n);
        }
    }

    void detail::gfxDebugNameChanged(GfxObject* o) noexcept { static_cast<D3D12Object*>(o)->applyDebugName(o->debugName.cStr()); }
#endif
}
