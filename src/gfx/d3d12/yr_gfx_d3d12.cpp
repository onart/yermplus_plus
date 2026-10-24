#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_log.h"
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

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <vector>

namespace yr {
    const char* backendName() noexcept { return "d3d12"; }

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

        struct QueueTimeline {
            struct Pending {
                uint64_t serial;
                std::vector<ID3D12CommandAllocator*> allocators;   // 이 제출이 쓴 명령 할당자(업로드). 끝나면 돌려받음
                std::vector<D3D12Object*> release;                 // 이 제출이 끝나면 놓을 것
            };
            ID3D12CommandQueue* queue{};
            ID3D12Fence* fence{};
            uint64_t submitted = 0;    // 마지막으로 매긴 번호(= 마지막으로 Signal 한 펜스 값)
            uint64_t completed = 0;    // 이 번호까지 끝남(단조 증가)
            std::vector<Pending> pending;   // 제출 순서(= 번호 순서)
            std::vector<ID3D12CommandAllocator*> freeAllocators;
            std::vector<D3D12Object*> nextRelease;   // 아직 제출하지 않은 번호를 기다리는 것(기록 중인 그리기, 열린 묶음)
            std::vector<D3D12Object*> finished;      // 칸이 끝나 나온 것. D3D12Context::releaseFinished 가 다시 판정

            /// 큐에 다음 번호로 신호를 겁니다. 그 번호의 칸을 만들고 돌려줍니다.
            uint64_t signal() {
                queue->Signal(fence, ++submitted);   // 실패는 디바이스 소실뿐이고, 그러면 완료 값이 UINT64_MAX 가 되어 기다림이 풀림
                pending.push_back({ submitted, {}, {} });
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
            void poll() { markCompleted(std::min(fence->GetCompletedValue(), submitted)); }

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
                if(fence->GetCompletedValue() < serial) fence->SetEventOnCompletion(serial, nullptr);   // 이벤트 없이 부르면 그 자리에서 막힘
                markCompleted(serial);
                return true;
            }

            /// o 가 serial 을 기다려야 하면 그 번호 이상인 가장 이른 칸에 매달고 true. 이미 끝났으면 false.
            /// 제출 전인 번호면 nextRelease 에 두고, 다음 제출 때 다시 판정합니다.
            bool attachRelease(D3D12Object* o, uint64_t serial) {
                if(serial <= completed) return false;
                if(serial > submitted) {
                    nextRelease.push_back(o);
                    return true;
                }
                for(Pending& p : pending) {
                    if(p.serial >= serial) {
                        p.release.push_back(o);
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
            uint64_t graphicsUse = 0;          // 그래픽스 큐에서 마지막으로 쓴 번호(기록할 때 노드의 예상 번호를 찍음 — G4d-2)
            uint64_t uploadSerial = 0;         // 업로드가 그래픽스 큐에서 쓸 수 있게 된 번호. 올린 게 없으면 0

            virtual ~D3D12Object() = default;
            /// GPU 쪽을 놓고 비웁니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다(핸들은 빈 껍데기가 됨).
            virtual void releaseGpu() = 0;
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
        };

        /// 업로드 명령 목록(COPY 큐)과 거기 모은 것. 묶음이 없으면 생성 하나마다 열고 바로 제출합니다.
        struct UploadRecorder {
            ID3D12GraphicsCommandList* list{};        // COPY 형. 제출 직후 다시 열 수 있어 하나를 계속 씀
            ID3D12CommandAllocator* allocator{};      // 열려 있으면 그 할당자. 없으면 닫힌 것
            std::vector<D3D12Object*> stamps;         // 제출할 때 uploadSerial 을 찍을 것(스테이징 포함)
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
                std::vector<std::pair<uint32_t, uint32_t>> free;   // (시작, 칸 수), 시작 순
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
            std::vector<std::unique_ptr<Block>> blocks;

            HRESULT addBlock(ID3D12Device* device, uint32_t size) {
                auto b = std::make_unique<Block>();
                D3D12_DESCRIPTOR_HEAP_DESC hd{};
                hd.Type = type;
                hd.NumDescriptors = size;
                hd.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
                const HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&b->heap));
                if(FAILED(hr)) return hr;
                b->cpu = b->heap->GetCPUDescriptorHandleForHeapStart();
                if(shaderVisible) b->gpu = b->heap->GetGPUDescriptorHandleForHeapStart();
                b->size = size;
                b->free.push_back({ 0, size });
                blocks.push_back(std::move(b));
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
                    const HRESULT hr = addBlock(device, std::max(blockSize, count));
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
                auto it = std::lower_bound(v.begin(), v.end(), std::make_pair(r->start, 0u));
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

        /// 셰이더에 보이는 CBV/SRV 힙의 칸 수(세트가 영구로 자리를 잡음, 사용자 2026-10-24). 칸 하나 32 바이트 안팎이라 4 MiB 쯤이고,
        /// 바인딩 티어 1 의 한도(1,000,000)보다 작게 둡니다. 모자라면 세트 생성이 OUT_OF_DEVICE_MEMORY 로 실패합니다.
        constexpr uint32_t GPU_DESCRIPTOR_CAPACITY = 1u << 17;
        /// 셰이더에 안 보이는 힙(텍스처 SRV·샘플러의 원본)의 블록 크기.
        constexpr uint32_t CPU_DESCRIPTOR_BLOCK = 256;

        /// 루트 서명 하나. Vulkan 의 파이프라인 레이아웃 자리입니다(세트 레이아웃 + push 범위 = 테이블 + 루트 CBV + 루트 상수).
        /// 루트 매개변수 순서: 세트 0~3 마다 [CBV/SRV 테이블][샘플러 테이블][동적 UBO 마다 루트 CBV], 끝에 push 루트 상수.
        /// 테이블 안은 정적 UBO 칸(CBV) 다음 텍스처 칸(SRV)이고, 세트를 만들 때 이 순서로 디스크립터를 씁니다.
        struct RootSignatureEntry {
            /// 세트 하나의 루트 매개변수 번호. 없으면 -1.
            struct SetParams {
                int32_t table = -1;          // 정적 UBO + 텍스처
                int32_t samplerTable = -1;
                int32_t firstDynamic = -1;   // 동적 UBO 칸마다 하나씩 이어짐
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
            std::vector<std::unique_ptr<RootSignatureEntry>> entries;

            /// 루트 서명 DWORD 수(테이블 1, 루트 CBV 2, 루트 상수는 4 바이트마다 1). 한도는 D3D12 의 64 입니다.
            static uint32_t cost(const ShaderSetLayout* sets, const bool* declared, uint32_t pushSize) {
                uint32_t n = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    const ShaderSetLayout& l = sets[s];
                    if(l.count[uint32_t(ShaderResourceType::STATIC_UBO)] + l.count[uint32_t(ShaderResourceType::SAMPLED_TEXTURE)]) n += 1;
                    if(l.count[uint32_t(ShaderResourceType::SAMPLER)]) n += 1;
                    n += 2u * l.count[uint32_t(ShaderResourceType::DYNAMIC_UBO)];
                }
                return n + (pushSize + 3) / 4;
            }

            /// 없으면 만듭니다. 실패하면 *out 을 건드리지 않습니다.
            HRESULT acquire(ID3D12Device* device, const ShaderSetLayout* sets, const bool* declared, uint32_t pushSize, const RootSignatureEntry** out) {
                for(const auto& e : entries) {
                    if(e->pushSize == pushSize && std::equal(declared, declared + SHADER_SET_COUNT, e->declared)
                        && std::memcmp(e->sets, sets, sizeof(e->sets)) == 0) {
                        *out = e.get();
                        return S_OK;
                    }
                }
                auto e = std::make_unique<RootSignatureEntry>();
                std::memcpy(e->sets, sets, sizeof(e->sets));
                std::copy(declared, declared + SHADER_SET_COUNT, e->declared);
                e->pushSize = pushSize;

                D3D12_DESCRIPTOR_RANGE ranges[SHADER_SET_COUNT][3]{};   // [세트][CBV, SRV, 샘플러]
                std::vector<D3D12_ROOT_PARAMETER> params;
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
                    if(rangeCount) {
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                        p.DescriptorTable = { rangeCount, ranges[s] };
                        e->params[s].table = static_cast<int32_t>(params.size());
                        params.push_back(p);
                    }
                    if(count(ShaderResourceType::SAMPLER)) {
                        ranges[s][2] = { D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, count(ShaderResourceType::SAMPLER),
                            reg(ShaderResourceType::SAMPLER), s, 0 };
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                        p.DescriptorTable = { 1, &ranges[s][2] };
                        e->params[s].samplerTable = static_cast<int32_t>(params.size());
                        params.push_back(p);
                    }
                    for(uint32_t i = 0; i < count(ShaderResourceType::DYNAMIC_UBO); ++i) {
                        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                        p.Descriptor = { reg(ShaderResourceType::DYNAMIC_UBO) + i, s };
                        if(i == 0) e->params[s].firstDynamic = static_cast<int32_t>(params.size());
                        params.push_back(p);
                    }
                }
                if(pushSize) {
                    D3D12_ROOT_PARAMETER p{};
                    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                    p.Constants = { SHADER_D3D12_PUSH_REGISTER, SHADER_D3D12_PUSH_SPACE, (pushSize + 3) / 4 };
                    p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                    e->pushParam = static_cast<int32_t>(params.size());
                    params.push_back(p);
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
                entries.push_back(std::move(e));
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
        struct D3D12Context {
            IDXGIFactory4* factory{};
            ID3D12Device* device{};          // switchAdapter 가 후보를 다 쓰면 nullptr
            QueueTimeline gq;                // 그래픽스 큐. 노드와 present 가 제출
            QueueTimeline cq;                // COPY 큐. 업로드가 제출하고, 그래픽스 큐가 GPU 에서 그 펜스를 기다림
            LUID adapter{};
            std::vector<LUID> excluded;      // 디바이스나 스왑체인을 만들 수 없었던 어댑터
            uint32_t generation = 0;         // 디바이스를 만들 때마다 +1
            bool tearing = false;            // DXGI_FEATURE_PRESENT_ALLOW_TEARING (설계 03 §2.4)
            bool debugLayer = false;
#ifndef NDEBUG
            ID3D12InfoQueue* infoQueue{};
#endif
            // ---- 리소스 (디바이스와 함께 만들고 함께 놓음) ----
            D3D12MA::Allocator* memory{};
            UploadRecorder upload;
            LiveList live;                          // 핸들이 살아 있는 리소스
            std::vector<D3D12Object*> samplers;     // 살아 있는 샘플러(SamplerObject). 같은 옵션이면 다시 씀
            DescriptorAllocator srvCpu;             // 텍스처 SRV 원본(셰이더에 안 보임). 세트를 만들 때 셰이더에 보이는 힙으로 복사
            DescriptorAllocator samplerCpu;         // 샘플러 원본(셰이더에 안 보임). 그리기 때 샘플러 링으로 복사(G4d-2)
            DescriptorAllocator cbvSrvGpu;          // 셰이더에 보이는 CBV/SRV 힙. 세트가 영구로 자리를 잡음
            RootSignatureTable rootSignatures;      // 디바이스 수명
            D3D12_RESOURCE_BINDING_TIER bindingTier = D3D12_RESOURCE_BINDING_TIER_1;
            bool alphaBlendFactor = false;          // OPTIONS13 의 AlphaBlendFactorSupported(D3D12_BLEND_ALPHA_FACTOR)
            /// 노드가 기록하는 동안(G4d-2)은 업로드 뒤 그래픽스 큐에 따로 신호를 걸지 않고 그 노드의 제출 번호를 씁니다(Vulkan rides 와 같은 자리).
            bool recording = false;

            /// 마지막 참조가 놓인 것(스테이징 포함). GPU 사용이 다 끝났으면 바로 놓고, 아니면 그래픽스 큐의 제출 칸에 매답니다.
            /// 업로드 번호도 그래픽스 큐 번호라(COPY 큐 뒤 그래픽스 큐가 기다림) 그래픽스 큐 하나만 봅니다.
            void releaseWhenDone(D3D12Object* o) {
                if(gq.attachRelease(o, std::max(o->graphicsUse, o->uploadSerial))) return;
                delete o;
            }

            /// 끝난 칸에서 나온 것을 다시 판정합니다.
            void releaseFinished() {
                while(!gq.finished.empty()) {
                    std::vector<D3D12Object*> v;
                    v.swap(gq.finished);
                    for(D3D12Object* o : v) releaseWhenDone(o);
                }
            }

            /// GPU 를 쉬게 한 뒤 리소스 쪽을 전부 놓습니다(큐·펜스·디바이스는 남김). 핸들이 아직 살아 있는 것(종료 순서상
            /// Updator::finalize 가 뒤라 Updatee 가 쥔 것 등)은 GPU 쪽만 놓고, 핸들은 빈 껍데기가 됩니다(세대가 달라 isCurrent 가 거짓).
            void releaseResources() {
                if(gq.queue && gq.fence) gq.waitFor(gq.signal());
                if(upload.allocator || upload.depth) {
                    LOGWITH("Upload batch still open at device destruction; its transfers are dropped");
                    if(upload.allocator) {
                        upload.list->Close();
                        cq.freeAllocators.push_back(upload.allocator);
                    }
                }
                for(D3D12Object* o : upload.stamps) o->uploadSerial = 0;   // 실행되지 않음 → 기다릴 것 없음
                upload.stamps.clear();
                upload.allocator = nullptr;
                upload.depth = 0;
                recording = false;
                // 유휴이므로 제출한 것은 모두 끝났고, 제출하지 못한 기록이 쓰던 것도 이제 놓아도 됩니다.
                gq.markAllCompleted();
                cq.markAllCompleted();
                gq.onSubmitted();
                releaseFinished();
                while(!gq.nextRelease.empty()) {   // 지우는 중에 딸린 것(텍스처의 기본 샘플러)이 놓일 수 있음
                    std::vector<D3D12Object*> v;
                    v.swap(gq.nextRelease);
                    for(D3D12Object* o : v) delete o;
                }
                if(live.count) {
                    LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                    for(D3D12Object* o = live.head; o; o = o->liveNext) o->releaseGpu();
                    live = LiveList{};
                }
                samplers.clear();
                rootSignatures.destroy();
                srvCpu.destroy();
                samplerCpu.destroy();
                cbvSrvGpu.destroy();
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
                release(device);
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
            if(!isCurrent()) {   // 디바이스와 함께 GPU 쪽은 이미 사라짐
                delete this;
                return;
            }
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
                    LOGWITH("D3D12 debug:", static_cast<int>(msg->Severity), msg->pDescription);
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

        /// 그래픽스 큐가 쉴 때까지 기다립니다. COPY 큐의 제출은 늘 그래픽스 큐가 뒤따라 기다리므로 함께 끝납니다.
        void waitIdle() {
            if(!ctx || !ctx->device || !ctx->gq.queue || !ctx->gq.fence) return;
            waitFence(signal());
            if(ctx->cq.fence) ctx->cq.markAllCompleted();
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
            ctx->cq.freeAllocators.push_back(allocator);
            hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator, nullptr, IID_PPV_ARGS(&ctx->upload.list));
            if(FAILED(hr)) return hr;
            ctx->upload.list->Close();

            hr = ctx->srvCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->samplerCpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, false, CPU_DESCRIPTOR_BLOCK);
            if(SUCCEEDED(hr)) hr = ctx->cbvSrvGpu.init(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, true, GPU_DESCRIPTOR_CAPACITY);
            if(FAILED(hr)) return hr;

            D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
            if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) {
                ctx->bindingTier = options.ResourceBindingTier;
            }
            // 런타임이 이 질의를 모르면(Agility SDK 이전) 실패하고 없는 것으로 둡니다.
            D3D12_FEATURE_DATA_D3D12_OPTIONS13 options13{};
            ctx->alphaBlendFactor = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13, &options13, sizeof(options13)))
                && options13.AlphaBlendFactorSupported;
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
                const std::string name = std::filesystem::path(desc.Description).u8string();
                if(SUCCEEDED(hr)) {
                    ++ctx->generation;
                    hr = createResourceObjects(adapter);
                }
                release(adapter);
                if(FAILED(hr)) {
                    LOGWITH("D3D12 device creation failed on", name, static_cast<long>(hr));
                    ctx->releaseDevice();
                    ctx->excluded.push_back(desc.AdapterLuid);
                    continue;
                }
                ctx->adapter = desc.AdapterLuid;
#ifndef NDEBUG
                if(ctx->debugLayer) ctx->device->QueryInterface(IID_PPV_ARGS(&ctx->infoQueue));
#endif
                LOGWITH("D3D12", name, "dedicated MB", desc.DedicatedVideoMemory >> 20, "tearing", ctx->tearing,
                    "binding tier", static_cast<int>(ctx->bindingTier), "alpha blend factor", ctx->alphaBlendFactor);
                return true;
            }
        }

        /// 지금 어댑터를 후보에서 빼고 다음 어댑터로 디바이스를 다시 만듭니다.
        bool switchAdapter() {
            ctx->excluded.push_back(ctx->adapter);
            waitIdle();
            drainDebugMessages();
            ctx->releaseDevice();
            return createDevice();
        }
    }

    bool Graphics::init() {
        if(ctx) return true;
        // 아래 도우미들이 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다.
        // 실패하면 ctx 만 비우고 돌아가고(owner 가 정리), 다 성공하면 owner 가 소유를 놓습니다.
        auto owner = std::make_unique<D3D12Context>();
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
        owner.release();
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        ctx->releaseResources();   // 유휴를 기다린 뒤. 아래 보고에 엔진 리소스가 섞이지 않게 먼저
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

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    namespace {
        constexpr UINT SLOTS = Graphics::FRAMES_IN_FLIGHT;
        constexpr UINT BUFFER_COUNT = SLOTS + 1;
        constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_B8G8R8A8_UNORM;

        /// 프레임 슬롯. 그 슬롯의 마지막 제출이 끝나면(fenceValue) 할당자를 다시 씁니다.
        struct Slot {
            ID3D12CommandAllocator* allocator{};
            uint64_t fenceValue = 0;
        };

        struct PresentData {
            // ---- 디바이스에 딸린 것. deviceGeneration 이 ctx->generation 과 같을 때만 유효 ----
            uint32_t deviceGeneration = 0;
            Slot slots[SLOTS]{};
            uint32_t slot = 0;
            ID3D12GraphicsCommandList* list{};
            ID3D12DescriptorHeap* rtvHeap{};
            UINT rtvStride = 0;

            IDXGISwapChain3* swapchain{};
            ID3D12Resource* buffers[BUFFER_COUNT]{};
            HWND hwnd{};
            UINT width = 0, height = 0;
            UINT flags = 0;   // 스왑체인 생성 플래그. ResizeBuffers 에 그대로 넘깁니다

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
            void releaseDeviceObjects() {
                if(deviceObjectsValid()) waitIdle();
                releaseSwapchain();
                release(rtvHeap);
                release(list);
                for(Slot& s : slots) { release(s.allocator); s.fenceValue = 0; }
                slot = 0;
            }

            ~PresentData() { releaseDeviceObjects(); }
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
            return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
        }

        bool framebufferSize(const detail::NativeHandle& h, UINT* width, UINT* height) {
            if(h.width <= 0 || h.height <= 0) return false;
            *width = static_cast<UINT>(h.width);
            *height = static_cast<UINT>(h.height);
            return true;
        }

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
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U11) ----------------------------------------------------------
    // 스왑체인은 노드가 가집니다. 한 HWND 에 flip 모델 스왑체인은 하나뿐입니다.

    // 노드 초기화 때 스왑체인을 만듭니다. 메인 창이고 DEVICE_REMOVED 로 실패하면 어댑터를 바꿔 다시
    // 시도합니다(위 "디바이스" 주석). 그 밖의 실패나 최소화면 execute 가 다시 시도합니다.
    void PresentGraph::createSwapchain() {
        if(!ctx || !ctx->device) return;
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        UINT width = 0, height = 0;
        if(!h.hwnd || !framebufferSize(h, &width, &height)) return;

        auto p = new PresentData;
        data = p;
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
        auto p = static_cast<PresentData*>(data);
        if(!ctx || !h.hwnd) {
            if(p) { delete p; data = nullptr; }   // 창이 사라졌으면 스왑체인도 놓음
            status = SurfaceStatus::LOST;
            return;
        }
        if(!ctx->device) { status = SurfaceStatus::DEVICE_LOST; return; }   // 쓸 어댑터가 남지 않음

        const HWND hwnd = static_cast<HWND>(h.hwnd);
        UINT width = 0, height = 0;
        if(!framebufferSize(h, &width, &height)) { status = SurfaceStatus::MINIMIZED; return; }

        if(!p) {
            p = new PresentData;
            data = p;
        }
        if(!ensureDeviceObjects(*p)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        if(!p->swapchain || p->hwnd != hwnd) {
            if(FAILED(buildSwapchain(*p, hwnd, width, height))) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }
        else if(p->width != width || p->height != height) {
            if(!resize(*p, width, height)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }

        Slot& s = p->slots[p->slot];
        waitFence(s.fenceValue);   // 이 슬롯의 지난 제출이 끝나야 할당자를 다시 씀
        s.allocator->Reset();
        p->list->Reset(s.allocator, nullptr);

        const UINT index = p->swapchain->GetCurrentBackBufferIndex();
        ID3D12Resource* back = p->buffers[index];
        const D3D12_RESOURCE_BARRIER toRT = layoutTransitionBarrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        p->list->ResourceBarrier(1, &toRT);
        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        const float color[4] = { 0.2f, 0.2f, 0.35f, 1.0f };
        p->list->ClearRenderTargetView(rtvHandle(*p, index), color, 0, nullptr);
        const D3D12_RESOURCE_BARRIER toPresent = layoutTransitionBarrier(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        p->list->ResourceBarrier(1, &toPresent);
        p->list->Close();

        ID3D12CommandList* lists[] = { p->list };
        ctx->gq.queue->ExecuteCommandLists(1, lists);

        const bool vsync = detail::windowGfx(w)->vsync;
        const UINT interval = vsync ? 1 : 0;
        const UINT presentFlags = (!vsync && ctx->tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
        const HRESULT hr = p->swapchain->Present(interval, presentFlags);
        s.fenceValue = signal();
        p->slot = (p->slot + 1) % SLOTS;
        collectRetired();

        if(isDeviceLost(hr)) {
            LOGWITH("D3D12 device lost:", static_cast<long>(ctx->device->GetDeviceRemovedReason()));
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
    //     텍스처(동시 접근 아님)는 읽기 상태로만 승격되는데 여기서는 읽기뿐입니다.
    //
    // 갱신 가능한 버퍼는 UPLOAD 힙(CPU 가 쓰는 메모리, GENERIC_READ 고정)의 링 사본입니다. 사본마다 그래픽스 큐 번호(graphicsUse)를 들고,
    // 갱신할 때 그 번호가 끝난 사본에 씁니다. G4d-2 의 기록은 사본과 객체 둘 다의 graphicsUse 를 찍어야 합니다.

    namespace {
        /// HRESULT → 공용 결과.
        GfxResult toResult(HRESULT hr) {
            if(hr == E_OUTOFMEMORY) return GfxResult::OUT_OF_DEVICE_MEMORY;
            if(hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) return GfxResult::DEVICE_LOST;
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
                case TextureFormat::R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
                case TextureFormat::D24_UNORM_S8_UINT: return DXGI_FORMAT_D24_UNORM_S8_UINT;
                case TextureFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return DXGI_FORMAT_UNKNOWN;
        }

        bool deviceReady() {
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

        /// Mesh·UniformBuffer 공용. 고정이면 copies[0] 하나(DEFAULT 힙, 업로드로 채움),
        /// 갱신 가능이면 링 사본(UPLOAD 힙)이고 current 가 지금 사본입니다.
        /// 유니폼 버퍼의 칸은 CBV 규칙(주소·크기 모두 256 바이트 정렬)에 맞춰 256 의 배수 간격입니다(정적·동적 모두).
        struct BufferObject : D3D12Object {
            bool fixed = true;
            uint64_t size = 0;              // 사본 하나의 바이트 수
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0;
            uint32_t indexSize = 0, indexCapacity = 0;
            uint64_t indexOffset = 0;       // 인덱스 영역 시작(4 바이트 정렬)
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            bool dynamic = false;
            std::vector<uint8_t> shadow;    // 갱신 가능 UBO 의 최신 내용. 사본을 바꿀 때 통째로 옮깁니다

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

        /// hostWrite 면 UPLOAD 힙(GENERIC_READ, 계속 매핑), 아니면 DEFAULT 힙(COMMON — 업로드가 암묵 승격으로 씀).
        HRESULT createD3D12Buffer(uint64_t size, bool hostWrite, D3D12MA::Allocation** alloc, uint8_t** mapped) {
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width = size;
            rd.Height = 1;
            rd.DepthOrArraySize = 1;
            rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_UNKNOWN;
            rd.SampleDesc.Count = 1;
            rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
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

        HRESULT createBufferCopy(uint64_t size, bool hostWrite, BufferCopy* c) {
            const HRESULT hr = createD3D12Buffer(size, hostWrite, &c->alloc, &c->mapped);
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
                q.freeAllocators.pop_back();
                hr = a->Reset();
            }
            else {
                hr = ctx->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&a));
            }
            if(SUCCEEDED(hr)) hr = u.list->Reset(a, nullptr);
            if(FAILED(hr)) {
                if(a) q.freeAllocators.push_back(a);
                return hr;
            }
            u.allocator = a;
            return S_OK;
        }

        /// 스테이징 객체를 업로드에 매답니다: 대상과 스테이징에 제출 때 번호를 찍고, 스테이징은 그 번호가 끝나면 놓입니다.
        void stampUpload(D3D12Object* dst, std::unique_ptr<StagingObject> staging) {
            UploadRecorder& u = ctx->upload;
            staging->generation = ctx->generation;
            for(D3D12Object* o : { dst, static_cast<D3D12Object*>(staging.get()) }) {
                o->uploadSerial = UNSUBMITTED;
                u.stamps.push_back(o);
            }
            ctx->releaseWhenDone(staging.release());   // 제출 전이라 nextRelease 로. 제출해 끝나면 해제
        }

        /// regions 를 스테이징에 담아 target 으로 복사하는 명령을 기록합니다. 스테이징의 배치는 대상과 같습니다.
        /// 실패하면 아무것도 기록하지 않습니다. dst 와 스테이징은 제출 때 번호가 찍힙니다.
        HRESULT recordUpload(BufferObject* dst, ID3D12Resource* target, const UploadRegion* regions, size_t count) {
            uint64_t total = 0;
            for(size_t i = 0; i < count; ++i) total = std::max(total, regions[i].offset + regions[i].size);
            if(total == 0) return S_OK;

            auto staging = std::make_unique<StagingObject>();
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
        /// 열린 것이 없으면 S_OK. 노드가 기록 중이면(G4d-2) 그래픽스 큐에 신호를 따로 걸지 않고 그 노드의 예상 번호를 찍습니다.
        /// 닫기에 실패하면 기록한 전송은 실행되지 않으므로 번호 0(기다릴 것 없음)을 찍습니다.
        HRESULT submitUploads() {
            UploadRecorder& u = ctx->upload;
            if(!u.allocator) return S_OK;
            QueueTimeline& c = ctx->cq;
            QueueTimeline& g = ctx->gq;
            const HRESULT hr = u.list->Close();
            uint64_t serial = 0;
            if(SUCCEEDED(hr)) {
                ID3D12CommandList* lists[] = { u.list };
                c.queue->ExecuteCommandLists(1, lists);
                const uint64_t copySerial = c.signal();
                c.pending.back().allocators.push_back(u.allocator);
                g.queue->Wait(c.fence, copySerial);   // 이 뒤의 그래픽스 큐 제출은 복사가 끝난 뒤에 실행됨
                serial = ctx->recording ? g.submitted + 1 : signal();
            }
            else {
                c.freeAllocators.push_back(u.allocator);   // 실행하지 않았으니 바로 다시 씀
            }
            for(D3D12Object* o : u.stamps) o->uploadSerial = serial;
            u.stamps.clear();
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

        /// 빈 핸들·옛 디바이스의 핸들이면 알리고 nullptr.
        BufferObject* liveBuffer(detail::GfxObject* o) {
            auto b = static_cast<BufferObject*>(o);
            if(!b || !b->isCurrent()) {
                YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
                return nullptr;
            }
            return b;
        }

        /// 만든 객체를 핸들에 넘길 준비.
        template<class T>
        T* adopt(std::unique_ptr<T> o) {
            o->generation = ctx->generation;
            ctx->live.link(o.get());
            detail::setGfxResult(GfxResult::OK);
            return o.release();
        }
    }

    void Graphics::beginUploadBatch() {
        if(!ctx || !ctx->device) return;
        ++ctx->upload.depth;
    }

    void Graphics::endUploadBatch() {
        if(!ctx || !ctx->device || ctx->upload.depth == 0) return;
        if(--ctx->upload.depth) return;
        const HRESULT hr = submitUploads();
        if(SUCCEEDED(hr)) detail::setGfxResult(GfxResult::OK);
        else detail::setGfxResult(toResult(hr), hr);
    }

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        if(!deviceReady()) return {};
        collectRetired();
        const bool indexed = o.indices || (!o.fixed && o.indexCount > 0);
        if(o.vertexStride == 0 || o.vertexCount == 0 || (o.fixed && !o.vertices)
            || (o.indices && o.indexCount == 0)
            || (indexed && o.indexSize != 2 && o.indexSize != 4)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto b = std::make_unique<BufferObject>();
        b->fixed = o.fixed;
        b->vertexStride = o.vertexStride;
        b->vertexCapacity = o.vertexCount;
        b->indexSize = indexed ? o.indexSize : 0;
        b->indexCapacity = indexed ? o.indexCount : 0;
        const uint64_t vertexBytes = uint64_t(o.vertexStride) * o.vertexCount;
        b->indexOffset = alignUp(vertexBytes, 4);
        b->size = indexed ? b->indexOffset + uint64_t(b->indexSize) * b->indexCapacity : vertexBytes;

        BufferCopy& c = b->copies[0];
        HRESULT hr = createBufferCopy(b->size, !o.fixed, &c);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        b->copyCount = 1;
        c.vertexCount = o.vertices ? o.vertexCount : 0;
        c.indexCount = o.indices ? o.indexCount : 0;

        if(o.fixed) {
            UploadRegion regions[2] = { { o.vertices, 0, vertexBytes }, { o.indices, b->indexOffset, uint64_t(b->indexSize) * o.indexCount } };
            hr = recordUpload(b.get(), c.resource, regions, o.indices ? 2 : 1);
            if(SUCCEEDED(hr)) hr = finishCreationUpload();
            if(FAILED(hr)) {   // 기록하지 못했거나 실행되지 않음(번호 0). 만든 것은 b 의 소멸자가 놓음
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
        }
        else {
            if(o.vertices) writeCopy(c, 0, o.vertices, vertexBytes);
            if(o.indices) writeCopy(c, b->indexOffset, o.indices, uint64_t(b->indexSize) * o.indexCount);
        }
        return Mesh(adopt(std::move(b)));
    }

    void Mesh::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        BufferObject* b = liveBuffer(get());
        if(!b || b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!acquireWritableCopy(b, &ci, &switched)) return false;
        BufferCopy& c = b->copies[ci];
        writeCopy(c, 0, vertices, uint64_t(b->vertexStride) * vertexCount);
        writeCopy(c, b->indexOffset, indices, uint64_t(b->indexSize) * indexCount);
        c.vertexCount = vertexCount;
        c.indexCount = indexCount;
        b->current = ci;
        return true;
    }

    bool Mesh::isUploaded() const {
        const BufferObject* b = liveBuffer(get());
        return b && bufferUploaded(b);
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        if(!deviceReady()) return {};
        collectRetired();
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // CBV 하나가 볼 수 있는 크기는 4096 개의 16 바이트 상수(64 KiB)입니다.
        if(o.size > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = std::make_unique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(alignUp(o.size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT));
        b->elementCount = o.count;
        b->size = uint64_t(b->elementStride) * o.count;

        // initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride.
        std::vector<UploadRegion> regions;
        if(o.initialData) {
            regions.reserve(o.count);
            for(uint32_t i = 0; i < o.count; ++i) {
                regions.push_back({ static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, uint64_t(b->elementStride) * i, o.size });
            }
        }

        BufferCopy& c = b->copies[0];
        HRESULT hr = createBufferCopy(b->size, !o.fixed, &c);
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
        return UniformBuffer(adopt(std::move(b)));
    }

    void UniformBuffer::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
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
        return true;
    }

    bool UniformBuffer::isUploaded() const {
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

            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(descriptor.block) ctx->samplerCpu.free(&descriptor);
            }
        };

        /// 텍스처. 데이터로 만든 것은 늘 COMMON 이고 읽을 때 암묵 승격됩니다(위 머리 주석). 렌더 타깃(G4d-2)은 sampledAfter 일 때만 SRV 가 있습니다.
        struct TextureObject : D3D12Object {
            D3D12MA::Allocation* alloc{};
            ID3D12Resource* resource{};              // alloc 의 것
            DescriptorAllocator::Range srv;          // srvCpu 의 칸 하나. 없으면 빈 묶음
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            uint32_t width = 0, height = 0, mipLevels = 1, layers = 1;
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠

            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(srv.block) ctx->srvCpu.free(&srv);
                release(alloc);
                resource = nullptr;
            }
        };
    }

    // ---- 샘플러 --------------------------------------------------------------------------------

    Sampler Graphics::createSampler(const SamplerCreationOptions& o) {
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
                return Sampler(s);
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
            sd.MaxAnisotropy = std::min<UINT>(o.maxAnisotropy, D3D12_REQ_MAXANISOTROPY);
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

        auto s = std::make_unique<SamplerObject>();
        s->options = o;
        const HRESULT hr = ctx->samplerCpu.allocate(ctx->device, 1, &s->descriptor);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        ctx->device->CreateSampler(&sd, ctx->samplerCpu.cpu(s->descriptor, 0));
        ctx->samplers.push_back(s.get());
        return Sampler(adopt(std::move(s)));
    }

    void Sampler::disposeValue() {
        auto s = static_cast<D3D12Object*>(get());
        if(s->isCurrent()) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(std::find(v.begin(), v.end(), s));
        }
        s->dispose();
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        if(!deviceReady()) return {};
        collectRetired();
        const DXGI_FORMAT format = toDxgiFormat(o.format);
        const uint32_t texel = formatBytes(o.format);
        const bool cube = o.type == TextureType::CUBE;
        if(o.type != TextureType::TEXTURE_2D && !cube) {
            YR_DEBUG_ALERT("unknown TextureType", static_cast<uint32_t>(o.type));
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t maxMips = 1;
        for(uint32_t d = std::max(o.width, o.height); d > 1; d >>= 1) ++maxMips;
        if(format == DXGI_FORMAT_UNKNOWN || o.width == 0 || o.height == 0 || !o.data
            || o.mipLevels == 0 || o.mipLevels > maxMips || (cube && o.width != o.height)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 깊이 텍스처는 렌더 타깃(G4d-2)에서 생깁니다. 데이터에서 올리는 길은 두지 않습니다.
        if(isDepthFormat(o.format)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEPTH_TEXTURE);
            return {};
        }
        const uint32_t maxDim = cube ? D3D12_REQ_TEXTURECUBE_DIMENSION : D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        if(o.width > maxDim || o.height > maxDim) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_SIZE);
            return {};
        }
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{ format };
        const D3D12_FORMAT_SUPPORT1 need = (cube ? D3D12_FORMAT_SUPPORT1_TEXTURECUBE : D3D12_FORMAT_SUPPORT1_TEXTURE2D)
            | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
        if(FAILED(ctx->device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs))) || (fs.Support1 & need) != need) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }

        auto t = std::make_unique<TextureObject>();
        t->format = format;
        t->width = o.width;
        t->height = o.height;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : 1;
        t->defaultSampler = o.defaultSampler ? o.defaultSampler : Graphics::createSampler(SamplerCreationOptions{});
        if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김

        // 텍스처(DEFAULT 힙, COMMON)와 SRV 원본. 실패하면 만든 것까지 t 의 소멸자가 놓습니다.
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = o.width;
        rd.Height = o.height;
        rd.DepthOrArraySize = static_cast<UINT16>(t->layers);
        rd.MipLevels = static_cast<UINT16>(o.mipLevels);
        rd.Format = format;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        D3D12MA::ALLOCATION_DESC ad{};
        ad.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        HRESULT hr = ctx->memory->CreateResource(&ad, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, &t->alloc, IID_NULL, nullptr);
        if(SUCCEEDED(hr)) {
            t->resource = t->alloc->GetResource();
            hr = ctx->srvCpu.allocate(ctx->device, 1, &t->srv);
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.Format = format;
        vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(cube) {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            vd.TextureCube.MipLevels = o.mipLevels;
        }
        else {
            vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            vd.Texture2D.MipLevels = o.mipLevels;
        }
        ctx->device->CreateShaderResourceView(t->resource, &vd, ctx->srvCpu.cpu(t->srv, 0));

        // 스테이징 배치: 서브리소스(= 밉 + 면 × 밉 수, 원본의 면마다 밉 0, 1, … 순서와 같음)마다 행 피치를 256 바이트로 맞춘 자리를
        // 디바이스가 알려 줍니다(GetCopyableFootprints — 서브리소스 시작은 512 바이트 정렬). 원본은 행 사이 패딩이 없으므로 행마다 옮깁니다.
        const uint32_t subresources = t->layers * o.mipLevels;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresources);
        std::vector<UINT> rows(subresources);
        UINT64 stagingSize = 0;
        ctx->device->GetCopyableFootprints(&rd, 0, subresources, 0, footprints.data(), rows.data(), nullptr, &stagingSize);
        auto staging = std::make_unique<StagingObject>();
        uint8_t* mapped = nullptr;
        hr = createD3D12Buffer(stagingSize, true, &staging->alloc, &mapped);
        if(SUCCEEDED(hr)) hr = openUploadList();
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        const uint8_t* src = static_cast<const uint8_t*>(o.data);
        ID3D12Resource* stagingResource = staging->alloc->GetResource();
        for(uint32_t i = 0; i < subresources; ++i) {
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp = footprints[i];
            const size_t rowBytes = size_t(fp.Footprint.Width) * texel;
            for(UINT y = 0; y < rows[i]; ++y) {
                std::memcpy(mapped + fp.Offset + size_t(y) * fp.Footprint.RowPitch, src, rowBytes);
                src += rowBytes;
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

        hr = finishCreationUpload();
        if(FAILED(hr)) {   // 실행되지 않음(번호 0)
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        return Texture(adopt(std::move(t)));
    }

    void Texture::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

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
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            YR_DEBUG_ALERT("texture handle is empty or belongs to a destroyed device");
            return false;
        }
        return ctx->gq.isDone(t->uploadSerial);
    }

    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage) {
        if(!ctx || !ctx->device) return false;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs{ toDxgiFormat(format) };
        if(fs.Format == DXGI_FORMAT_UNKNOWN) return false;
        D3D12_FORMAT_SUPPORT1 need = D3D12_FORMAT_SUPPORT1_NONE;
        switch(usage) {
            case FormatUsage::SAMPLED:
                need = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
                // 깊이는 TYPELESS 로 만들고 색 포맷 뷰로 읽으므로 그 뷰 포맷을 봅니다(D3D11 과 같은 짝)
                if(format == TextureFormat::D24_UNORM_S8_UINT) fs.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                else if(format == TextureFormat::D32_FLOAT) fs.Format = DXGI_FORMAT_R32_FLOAT;
                break;
            case FormatUsage::COLOR_TARGET: need = D3D12_FORMAT_SUPPORT1_RENDER_TARGET; break;
            case FormatUsage::DEPTH_TARGET: need = D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL; break;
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
            std::vector<uint8_t> bytecode;
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            std::vector<ShaderVertexInput> vertexInputs;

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
                    else if(std::memcmp(sets[s].count, l.count, sizeof(l.count)) != 0 || sets[s].readonlyStorage != l.readonlyStorage) {
                        return GfxResult::MISMATCH;
                    }
                }
                pushSize = std::max(pushSize, m.pushSize);
                return GfxResult::OK;
            }

            /// 합친 결과의 루트 서명. 한도를 넘으면 UNSUPPORTED, D3D12 실패면 *hr 에 그 값.
            /// 단계당 한도(바인딩 티어): CBV 는 티어 1·2 가 14, SRV 는 티어 1 이 128, 샘플러는 티어 1 이 16 이고 그 위는 힙 크기까지입니다.
            /// 동적 UBO 의 루트 CBV 도 CBV 수에 듭니다. 루트 서명은 64 DWORD 까지입니다.
            GfxResult acquire(const RootSignatureEntry** out, HRESULT* hr) const {
                *hr = S_OK;
                uint32_t total[SHADER_RESOURCE_TYPE_COUNT]{};
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) total[t] += sets[s].count[t];
                }
                auto n = [&](ShaderResourceType t) { return total[static_cast<uint32_t>(t)]; };
                const uint32_t cbv = n(ShaderResourceType::STATIC_UBO) + n(ShaderResourceType::DYNAMIC_UBO);
                const D3D12_RESOURCE_BINDING_TIER tier = ctx->bindingTier;
                if((tier <= D3D12_RESOURCE_BINDING_TIER_2 && cbv > D3D12_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_1 && n(ShaderResourceType::SAMPLED_TEXTURE) > D3D12_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT)
                    || (tier == D3D12_RESOURCE_BINDING_TIER_1 && n(ShaderResourceType::SAMPLER) > D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT)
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
        size_t codeSize = 0;
        const void* code = blob.code(ShaderTarget::DXIL, &codeSize);
        if(!code) {
            detail::setGfxResult(GfxResult::NO_SHADER_BLOB);
            return {};
        }
        // 루트 서명의 범위가 이 레지스터를 그대로 씁니다. 개수가 있는데 레지스터가 없으면 컨테이너가 손상된 것입니다.
        auto m = std::make_unique<ShaderModuleObject>();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            m->sets[s] = *blob.setLayout(s);
            const ShaderSetLayout& l = m->sets[s];
            for(ShaderResourceType type : { ShaderResourceType::STATIC_UBO, ShaderResourceType::DYNAMIC_UBO,
                                            ShaderResourceType::SAMPLED_TEXTURE, ShaderResourceType::SAMPLER }) {
                const uint32_t t = static_cast<uint32_t>(type);
                if(l.count[t] && (l.d3d12Register[t] == SHADER_NO_REGISTER || uint32_t(l.d3d12Register[t]) + l.count[t] > SHADER_NO_REGISTER)) {
                    detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(ShaderBlob::Result::CORRUPT));
                    return {};
                }
            }
        }
        const uint8_t* bytes = static_cast<const uint8_t*>(code);
        m->bytecode.assign(bytes, bytes + codeSize);
        m->stage = stage;
        m->pushSize = blob.pushConstantSize();
        uint32_t inputCount = 0;
        const ShaderVertexInput* inputs = blob.vertexInputs(&inputCount);
        m->vertexInputs.assign(inputs, inputs + inputCount);
        return ShaderModule(adopt(std::move(m)));
    }

    // 파이프라인은 모듈을 쥐지 않으므로(PSO 를 만든 뒤 바이트코드는 필요 없음) 쓰인 번호 없이 곧바로 놓입니다.
    void ShaderModule::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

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
            ID3D12PipelineState* pso{};
            const RootSignatureEntry* root = nullptr;   // 세트 바인딩·push 에 씀(G4d-2)
            D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;   // 그리기 때 IASetPrimitiveTopology
            UINT stencilRef = 0;                        // 그리기 때 OMSetStencilRef
            float blendFactor[4]{};                     // 그리기 때 OMSetBlendFactor
            bool cullAll = false;                       // Culling::ALL: D3D 에 없어 이 파이프라인의 그리기를 건너뜀
            TargetLayout targets;                       // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)

            ~PipelineObject() override { releaseGpu(); }
            void releaseGpu() override { release(pso); }
        };
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        if(!deviceReady()) return {};

        // ---- 셰이더: 정점 필수, 프래그먼트는 생략 가능(깊이만 그리기) ----
        const auto vsm = o.vertexShader ? static_cast<const ShaderModuleObject*>(o.vertexShader->get()) : nullptr;
        const auto fsm = o.fragmentShader ? static_cast<const ShaderModuleObject*>(o.fragmentShader->get()) : nullptr;
        if(!vsm || !vsm->isCurrent() || vsm->stage != ShaderStage::VERTEX
            || (o.fragmentShader && (!fsm || !fsm->isCurrent() || fsm->stage != ShaderStage::FRAGMENT))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 타깃 배치: 색은 앞에서부터 빈칸 없이, 깊이는 깊이 포맷. 서브패스·MSAA 는 아직 ----
        const TargetLayout& tl = o.targets;
        if(tl.subpass != 0) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SUBPASS);
            return {};
        }
        if(tl.samples != 1) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE);
            return {};
        }
        DXGI_FORMAT colorFormats[TargetLayout::MAX_COLOR_TARGETS]{};
        uint32_t colorCount = 0;
        bool gap = false;
        for(TextureFormat f : tl.color) {
            if(f == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if(gap || isDepthFormat(f) || toDxgiFormat(f) == DXGI_FORMAT_UNKNOWN) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            colorFormats[colorCount++] = toDxgiFormat(f);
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
            if(stride > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES || elementCount + count > MAX_ATTRS) {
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
        // 셰이더가 읽는 입력마다 같은 location 의 속성이 있어야 하고 성분 수·기본 타입이 맞아야 합니다. 남는 속성은 둡니다.
        for(const ShaderVertexInput& in : vsm->vertexInputs) {
            const VertexAttribute* a = in.location < MAX_ATTRS ? byLocation[in.location] : nullptr;
            if(!a) {
                LOGWITH("Pipeline vertex input mismatch: no attribute for shader input location", uint32_t(in.location));
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::VERTEX_INPUT_MISSING);
                return {};
            }
            if(a->components != in.components) {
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
        bool dualSource = false;
        for(uint32_t i = 0; i < colorCount; ++i) {
            const AlphaBlend& b = o.alphaBlend[i];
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
            bd.IndependentBlendEnable |= i > 0 && b != o.alphaBlend[0];
            D3D12_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[i];
            rt.BlendEnable = b != AlphaBlend::overwrite() ? TRUE : FALSE;
            rt.SrcBlend = COLOR_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            rt.DestBlend = COLOR_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            rt.BlendOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            rt.SrcBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            rt.DestBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            rt.BlendOpAlpha = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            rt.LogicOp = D3D12_LOGIC_OP_NOOP;
            rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        if(dualSource && colorCount > 1) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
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

        auto p = std::make_unique<PipelineObject>();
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
        return Pipeline(adopt(std::move(p)));
    }

    void Pipeline::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04g G4d-1, G2g 를 따라감)
    // =====================================================================
    //
    // 세트 = 디스크립터 테이블입니다. 정적 UBO(CBV)와 텍스처(SRV)는 셰이더에 보이는 힙에 연속 칸을 영구로 잡아 써 두고(그리기 때
    // 복사 없음), 그리기 때는 그 칸의 GPU 주소를 테이블로 묶기만 합니다. 동적 UBO 는 테이블이 아니라 루트 CBV(그리기마다 버퍼 주소 +
    // 칸 × 간격)이고, 샘플러는 샘플러 힙 한도(2048) 때문에 그리기 때 원본을 링으로 복사합니다(G4d-2).

    namespace {
        /// 불변 세트. 묶은 리소스의 참조를 쥐고, 세트가 놓일 때(그 세트를 쓴 제출이 끝난 뒤) 함께 놓습니다. 그래서 세트로 쓴
        /// 리소스는 세트의 graphicsUse 만 찍으면 수명이 맞습니다.
        ///
        /// 갱신 가능한 정적 UBO 는 링 사본마다 주소가 달라, 사본 조합마다 CBV/SRV 칸 묶음 변형을 그때그때 만들어 둡니다(Vulkan 과 같은 규칙,
        /// 조합 수는 3^(갱신 가능 버퍼 수) 이하이고 변형은 세트와 함께 놓임). G4d-2 는 묶은 변형이 가리키는 사본의 graphicsUse 도 찍어야 합니다.
        struct SetObject : D3D12Object {
            struct Variant {
                uint64_t key;                       // 갱신 가능 정적 UBO 마다 지금 사본 번호 2비트
                DescriptorAllocator::Range range;   // cbvSrvGpu 의 칸: 정적 UBO 칸 다음 텍스처 칸
            };
            ShaderSetLayout layout{};                           // 타입별 개수(파이프라인과 대조)
            std::vector<UniformBuffer> uniformBuffers;          // STATIC_UBO 자리
            std::vector<UniformBuffer> dynamicUniformBuffers;   // DYNAMIC_UBO 자리
            std::vector<Texture> textures;                      // SAMPLED_TEXTURE 자리
            std::vector<Sampler> samplers;                      // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            std::vector<const BufferObject*> updatable;         // 갱신 가능 정적 UBO(변형 열쇠의 순서)
            std::vector<Variant> variants;

            ~SetObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(Variant& v : variants) ctx->cbvSrvGpu.free(&v.range);
                variants.clear();
            }

            /// 지금 사본 조합의 변형. 없으면 만들어 씁니다. 실패하면 *out 을 건드리지 않습니다.
            HRESULT current(const Variant** out) {
                uint64_t key = 0;
                for(size_t k = 0; k < updatable.size(); ++k) key |= uint64_t(updatable[k]->current) << (2 * k);
                for(const Variant& v : variants) {
                    if(v.key == key) {
                        *out = &v;
                        return S_OK;
                    }
                }

                Variant v{ key, {} };
                const uint32_t count = static_cast<uint32_t>(uniformBuffers.size() + textures.size());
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
                variants.push_back(v);
                *out = &variants.back();
                return S_OK;
            }
        };
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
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
        // 채울 배열이 아직 없는 타입(결합 샘플러·입력 첨부 — 준고급, 저장 버퍼 — G5)
        if(count(ShaderResourceType::COMBINED_SAMPLER) || count(ShaderResourceType::INPUT_ATTACHMENT)
            || count(ShaderResourceType::STATIC_STORAGE) || count(ShaderResourceType::DYNAMIC_STORAGE)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }

        // ---- 개수: 레이아웃의 타입별 개수와 같아야 함. 샘플러를 생략하면 텍스처마다 기본 샘플러(개수가 같을 때만) ----
        const bool defaultSamplers = o.samplerCount == 0 && count(ShaderResourceType::SAMPLER) > 0;
        if(o.uniformBufferCount != count(ShaderResourceType::STATIC_UBO) || o.dynamicUniformBufferCount != count(ShaderResourceType::DYNAMIC_UBO)
            || o.textureCount != count(ShaderResourceType::SAMPLED_TEXTURE)
            || (defaultSamplers ? count(ShaderResourceType::SAMPLER) != o.textureCount : o.samplerCount != count(ShaderResourceType::SAMPLER))) {
            LOGWITH("Shader resource set mismatch: resource counts differ from the set layout (UBO", o.uniformBufferCount, "/",
                count(ShaderResourceType::STATIC_UBO), ", dynamic UBO", o.dynamicUniformBufferCount, "/", count(ShaderResourceType::DYNAMIC_UBO),
                ", texture", o.textureCount, "/", count(ShaderResourceType::SAMPLED_TEXTURE), ", sampler", o.samplerCount, "/",
                count(ShaderResourceType::SAMPLER), ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SET_RESOURCE_COUNT);
            return {};
        }
        if((o.uniformBufferCount && !o.uniformBuffers) || (o.dynamicUniformBufferCount && !o.dynamicUniformBuffers)
            || (o.textureCount && !o.textures) || (o.samplerCount && !o.samplers)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto s = std::make_unique<SetObject>();
        s->layout = desc;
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
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).push_back(*list[i]);
                if(!dynamicSlot && !b->fixed) s->updatable.push_back(b);   // 동적 UBO 는 루트 CBV 라 그리기 때 사본 주소를 씀
            }
        }
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !t->isCurrent() || !t->srv.block) {   // SRV 가 없으면 sampledAfter 가 아닌 렌더 타깃(그런 핸들은 꺼낼 길이 없음)
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->textures.push_back(*o.textures[i]);
            if(defaultSamplers) s->samplers.push_back(t->defaultSampler);
        }
        for(uint32_t i = 0; i < o.samplerCount; ++i) {
            const auto sm = o.samplers[i] ? static_cast<const SamplerObject*>(o.samplers[i]->get()) : nullptr;
            if(!sm || !sm->isCurrent()) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->samplers.push_back(*o.samplers[i]);
        }
        if(s->updatable.size() > 32) {   // 변형 열쇠 64비트 = 버퍼마다 2비트
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UPDATABLE_BUFFER_COUNT);
            return {};
        }

        const SetObject::Variant* first = nullptr;
        const HRESULT hr = s->current(&first);   // 지금 조합의 변형을 미리 만들어 실패를 여기서 알림
        if(FAILED(hr)) {
            if(hr == E_OUTOFMEMORY) LOGWITH("Shader-visible descriptor heap is full (", GPU_DESCRIPTOR_CAPACITY, "descriptors)");
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        return ShaderResourceSet(adopt(std::move(s)));
    }

    void ShaderResourceSet::disposeValue() { static_cast<D3D12Object*>(get())->dispose(); }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다.
    bool Graphics::supports(GfxFeature) { return false; }

    // =====================================================================
    // 패스·패스 노드 — G4d-2 에서 채웁니다. 그때까지 패스는 만들 수 없고, 화면 패스는 위 present 노드의 고정색 지우기입니다.
    // =====================================================================

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
        return {};
    }
    TargetLayout PresentGraph::targetLayout() const {
        TargetLayout t;
        t.color[0] = TextureFormat::NONE;
        return t;
    }
    void PassGraph::execute() {}
    // 아래는 비어 있지 않은 핸들에서만 불리므로 닿지 않습니다.
    void RenderPass::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    uint32_t RenderPass::width() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t RenderPass::height() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    TargetLayout RenderPass::targetLayout() const { YR_DEBUG_ALERT("unreachable"); return TargetLayout{}; }
    uint32_t RenderPass::rotationQuarters() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    ClipConvention RenderPass::clipConvention() const { YR_DEBUG_ALERT("unreachable"); return NATIVE_CLIP_CONVENTION; }
    Texture RenderPass::colorTarget(uint32_t) const { YR_DEBUG_ALERT("unreachable"); return {}; }
    Texture RenderPass::depthTarget() const { YR_DEBUG_ALERT("unreachable"); return {}; }
    void RenderPass::setViewport(float, float, float, float) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::setScissor(int32_t, int32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::bindPipeline(const Pipeline&) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::bindSet(uint32_t, const ShaderResourceSet&, const uint32_t*, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::push(const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::draw(const Mesh*, uint32_t, uint32_t, const Mesh*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::record(const DrawItem&) { YR_DEBUG_ALERT("unreachable"); }
}
