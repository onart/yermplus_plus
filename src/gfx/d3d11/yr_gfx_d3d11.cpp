#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_log.h"
#include "../../core/yr_frame_stats.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../../platform/yr_gui_internal.h"
#include "../yr_gfx_node_data.h"
#include "../yr_gfx_recipe.h"
#include "../../shaders/yr_shader_blob.h"

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d11_1.h>
#include <dxgi1_5.h>
#include "yr_gfx_d3d11.h"   // 저수준 접근(GfxLowLevel)
// 셰이더 resolve 빌트인(spec-04q G9b, src/shaders/gfx)
#include "gfx/msaa_resolve_vert_yrsh.h"
#include "gfx/msaa_resolve_color_frag_yrsh.h"
#include "gfx/stencil_copy_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_nearest_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_sample0_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_farthest_frag_yrsh.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <iterator>
#include "../../core/yr_unique_ptr.h"
#include <thread>
#include "../../core/yr_array.h"
#include "../../core/yr_algorithm.h"
#include "../../core/yr_string.h"

namespace yr {
    const char* backendName() noexcept { return "d3d11"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::DXBC)); }

    namespace {
        /// COM 객체를 놓고 nullptr 로 둡니다.
        template<class T> void release(T*& p) {
            if(p) { p->Release(); p = nullptr; }
        }

        // ---- 리소스 객체 공통 -------------------------------------------------------------------
        //
        // D3D11 에는 지연 해제가 없습니다(사용자, 2026-10-18). 마지막 참조가 놓이면 그 자리에서 COM 객체를 놓습니다 —
        // GPU 가 아직 쓰는 중이어도 Release 는 안전하고 실제 해제는 드라이버가 미룹니다. 밖에서 보는 계약("마지막 참조를 놓으면
        // 해제")은 Vulkan 과 같습니다. 큐 제출 번호·배리어·소유권은 Vulkan 안쪽 장치라 대응물이 없습니다.

        struct D3D11Object : detail::GfxObject {
            D3D11Object* livePrev = nullptr;   // LiveList
            D3D11Object* liveNext = nullptr;
            uint32_t generation = 0;           // 만든 디바이스 세대
            UniquePtr<detail::GfxRecipe> recipe;   // 잃은 뒤 다시 만들 재료(spec-62, DeviceLostPolicy::RECREATE 일 때만)

            D3D11Object() = default;
            /// 파생의 옮기기가 내용만 옮기게 합니다(takeBody): 참조 수·목록 고리·세대·이름은 객체의 신원이라 그대로 둡니다.
            D3D11Object& operator=(D3D11Object&&) noexcept { return *this; }
            /// GPU 쪽이 빈(잃은) 이것에 같은 종류의 o 의 내용을 옮기고 o 를 비웁니다(detail::moveIntoLost). 못 옮기는 종류이거나 꼴이 다르면 false.
            virtual bool takeBody(D3D11Object*) { return false; }
            virtual ~D3D11Object() = default;
            /// COM 객체를 놓고 비웁니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다(핸들은 빈 껍데기가 됨).
            virtual void releaseGpu() = 0;
#if YR_GPU_PROFILE
            /// 디버그 이름(spec-29 GT ③b): 지금 있는 원래 핸들 모두에 n 을 닮(종류마다 덮어씀 — 원래 객체가 없는 종류는 그대로).
            virtual void applyDebugName(const char*) {}
#endif
            /// 지금 디바이스의 것인가. 디바이스를 바꿨거나(switchAdapter) free 뒤면 GPU 쪽은 이미 놓였습니다(아래 ctx 뒤에 정의).
            bool isCurrent() const;
            /// 마지막 참조가 놓였을 때(핸들의 disposeValue). 살아 있는 목록에서 빼고 지웁니다.
            void dispose();
        };

        /// 핸들이 살아 있는 리소스(침입형 양방향 목록). 디바이스를 놓을 때 남은 것의 GPU 쪽을 강제로 놓는 데 씁니다.
        struct LiveList {
            D3D11Object* head = nullptr;
            uint32_t count = 0;

            void link(D3D11Object* o) {
                o->livePrev = nullptr;
                o->liveNext = head;
                if(head) head->livePrev = o;
                head = o;
                ++count;
            }
            void unlink(D3D11Object* o) {
                if(o->livePrev) o->livePrev->liveNext = o->liveNext;
                else head = o->liveNext;
                if(o->liveNext) o->liveNext->livePrev = o->livePrev;
                o->livePrev = o->liveNext = nullptr;
                --count;
            }
            /// o 의 것을 모두 가져옵니다(o 는 빔).
            void take(LiveList& o) {
                if(!o.head) return;
                D3D11Object* tail = o.head;
                while(tail->liveNext) tail = tail->liveNext;
                tail->liveNext = head;
                if(head) head->livePrev = tail;
                head = o.head;
                count += o.count;
                o = LiveList{};
            }
            /// 잃은 목록 from 의 o 를 지금 디바이스(generation)의 것으로 되돌립니다. GPU 쪽은 이미 다시 만든 뒤여야 합니다.
            void revive(D3D11Object* o, LiveList& from, uint32_t generation) {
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

        /// 단계(정점·픽셀)마다 지금 묶여 있는 상수 버퍼·SRV·샘플러. 같은 범위가 이미 묶여 있으면 다시 부르지 않습니다.
        /// 레지스터는 파이프라인(셰이더)이 정하므로 세트 자리가 아니라 레지스터로 기억합니다(다른 파이프라인의 다른 세트가 같은
        /// 레지스터를 덮을 수 있음). 패스를 열 때 SRV 를 비웁니다 — 이번 타깃이 입력에 남아 있으면 런타임이 OM 에 묶으면서 그 SRV 를
        /// 조용히 null 로 바꿔(실측: 디버그 레이어 메시지 없음) 이 기억이 실제 상태와 어긋나기 때문입니다.
        /// ClearState 뒤에는 통째로 비웁니다.
        struct BindCache {
            static constexpr uint32_t STAGES = 2;   // 0 정점, 1 픽셀
            ID3D11Buffer* cbs[STAGES][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
            ID3D11ShaderResourceView* srvs[STAGES][D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
            ID3D11SamplerState* samplers[STAGES][D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT]{};
            uint32_t srvEnd[STAGES]{};               // 묶인 SRV 칸의 끝(패스를 열 때 비울 범위)
            /// 11.1 오프셋 경로로 묶은 상수 버퍼의 시작 상수(16 바이트 단위). 버퍼 포인터가 같을 때만 의미가 있습니다
            /// (정적 UBO 는 늘 통째로 묶고 동적 UBO·push 버퍼와 포인터가 겹치지 않으므로, 통째로 묶을 때는 갱신하지 않음).
            UINT cbFirst[STAGES][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
        };

        // 11.1 링(사용자, 2026-10-24). 동적 UBO 는 앞쪽에 칸 전부(stride × count)를 두고 뒤에 update 된 칸을 NO_OVERWRITE 로
        // 이어 쓰며, 꽉 차면 DISCARD 로 새 메모리에 그림자 전체를 앞쪽에 두고 처음부터. push 는 256 바이트씩 이어 씁니다.
        constexpr uint32_t RING_TAIL_MIN = 65536;    // 동적 UBO 링의 뒤쪽 크기 하한(뒤쪽 = max(stride × count, 이것))
        constexpr uint32_t PUSH_RING_SIZE = 65536;   // push 링 크기(256 바이트 칸 256 개)
    }

    // ---- 디바이스 (설계 03 U5/U7) ------------------------------------------------------------
    //
    // 어댑터는 소프트웨어 어댑터를 빼고 **전용 비디오 메모리가 가장 많은 것**을 고릅니다(같으면 열거 순).
    //
    // 일부 휴대용 기기는 외장 GPU 를 살려 둔 채 잠그는 옵션이 있어, 그 어댑터로 디바이스는 만들어지지만
    // 스왑체인 생성이 DEVICE_REMOVED 로 실패합니다. 그래서 **메인 창의 present 노드가 초기화될 때**
    // 스왑체인 생성이 그렇게 실패하면 그 어댑터를 후보에서 빼고 디바이스를 다시 만듭니다(switchAdapter).
    namespace {
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

        /// 셰이더 resolve(spec-04q G9b — 깊이 모드 전부, 색 SAMPLE_ZERO)의 디바이스 공용 객체: 전체 화면 삼각형 정점 셰이더, 종류마다 픽셀 셰이더
        /// (MSAA 본체를 t0 의 Texture2DMS 로 읽음), 깊이는 늘 통과·쓰기 / 색은 깊이 끔 상태, 컬링 없는 래스터 상태. 처음 쓸 때 만듭니다.
        struct ResolveKit {
            enum Kind : uint32_t { COLOR_SAMPLE_ZERO, DEPTH_NEAREST, DEPTH_SAMPLE_ZERO, DEPTH_FARTHEST, KIND_COUNT };
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps[KIND_COUNT]{};
            ID3D11PixelShader* stencilCopy{};   // 스텐실 사본(spec-38 GB④): 스텐실 면 보기(X24_G8 의 G)를 R8_UINT 로
            ID3D11DepthStencilState* depthWrite{};
            ID3D11DepthStencilState* depthOff{};
            ID3D11RasterizerState* raster{};

            /// 셋이 다 있으면 참(없으면 만듦).
            bool prepare(ID3D11Device* device) {
                if(vs) return true;
                const unsigned char* const blobData[KIND_COUNT + 1] = { msaa_resolve_color_frag_yrsh, msaa_resolve_depth_nearest_frag_yrsh,
                    msaa_resolve_depth_sample0_frag_yrsh, msaa_resolve_depth_farthest_frag_yrsh, msaa_resolve_vert_yrsh };
                const size_t blobSize[KIND_COUNT + 1] = { msaa_resolve_color_frag_yrsh_size, msaa_resolve_depth_nearest_frag_yrsh_size,
                    msaa_resolve_depth_sample0_frag_yrsh_size, msaa_resolve_depth_farthest_frag_yrsh_size, msaa_resolve_vert_yrsh_size };
                HRESULT hr = S_OK;
                for(uint32_t k = 0; k <= KIND_COUNT && SUCCEEDED(hr); ++k) {
                    ShaderBlob blob;
                    size_t size = 0;
                    const void* code = ShaderBlob::open(blobData[k], blobSize[k], &blob) == ShaderBlob::Result::OK ? blob.code(ShaderTarget::DXBC, &size) : nullptr;
                    if(!code) { hr = E_FAIL; break; }
                    hr = k == KIND_COUNT ? device->CreateVertexShader(code, size, nullptr, &vs) : device->CreatePixelShader(code, size, nullptr, &ps[k]);
                }
                if(SUCCEEDED(hr)) {
                    ShaderBlob blob;
                    size_t size = 0;
                    const void* code = ShaderBlob::open(stencil_copy_frag_yrsh, stencil_copy_frag_yrsh_size, &blob) == ShaderBlob::Result::OK
                        ? blob.code(ShaderTarget::DXBC, &size) : nullptr;
                    hr = code ? device->CreatePixelShader(code, size, nullptr, &stencilCopy) : E_FAIL;
                }
                D3D11_DEPTH_STENCIL_DESC dd{};
                dd.DepthEnable = TRUE;
                dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
                dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
                if(SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&dd, &depthWrite);
                dd.DepthEnable = FALSE;
                dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
                if(SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&dd, &depthOff);
                D3D11_RASTERIZER_DESC rd{};
                rd.FillMode = D3D11_FILL_SOLID;
                rd.CullMode = D3D11_CULL_NONE;
                rd.DepthClipEnable = TRUE;
                if(SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rd, &raster);
                if(FAILED(hr)) {
                    destroy();
                    return false;
                }
                return true;
            }

            void destroy() {
                release(vs);
                for(ID3D11PixelShader*& p : ps) release(p);
                release(stencilCopy);
                release(depthWrite);
                release(depthOff);
                release(raster);
            }
        };

        struct D3D11Context {
            IDXGIFactory2* factory{};
            ID3D11Device* device{};          // switchAdapter 가 후보를 다 쓰면 nullptr
            ID3D11DeviceContext* context{};
            /// 11.1 런타임이면(DiscardView·*SetConstantBuffers1). YR_D3D11_FORCE_11_0 이면 늘 nullptr(11.0 경로만 시험).
            ID3D11DeviceContext1* context1{};
            /// D3D11_OPTIONS 의 ConstantBufferOffsetting(context1 이 있을 때만). 참이면 동적 UBO·push 가 11.1 링 경로입니다.
            /// 런타임은 ConstantBufferPartialUpdate·MapNoOverwriteOnDynamicConstantBuffer 를 이것과 늘 같게 둡니다(문서).
            /// 기능 수준이 아니라 이 비트로 고릅니다(새 드라이버면 11_0 기능 수준에서도 참).
            bool cbOffsetting = false;
            LUID adapter{};                  // 지금 디바이스의 어댑터
            Array<LUID> excluded;      // 스왑체인을 만들 수 없었던 어댑터
            uint32_t generation = 0;         // 디바이스를 만들 때마다 +1. 옛 디바이스의 스왑체인·리소스를 가려냄
            bool tearing = false;            // DXGI_FEATURE_PRESENT_ALLOW_TEARING. vsync 끔에 씁니다(설계 03 §2.4)
            GfxLimits gfxLimits{};           // Graphics::limits(spec-19). 생성·기록 검사도 이 칸을 봅니다(createDevice 가 채움)
#ifndef NDEBUG
            ID3D11InfoQueue* infoQueue{};    // 디버그 레이어가 있을 때만
#endif
            // ---- 리소스 (디바이스와 함께 만들고 함께 놓음) ----
            LiveList live;
            Array<D3D11Object*> samplers;   // 같은 옵션이면 다시 씀(놓일 때 빼냄)
            /// push 상수의 상수 버퍼(b0). 단계마다 같은 것을 묶고, 바뀌었으면 그리기 직전에 그림자를 올립니다.
            /// 11.0 은 128 바이트를 Map(WRITE_DISCARD), 11.1 은 PUSH_RING_SIZE 링의 끝에 NO_OVERWRITE 로 이어 쓰고 그 오프셋으로 묶음.
            ID3D11Buffer* pushBuffer{};
            uint8_t pushShadow[SHADER_PUSH_CONSTANT_MAX]{};
            bool pushDirty = true;
            uint32_t pushTail = PUSH_RING_SIZE;   // 11.1: 이어 쓸 자리(처음은 꽉 찬 것으로 두어 DISCARD 부터)
            uint32_t pushOffset = 0;              // 11.1: 지금 내용이 든 바이트 위치
            BindCache bound;
            uint64_t drawSerial = 0;          // 그리기마다 +1. 한 그리기 안에서 같은 동적 UBO 를 다른 칸으로 묶는 것을 가려냄
            ResolveKit resolve;               // MSAA 셰이더 resolve(spec-04q G9b)

            // ---- 읽기(spec-04n G8b): 요청마다 원본을 STAGING 리소스로 옮기고 이벤트 쿼리를 겁니다 ----
            struct ReadbackStaging {
                ID3D11Resource* resource{};
                bool texture = false;                      // 텍스처(format·width·height 가 같아야 다시 씀) 또는 버퍼(bytes 이상이면 씀)
                DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
                uint32_t width = 0, height = 0;
                uint64_t bytes = 0;
            };
            struct PendingReadback {
                uint64_t ticket = 0;
                ReadbackCallback callback = nullptr;
                void* user = nullptr;
                ID3D11Query* query{};                      // 옮기는 복사 뒤에 건 이벤트. 끝나면 콜백
                ReadbackStaging staging;                   // lost 면 비어 있음
                bool lost = false;                         // 디바이스를 놓았음 → DEVICE_LOST 로 콜백
                bool depth24 = false;                      // D24 정수(32비트 칸의 아래 24비트) → float32 로 풀어 줌
                uint64_t skip = 0;                         // 버퍼: 중간 버퍼의 앞에서 건너뛸 바이트
                ReadbackResult meta;                       // data 를 뺀 결과(크기·포맷)
            };
            Array<ReadbackStaging> freeStaging;      // 다시 쓸 STAGING 리소스(링, 넷까지)
            Array<PendingReadback> readbacks;        // 요청 순서
            /// 깊이 타깃의 부분 사각형 복사용 중간 텍스처(깊이 바인드 없는 TYPELESS, 타깃과 같은 크기). D3D11 은 깊이 타깃에서
            /// 통째로만 복사하므로 여기로 통째 옮긴 뒤 사각형을 옮깁니다(사용자 2026-11-07). 크기·포맷이 다르면 새로 만듦.
            ID3D11Texture2D* depthCopyScratch{};
            /// 서브패스 일부만 돈 렌더 패스 사슬(yr_gfx_pass.h 사슬 절). 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫습니다.
            ChainObject* openChain = nullptr;
#if YR_GPU_CAPTURE
            void* captureSubpassNode = nullptr;   // SubpassGraph 가 서브패스를 돌리는 동안 그 노드의 캡처 자리(spec-65 FC)
#endif
            RenderPassChain openChainRef;   // 열려 있는 동안 사슬을 살려 둠

            /// 핸들이 아직 살아 있는 리소스의 GPU 쪽을 놓습니다(종료 순서상 Updator::finalize 가 뒤라 Updatee 가 쥔 것 등).
            /// 핸들은 빈 껍데기가 되어 lost 목록으로 가고(세대가 달라 isCurrent 가 거짓), 되살아나거나 놓일 때 CPU 쪽만 지웁니다.
            /// 디바이스 것인 push 버퍼도 놓습니다.
            void releaseResources() {
                if(!device) return;
                detail::GfxNodeData::releaseAll();      // 노드가 쥔 것(스왑체인)과 화면 패스 핸들(spec-62)
                detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의를 장치보다 먼저(spec-29 GT ②a)
                openChain = nullptr;
                openChainRef = RenderPassChain{};   // 마지막 참조면 여기서 놓임(아직 살아 있는 목록에 있음)
                if(live.count) {
                    LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                    for(D3D11Object* o = live.head; o; o = o->liveNext) o->releaseGpu();
                    lost.take(live);
                }
                // 읽기: 기다리던 것은 결과 없이 DEVICE_LOST 로 콜백합니다(다음 펌프 또는 Graphics::free).
                for(ReadbackStaging& s : freeStaging) release(s.resource);
                freeStaging.clear();
                for(PendingReadback& p : readbacks) {
                    release(p.query);
                    release(p.staging.resource);
                    p.staging = ReadbackStaging{};
                    p.lost = true;
                }
                release(depthCopyScratch);
                resolve.destroy();
                samplers.clear();
                release(pushBuffer);
                pushDirty = true;
                pushTail = PUSH_RING_SIZE;
                pushOffset = 0;
                bound = BindCache{};
            }
            void releaseDevice() {
                releaseResources();
#ifndef NDEBUG
                release(infoQueue);
#endif
                if(context) {   // flip 모델은 창 하나에 스왑체인 하나라, 미뤄 둔 해제(스왑체인)를 여기서 끝내야 새 디바이스가 만들 수 있음
                    context->ClearState();
                    context->Flush();
                }
                release(context1);
                cbOffsetting = false;
                release(context);
                release(device);
            }
            ~D3D11Context() {
                releaseDevice();
                release(factory);
            }
        };
        D3D11Context* ctx{};

        bool D3D11Object::isCurrent() const { return ctx && ctx->device && generation == ctx->generation; }

        void D3D11Object::dispose() {
            if(isCurrent()) ctx->live.unlink(this);
            else lost.unlink(this);   // 디바이스와 함께 GPU 쪽은 이미 놓임
            delete this;
        }

        /// 디버그 레이어 메시지를 로그로 옮깁니다. 디버거 없이 실행해도 보이게 하려는 것입니다.
        void drainDebugMessages() {
#ifndef NDEBUG
            if(!ctx || !ctx->infoQueue) return;
            ID3D11InfoQueue* q = ctx->infoQueue;
            const UINT64 n = q->GetNumStoredMessages();
            for(UINT64 i = 0; i < n; ++i) {
                SIZE_T size = 0;
                if(FAILED(q->GetMessage(i, nullptr, &size))) continue;
                auto msg = static_cast<D3D11_MESSAGE*>(::operator new(size));
                if(SUCCEEDED(q->GetMessage(i, msg, &size))) {
                    // 손상·오류는 엔진이 막지 못한 잘못된 사용이므로 알립니다(시험이 알림 수로 셈). 경고 이하는 로그만.
                    if(msg->Severity <= D3D11_MESSAGE_SEVERITY_ERROR) YR_GFX_VALIDATION_ERROR("D3D11 debug:", static_cast<int>(msg->Severity), msg->pDescription);
                    else LOGWITH("D3D11 debug:", static_cast<int>(msg->Severity), msg->pDescription);
                }
                ::operator delete(msg);
            }
            q->ClearStoredMessages();
#endif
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

        HRESULT createDeviceOn(IDXGIAdapter1* adapter, UINT flags) {
            const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
            // 어댑터를 직접 줄 때는 드라이버 타입이 UNKNOWN 이어야 합니다(HARDWARE 면 E_INVALIDARG).
            return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                &ctx->device, nullptr, &ctx->context);
        }

        /// 남은 후보로 디바이스를 만듭니다. 만들 수 없는 어댑터는 후보에서 빼고 다음으로 넘어갑니다.
        bool createDevice() {
            for(;;) {
                IDXGIAdapter1* adapter = pickAdapter();
                if(!adapter) {
                    LOGWITH("No usable hardware adapter for D3D11");
                    return false;
                }
                DXGI_ADAPTER_DESC1 desc{};
                adapter->GetDesc1(&desc);
                const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifndef NDEBUG
                // 디버그 레이어(그래픽 도구 선택적 기능)가 없는 PC 에서는 실패하므로 없이 다시 시도합니다.
                HRESULT hr = createDeviceOn(adapter, flags | D3D11_CREATE_DEVICE_DEBUG);
                if(FAILED(hr)) hr = createDeviceOn(adapter, flags);
#else
                HRESULT hr = createDeviceOn(adapter, flags);
#endif
                release(adapter);
                const std::string u8Name = std::filesystem::path(desc.Description).u8string();
                const String name(u8Name.data(), u8Name.size());
                if(FAILED(hr)) {
                    LOGWITH("D3D11CreateDevice failed on", name, static_cast<long>(hr));
                    ctx->excluded.pushBack(desc.AdapterLuid);
                    continue;
                }
                ctx->adapter = desc.AdapterLuid;
                ++ctx->generation;
#ifndef NDEBUG
                ctx->device->QueryInterface(IID_PPV_ARGS(&ctx->infoQueue));   // 디버그 레이어가 없으면 실패하고 비어 있음
#endif
                // 11.1 경로: 런타임이 11.1 이면 context1, 드라이버가 오프셋을 받으면 cbOffsetting
#ifndef YR_D3D11_FORCE_11_0
                if(SUCCEEDED(ctx->context->QueryInterface(IID_PPV_ARGS(&ctx->context1)))) {
                    D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
                    ctx->cbOffsetting = SUCCEEDED(ctx->device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)))
                        && options.ConstantBufferOffsetting;
                }
#endif
                // push 상수 버퍼(11.1 이면 링). 못 만들면 push 를 쓰는 파이프라인의 그리기만 건너뜁니다(알림).
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = ctx->cbOffsetting ? PUSH_RING_SIZE : SHADER_PUSH_CONSTANT_MAX;
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                hr = ctx->device->CreateBuffer(&bd, nullptr, &ctx->pushBuffer);
                if(FAILED(hr)) LOGWITH("Failed to create the push constant buffer:", static_cast<long>(hr));
                ctx->pushDirty = true;
                ctx->pushTail = PUSH_RING_SIZE;
                // ---- 장치 한도 표(spec-19 GfxLimits). FL 11.0 이상(createDeviceOn 이 그 아래를 만들지 않음)의 API 상한이라 상수입니다.
                // 리소스 하나의 크기만 VRAM 에 따른 식: min(max(128 MB, VRAM × 0.25), 2048 MB)(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_*) ----
                {
                    GfxLimits& g = ctx->gfxLimits;
                    g = GfxLimits{};
                    const uint64_t vramMb = uint64_t(desc.DedicatedVideoMemory) >> 20;
                    const uint64_t resourceMb = yr::min<uint64_t>(yr::max<uint64_t>(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM,
                        uint64_t(double(vramMb) * D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM)), D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM);
                    g.maxStorageBufferTotal = resourceMb << 20;
                    g.maxStorageBufferBinding = yr::min<uint64_t>(uint64_t(4) << D3D11_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP, g.maxStorageBufferTotal);   // 원시 뷰 2^27 원소 × 4
                    g.maxUniformBufferBinding = D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16;   // 상수 4096 개(64 KiB)
                    g.minStorageBufferOffsetAlignment = D3D11_RAW_UAV_SRV_BYTE_ALIGNMENT;
                    g.minUniformBufferOffsetAlignment = 256;   // 11.1 상수 버퍼 오프셋(16 상수) 단위
                    g.maxTexture2D = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    g.maxTexture3D = D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
                    g.maxTextureCube = D3D11_REQ_TEXTURECUBE_DIMENSION;
                    g.maxTextureArrayLayers = D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
                    g.maxTargetHeight = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    g.maxTargetWidth = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                    // 표본 수: 그 수를 RGBA8_UNORM·D32_FLOAT 로 못 하면 장치가 못 하는 것(MULTISAMPLE)으로 봅니다
                    for(uint32_t samples = 1; samples <= 8; samples *= 2) {
                        if(Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, samples)) g.colorSampleCounts |= samples;
                        if(Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, samples)) g.depthSampleCounts |= samples;
                    }
                    g.maxDispatchGroups[0] = g.maxDispatchGroups[1] = g.maxDispatchGroups[2] = D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
                    g.maxWorkgroupSize[0] = D3D11_CS_THREAD_GROUP_MAX_X;
                    g.maxWorkgroupSize[1] = D3D11_CS_THREAD_GROUP_MAX_Y;
                    g.maxWorkgroupSize[2] = D3D11_CS_THREAD_GROUP_MAX_Z;
                    g.maxWorkgroupInvocations = D3D11_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
                    g.maxWorkgroupSharedBytes = D3D11_CS_TGSM_REGISTER_COUNT * 4;   // 32 KiB
                    g.maxAnisotropy = D3D11_REQ_MAXANISOTROPY;
                    g.maxVertexAttributes = D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
                    g.maxVertexStride = D3D11_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES;
                    g.maxDrawIndirectCount = UINT32_MAX;   // 다중이 없어 하나씩(상한 없음, spec-34 IBb)
                }
                LOGWITH("D3D11", name, "dedicated MB", desc.DedicatedVideoMemory >> 20, "tearing", ctx->tearing,
                    "feature level", ctx->device->GetFeatureLevel() == D3D_FEATURE_LEVEL_11_1 ? "11_1" : "11_0",
                    "runtime 11.1", ctx->context1 != nullptr, "cb offsetting", ctx->cbOffsetting);
#if YR_GPU_PROFILE
                {   // GPU 측정 모듈에 장치·즉시 컨텍스트(spec-29 GT ②a)
                    GpuProfileHost host;
                    host.d3d11Device = ctx->device;
                    host.d3d11Context = ctx->context;
                    detail::gpuProfileDeviceCreated(host);
                }
#endif
                return true;
            }
        }

        /// 지금 어댑터를 후보에서 빼고 다음 어댑터로 디바이스를 다시 만듭니다.
        bool switchAdapter() {
            ctx->excluded.pushBack(ctx->adapter);
            if(ctx->context) ctx->context->ClearState();
            drainDebugMessages();
            ctx->releaseDevice();
            if(!createDevice()) return false;
            detail::clearDeviceLost();
            return true;
        }

        bool isDeviceLost(HRESULT hr) {
            return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
        }
    }

#if YR_GPU_CAPTURE
    namespace {   // 아래 읽기 절(spec-65 FC3)
        void captureTouched();
        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]);
    }
#endif

    bool Graphics::init(const GraphicsConfig&) {
        if(ctx) return true;
        // 아래 도우미들이 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다.
        // 실패하면 ctx 만 비우고 돌아가고(owner 가 정리), 다 성공하면 owner 가 소유를 놓습니다.
        auto owner = makeUnique<D3D11Context>();
        ctx = owner.get();

        if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&ctx->factory)))) {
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
        YR_CAPTURE(detail::gpuCaptureReadNow = captureTouched; detail::gpuCaptureMeshSize = captureMeshSize;)
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        // 기다리던 읽기는 꼭 한 번 콜백합니다: 유휴를 기다려 끝난 것은 결과와 함께, 나머지(디바이스를 이미 놓은 것)는 DEVICE_LOST 로.
        waitDeviceIdle();
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        if(ctx->context) ctx->context->ClearState();
        ctx->releaseResources();   // 아래 보고에 엔진 리소스가 섞이지 않게 먼저
#ifndef NDEBUG
        // 아직 살아 있는 객체를 보고합니다. 디바이스 자신과 이 컨텍스트가 쥔 것 외에 나오면 누수입니다.
        ID3D11Debug* debug{};
        if(ctx->infoQueue && SUCCEEDED(ctx->device->QueryInterface(IID_PPV_ARGS(&debug)))) {
            ctx->context->Flush();
            debug->ReportLiveDeviceObjects(D3D11_RLDO_SUMMARY | D3D11_RLDO_IGNORE_INTERNAL);
            release(debug);
        }
#endif
        drainDebugMessages();
        delete ctx;
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        if(!ctx || !ctx->device) return;
        D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0 };
        ID3D11Query* query{};
        if(FAILED(ctx->device->CreateQuery(&qd, &query))) { ctx->context->Flush(); return; }
        ctx->context->End(query);
        ctx->context->Flush();
        BOOL done = FALSE;
        HRESULT hr;
        ULONGLONG begin = GetTickCount64();
        while((hr = ctx->context->GetData(query, &done, sizeof(done), 0)) == S_FALSE) {
            if(begin && GetTickCount64() - begin > 5000) {
                LOGWARN("Waiting for the GPU for more than 5 seconds");   // 알리기만 하고 계속 기다림(spec-62)
                begin = 0;
            }
            std::this_thread::yield();
        }
        release(query);
        if(isDeviceLost(hr)) detail::reportDeviceLost("GPU wait", ctx->device->GetDeviceRemovedReason());
    }

    // =====================================================================
    // 리소스 (spec-04d G4a-1: G2b~G2g 를 따라감)
    // =====================================================================
    //
    // 만드는 즉시 내용이 들어갑니다(업로드 묶음은 할 일이 없고 isUploaded 는 늘 true). 갱신 가능한 버퍼는 USAGE_DYNAMIC +
    // Map(WRITE_DISCARD) 이라, GPU 가 아직 읽는 중에 다시 써도 드라이버가 새 메모리를 줍니다(링 사본은 Vulkan 안쪽 장치라 사본 1개).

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

        /// Mesh·UniformBuffer·StorageBuffer 공용.
        /// 메시: 정점(+ 4 바이트 정렬한 인덱스) 한 버퍼. 고정이면 IMMUTABLE, 갱신 가능이면 DYNAMIC.
        /// 저장 버퍼(G5e): 원시(raw) 버퍼(MISC_BUFFER_ALLOW_RAW_VIEWS)이고 셰이더에서는 ByteAddressBuffer·RWByteAddressBuffer 입니다.
        ///   쓰는 버퍼는 DEFAULT + UAV, 읽기만 하는 고정 버퍼는 IMMUTABLE, 갱신 가능이면 DYNAMIC(update 마다 그림자를 통째로 올림).
        ///   정적이면 버퍼 전체의 SRV(쓰면 UAV 도)를 만들 때 만들고, 동적이면 SRV·UAV 에 동적 오프셋이 없어 칸마다 따로 만든 뷰
        ///   (FirstElement = 칸 위치)를 골라 묶습니다 — 뷰는 그 칸을 처음 묶을 때 만들어 둡니다(사용자 2026-10-25).
        /// 유니폼 버퍼: 정적이면 칸 하나 크기의 CB(고정이면 IMMUTABLE, 갱신 가능이면 DYNAMIC 이고 update 마다 그림자를 통째로 올림).
        ///   동적이면 11.0 은 칸 하나 크기의 단일 CB 이고, 그리기 직전에 고른 칸을 그림자에서 Map(WRITE_DISCARD) 으로 옮깁니다.
        ///   11.1(cbOffsetting)은 링 CB(앞쪽에 칸 전부 + 뒤쪽 이어 쓰기)이고, 그리기 직전에 고른 칸이 링에 없으면(update 뒤) 끝에
        ///   NO_OVERWRITE 로 이어 쓰고 그 오프셋으로 묶습니다. 꽉 차면 DISCARD 로 새 메모리에 그림자 전체를 앞쪽에 두고 처음부터.
        struct BufferObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11Buffer* buffer{};
            bool fixed = true;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0, vertexCount = 0;
            uint32_t indexSize = 0, indexCapacity = 0, indexCount = 0;
            uint32_t indexOffset = 0;   // 인덱스 영역 시작(4 바이트 정렬)
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            bool dynamic = false;
            /// 갱신 가능 버퍼(메시 포함)·동적 UBO 의 내용(WRITE_DISCARD 는 버퍼 전체를 새로 주므로 통째로 다시 씀). 고정 유니폼 버퍼도
            /// detail::keepsForRestore 면 있습니다. 있으면 디바이스를 잃은 뒤 되살아납니다(spec-62).
            Array<uint8_t> shadow;
            bool zeroed = false;            // 고정인데 처음 내용 없이 0 으로 만듦(GPU 가 채움) — 잃은 뒤 다시 0 으로 되살림(spec-62)
            D3D11_BUFFER_DESC desc{};       // 되살릴 때 같은 버퍼를 만듦
            uint32_t loadedIndex = UINT32_MAX;   // 동적 UBO: 단일 CB 에 지금 든 칸. 그 칸을 update 하면 UINT32_MAX(다음 그리기에 다시 올림)
            uint64_t drawSerial = 0;             // 동적 UBO(11.0): 마지막으로 칸을 정한 그리기와 그 칸
            uint32_t drawIndex = 0;
            Array<uint32_t> ringOffsets;   // 동적 UBO(11.1): 칸마다 지금 내용이 든 바이트 위치. UINT32_MAX 면 없음(update 뒤·첫 DISCARD 전)
            uint32_t ringTail = 0;               // 동적 UBO(11.1): 이어 쓸 자리(처음은 ringSize 로 두어 DISCARD 부터)
            uint32_t ringSize = 0;               // 동적 UBO(11.1): 버퍼 크기
            // 저장 버퍼
            bool storage = false;
            bool writable = false;
            bool indirect = false;               // 간접 인자로 읽을 수 있음(MISC_DRAWINDIRECT_ARGS, spec-34 IBa)
            ID3D11ShaderResourceView* srv{};      // 정적: 버퍼 전체
            ID3D11UnorderedAccessView* uav{};     // 정적·쓰는 버퍼: 버퍼 전체
            Array<ID3D11ShaderResourceView*> elementSrvs;   // 동적: 칸마다(처음 쓸 때 만듦)
            Array<ID3D11UnorderedAccessView*> elementUavs;  // 동적·쓰는 버퍼: 칸마다(처음 쓸 때 만듦)

            /// 동적 저장 버퍼 칸 index 의 뷰(없으면 만듦). 쓰면 UAV, 아니면 SRV 를 *srvOut·*uavOut 중 하나에. 실패하면 false.
            bool elementView(uint32_t index, bool write, ID3D11ShaderResourceView** srvOut, ID3D11UnorderedAccessView** uavOut) {
                if(write) {
                    if(!elementUavs[index]) {
                        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                        ud.Format = DXGI_FORMAT_R32_TYPELESS;
                        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                        ud.Buffer.FirstElement = elementStride / 4 * index;
                        ud.Buffer.NumElements = elementSize / 4;
                        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                        const HRESULT hr = ctx->device->CreateUnorderedAccessView(buffer, &ud, &elementUavs[index]);
                        if(FAILED(hr)) { LOGWITH("Failed to create a storage buffer element view:", static_cast<long>(hr)); return false; }
                    }
                    *uavOut = elementUavs[index];
                    return true;
                }
                if(!elementSrvs[index]) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                    sd.Format = DXGI_FORMAT_R32_TYPELESS;
                    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
                    sd.BufferEx.FirstElement = elementStride / 4 * index;
                    sd.BufferEx.NumElements = elementSize / 4;
                    sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
                    const HRESULT hr = ctx->device->CreateShaderResourceView(buffer, &sd, &elementSrvs[index]);
                    if(FAILED(hr)) { LOGWITH("Failed to create a storage buffer element view:", static_cast<long>(hr)); return false; }
                }
                *srvOut = elementSrvs[index];
                return true;
            }

            BufferObject& operator=(BufferObject&&) = default;
            /// 이미 만든 세트·쓰는 쪽이 기대하는 꼴(메시인가, 동적 자리, 갱신 가능, 쓰기, 간접 인자)이 같아야 합니다.
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<BufferObject*>(o);
                if((vertexStride != 0) != (f->vertexStride != 0) || dynamic != f->dynamic || (vertexStride == 0 && fixed != f->fixed)
                    || (writable && !f->writable) || (indirect && !f->indirect)) return false;
                *this = std::move(*f);
                *f = BufferObject{};
                return true;
            }
            ~BufferObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(ID3D11ShaderResourceView*& v : elementSrvs) release(v);
                for(ID3D11UnorderedAccessView*& v : elementUavs) release(v);
                release(uav);
                release(srv);
                release(buffer);
            }
        };
    }

    namespace {
        /// 빈 핸들이면 알리고, 잃은 디바이스의 핸들이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        BufferObject* liveBuffer(detail::GfxObject* o) {
            auto b = static_cast<BufferObject*>(o);
            if(!b || !b->isCurrent()) {
                if(b) {
                    detail::logStaleHandle(b, "Buffer");
                    if(detail::onGfxTickThread()) detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT("buffer handle is empty");
                return nullptr;
            }
            return b;
        }
    }

    void Graphics::beginUploadBatch() {}   // D3D11 은 만드는 즉시 내용이 들어갑니다
    void Graphics::endUploadBatch() {}

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        const size_t vertexBytes = size_t(o.vertexStride) * o.vertexCount;
        b->indexOffset = static_cast<uint32_t>((vertexBytes + 3) / 4 * 4);
        size_t size = indexed ? b->indexOffset + size_t(b->indexSize) * b->indexCapacity : vertexBytes;
        if(o.gpuWritable) {
            // 컴퓨트가 쓰는 메시(spec-58 AN4): 같은 버퍼가 쓰는 원시 저장 칸 하나(Graphics::meshStorage). 크기는 4 의 배수로 올림.
            size = (size + 3) / 4 * 4;
            if(size > ctx->gfxLimits.maxStorageBufferBinding) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
                return {};
            }
            b->storage = true;
            b->writable = true;
            b->elementSize = b->elementStride = uint32_t(size);
            b->elementCount = 1;
        }
        b->vertexCount = o.vertices || o.gpuWritable ? o.vertexCount : 0;
        b->indexCount = o.indices || (o.gpuWritable && indexed) ? o.indexCount : 0;   // gpuWritable 은 컴퓨트가 쓰니 가득으로 셈

        // 처음 내용(고정이면 필수). 정점과 인덱스를 한 덩어리로 모읍니다.
        Array<uint8_t> bytes;
        if(o.vertices || o.gpuWritable) {   // gpuWritable 이고 vertices 가 없으면 정점 자리는 0
            bytes.assign(size, 0);
            if(o.vertices) std::memcpy(bytes.data(), o.vertices, vertexBytes);
            if(o.indices) std::memcpy(bytes.data() + b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
        }
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(size);
        bd.Usage = o.gpuWritable ? D3D11_USAGE_DEFAULT : o.fixed ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER | (indexed ? D3D11_BIND_INDEX_BUFFER : 0)
            | (o.gpuWritable ? D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS : 0);
        bd.CPUAccessFlags = o.fixed ? 0 : D3D11_CPU_ACCESS_WRITE;
        bd.MiscFlags = o.gpuWritable ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
        const D3D11_SUBRESOURCE_DATA init{ bytes.data(), 0, 0 };
        HRESULT hr = ctx->device->CreateBuffer(&bd, bytes.empty() ? nullptr : &init, &b->buffer);
        if(SUCCEEDED(hr) && o.gpuWritable) {   // createStorageBuffer 의 정적 뷰와 같음(버퍼 전체)
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_TYPELESS;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            sd.BufferEx.NumElements = UINT(size / 4);
            sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
            hr = ctx->device->CreateShaderResourceView(b->buffer, &sd, &b->srv);
            if(SUCCEEDED(hr)) {
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                ud.Format = DXGI_FORMAT_R32_TYPELESS;
                ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                ud.Buffer.NumElements = UINT(size / 4);
                ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                hr = ctx->device->CreateUnorderedAccessView(b->buffer, &ud, &b->uav);
            }
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(!o.fixed) {   // updateRange 가 WRITE_DISCARD 로 통째로 다시 쓸 내용
            if(bytes.empty()) bytes.assign(size, 0);
            b->shadow = std::move(bytes);
        }
        b->zeroed = o.gpuWritable && !o.vertices && !o.indices;
        b->desc = bd;
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        Mesh created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Mesh::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("vertexCount", vertexCount).uintArg("indexCount", indexCount);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        // WRITE_DISCARD 는 버퍼 전체를 새 메모리로 주므로(이전 내용은 GPU 가 다 읽을 때까지 남음) 쓸 것을 다 씁니다.
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a mesh:", static_cast<long>(hr));
            return false;
        }
        if(vertexCount) std::memcpy(m.pData, vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(static_cast<uint8_t*>(m.pData) + b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        ctx->context->Unmap(b->buffer, 0);
        if(vertexCount) std::memcpy(b->shadow.data(), vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(b->shadow.data() + b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        b->vertexCount = vertexCount;
        b->indexCount = indexCount;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || (vertexCount && !vertices) || (indexCount && !indices)
            || (vertexCount && (vertexCount > b->vertexCount || firstVertex > b->vertexCount - vertexCount))
            || (indexCount && (indexCount > b->indexCount || firstIndex > b->indexCount - indexCount))) return false;
        if(!vertexCount && !indexCount) return true;
        // WRITE_DISCARD 는 버퍼 전체를 새 메모리로 주므로 그림자에 바꾼 뒤 그리는 범위를 통째로 올립니다.
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a mesh:", static_cast<long>(hr));
            return false;
        }
        if(vertexCount) std::memcpy(b->shadow.data() + size_t(b->vertexStride) * firstVertex, vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(b->shadow.data() + b->indexOffset + size_t(b->indexSize) * firstIndex, indices, size_t(b->indexSize) * indexCount);
        std::memcpy(m.pData, b->shadow.data(), size_t(b->vertexStride) * b->vertexCount);
        if(b->indexCount) std::memcpy(static_cast<uint8_t*>(m.pData) + b->indexOffset, b->shadow.data() + b->indexOffset, size_t(b->indexSize) * b->indexCount);
        ctx->context->Unmap(b->buffer, 0);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;   // 만드는 즉시 들어감
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.size > ctx->gfxLimits.maxUniformBufferBinding) {   // 상수 4096 개(64 KiB)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        // 동적 UBO 칸 정렬은 256(11.1 의 *SetConstantBuffers1 오프셋 단위 = 상수 16 개). 11.0 경로에서는 그림자 배치에만 쓰입니다.
        b->elementStride = o.dynamic ? (o.size + 255) / 256 * 256 : o.size;
        b->elementCount = o.count;
        UINT byteWidth = (o.size + 15) / 16 * 16;   // 상수 버퍼 크기는 16 의 배수
        if(o.dynamic && ctx->cbOffsetting) {   // 11.1 링: 앞쪽 칸 전부 + 뒤쪽 max(칸 전부, RING_TAIL_MIN). 첫 그리기가 DISCARD 로 채움
            const size_t base = size_t(b->elementStride) * o.count;
            const size_t size = base + yr::max(base, size_t(RING_TAIL_MIN));
            if(size > UINT32_MAX) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
                return {};
            }
            byteWidth = static_cast<UINT>(size);
            b->ringSize = byteWidth;
            b->ringTail = byteWidth;
            b->ringOffsets.assign(o.count, UINT32_MAX);
        }

        // 그림자: 동적이거나 갱신 가능하면(잃은 뒤 되살릴 것이면 고정도). initialData 는 칸 사이 틈 없이 size × count 바이트, 그림자는 칸마다 stride.
        if(o.dynamic || !o.fixed || detail::keepsForRestore()) {
            b->shadow.assign(size_t(b->elementStride) * o.count, 0);
            if(o.initialData) {
                for(uint32_t i = 0; i < o.count; ++i) {
                    std::memcpy(b->shadow.data() + size_t(b->elementStride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
                }
            }
        }
        // 버퍼의 처음 내용: 정적이면 그 칸(16 의 배수로 채움). 동적은 그리기 때 옮기므로 없음.
        Array<uint8_t> init;
        if(!o.dynamic) {
            init.assign(byteWidth, 0);
            if(o.initialData) std::memcpy(init.data(), o.initialData, o.size);
        }
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = byteWidth;
        bd.Usage = (o.fixed && !o.dynamic) ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = bd.Usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0;
        const D3D11_SUBRESOURCE_DATA data{ init.data(), 0, 0 };
        const HRESULT hr = ctx->device->CreateBuffer(&bd, init.empty() ? nullptr : &data, &b->buffer);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        b->desc = bd;
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        UniformBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void UniformBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        std::memcpy(b->shadow.data() + size_t(b->elementStride) * index + offset, data, size);
        if(b->dynamic) {   // 그리기 때 고른 칸을 옮기므로, 지금 든 칸을 바꿨으면 다음 그리기에 다시 올림
            if(b->loadedIndex == index) b->loadedIndex = UINT32_MAX;          // 11.0: 단일 CB 에 든 칸
            if(!b->ringOffsets.empty()) b->ringOffsets[index] = UINT32_MAX;   // 11.1: 링의 옛 자리는 GPU 가 읽도록 두고 다음에 이어 씀
            YR_CAPTURE(cap.uintArg("size", size).sent();)
            return true;
        }
        // 정적: WRITE_DISCARD 는 버퍼 전체를 새 메모리로 주므로 그림자를 통째로 올립니다(이전 내용은 GPU 가 다 읽을 때까지 남음).
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a uniform buffer:", static_cast<long>(hr));
            return false;
        }
        std::memcpy(m.pData, b->shadow.data(), b->elementSize);
        ctx->context->Unmap(b->buffer, 0);
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool UniformBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) {
            std::memcpy(b->shadow.data() + size_t(b->elementStride) * (first + i), src + size_t(srcStride) * i, b->elementSize);
        }
        if(b->dynamic) {   // update 와 같이, 바꾼 칸이 든 자리를 버려 다음 그리기에 다시 올림
            if(b->loadedIndex >= first && b->loadedIndex - first < count) b->loadedIndex = UINT32_MAX;
            if(!b->ringOffsets.empty()) yr::fill(b->ringOffsets.begin() + first, b->ringOffsets.begin() + first + count, UINT32_MAX);
            YR_CAPTURE(cap.sent();)
            return true;
        }
        // 정적은 칸 하나(update 와 같음)
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a uniform buffer:", static_cast<long>(hr));
            return false;
        }
        std::memcpy(m.pData, b->shadow.data(), b->elementSize);
        ctx->context->Unmap(b->buffer, 0);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;
    }

    // ---- 저장 버퍼 (spec-04j G5e) -----------------------------------------------------------------

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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

        auto b = makeUnique<BufferObject>();
        b->storage = true;
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->writable = o.writable;
        b->indirect = o.indirect;
        b->elementSize = o.size;
        b->elementStride = o.dynamic ? (o.size + D3D11_RAW_UAV_SRV_BYTE_ALIGNMENT - 1) / D3D11_RAW_UAV_SRV_BYTE_ALIGNMENT * D3D11_RAW_UAV_SRV_BYTE_ALIGNMENT : o.size;
        b->elementCount = o.count;
        const size_t size = size_t(b->elementStride) * o.count;
        if(uint64_t(size) > ctx->gfxLimits.maxStorageBufferTotal) {   // 리소스 하나의 크기(VRAM 에 따른 식, 2 GiB 이하)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }
        if(o.dynamic) {
            b->elementSrvs.assign(o.count, nullptr);
            if(o.writable) b->elementUavs.assign(o.count, nullptr);
        }

        // 처음 내용: initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride. 없으면 0. 갱신 가능이면 그림자가 처음 내용
        Array<uint8_t> init(size, 0);
        if(o.initialData) {
            for(uint32_t i = 0; i < o.count; ++i) {
                std::memcpy(init.data() + size_t(b->elementStride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
            }
        }
        // 정점·인덱스 입력 용도는 나중에 더하기만 하도록 미리 켭니다(사용자 2026-10-25, 원시 버퍼는 둘과 함께 쓸 수 있음).
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(size);
        bd.Usage = o.writable ? D3D11_USAGE_DEFAULT : o.fixed ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER
            | (o.writable ? D3D11_BIND_UNORDERED_ACCESS : 0);
        bd.CPUAccessFlags = bd.Usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | (o.indirect ? D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS : 0);   // 원시 + 간접 인자는 함께 됨
        const D3D11_SUBRESOURCE_DATA data{ init.data(), 0, 0 };
        HRESULT hr = ctx->device->CreateBuffer(&bd, &data, &b->buffer);
        if(SUCCEEDED(hr) && !o.dynamic) {
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_TYPELESS;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            sd.BufferEx.NumElements = o.size / 4;
            sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
            hr = ctx->device->CreateShaderResourceView(b->buffer, &sd, &b->srv);
            if(SUCCEEDED(hr) && o.writable) {
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                ud.Format = DXGI_FORMAT_R32_TYPELESS;
                ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                ud.Buffer.NumElements = o.size / 4;
                ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                hr = ctx->device->CreateUnorderedAccessView(b->buffer, &ud, &b->uav);
            }
        }
        if(FAILED(hr)) {   // 만든 것은 b 의 소멸자가 놓음
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(!o.fixed) b->shadow = std::move(init);
        b->zeroed = !o.initialData && o.fixed;
        b->desc = bd;
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        StorageBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void StorageBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    StorageBuffer Graphics::meshStorage(const Mesh& mesh) {
        auto b = mesh ? static_cast<BufferObject*>(mesh.get()) : nullptr;
        if(!b || !b->isCurrent() || !b->storage) {   // 메시의 storage 는 gpuWritable 일 때만 섬
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        ++b->refs;   // 같은 객체를 두 핸들이 함께 듦(놓기는 마지막 핸들)
        detail::setGfxResult(GfxResult::OK);
        return StorageBuffer(b);
    }

    bool StorageBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        std::memcpy(b->shadow.data() + size_t(b->elementStride) * index + offset, data, size);
        // WRITE_DISCARD 는 버퍼 전체를 새 메모리로 주므로 그림자를 통째로 올립니다(UniformBuffer 정적과 같음). 뷰는 그대로 유효합니다.
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a storage buffer:", static_cast<long>(hr));
            return false;
        }
        std::memcpy(m.pData, b->shadow.data(), b->shadow.size());
        ctx->context->Unmap(b->buffer, 0);
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool StorageBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) {
            std::memcpy(b->shadow.data() + size_t(b->elementStride) * (first + i), src + size_t(srcStride) * i, b->elementSize);
        }
        // update 와 같이 그림자를 통째로 한 번 올립니다.
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = ctx->context->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if(FAILED(hr)) {
            LOGWITH("Failed to map a storage buffer:", static_cast<long>(hr));
            return false;
        }
        std::memcpy(m.pData, b->shadow.data(), b->shadow.size());
        ctx->context->Unmap(b->buffer, 0);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool StorageBuffer::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04d G4a-1, G2d 를 따라감)
    // =====================================================================

    namespace {
        struct SamplerObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11SamplerState* state{};
            SamplerCreationOptions options;   // 같은 옵션이면 이 객체를 다시 씀

            SamplerObject& operator=(SamplerObject&&) = default;
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<SamplerObject*>(o);
                *this = std::move(*f);
                *f = SamplerObject{};
                return true;
            }
            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override { release(state); }
        };

        /// 텍스처. 렌더 타깃이면 sampledAfter 일 때만 SRV 가 있고, 첨부용 뷰(RTV·DSV)는 패스가 듭니다.
        /// 저장 텍스처(G5e)는 DEFAULT + UAV 이고, 셰이더가 읽기만 하는 자리에는 SRV 를 묶습니다.
        struct TextureObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11Texture2D* texture{};
            ID3D11Texture3D* volume{};                 // TEXTURE_3D 면 texture 대신 이것(복사·읽기 원본이 아님)
            ID3D11ShaderResourceView* srv{};
            ID3D11UnorderedAccessView* uav{};          // 저장 텍스처만(밉 0, 층·z 통째)
            Array<ID3D11UnorderedAccessView*> mipUavs;   // 저장 텍스처 밉 1, 2, …(spec-04r G10)
            Array<ID3D11ShaderResourceView*> mipSrvs;    // 저장 텍스처의 밉이 2 이상: 밉마다 SRV(읽기 전용 저장 자리)
            uint32_t width = 0, height = 0, mipLevels = 1;
            uint32_t layers = 1, depth = 1;                     // 층 수(배열·큐브)·z 칸 수(3D) — 복사 원본의 범위(spec-04r G10b)
            TextureFormat engineFormat = TextureFormat::NONE;   // 저장 텍스처 자리의 포맷 한정자와 대조
            bool storage = false;
            bool arrayType = false;   // TEXTURE_2D_ARRAY 로 만듦(저장 자리의 image2DArray 대조, spec-04r G10)
            bool renderTarget = false;   // TextureCreationOptions::renderTarget(spec-38 GB①) — 패스가 (layer, mip) 하나에 RTV·DSV 를 만듦
            bool generateMips = false;   // TextureCreationOptions::generateMips(spec-38 GB②) — GENERATE_MIPS 로 만듦, TransferPass::generateMips 를 받음
            bool volumeType = false;     // TEXTURE_3D(volume 은 잃으면 비므로 따로 기억)
            bool cube = false;           // TEXTURE_CUBE(층 범위 밉 생성의 뷰를 2D 배열로 — 큐브 자원도 2D 배열 뷰를 받음)
            bool updatable = false;      // TextureCreationOptions::updatable(spec-38 GB③) — DEFAULT 로 만듦, Texture::updateRegion 을 받음
            /// 스텐실 읽기(spec-38 GB④): D3D11 의 스텐실 면 보기는 스텐실을 G 에 두므로(X24_TYPELESS_G8_UINT), 엔진이 패스 끝에 R8_UINT 사본으로
            /// 옮깁니다. stencilSampledAfter 깊이 텍스처는 같은 크기·밉·층·종류의 사본(stencilCopy)을 쥐고 Texture::stencil 이 그것을 돌려줍니다
            /// (그 텍스처를 타깃으로 한 패스가 끝날 때 쓴 (층, 밉) 만 채움). stencilOnly 는 그 사본(세트에는 정수 UINT 텍스처).
            bool stencilSampledAfter = false;
            bool stencilOnly = false;
            Texture stencilCopy;
            bool target = false;      // 패스·사슬이 만든 타깃(본체 포함). 재료(TargetRecipe)가 되살림
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠
            /// 되살린 렌더 타깃(spec-62): 아직 아무것도 그리지 않은 하위 자원(층 × 밉 수 + 밉)이 1. 처음 쓰는 패스가 LOAD 면 지움 값으로
            /// 시작합니다. 되살린 적이 없으면 비어 있음.
            Array<uint8_t> noContent;

            TextureObject& operator=(TextureObject&&) = default;
            /// 패스 타깃은 재료(TargetRecipe)가 되살리고, 데이터 텍스처는 세트가 읽는 꼴이 같아야 합니다(큐브는 배열이 아닌 층 6).
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<TextureObject*>(o);
                if(stencilOnly != f->stencilOnly || arrayType != f->arrayType || (!stencilOnly && (target || f->target || volumeType != f->volumeType || storage != f->storage
                    || (!arrayType && layers != f->layers) || formatBaseType(engineFormat) != formatBaseType(f->engineFormat)))) return false;
                Texture copy = std::move(stencilCopy);   // 앱이 쥔 스텐실 사본은 제 핸들 그대로 되살림
                *this = std::move(*f);
                if(copy && stencilCopy) {
                    auto c = static_cast<TextureObject*>(copy.get());
                    auto made = static_cast<const TextureObject*>(stencilCopy.get());
                    if(c->isCurrent() ? c->width == made->width && c->height == made->height && c->mipLevels == made->mipLevels && c->layers == made->layers
                        : detail::moveIntoLost(c, stencilCopy.get())) stencilCopy = std::move(copy);
                }
                *f = TextureObject{};
                return true;
            }
            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(ID3D11UnorderedAccessView*& v : mipUavs) release(v);
                for(ID3D11ShaderResourceView*& v : mipSrvs) release(v);
                mipUavs.clear();
                mipSrvs.clear();
                release(uav);
                release(srv);
                release(texture);
                release(volume);
            }
        };

        /// 패스·사슬이 만든 타깃과 스텐실 사본의 재료(spec-62 4단계). 텍스처마다 하나씩이라 여러 패스가 함께 쓰는(shareFrom) 것도 앱이 따로 쥔 것도 한
        /// 번에 됩니다. RTV·DSV 는 패스가 다시 만듭니다. 그린 내용은 돌아오지 않습니다(TextureObject::noContent).
        class TargetRecipe final : public detail::GfxRecipe {
        public:
            /// srv 는 셰이더가 읽지 않으면 nullptr.
            TargetRecipe(const D3D11_TEXTURE2D_DESC& desc, const D3D11_SHADER_RESOURCE_VIEW_DESC* srv) : GfxRecipe(0), desc(desc), hasSrv(srv != nullptr) {
                if(srv) srvDesc = *srv;
            }
            bool remake(detail::GfxObject* o) const override {
                auto t = static_cast<TextureObject*>(o);
                HRESULT hr = ctx->device->CreateTexture2D(&desc, nullptr, &t->texture);
                if(SUCCEEDED(hr) && hasSrv) hr = ctx->device->CreateShaderResourceView(t->texture, &srvDesc, &t->srv);
                if(FAILED(hr)) {
                    t->releaseGpu();
                    detail::setGfxResult(toResult(hr), hr);
                    return false;
                }
                ctx->live.revive(t, lost, ctx->generation);
                return true;
            }
        private:
            D3D11_TEXTURE2D_DESC desc;
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            bool hasSrv;
        };

        /// 스텐실 사본(spec-38 GB④): R8_UINT, 크기·밉·층은 깊이 쪽과 같고 종류는 array 면 2D 배열, 아니면 2D(큐브는 면 6 층의 2D 배열 —
        /// 정수 텍스처는 HLSL 에서 큐브로 읽을 길이 없음). 그리기 타깃 + 통째 SRV(utexture2D 류)이고
        /// 기본 샘플러는 가장 가까운 점(정수). 내용은 패스 끝 사본 그리기가 채웁니다. 참조 하나를 든 객체를 돌려주고(부르는 쪽이 Texture 로
        /// 감쌈), 실패하면 nullptr(결과는 남김).
        TextureObject* createStencilCopy(uint32_t width, uint32_t height, uint32_t mips, uint32_t layers, bool array) {
            auto t = makeUnique<TextureObject>();
            t->width = width;
            t->height = height;
            t->mipLevels = mips;
            t->layers = layers;
            t->arrayType = array;
            t->engineFormat = TextureFormat::D24_UNORM_S8_UINT;
            t->stencilOnly = true;
            SamplerCreationOptions so{};
            so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
            t->defaultSampler = Graphics::createSampler(so);
            if(!t->defaultSampler) return nullptr;   // 결과는 createSampler 가 남김
            D3D11_TEXTURE2D_DESC td{};
            td.Width = width;
            td.Height = height;
            td.MipLevels = mips;
            td.ArraySize = layers;
            td.Format = DXGI_FORMAT_R8_UINT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            HRESULT hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
            if(SUCCEEDED(hr)) {
                D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                vd.Format = DXGI_FORMAT_R8_UINT;
                if(array) {
                    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                    vd.Texture2DArray.MipLevels = mips;
                    vd.Texture2DArray.ArraySize = layers;
                }
                else {
                    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    vd.Texture2D.MipLevels = mips;
                }
                hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
                if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(td, &vd);
            }
            if(FAILED(hr)) {   // 만든 것은 t 의 소멸자가 놓음
                detail::setGfxResult(toResult(hr), hr);
                return nullptr;
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            detail::setGfxResult(GfxResult::OK);
            return t.release();
        }
    }

    // ---- 샘플러 --------------------------------------------------------------------------------

    Sampler Graphics::createSampler(const SamplerCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.maxAnisotropy == 0 || !(o.minLod <= o.maxLod)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 같은 옵션이면 있는 것을 돌려줍니다. D3D11 런타임도 같은 기술자면 같은 객체를 주지만, 엔진의 합치기를 그대로 둡니다
        // (백엔드마다 다르게 하지 않음). 만드는 쪽이 카운터를 올려서 넘깁니다.
        for(D3D11Object* v : ctx->samplers) {
            auto s = static_cast<SamplerObject*>(v);
            if(s->options == o) {
                ++s->refs;
                detail::setGfxResult(GfxResult::OK);
                Sampler created(s);
                YR_CAPTURE(cap.resourceArg("resource", created).sent();)
                return created;
            }
        }

        // 열거형 → D3D11 값 표. 칸 수는 열거형의 마지막 값으로 맞춥니다.
        constexpr D3D11_FILTER_TYPE FILTERS[] = { D3D11_FILTER_TYPE_POINT, D3D11_FILTER_TYPE_LINEAR };
        constexpr D3D11_TEXTURE_ADDRESS_MODE ADDRESS_MODES[] = { D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP };
        constexpr D3D11_COMPARISON_FUNC COMPARE_OPS[] = {
            D3D11_COMPARISON_NEVER, D3D11_COMPARISON_LESS, D3D11_COMPARISON_EQUAL, D3D11_COMPARISON_LESS_EQUAL,
            D3D11_COMPARISON_GREATER, D3D11_COMPARISON_NOT_EQUAL, D3D11_COMPARISON_GREATER_EQUAL, D3D11_COMPARISON_ALWAYS };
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

        // 이방성은 축소·확대·밉 거르기를 모두 이방성으로 바꿉니다(D3D11 의 필터 조합). 상한 16 으로 줄입니다.
        D3D11_SAMPLER_DESC sd{};
        const D3D11_FILTER_REDUCTION_TYPE reduction = o.compare ? D3D11_FILTER_REDUCTION_TYPE_COMPARISON : D3D11_FILTER_REDUCTION_TYPE_STANDARD;
        if(o.maxAnisotropy > 1) {
            sd.Filter = static_cast<D3D11_FILTER>(D3D11_ENCODE_ANISOTROPIC_FILTER(reduction));
            sd.MaxAnisotropy = yr::min<UINT>(o.maxAnisotropy, ctx->gfxLimits.maxAnisotropy);
        }
        else {
            sd.Filter = static_cast<D3D11_FILTER>(D3D11_ENCODE_BASIC_FILTER(FILTERS[static_cast<size_t>(o.minFilter)],
                FILTERS[static_cast<size_t>(o.magFilter)], FILTERS[static_cast<size_t>(o.mipFilter)], reduction));
            sd.MaxAnisotropy = 1;
        }
        sd.AddressU = ADDRESS_MODES[static_cast<size_t>(o.addressU)];
        sd.AddressV = ADDRESS_MODES[static_cast<size_t>(o.addressV)];
        sd.AddressW = ADDRESS_MODES[static_cast<size_t>(o.addressW)];
        sd.ComparisonFunc = o.compare ? COMPARE_OPS[static_cast<size_t>(o.compareOp)] : D3D11_COMPARISON_NEVER;
        sd.MinLOD = o.minLod;
        sd.MaxLOD = o.maxLod;   // 경계 색 자르기는 두지 않으므로 BorderColor 는 쓰이지 않음

        auto s = makeUnique<SamplerObject>();
        s->options = o;
        const HRESULT hr = ctx->device->CreateSamplerState(&sd, &s->state);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        s->generation = ctx->generation;
        ctx->live.link(s.get());
        ctx->samplers.pushBack(s.get());
        detail::setGfxResult(GfxResult::OK);
        Sampler created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Sampler::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        auto s = static_cast<D3D11Object*>(get());
        if(s->isCurrent()) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(yr::find(v.begin(), v.end(), s));
        }
        s->dispose();
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        const DXGI_FORMAT format = toDxgiFormat(o.format);
        const uint32_t blockBytes = formatBytes(o.format);   // 비압축은 텍셀 하나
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
        // 깊이 텍스처는 패스 타깃(renderTarget, spec-38 GB①)으로만 생깁니다. 데이터에서 올리는 길은 두지 않습니다.
        const bool depthFormat = isDepthFormat(o.format);
        if(depthFormat && (!o.renderTarget || o.updatable)) {   // 부분 갱신(spec-38 GB③)도 데이터에서 올리는 길이라 색 포맷만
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
        // 스텐실 읽기(spec-38 GB④): renderTarget 인 D24S8 만(R8_UINT 사본)
        if(o.stencilSampledAfter && (!o.renderTarget || o.format != TextureFormat::D24_UNORM_S8_UINT)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.renderTarget && !supportsFormat(o.format, depthFormat ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, depthFormat ? GfxReason::FORMAT_DEPTH_TARGET : GfxReason::FORMAT_COLOR_TARGET);
            return {};
        }
        // 밉 생성(spec-38 GB②): 2D·큐브·2D 배열, GenerateMips 가 되는 포맷만(MIP_AUTOGEN)
        if(o.generateMips && (volume || !supportsFormat(o.format, FormatUsage::GENERATE_MIPS))) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MIP_GENERATION);
            return {};
        }
        // 깊이(renderTarget)는 TYPELESS 로 만들고 색 포맷 뷰로 읽음(createRenderPass 의 sampledAfter 깊이와 같은 짝). 지원 검사는 그 뷰 포맷으로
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
        UINT support = 0;
        const UINT need = (cube ? D3D11_FORMAT_SUPPORT_TEXTURECUBE : volume ? D3D11_FORMAT_SUPPORT_TEXTURE3D : D3D11_FORMAT_SUPPORT_TEXTURE2D)
            | (formatBaseType(o.format) != ShaderBaseType::FLOAT ? D3D11_FORMAT_SUPPORT_SHADER_LOAD : D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);   // 정수는 읽기만(G10c)
        if(format == DXGI_FORMAT_UNKNOWN || FAILED(ctx->device->CheckFormatSupport(srvFormat, &support)) || (support & need) != need) {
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
        t->width = o.width;
        t->height = o.height;
        t->engineFormat = o.format;
        t->storage = o.storage;
        t->arrayType = array;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->cube = cube;
        t->volumeType = volume;
        t->mipLevels = o.mipLevels;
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

        // 서브리소스 순서(면마다 밉 0, 1, …)가 원본 데이터 순서와 같습니다(D3D11CalcSubresource = 밉 + 면 × 밉 수).
        // 데이터 없는 저장 텍스처는 0 으로 시작합니다(저장 텍스처는 비압축이라 밉 0 크기면 됨).
        // 압축 포맷의 행 간격은 블록 한 행입니다.
        // 밉 생성(generateMips)이면 원본은 층마다 밉 0 만이고, 처음 데이터를 줄 수 없어(모든 서브리소스가 필요) 만든 뒤 밉 0 을 UpdateSubresource
        // 로 올리고 GenerateMips 로 채웁니다(init 은 층마다 밉 0 하나).
        const uint32_t dataMips = o.generateMips ? 1 : o.mipLevels;
        const uint32_t layers = cube ? 6 : array ? o.arrayLayers : 1;
        const uint32_t depth = volume ? o.depth : 1;
        t->layers = layers;
        t->depth = depth;
        Array<D3D11_SUBRESOURCE_DATA> init;
        init.reserve(size_t(layers) * o.mipLevels);
        Array<uint8_t> zeros;
        if(!o.data && !o.renderTarget) {   // 저장 텍스처(비압축): 층 × 밉 전체(spec-04r G10 — 배열·밉)
            size_t total = 0;
            for(uint32_t mip = 0; mip < o.mipLevels; ++mip) {
                total += size_t(yr::max(1u, o.width >> mip)) * yr::max(1u, o.height >> mip) * yr::max(1u, depth >> mip) * blockBytes;
            }
            zeros.assign(total * layers, 0);
        }
        const uint8_t* src = o.data ? static_cast<const uint8_t*>(o.data) : zeros.data();
        for(uint32_t layer = 0; src && layer < layers; ++layer) {   // 데이터 없는 패스 타깃은 init 없음
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip), d = yr::max(1u, depth >> mip);
                const uint32_t rowBytes = (w + blockW - 1) / blockW * blockBytes, rows = (h + blockH - 1) / blockH;
                init.pushBack({ src, rowBytes, rowBytes * rows });   // 3D 는 z 조각 간격 = 조각 바이트
                src += size_t(rowBytes) * rows * d;
            }
        }
        if(volume) {
            D3D11_TEXTURE3D_DESC vd3{};
            vd3.Width = o.width;
            vd3.Height = o.height;
            vd3.Depth = depth;
            vd3.MipLevels = o.mipLevels;
            vd3.Format = format;
            vd3.Usage = o.storage || o.updatable ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
            vd3.BindFlags = D3D11_BIND_SHADER_RESOURCE | (o.storage ? D3D11_BIND_UNORDERED_ACCESS : 0);
            HRESULT hr = ctx->device->CreateTexture3D(&vd3, init.data(), &t->volume);
            if(SUCCEEDED(hr)) {
                D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                vd.Format = format;
                vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
                vd.Texture3D.MipLevels = o.mipLevels;
                hr = ctx->device->CreateShaderResourceView(t->volume, &vd, &t->srv);
            }
            for(uint32_t m = 0; SUCCEEDED(hr) && o.storage && m < o.mipLevels; ++m) {   // 밉마다 UAV(z 통째) + 밉 SRV(spec-04r G10)
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                ud.Format = format;
                ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
                ud.Texture3D.MipSlice = m;
                ud.Texture3D.WSize = yr::max(1u, depth >> m);
                ID3D11UnorderedAccessView* v = nullptr;
                hr = ctx->device->CreateUnorderedAccessView(t->volume, &ud, &v);
                if(SUCCEEDED(hr)) { if(m == 0) t->uav = v; else t->mipUavs.pushBack(v); }
                if(SUCCEEDED(hr) && o.mipLevels > 1) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC md{};
                    md.Format = format;
                    md.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
                    md.Texture3D.MostDetailedMip = m;
                    md.Texture3D.MipLevels = 1;
                    ID3D11ShaderResourceView* sv = nullptr;
                    hr = ctx->device->CreateShaderResourceView(t->volume, &md, &sv);
                    if(SUCCEEDED(hr)) t->mipSrvs.pushBack(sv);
                }
            }
            if(FAILED(hr)) {   // 만든 것은 t 의 소멸자가 놓음
                detail::setGfxResult(toResult(hr), hr);
                return {};
            }
            if(detail::keepsForRestore()) {
                if(!o.data) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
                else if(detail::SmallTextureRecipe::fits(o)) t->recipe = makeUnique<detail::SmallTextureRecipe>(o);
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            detail::setGfxResult(GfxResult::OK);
            Texture created(t.release());
            YR_CAPTURE(cap.resourceArg("resource", created).sent();)
            return created;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = o.width;
        td.Height = o.height;
        td.MipLevels = o.mipLevels;
        td.ArraySize = layers;
        td.Format = resourceFormat;
        td.SampleDesc.Count = 1;
        td.Usage = o.storage || o.renderTarget || o.updatable ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (o.storage ? D3D11_BIND_UNORDERED_ACCESS : 0);
        if(o.renderTarget) {   // 패스 타깃(spec-38 GB①): 정수 색은 지우기 UAV 도(createRenderPass 의 정수 타깃과 같음)
            td.BindFlags |= depthFormat ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET;
            if(!depthFormat && formatBaseType(o.format) != ShaderBaseType::FLOAT) td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
        }
        td.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
        if(o.generateMips) {   // GenerateMips 는 렌더 타깃 바인드·DEFAULT 를 요구
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags |= D3D11_BIND_RENDER_TARGET;
            td.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
        }
        // 데이터 없는 패스 타깃은 내용을 정하지 않음(init 없음)
        HRESULT hr = ctx->device->CreateTexture2D(&td, (o.renderTarget && !o.data) || o.generateMips ? nullptr : init.data(), &t->texture);
        if(SUCCEEDED(hr)) {
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            vd.Format = srvFormat;
            if(cube) {
                vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
                vd.TextureCube.MipLevels = o.mipLevels;
            }
            else if(array) {
                vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                vd.Texture2DArray.MipLevels = o.mipLevels;
                vd.Texture2DArray.ArraySize = layers;
            }
            else {
                vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                vd.Texture2D.MipLevels = o.mipLevels;
            }
            hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
        }
        for(uint32_t m = 0; SUCCEEDED(hr) && o.storage && m < o.mipLevels; ++m) {   // 밉마다 UAV(층 통째) + 밉 SRV(spec-04r G10)
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
            ud.Format = format;
            D3D11_SHADER_RESOURCE_VIEW_DESC md{};
            md.Format = format;
            if(array) {
                ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
                ud.Texture2DArray.MipSlice = m;
                ud.Texture2DArray.ArraySize = layers;
                md.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                md.Texture2DArray.MostDetailedMip = m;
                md.Texture2DArray.MipLevels = 1;
                md.Texture2DArray.ArraySize = layers;
            }
            else {
                ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
                ud.Texture2D.MipSlice = m;
                md.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                md.Texture2D.MostDetailedMip = m;
                md.Texture2D.MipLevels = 1;
            }
            ID3D11UnorderedAccessView* v = nullptr;
            hr = ctx->device->CreateUnorderedAccessView(t->texture, &ud, &v);
            if(SUCCEEDED(hr)) { if(m == 0) t->uav = v; else t->mipUavs.pushBack(v); }
            if(SUCCEEDED(hr) && o.mipLevels > 1) {
                ID3D11ShaderResourceView* sv = nullptr;
                hr = ctx->device->CreateShaderResourceView(t->texture, &md, &sv);
                if(SUCCEEDED(hr)) t->mipSrvs.pushBack(sv);
            }
        }
        if(FAILED(hr)) {   // 만든 것은 t 의 소멸자가 놓음
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(o.stencilSampledAfter) {   // 스텐실 사본(spec-38 GB④)
            TextureObject* sc = createStencilCopy(o.width, o.height, o.mipLevels, layers, array || cube);
            if(!sc) return {};   // 결과는 만드는 쪽이 남김
            t->stencilCopy = Texture(sc);
            t->stencilSampledAfter = true;
        }
        if(o.generateMips && !init.empty()) {   // 층마다 밉 0(서브리소스 = 층 × 밉 수) → 나머지 밉
            for(uint32_t layer = 0; layer < layers; ++layer) {
                ctx->context->UpdateSubresource(t->texture, layer * o.mipLevels, nullptr, init[layer].pSysMem, init[layer].SysMemPitch, 0);
            }
            if(o.mipLevels > 1) ctx->context->GenerateMips(t->srv);
        }
        if(detail::keepsForRestore()) {
            if(!o.data) t->recipe = makeUnique<detail::BlankTextureRecipe>(o);
            else if(detail::SmallTextureRecipe::fits(o)) t->recipe = makeUnique<detail::SmallTextureRecipe>(o);
        }
        t->generation = ctx->generation;
        ctx->live.link(t.get());
        detail::setGfxResult(GfxResult::OK);
        Texture created(t.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Texture::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    Texture Texture::stencil() const {
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return {};
        }
        return t->stencilCopy;   // stencilSampledAfter 가 아니면 빈 핸들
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
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            if(t) {
                detail::logStaleHandle(t, "Texture");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("texture handle is empty");
            return false;
        }
        return true;
    }

    // 부분 갱신(spec-38 GB③): 즉시 컨텍스트의 UpdateSubresource(DEFAULT 자원) — 명령 순서가 곧 큐 순서라 앞서 낸 그리기는 이전 내용,
    // 뒤의 것은 새 내용을 봅니다(드라이버가 사본을 쥠). 3D 는 상자의 z 가 layer.
    bool Texture::updateRegion(const void* data, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes) {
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
        uint32_t rowSize = 0, rows = 0;
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, t->volume != nullptr,
                layer, mip, x, y, width, height, rowBytes, &rowSize, &rows)) {
            return false;
        }
        if(!t->noContent.empty() && !t->volume) t->noContent[size_t(layer) * t->mipLevels + mip] = 0;
        // 압축 포맷의 밉 끝 조각 블록은 상자를 블록 배수(물리 크기)로 늘립니다 — 상자 좌표는 블록 정렬이어야 함(디버그 층)
        const uint32_t bw = formatBlockWidth(t->engineFormat), bh = formatBlockHeight(t->engineFormat);
        const D3D11_BOX box{ x, y, t->volume ? layer : 0, x + (width + bw - 1) / bw * bw, y + (height + bh - 1) / bh * bh, (t->volume ? layer : 0) + 1 };
        const uint32_t pitch = rowBytes ? rowBytes : rowSize;
        if(t->volume) ctx->context->UpdateSubresource(t->volume, mip, &box, data, pitch, pitch * rows);
        else ctx->context->UpdateSubresource(t->texture, D3D11CalcSubresource(mip, layer, t->mipLevels), &box, data, pitch, pitch * rows);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx || !ctx->device) return false;
        DXGI_FORMAT f = toDxgiFormat(format);
        if(f == DXGI_FORMAT_UNKNOWN) return false;
        // 표본 수 1 밖은 타깃 둘만(다중 표본 텍스처를 샘플링·저장하는 길은 없음). 그 수의 품질 수준이 하나 이상이어야 하고(표준 패턴을 씀),
        // 색은 MSAA 렌더 타깃·resolve 능력도 봅니다(깊이는 resolve 하지 않음 — G9a).
        // 정수 포맷(spec-04r G10c)은 거르기(SHADER_SAMPLE)가 없어 읽기(SHADER_LOAD)를 보고, MSAA 는 없습니다(resolve 가 평균).
        const bool integer = formatBaseType(format) != ShaderBaseType::FLOAT;
        UINT msNeed = 0;
        if(samples != 1) {
            if(samples != 2 && samples != 4 && samples != 8) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(integer) return false;
            UINT quality = 0;
            if(FAILED(ctx->device->CheckMultisampleQualityLevels(f, samples, &quality)) || quality == 0) return false;
            if(usage == FormatUsage::COLOR_TARGET) msNeed = D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE;
        }
        UINT need = msNeed;
        switch(usage) {
            case FormatUsage::SAMPLED:
                need = D3D11_FORMAT_SUPPORT_TEXTURE2D | (integer ? D3D11_FORMAT_SUPPORT_SHADER_LOAD : D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);
                // 깊이는 TYPELESS 로 만들고 색 포맷 뷰로 읽으므로 그 뷰 포맷을 봅니다(createRenderPass 와 같은 짝)
                if(format == TextureFormat::D24_UNORM_S8_UINT) f = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                else if(format == TextureFormat::D32_FLOAT) f = DXGI_FORMAT_R32_FLOAT;
                break;
            case FormatUsage::COLOR_TARGET: need |= D3D11_FORMAT_SUPPORT_RENDER_TARGET; break;
            case FormatUsage::DEPTH_TARGET: need |= D3D11_FORMAT_SUPPORT_DEPTH_STENCIL; break;
            // 쓰기만은 형식 있는 UAV 저장, 읽고 쓰기는 형식 있는 UAV 읽기까지(R32 계열 밖은 기능 수준이 아니라 장치의 선택 능력
            // TypedUAVLoadAdditionalFormats 에 달림 — 장치가 답함. 11_0 강제 장치도 그 능력이 있으면 됨, 2026-10-28 실측).
            // 저장 텍스처도 늘 샘플링할 수 있게 만드므로 SAMPLED 도 봅니다(Vulkan 과 같음).
            case FormatUsage::STORAGE:
            case FormatUsage::STORAGE_READ_WRITE: {
                // 셰이더 이미지 포맷(ShaderImageFormat)에 있는 것만. 장치가 되더라도 나머지(BGRA8·D32 등)는 엔진 셰이더로 묶을 수 없어 저수준 몫(G6)
                if(format != TextureFormat::RGBA8_UNORM && format != TextureFormat::R8_UNORM && format != TextureFormat::RG8_UNORM
                    && format != TextureFormat::RGBA16_FLOAT && format != TextureFormat::R32_FLOAT && format != TextureFormat::R32_UINT
                    && format != TextureFormat::R32_SINT && format != TextureFormat::RG32_UINT) return false;
                UINT support = 0;
                const UINT need1 = D3D11_FORMAT_SUPPORT_TEXTURE2D | (integer ? D3D11_FORMAT_SUPPORT_SHADER_LOAD : D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)
                    | D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
                if(FAILED(ctx->device->CheckFormatSupport(f, &support)) || (support & need1) != need1) return false;
                D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs2{ f, 0 };
                const UINT need2 = usage == FormatUsage::STORAGE_READ_WRITE
                    ? D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE | D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD : D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE;
                return SUCCEEDED(ctx->device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs2, sizeof(fs2)))
                    && (fs2.OutFormatSupport2 & need2) == need2;
            }
            // 밉 생성(spec-38 GB②)은 GenerateMips(MIP_AUTOGEN — 렌더 타깃·거르기 포함). 압축·정수·깊이는 늘 거짓
            case FormatUsage::GENERATE_MIPS:
                if(isCompressedFormat(format) || isDepthFormat(format) || integer) return false;
                need = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE | D3D11_FORMAT_SUPPORT_RENDER_TARGET
                    | D3D11_FORMAT_SUPPORT_MIP_AUTOGEN;
                break;
        }
        if(need == 0) {
            YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
            return false;
        }
        UINT support = 0;
        return SUCCEEDED(ctx->device->CheckFormatSupport(f, &support)) && (support & need) == need;
    }

    // =====================================================================
    // 셰이더 모듈 (spec-04d G4a-1, G2e 를 따라감)
    // =====================================================================

    namespace {
        /// 셰이더 한 단계. 컨테이너의 DXBC 로 만든 셰이더 객체와, 쓸 것(레이아웃·D3D11 레지스터, push 크기, 정점 입력)을 복사해 듭니다.
        struct ShaderModuleObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11DeviceChild* shader{};   // ID3D11VertexShader·ID3D11PixelShader·ID3D11ComputeShader
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            Array<ShaderVertexInput> vertexInputs;
            Array<uint8_t> bytecode;   // 정점 셰이더만: 파이프라인에서 입력 레이아웃을 만들 때 씀
            uint32_t inputAttachmentMask = 0;  // YR_INPUT_ATTACHMENTS 의 마스크(조각 셰이더, 없으면 0)
            bool inputMultisample = false;        // #pragma yr_input_multisample 판(spec-04q G9c — 표본 > 1 사슬 전용)

            ShaderModuleObject& operator=(ShaderModuleObject&&) = default;
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<ShaderModuleObject*>(o);
                *this = std::move(*f);
                *f = ShaderModuleObject{};
                return true;
            }
            ~ShaderModuleObject() override { releaseGpu(); }
            void releaseGpu() override { release(shader); }
        };
    }

    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        // ray query 셰이더(#pragma yr_ray_query)는 이 백엔드에 없습니다(GfxFeature::RAY_QUERY 의 원인과 같음).
        if(blob.rayQuery()) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }
        size_t codeSize = 0;
        const void* code = blob.code(ShaderTarget::DXBC, &codeSize);
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::DXBC)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): dxbc");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB, GfxReason::BLOB_STRIPPED);
            }
            else { detail::setGfxResult(GfxResult::NO_SHADER_BLOB); }
            return {};
        }
        // 레지스터는 굽는 도구가 단계 한도 안에서 매겼습니다. 그리기 때 그대로 배열 칸으로 쓰므로 범위를 한 번 봅니다.
        auto m = makeUnique<ShaderModuleObject>();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            m->sets[s] = *blob.setLayout(s);
            const ShaderSetLayout& l = m->sets[s];
            const struct { ShaderResourceType type; uint32_t limit; } classes[] = {
                { ShaderResourceType::STATIC_UBO, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT },
                { ShaderResourceType::DYNAMIC_UBO, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT },
                { ShaderResourceType::SAMPLED_TEXTURE, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT },
                { ShaderResourceType::SAMPLER, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT },
                { ShaderResourceType::INPUT_ATTACHMENT, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT },   // 폴백: 같은 픽셀 텍스처 읽기(t)
                // 저장 리소스는 읽기만 하면 t, 쓰면 u(도구가 기능 수준 11_0 의 8 칸 안에서 매김)
                { ShaderResourceType::STATIC_STORAGE, uint32_t((l.readonlyStorage & 1u) ? D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT) },
                { ShaderResourceType::DYNAMIC_STORAGE, uint32_t((l.readonlyStorage & 2u) ? D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT) },
                { ShaderResourceType::STORAGE_TEXTURE, uint32_t(l.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY)
                    ? D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT) },
            };
            for(const auto& c : classes) {
                const uint32_t t = static_cast<uint32_t>(c.type);
                if(l.count[t] && (l.d3d11Register[t] == SHADER_NO_REGISTER || uint32_t(l.d3d11Register[t]) + l.count[t] > c.limit)) {
                    detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(ShaderBlob::Result::CORRUPT));
                    return {};
                }
            }
        }

        HRESULT hr = E_FAIL;
        if(stage == ShaderStage::VERTEX) {
            ID3D11VertexShader* vs{};
            hr = ctx->device->CreateVertexShader(code, codeSize, nullptr, &vs);
            m->shader = vs;
            const uint8_t* bytes = static_cast<const uint8_t*>(code);
            m->bytecode.assign(bytes, codeSize);
        }
        else if(stage == ShaderStage::FRAGMENT) {
            ID3D11PixelShader* ps{};
            hr = ctx->device->CreatePixelShader(code, codeSize, nullptr, &ps);
            m->shader = ps;
        }
        else if(stage == ShaderStage::COMPUTE) {
            ID3D11ComputeShader* cs{};
            hr = ctx->device->CreateComputeShader(code, codeSize, nullptr, &cs);
            m->shader = cs;
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        m->stage = stage;
        m->pushSize = blob.pushConstantSize();
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();
        uint32_t inputCount = 0;
        const ShaderVertexInput* inputs = blob.vertexInputs(&inputCount);
        m->vertexInputs.assign(inputs, inputCount);

        if(detail::keepsForRestore()) m->recipe = makeUnique<detail::ShaderRecipe>(o);
        m->generation = ctx->generation;
        ctx->live.link(m.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderModule created(m.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    // 파이프라인은 셰이더 객체를 AddRef 해 쥐므로 모듈 핸들은 곧바로 놓아도 됩니다.
    void ShaderModule::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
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
    // 그래픽스 파이프라인 (spec-04d G4a-1, G2f 를 따라감)
    // =====================================================================
    //
    // D3D11 에는 PSO 가 없으니 상태 객체 묶음입니다(입력 레이아웃·래스터라이저·깊이 스텐실·블렌드·토폴로지·단계별 셰이더 객체).
    // 공용 결정은 "파이프라인은 셰이더 모듈 핸들을 쥐지 않음"이고, 그릴 때 필요한 셰이더 COM 객체는 AddRef 해 쥡니다(핸들 수명과 별개).
    // 타깃 배치는 D3D11 이 생성 때 요구하지 않지만 Vulkan 과 같은 검사를 하고 들고 있다가, 패스와 다르면 그릴 때 알립니다.

    namespace {
        struct PipelineObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11VertexShader* vs{};
            ID3D11PixelShader* ps{};                 // 없으면 깊이만 그리기
            ID3D11InputLayout* inputLayout{};        // 정점·인스턴스 흐름이 없으면 없음
            ID3D11RasterizerState* raster{};
            ID3D11DepthStencilState* depthStencil{};
            ID3D11BlendState* blend{};
            D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            UINT stencilRef = 0;
            float blendFactor[4]{};
            bool cullAll = false;                    // Culling::ALL: D3D 에 없어 이 파이프라인의 그리기를 건너뜀
            TargetLayout targets;                    // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)
            uint32_t pushSize = 0;                   // 단계 중 큰 쪽
            bool declared[SHADER_SET_COUNT]{};       // 어느 단계든 선언한 세트(빈 레이아웃이 아닌 것)
            ShaderSetLayout sets[SHADER_SET_COUNT]{};   // 단계를 합친 레이아웃(세트와 대조)
            /// [단계 0 정점·1 픽셀][세트][타입] 그 단계 셰이더의 레지스터 시작. 그 단계가 선언하지 않았으면 SHADER_NO_REGISTER.
            uint8_t registers[BindCache::STAGES][SHADER_SET_COUNT][SHADER_RESOURCE_TYPE_COUNT]{};

            PipelineObject& operator=(PipelineObject&&) = default;
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<PipelineObject*>(o);
                *this = std::move(*f);
                *f = PipelineObject{};
                return true;
            }
            ~PipelineObject() override { releaseGpu(); }
            void releaseGpu() override {
                release(blend);
                release(depthStencil);
                release(raster);
                release(inputLayout);
                release(ps);
                release(vs);
            }
        };
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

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
        // 표본 수: 1·2·4·8 만, 사슬 서브패스는 1 만(G9c). 포맷마다의 지원은 아래 포맷 검사에서. 그 수를 RGBA8_UNORM·D32_FLOAT 로도 못 하면
        // 장치가 그 수를 못 하는 것으로 봅니다(MULTISAMPLE)
        if(tl.samples != 1 && tl.samples != 2 && tl.samples != 4 && tl.samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1(사슬 서브패스는 빈칸 포함 — 빈칸은 RTV 없음)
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
            colorCount = i + 1;
            ++realColors;
        }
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

        constexpr uint32_t MAX_ATTRS = D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
        const VertexAttribute* byLocation[MAX_ATTRS]{};   // 셰이더 입력 대조용
        D3D11_INPUT_ELEMENT_DESC elements[MAX_ATTRS]{};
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
                const DXGI_FORMAT vf = VERTEX_FORMATS[type][a.components - 1][a.normalized ? 1 : 0];
                UINT support = 0;
                if(vf == DXGI_FORMAT_UNKNOWN || FAILED(ctx->device->CheckFormatSupport(vf, &support)) || !(support & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
                    return {};
                }
                byLocation[a.location] = &a;
                D3D11_INPUT_ELEMENT_DESC& e = elements[elementCount++];
                e.SemanticName = "TEXCOORD";
                e.SemanticIndex = a.location;
                e.Format = vf;
                e.InputSlot = stream;
                e.AlignedByteOffset = a.offset;
                e.InputSlotClass = stream == 0 ? D3D11_INPUT_PER_VERTEX_DATA : D3D11_INPUT_PER_INSTANCE_DATA;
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

        // ---- 고정 상태: 열거형 → D3D11 값 표(칸 수는 열거형의 마지막 값으로 맞춤) ----
        constexpr D3D11_PRIMITIVE_TOPOLOGY TOPOLOGIES[] = { D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
            D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP };
        constexpr D3D11_CULL_MODE CULL_MODES[] = { D3D11_CULL_NONE, D3D11_CULL_BACK, D3D11_CULL_FRONT, D3D11_CULL_NONE };   // ALL 은 그리기를 건너뜀
        constexpr D3D11_COMPARISON_FUNC COMPARE_OPS[] = { D3D11_COMPARISON_NEVER, D3D11_COMPARISON_LESS, D3D11_COMPARISON_EQUAL,
            D3D11_COMPARISON_LESS_EQUAL, D3D11_COMPARISON_GREATER, D3D11_COMPARISON_NOT_EQUAL, D3D11_COMPARISON_GREATER_EQUAL, D3D11_COMPARISON_ALWAYS };
        constexpr D3D11_STENCIL_OP STENCIL_OPS[] = { D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_ZERO, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_INCR_SAT,
            D3D11_STENCIL_OP_DECR_SAT, D3D11_STENCIL_OP_INVERT, D3D11_STENCIL_OP_INCR, D3D11_STENCIL_OP_DECR };
        constexpr D3D11_BLEND_OP BLEND_OPS[] = { D3D11_BLEND_OP_ADD, D3D11_BLEND_OP_SUBTRACT, D3D11_BLEND_OP_REV_SUBTRACT, D3D11_BLEND_OP_MIN, D3D11_BLEND_OP_MAX };
        // 색 인자. CONSTANT_ALPHA 계열은 D3D11 에 없어(상수는 색 그대로만) 아래에서 UNSUPPORTED 로 거르고, 표의 칸은 자리만 채웁니다.
        constexpr D3D11_BLEND COLOR_FACTORS[] = { D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_SRC_COLOR,
            D3D11_BLEND_INV_SRC_COLOR, D3D11_BLEND_DEST_COLOR, D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_SRC_ALPHA,
            D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_INV_DEST_ALPHA, D3D11_BLEND_BLEND_FACTOR,
            D3D11_BLEND_INV_BLEND_FACTOR, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_INV_BLEND_FACTOR,
            D3D11_BLEND_SRC_ALPHA_SAT, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_INV_SRC1_COLOR, D3D11_BLEND_SRC1_ALPHA,
            D3D11_BLEND_INV_SRC1_ALPHA };
        // 알파 인자. D3D11 은 알파 자리에 _COLOR 인자를 받지 않으므로 같은 값이 되는 _ALPHA 로 바꿉니다(알파 성분에서 색 = 알파).
        constexpr D3D11_BLEND ALPHA_FACTORS[] = { D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_SRC_ALPHA,
            D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_INV_DEST_ALPHA, D3D11_BLEND_SRC_ALPHA,
            D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_INV_DEST_ALPHA, D3D11_BLEND_BLEND_FACTOR,
            D3D11_BLEND_INV_BLEND_FACTOR, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_INV_BLEND_FACTOR,
            D3D11_BLEND_SRC_ALPHA_SAT, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_SRC1_ALPHA,
            D3D11_BLEND_INV_SRC1_ALPHA };
        static_assert(std::size(TOPOLOGIES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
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
        // D3D11 은 스텐실 기준값·마스크가 앞·뒷면 하나씩입니다.
        if(ds.stencilTest && (ds.stencilFront.reference != ds.stencilBack.reference || ds.stencilFront.writeMask != ds.stencilBack.writeMask
            || ds.stencilFront.compareMask != ds.stencilBack.compareMask)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_FACES_DIFFER);
            return {};
        }

        // 블렌드: 덮어쓰기면 끔. 색 타깃마다 다르면 독립 블렌드(11.0 에 늘 있음), SRC1 인자(이중 소스)는 색 타깃 0 하나일 때만 됩니다.
        D3D11_BLEND_DESC bd{};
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
                if(f == BlendFactor::CONSTANT_ALPHA || f == BlendFactor::ONE_MINUS_CONSTANT_ALPHA) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CONSTANT_ALPHA_COLOR_FACTOR);
                    return {};
                }
            }
            if(o.colorWriteMask[i] & ~COLOR_WRITE_ALL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            bd.IndependentBlendEnable |= i > firstColor && (b != o.alphaBlend[firstColor] || o.colorWriteMask[i] != o.colorWriteMask[firstColor]);
            D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[i];
            rt.BlendEnable = b != AlphaBlend::overwrite() ? TRUE : FALSE;
            rt.SrcBlend = COLOR_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            rt.DestBlend = COLOR_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            rt.BlendOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            rt.SrcBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            rt.DestBlendAlpha = ALPHA_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            rt.BlendOpAlpha = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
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

        // ---- 레이아웃: 단계마다 같은 세트를 같게 선언했는가, push 크기는 단계 중 큰 쪽. 레지스터는 단계마다 셰이더의 것 ----
        // 레지스터 한도는 굽는 도구가 단계마다 이미 지켰습니다(D3D11 단계당 b 14·t 128·s 16).
        auto p = makeUnique<PipelineObject>();
        for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
            const ShaderModuleObject* m = st == 0 ? vsm : fsm;
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                yr::fill(p->registers[st][s], p->registers[st][s] + sizeof(p->registers[st][s]) / sizeof(p->registers[st][s][0]), SHADER_NO_REGISTER);
                if(!m) continue;
                const ShaderSetLayout& l = m->sets[s];
                bool any = false;
                for(uint16_t c : l.count) any |= c != 0;
                if(!any) continue;
                if(!p->declared[s]) {
                    p->sets[s] = l;
                    p->declared[s] = true;
                }
                else if(std::memcmp(p->sets[s].count, l.count, sizeof(l.count)) != 0 || p->sets[s].readonlyStorage != l.readonlyStorage
                    || p->sets[s].storageTextureFormat != l.storageTextureFormat || p->sets[s].storageTextureAccess != l.storageTextureAccess || p->sets[s].storageArray != l.storageArray || p->sets[s].sampleType != l.sampleType
                    || p->sets[s].textureSplits != l.textureSplits || p->sets[s].samplerSplits != l.samplerSplits) {
                    LOGWITH("Pipeline layout mismatch: a descriptor set is declared differently between the vertex and fragment shaders");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STAGE_SET_LAYOUT);
                    return {};
                }
                for(size_t k = 0; k < sizeof(l.d3d11Register) / sizeof(l.d3d11Register[0]); ++k) p->registers[st][s][k] = l.d3d11Register[k];
            }
            if(m) p->pushSize = yr::max(p->pushSize, m->pushSize);
        }
        if(p->pushSize > SHADER_PUSH_CONSTANT_MAX) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }

        // ---- 생성 ----
        // 감김은 그대로 넣습니다(yr_gfx_resource.h 머리 주석). 가위는 늘 켭니다 — 꺼져 있으면 D3D11 이 가위를 무시하므로,
        // 패스를 열 때 가위를 타깃 전체로 두고 setScissor 로 좁힙니다.
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = CULL_MODES[static_cast<size_t>(o.cullMode)];
        rd.FrontCounterClockwise = o.frontFace == FrontFace::COUNTER_CLOCKWISE ? TRUE : FALSE;
        rd.DepthClipEnable = TRUE;
        rd.ScissorEnable = TRUE;
        rd.MultisampleEnable = tl.samples > 1 ? TRUE : FALSE;   // 10.1 이상에서 삼각형은 타깃 표본 수를 따르고, 이 칸은 선(사각형 선) 그리기에만 듦
        rd.DepthBias = static_cast<INT>(std::lround(ds.depthBiasConstant));
        rd.SlopeScaledDepthBias = ds.depthBiasSlope;
        rd.DepthBiasClamp = ds.depthBiasClamp;

        // 깊이 타깃이 없는 배치에서는 D3D11 이 깊이·스텐실 시험을 하지 않습니다(상태는 그대로 둠).
        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = ds.depthTest ? TRUE : FALSE;
        dd.DepthWriteMask = ds.depthWrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = COMPARE_OPS[static_cast<size_t>(ds.comparison)];
        dd.StencilEnable = ds.stencilTest ? TRUE : FALSE;
        dd.StencilReadMask = static_cast<UINT8>(ds.stencilFront.compareMask);
        dd.StencilWriteMask = static_cast<UINT8>(ds.stencilFront.writeMask);
        D3D11_DEPTH_STENCILOP_DESC* sides[2] = { &dd.FrontFace, &dd.BackFace };
        const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
        for(int i = 0; i < 2; ++i) {
            sides[i]->StencilFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
            sides[i]->StencilDepthFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
            sides[i]->StencilPassOp = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
            sides[i]->StencilFunc = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
        }

        HRESULT hr = vsm->shader->QueryInterface(IID_PPV_ARGS(&p->vs));
        if(SUCCEEDED(hr) && fsm) hr = fsm->shader->QueryInterface(IID_PPV_ARGS(&p->ps));
        if(SUCCEEDED(hr) && elementCount) {
            hr = ctx->device->CreateInputLayout(elements, elementCount, vsm->bytecode.data(), vsm->bytecode.size(), &p->inputLayout);
        }
        if(SUCCEEDED(hr)) hr = ctx->device->CreateRasterizerState(&rd, &p->raster);
        if(SUCCEEDED(hr)) hr = ctx->device->CreateDepthStencilState(&dd, &p->depthStencil);
        if(SUCCEEDED(hr)) hr = ctx->device->CreateBlendState(&bd, &p->blend);
        if(FAILED(hr)) {   // 만든 것은 p 의 소멸자가 놓음
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        p->topology = TOPOLOGIES[static_cast<size_t>(o.topology)];
        p->stencilRef = ds.stencilFront.reference;
        for(int i = 0; i < 4; ++i) p->blendFactor[i] = o.blendConstant[i];
        p->cullAll = o.cullMode == Culling::ALL;
        p->targets = tl;
        p->vertexStride = o.vertexAttributeCount ? o.vertexStride : 0;
        p->instanceStride = o.instanceAttributeCount ? o.instanceStride : 0;
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::PipelineRecipe>(o);
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        Pipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Pipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    // =====================================================================
    // 컴퓨트 파이프라인 (spec-04j G5e)
    // =====================================================================
    //
    // 컴퓨트 셰이더 객체 하나와, 세트를 묶을 때 쓸 레이아웃·레지스터(그래픽스 파이프라인의 한 단계 몫)입니다.

    namespace {
        struct ComputePipelineObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            ID3D11ComputeShader* cs{};
            uint32_t pushSize = 0;
            bool declared[SHADER_SET_COUNT]{};
            ShaderSetLayout sets[SHADER_SET_COUNT]{};

            ComputePipelineObject& operator=(ComputePipelineObject&&) = default;
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<ComputePipelineObject*>(o);
                *this = std::move(*f);
                *f = ComputePipelineObject{};
                return true;
            }
            ~ComputePipelineObject() override { releaseGpu(); }
            void releaseGpu() override { release(cs); }
        };
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        const auto csm = o.computeShader ? static_cast<const ShaderModuleObject*>(o.computeShader->get()) : nullptr;
        if(!csm || !csm->isCurrent() || csm->stage != ShaderStage::COMPUTE) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(csm->pushSize > SHADER_PUSH_CONSTANT_MAX) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        auto p = makeUnique<ComputePipelineObject>();
        const HRESULT hr = csm->shader->QueryInterface(IID_PPV_ARGS(&p->cs));
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        p->pushSize = csm->pushSize;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            p->sets[s] = csm->sets[s];
            for(uint16_t c : p->sets[s].count) p->declared[s] |= c != 0;
        }
        if(detail::keepsForRestore()) p->recipe = makeUnique<detail::ComputePipelineRecipe>(o);
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        ComputePipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ComputePipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04d G4a-1, G2g 를 따라감)
    // =====================================================================
    //
    // D3D11 에는 세트가 없습니다. 세트 = 타입별 리소스 목록이고 레지스터는 파이프라인(셰이더)이 정하므로, 같은 세트도 파이프라인마다
    // 레지스터가 다를 수 있습니다. 그래서 그리기 직전에 지금 파이프라인의 단계별 레지스터로 묶습니다(RenderPass::draw).

    namespace {
        /// 사슬 서브패스 하나를 도는 내부 패스 노드(폴백: 서브패스마다 패스 하나). 패스 노드의 실행을 그대로 씁니다.
        class ChainPassGraph final : public PassGraph {
        public:
            using PassGraph::PassGraph;
            void run(PassRecorder* r) {
                setRecorder(r);
                execute();
            }
        };

        /// 렌더 패스 사슬(spec-06f S7a, 정의는 아래 사슬 절 — 세트가 첨부를 꺼내므로 여기 둠). 폴백이라 첨부는 텍스처 객체이고, 서브패스마다
        /// 그 서브패스가 쓰는 첨부만 RTV·DSV 로 든 RenderPassObject(passes[k], 칸 = 첨부 번호)와 그것을 도는 내부 노드(nodes[k])를 둡니다.
        /// 입력으로 읽는 첨부는 SRV 로 같은 픽셀을 읽습니다(셰이더의 텍스처 판).
        struct ChainObject : D3D11Object {
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];   // 첨부(표본 > 1 이면 다중 표본 본체 — 입력은 Texture2DMS SRV)
            Texture results[TargetLayout::MAX_COLOR_TARGETS];  // 표본 > 1: resolve 결과(layout.resolveMask, 마지막으로 쓰는 서브패스 끝 ResolveSubresource)
            Texture depth;
            RenderPass passes[MAX_SUB];
            UniquePtr<ChainPassGraph> nodes[MAX_SUB];
            uint32_t next = 0;   // 다음에 돌 서브패스 번호(0 이면 열려 있지 않음)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 내용을 담는 마지막 서브패스의 캡처 노드(닫을 때 남은 첨부를 여기에 적음)
            uint32_t captureEpoch = 0;     // 그 노드가 속한 캡처(gpuCaptureEpoch)
#endif

            /// 서브패스 k 를 기록 콜백 r 로 돕니다(r 이 nullptr 이면 지우기·저장만).
            void runSubpass(uint32_t k, PassRecorder* r);
            /// 남은 서브패스를 빈 채로 돌려 닫습니다. 열려 있지 않으면 아무것도 안 함.
            void close();
            ChainObject& operator=(ChainObject&&) = default;
            bool takeBody(D3D11Object* o) override;   // 사슬 절
            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };

        /// 불변 세트. 묶은 리소스의 참조를 쥐고, 그리기 때 넘길 COM 포인터를 같은 순서로 모아 둡니다(핸들이 쥐므로 AddRef 하지 않음 — 디바이스를
        /// 되살리면 reviveResourceSets 가 핸들에서 다시 모음).
        /// 저장 리소스(G5e)는 셰이더가 읽기만 하는 자리면 SRV(t), 쓰면 UAV(u)를 모읍니다. 동적 저장 버퍼는 칸마다 뷰가 달라 묶을 때 고릅니다.
        struct SetObject : D3D11Object {
            ShaderSetLayout layout{};                         // 타입별 개수·읽기 전용 표시(파이프라인과 대조)
            Array<UniformBuffer> uniformBuffers;        // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers; // DYNAMIC_UBO 자리
            Array<Texture> textures;                    // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                    // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<StorageBuffer> storageBuffers;        // STATIC_STORAGE 자리
            Array<StorageBuffer> dynamicStorageBuffers; // DYNAMIC_STORAGE 자리
            Array<Texture> storageTextures;             // STORAGE_TEXTURE 자리
            Array<uint32_t> storageMips;                // 위와 나란한 밉(storageTextureMips) — 되살릴 때 뷰를 다시 고름
            Array<Texture> inputAttachments;            // INPUT_ATTACHMENT 자리(사슬 첨부 — 폴백은 같은 픽셀 텍스처 읽기)
            Array<ID3D11Buffer*> cbs;
            Array<ID3D11Buffer*> dynamicCbs;
            Array<ID3D11ShaderResourceView*> srvs;
            Array<ID3D11SamplerState*> samplerStates;
            Array<ID3D11ShaderResourceView*> storageSrvs;          // STATIC_STORAGE(읽기만 하는 자리)
            Array<ID3D11UnorderedAccessView*> storageUavs;         // STATIC_STORAGE(쓰는 자리)
            Array<ID3D11ShaderResourceView*> storageTextureSrvs;   // STORAGE_TEXTURE(읽기만 하는 자리)
            Array<ID3D11UnorderedAccessView*> storageTextureUavs;  // STORAGE_TEXTURE(쓰는 자리)
            Array<ID3D11ShaderResourceView*> inputSrvs;            // INPUT_ATTACHMENT

            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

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
        const uint32_t inputMask = chain ? chain->layout.subpasses[o.inputSubpass].inputMask : 0;
        uint32_t inputCount = 0;
        for(uint32_t a = 0; a <= TargetLayout::MAX_COLOR_TARGETS; ++a) inputCount += (inputMask >> a) & 1u;   // 깊이 입력(마지막 칸)까지
        if(count(ShaderResourceType::INPUT_ATTACHMENT) != (chain ? inputCount : 0) || (chain && inputCount == 0)) {
            LOGWITH("Shader resource set mismatch: input attachment slots", count(ShaderResourceType::INPUT_ATTACHMENT), "/ subpass inputs", inputCount,
                chain ? "" : "(no inputChain given)");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::INPUT_ATTACHMENTS);
            return {};
        }
        // 채울 배열이 아직 없는 타입(결합 샘플러 — 준고급, 가속 구조 — Vulkan·D3D12 만)
        if(count(ShaderResourceType::COMBINED_SAMPLER) || count(ShaderResourceType::ACCELERATION_STRUCTURE)
            || count(ShaderResourceType::TEXTURE_TABLE)) {   // 자원 표는 Vulkan·D3D12 만(spec-34 IBc)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }

        // ---- 개수: 레이아웃의 타입별 개수와 같아야 함. 샘플러를 생략하면 텍스처마다 기본 샘플러(개수가 같을 때만) ----
        const bool defaultSamplers = o.samplerCount == 0 && count(ShaderResourceType::SAMPLER) > 0;
        if(o.uniformBufferCount != count(ShaderResourceType::STATIC_UBO) || o.dynamicUniformBufferCount != count(ShaderResourceType::DYNAMIC_UBO)
            || o.textureCount != count(ShaderResourceType::SAMPLED_TEXTURE)
            || (defaultSamplers ? count(ShaderResourceType::SAMPLER) != o.textureCount : o.samplerCount != count(ShaderResourceType::SAMPLER))
            || o.storageBufferCount != count(ShaderResourceType::STATIC_STORAGE)
            || o.dynamicStorageBufferCount != count(ShaderResourceType::DYNAMIC_STORAGE)
            || o.storageTextureCount != count(ShaderResourceType::STORAGE_TEXTURE)) {
            LOGWITH("Shader resource set mismatch: resource counts differ from the set layout (UBO", o.uniformBufferCount, "/",
                count(ShaderResourceType::STATIC_UBO), ", dynamic UBO", o.dynamicUniformBufferCount, "/", count(ShaderResourceType::DYNAMIC_UBO),
                ", texture", o.textureCount, "/", count(ShaderResourceType::SAMPLED_TEXTURE), ", sampler", o.samplerCount, "/",
                count(ShaderResourceType::SAMPLER), ", storage buffer", o.storageBufferCount, "/", count(ShaderResourceType::STATIC_STORAGE),
                ", dynamic storage buffer", o.dynamicStorageBufferCount, "/", count(ShaderResourceType::DYNAMIC_STORAGE),
                ", storage texture", o.storageTextureCount, "/", count(ShaderResourceType::STORAGE_TEXTURE), ")");
            detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SET_RESOURCE_COUNT);
            return {};
        }
        if((o.uniformBufferCount && !o.uniformBuffers) || (o.dynamicUniformBufferCount && !o.dynamicUniformBuffers)
            || (o.textureCount && !o.textures) || (o.samplerCount && !o.samplers)
            || (o.storageBufferCount && !o.storageBuffers) || (o.dynamicStorageBufferCount && !o.dynamicStorageBuffers)
            || (o.storageTextureCount && !o.storageTextures)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto s = makeUnique<SetObject>();
        s->layout = desc;
        // ---- 리소스: 비어 있지 않고 지금 디바이스의 것. 정적 자리는 dynamic = false, 동적 자리는 dynamic = true 버퍼 ----
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const UniformBuffer* const* list = dynamicSlot ? o.dynamicUniformBuffers : o.uniformBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicUniformBufferCount : o.uniformBufferCount;
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent() || b->storage) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "UBO slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::UBO_DYNAMIC_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).pushBack(*list[i]);
                (dynamicSlot ? s->dynamicCbs : s->cbs).pushBack(b->buffer);
            }
        }
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !t->isCurrent() || !t->srv) {   // SRV 가 없으면 sampledAfter 가 아닌 렌더 타깃(그런 핸들은 꺼낼 길이 없음)
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            // 샘플 타입(spec-04r G10c). 스텐실 사본(spec-38 GB④)은 정수(UINT)
            const ShaderBaseType baseType = t->stencilOnly ? ShaderBaseType::UINT : formatBaseType(t->engineFormat);
            if(static_cast<uint8_t>(baseType) != desc.sampleType) {
                LOGWITH("Shader resource set mismatch: texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat), t->stencilOnly ? "(stencil view)" : "",
                    "but the shader's sample type is", uint32_t(desc.sampleType), "(0 float, 1 int, 2 uint)");
                detail::setGfxResult(GfxResult::MISMATCH, GfxReason::SAMPLE_TYPE);
                return {};
            }
            s->textures.pushBack(*o.textures[i]);
            s->srvs.pushBack(t->srv);
            if(defaultSamplers) {
                s->samplers.pushBack(t->defaultSampler);
                s->samplerStates.pushBack(static_cast<const SamplerObject*>(t->defaultSampler.get())->state);
            }
        }
        for(uint32_t i = 0; i < o.samplerCount; ++i) {
            const auto sm = o.samplers[i] ? static_cast<const SamplerObject*>(o.samplers[i]->get()) : nullptr;
            if(!sm || !sm->isCurrent()) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            s->samplers.pushBack(*o.samplers[i]);
            s->samplerStates.pushBack(sm->state);
        }
        // 저장 버퍼: 정적·동적 자리는 dynamic 표시와, 셰이더가 쓰는(readonly 가 아닌) 자리는 writable 버퍼와 맞아야 함
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const StorageBuffer* const* list = dynamicSlot ? o.dynamicStorageBuffers : o.storageBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicStorageBufferCount : o.storageBufferCount;
            const bool slotWrites = !(desc.readonlyStorage & (dynamicSlot ? 2u : 1u));
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent() || !b->storage) {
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
                if(!dynamicSlot && slotWrites) s->storageUavs.pushBack(b->uav);
                else if(!dynamicSlot) s->storageSrvs.pushBack(b->srv);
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
            if(readOnly) s->storageTextureSrvs.pushBack(t->mipSrvs.empty() ? t->srv : t->mipSrvs[mip]);   // 밉 하나(spec-04r G10)
            else s->storageTextureUavs.pushBack(mip == 0 ? t->uav : t->mipUavs[mip - 1]);
        }
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            if(!((inputMask >> a) & 1u)) continue;
            s->inputAttachments.pushBack(chain->colors[a]);
            s->inputSrvs.pushBack(static_cast<const TextureObject*>(chain->colors[a].get())->srv);
        }
        if(inputMask & detail::CHAIN_INPUT_DEPTH_BIT) {   // 깊이 입력: 배열의 마지막 칸(사슬이 깊이를 TYPELESS + SRV 로 만듦)
            s->inputAttachments.pushBack(chain->depth);
            s->inputSrvs.pushBack(static_cast<const TextureObject*>(chain->depth.get())->srv);
        }

        s->generation = ctx->generation;
        ctx->live.link(s.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderResourceSet created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ShaderResourceSet::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
    }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다. 컴퓨트·저장 리소스는 기능 수준 11_0 이면 늘 있습니다(CS 5.0). 병렬 기록은 없습니다(즉시형).
    bool Graphics::isDeviceReady() { return ctx && ctx->device; }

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
            case GfxFeature::PARALLEL_RECORDING: return false;
            case GfxFeature::RAY_QUERY: return false;   // ray query 없음(yr_gfx_accel_none.cpp)
            // 깊이는 ResolveSubresource 가 안 되므로 늘 셰이더 resolve, 색 표본 0 도 셰이더(Texture2DMS 읽기, 기능 수준 10.1 이상)
            case GfxFeature::DEPTH_RESOLVE_MODES: return true;
            case GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO: return true;
            case GfxFeature::STORAGE_TEXTURE_3D: return true;
            case GfxFeature::CHAIN_MULTISAMPLE: return true;   // spec-04q G9c-b: 다중 표본 텍스처를 표본마다 읽는 셰이더(SV_SampleIndex, 10.1 이상)
            case GfxFeature::MULTI_DRAW_INDIRECT: return false;     // 간접 그리기는 한 번에 하나(백엔드가 하나씩 부름)
            case GfxFeature::DRAW_INDIRECT_COUNT: return false;     // 개수 버퍼 없음(늘 최대 수)
            case GfxFeature::INDIRECT_FIRST_INSTANCE: return true;  // StartInstanceLocation
            case GfxFeature::TEXTURE_TABLE: return false;   // 자원 표는 Vulkan·D3D12 만(spec-34 IBc 축 7)
            case GfxFeature::STENCIL_SAMPLING: return true;   // 패스 끝 R8_UINT 사본(spec-38 GB④)
        }
        YR_DEBUG_ALERT("unknown GfxFeature", static_cast<uint32_t>(feature));
        return false;
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04d G4a-2, G3 를 따라감)
    // =====================================================================
    //
    // 즉시형이라 기록해 두지 않고 원시 함수가 그대로 즉시 컨텍스트 호출입니다. 명령 버퍼·제출·슬롯 펜스는 없습니다.
    //   열기: 앞서 묶인 SRV 를 풀고(이 패스 타깃이 입력에 남아 있으면 런타임이 조용히 풀어 BindCache 가 어긋남) OMSetRenderTargets, 타깃마다 LoadOp
    //         (CLEAR 면 지우고, LOAD 는 아무것도 안 함, DONT_CARE 는 11.1 런타임이면 DiscardView), 뷰포트·가위는 타깃 전체.
    //   닫기: StoreOp::DISCARD 인 타깃은 11.1 런타임이면 DiscardView(STORE 는 할 일 없음). 그리고 타깃을 풂(OMSetRenderTargets(0, …)).
    //         다음 노드가 colorTarget·depthTarget 을 SRV 로 묶을 때 런타임이 SRV 를 null 로 바꾸지 않게 하려는 것으로, Vulkan 의
    //         "끝난 뒤 셰이더 읽기 레이아웃으로"와 같은 자리입니다.
    //   DiscardView 는 타일 기반 GPU 에서 타일 메모리 불러오기·저장을 건너뛰게 하고, 쓸모없다고 보는 드라이버는 무시합니다(사용자, 2026-10-24).
    //   문서상 DiscardAPIsSeenByDriver 로 경로를 나눌 필요가 없어 context1 유무만 봅니다.
    // 노드 사이 동기화도 없습니다. 즉시 컨텍스트는 호출 순서가 곧 실행 순서이고, GfxGraph 의 선행 연결이 순서만 정합니다.

    namespace {
        /// 패스. 오프스크린이면 타깃 이미지를 텍스처 객체로 만들어 Texture 핸들로 쥐고(sampledAfter 면 colorTarget 이 그대로 돌려줌),
        /// 첨부용 뷰(RTV·DSV)는 패스가 듭니다. 화면 패스(PresentGraph)는 색 타깃이 스왑체인 백버퍼라 colors 가 비고, rtvs[0] 은 노드가
        /// 프레임마다 백버퍼의 것을 빌려 넣습니다(놓지 않음).
        struct RenderPassObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            /// 표본 수 > 1(spec-04q G9a·G9b): 타깃마다 MSAA 본체와 단일 표본 결과. rtvs·dsv 는 본체의 것이고 colors·depth 는 결과(색은 패스 끝
            /// ResolveSubresource 또는 셰이더 resolve, 깊이는 store STORE·sampledAfter·copySource 일 때만 있고 늘 셰이더 resolve)입니다.
            /// 타깃 공유(shareFrom)면 빌린 본체·이미지의 참조를 쥐고 뷰는 이 패스 것입니다. 화면 패스는 본체 칸 0 만 있고 결과는 백버퍼이며,
            /// 깊이는 depth 가 MSAA 텍스처 그대로(G9a)입니다.
            static constexpr uint32_t DEPTH_TARGET = TargetLayout::MAX_COLOR_TARGETS;   // 아래 칸 배열의 깊이 자리
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            ID3D11RenderTargetView* rtvs[TargetLayout::MAX_COLOR_TARGETS]{};
            ID3D11DepthStencilView* dsv{};
            /// 정수 색 타깃(spec-04r G10c)의 지우기 UAV(RTV 지우기는 float 를 정수로 바꿔 2^24 위가 깨짐). 없으면 nullptr.
            ID3D11UnorderedAccessView* clearUavs[TargetLayout::MAX_COLOR_TARGETS]{};
            bool bodyKept[TargetLayout::MAX_COLOR_TARGETS + 1]{};   // 본체를 keepSamples 로 만듦(LOAD·공유 가능, 셰이더로 읽을 수 있음)
            /// 셰이더 resolve: 본체 SRV(Texture2DMS), 결과의 RTV·DSV, 종류(ResolveKit::Kind, 아니면 NO_SHADER_RESOLVE)
            static constexpr uint32_t NO_SHADER_RESOLVE = UINT32_MAX;
            ID3D11ShaderResourceView* bodySrvs[TargetLayout::MAX_COLOR_TARGETS + 1]{};
            ID3D11RenderTargetView* resultRtvs[TargetLayout::MAX_COLOR_TARGETS]{};
            ID3D11DepthStencilView* resultDsv{};
            /// 스텐실 읽기(spec-38 GB④): 패스 끝에 깊이의 스텐실 면 보기(stencilSrv — 그 (층, 밉) 하나의 2D 배열 뷰, X24_TYPELESS_G8_UINT)를
            /// R8_UINT 사본 stencil 의 같은 자리(stencilRtv)로 그립니다. 텍스처 타깃이면 stencil 은 그 텍스처의 stencilCopy.
            Texture stencil;
            ID3D11ShaderResourceView* stencilSrv{};
            ID3D11RenderTargetView* stencilRtv{};
            uint32_t shaderKind[TargetLayout::MAX_COLOR_TARGETS + 1]{ NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE,
                NO_SHADER_RESOLVE };
            static_assert(TargetLayout::MAX_COLOR_TARGETS + 1 == 5, "shaderKind initializer");
            bool borrowedColor = false;                // 화면 패스: rtvs[0] 은 빌린 것
            bool screen = false;                       // 화면 패스(PresentGraph 가 만들고 되살림)
            /// 사슬 서브패스의 패스(사슬 절): 칸 = 첨부 번호이고 그 서브패스가 쓰는 칸만 RTV·DSV 가 있음. 사슬의 내부 노드만 돌립니다(chainRun).
            const ChainObject* chain = nullptr;
            bool chainRun = false;
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_INDICES = 32;   // 세트 하나의 동적 버퍼 수 상한(Vulkan 과 같음)
            /// bindSet 이 정한 것. 그리기 직전에 지금 파이프라인이 선언한 자리만 묶습니다(파이프라인보다 먼저 정해도 됨).
            struct WantedSet {
                SetObject* set = nullptr;
                uint32_t indexCount = 0;
                uint32_t indices[MAX_DYNAMIC_INDICES]{};   // 칸 번호: 동적 UBO(11.0 은 그 칸을 단일 CB 로 옮김) 다음 동적 저장 버퍼(칸 뷰)
            };
            bool recording = false;
            const PipelineObject* pipeline = nullptr;
            WantedSet wanted[SHADER_SET_COUNT];
            const SetObject* checked[SHADER_SET_COUNT]{};   // 자기 타깃을 읽는지(피드백 루프) 이미 본 세트
            ID3D11Buffer* boundVertex{};               // 같은 버퍼면 다시 묶지 않음
            ID3D11Buffer* boundInstance{};
            ID3D11Buffer* boundIndex{};

            /// 노드가 패스를 연 뒤 record 를 부르기 전에. 기록 상태를 비웁니다(즉시 컨텍스트의 상태는 다른 패스가 바꿨을 수 있음).
#if YR_GPU_PROFILE
            detail::GpuProfileScopes profile;   // GPU 측정 구간(spec-29 GT ②a) — 노드가 기록 전에 start
#endif
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 기록의 목록 자리. 안 잡으면 nullptr — 노드가 기록 전에 넣고 끝에 비움
#endif
            void beginRecording() {
                recording = true;
                pipeline = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
                for(const SetObject*& c : checked) c = nullptr;
                boundVertex = boundInstance = boundIndex = nullptr;
            }

            /// record 가 끝난 뒤. 밖에서 원시 함수를 부르면 알리도록 하고, 세트 포인터를 남기지 않습니다.
            void endRecording() {
                recording = false;
                pipeline = nullptr;
                YR_CAPTURE(captureNode = nullptr;)
                for(WantedSet& w : wanted) w = WantedSet{};
                for(const SetObject*& c : checked) c = nullptr;
            }

            RenderPassObject& operator=(RenderPassObject&&) = default;
            bool takeBody(D3D11Object* o) override {
                auto f = static_cast<RenderPassObject*>(o);
                *this = std::move(*f);
                *f = RenderPassObject{};
                return true;
            }
            ~RenderPassObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                    release(clearUavs[i]);
                    if(i == 0 && borrowedColor) rtvs[0] = nullptr;
                    else release(rtvs[i]);
                    release(resultRtvs[i]);
                }
                for(ID3D11ShaderResourceView*& v : bodySrvs) release(v);
                release(stencilSrv);
                release(stencilRtv);
                release(resultDsv);
                release(dsv);
            }
        };

        /// 되살리는 중인 패스·사슬(spec-62, reviveResourceSets). 있으면 createRenderPass·createRenderPassChain 이 타깃을 새로 만들지 않고 그것의
        /// 텍스처(이미 제자리에서 살아났음)를 씁니다. tick 스레드 전용.
        const RenderPassObject* revivingPass = nullptr;
        const ChainObject* revivingChain = nullptr;
    }

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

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

        // ---- 타깃 공유(spec-04q G9b): 원본 패스의 그리는 면(표본 1 이면 이미지, MSAA 면 keepSamples 로 만든 본체)을 빌림 ----
        const RenderPassObject* srcs[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        uint32_t srcIndex[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const RenderPass& from = isDepth ? dt.shareFrom : o.color[t].shareFrom;
            if(!from) continue;
            auto src = static_cast<const RenderPassObject*>(from.get());
            const uint32_t k = isDepth ? 0 : o.color[t].shareIndex;
            bool ok = src->isCurrent() && !src->chain && !src->borrowedColor && src->options.width == o.width && src->options.height == o.height
                && src->layout.samples == samples
                && (isDepth ? src->layout.depthStencil == dt.format : k < src->colorCount && src->layout.color[k] == o.color[t].format);
            if(ok && msaa) ok = static_cast<bool>(isDepth ? src->msaaDepth : src->msaaColors[k]) && src->bodyKept[isDepth ? DEPTH_T : k];
            if(ok && !msaa) {
                auto ti = static_cast<const TextureObject*>((isDepth ? src->depth : src->colors[k]).get());
                const bool sampled = isDepth ? dt.sampledAfter : o.color[t].sampledAfter;
                ok = ti && (!sampled || ti->srv);   // 복사 원본은 DEFAULT 사용이면 따로 할 일이 없음
                // 스텐실 읽기(spec-38 GB④): 원본도 그 표시로 만들었어야 함(TYPELESS 리소스)
                if(isDepth && dt.stencilSampledAfter) ok = ok && src->options.depth.stencilSampledAfter;
            }
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            srcs[t] = src;
            srcIndex[t] = isDepth ? DEPTH_T : k;
        }

        // ---- MSAA 의 LOAD·resolve(spec-04q G9b): LOAD 는 본체가 남아 있을 때만(자기 본체 keepSamples, 빌린 본체는 위에서 봄).
        //      깊이 결과는 늘 셰이더 resolve(ResolveSubresource 는 깊이를 못 함), 색은 평균이면 ResolveSubresource·표본 0 이면 셰이더 ----
        const RenderPassObject* const revived = revivingPass;   // 있으면 타깃은 모두 그것의 텍스처(공유한 원본이 이미 놓였어도 됨)
        const bool depthResult = msaa && hasDepth && (dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource);
        if(msaa && !revived) {
            bool misuse = hasDepth && dt.load == LoadOp::LOAD && !dt.keepSamples && !srcs[DEPTH_T];
            for(uint32_t i = 0; i < colorCount; ++i) misuse = misuse || (o.color[i].load == LoadOp::LOAD && !o.color[i].keepSamples && !srcs[i]);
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

        // ---- 타깃: 타깃마다 그리는 면(표본 1 이면 이미지, MSAA 면 본체)과 MSAA 결과. 빌린 것은 참조만 늘리고 뷰는 이 패스 것 ----
        //   이미지·결과: 텍스처 객체(sampledAfter 면 SRV 도). copySource 는 DEFAULT 사용이면 따로 할 일이 없습니다(G5 의 읽기 때 씀).
        //   깊이를 셰이더로 읽으면(sampledAfter, MSAA 본체를 셰이더 resolve 하거나 남김) TYPELESS 로 만들고 뷰를 나눕니다.
        //   MSAA 본체는 표준 패턴(Vulkan 의 표준 표본 위치와 같음). 남기는 본체는 다른 패스의 셰이더 resolve 를 위해 늘 셰이더 읽기 용도입니다.
        HRESULT hr = S_OK;
        for(uint32_t t = 0; t <= DEPTH_T && SUCCEEDED(hr); ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const TextureFormat format = isDepth ? dt.format : o.color[t].format;
            DXGI_FORMAT typeless = toDxgiFormat(format), srvFormat = typeless;
            if(format == TextureFormat::D24_UNORM_S8_UINT) { typeless = DXGI_FORMAT_R24G8_TYPELESS; srvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; }
            else if(format == TextureFormat::D32_FLOAT) { typeless = DXGI_FORMAT_R32_TYPELESS; srvFormat = DXGI_FORMAT_R32_FLOAT; }
            const bool shaderResolve = msaa && (isDepth ? depthResult : o.color[t].resolve == ColorResolve::SAMPLE_ZERO);
            for(uint32_t role = 0; role < 2 && SUCCEEDED(hr); ++role) {   // 0 = 그리는 면, 1 = MSAA 결과
                if(role == 1 && (!msaa || (isDepth && !depthResult))) continue;
                const bool body = msaa && role == 0;
                ID3D11Texture2D* raw = nullptr;   // 그리는 면·결과의 텍스처(뷰를 만들 곳)
                if(texTarget[t]) {   // 텍스처 타깃(표본 1 이라 role 0 만): 사용자 텍스처의 참조를 쥐고 뷰는 그 (layer, mip) 하나
                    (isDepth ? p->depth : p->colors[t]) = isDepth ? dt.texture : o.color[t].texture;
                    raw = static_cast<TextureObject*>((isDepth ? p->depth : p->colors[t]).get())->texture;
                }
                else if(revived) {
                    const Texture& from = body ? (isDepth ? revived->msaaDepth : revived->msaaColors[t]) : (isDepth ? revived->depth : revived->colors[t]);
                    if(body) {
                        (isDepth ? p->msaaDepth : p->msaaColors[t]) = from;
                        p->bodyKept[t] = revived->bodyKept[t];
                    }
                    else (isDepth ? p->depth : p->colors[t]) = from;
                    raw = static_cast<const TextureObject*>(from.get())->texture;
                }
                else if(role == 0 && srcs[t]) {
                    const RenderPassObject* src = srcs[t];
                    const uint32_t k = srcIndex[t];
                    if(body) {
                        const Texture& from = k == DEPTH_T ? src->msaaDepth : src->msaaColors[k];
                        (isDepth ? p->msaaDepth : p->msaaColors[t]) = from;
                        raw = static_cast<const TextureObject*>(from.get())->texture;
                        p->bodyKept[t] = true;
                    }
                    else {
                        (isDepth ? p->depth : p->colors[t]) = k == DEPTH_T ? src->depth : src->colors[k];
                        raw = static_cast<TextureObject*>((isDepth ? p->depth : p->colors[t]).get())->texture;
                    }
                }
                else {
                    const bool keep = body && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                    // 스텐실 읽기(spec-38 GB④, 표본 1 만)도 셰이더가 읽는 깊이(TYPELESS — 깊이 SRV 도 생기지만 꺼내지 않음)
                    const bool sampled = body ? (shaderResolve || keep) : (isDepth ? dt.sampledAfter || dt.stencilSampledAfter : o.color[t].sampledAfter);
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = o.width;
                    td.Height = o.height;
                    td.MipLevels = 1;
                    td.ArraySize = 1;
                    td.Format = isDepth && sampled ? typeless : toDxgiFormat(format);
                    td.SampleDesc.Count = body ? samples : 1;
                    td.SampleDesc.Quality = body ? D3D11_STANDARD_MULTISAMPLE_PATTERN : 0;
                    td.Usage = D3D11_USAGE_DEFAULT;
                    td.BindFlags = (isDepth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | (sampled ? D3D11_BIND_SHADER_RESOURCE : 0);
                    if(!isDepth && formatBaseType(format) != ShaderBaseType::FLOAT) td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;   // 정수 지우기 UAV
                    hr = ctx->device->CreateTexture2D(&td, nullptr, &raw);
                    if(SUCCEEDED(hr)) {
                        auto tex = makeUnique<TextureObject>();
                        tex->width = o.width;
                        tex->height = o.height;
                        tex->texture = raw;
                        tex->engineFormat = format;
                        tex->target = true;
                        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                        const bool hasSrv = sampled && !body;   // 본체의 SRV(Texture2DMS)는 패스가 듦
                        if(hasSrv) {
                            vd.Format = srvFormat;
                            vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                            vd.Texture2D.MipLevels = 1;
                            hr = ctx->device->CreateShaderResourceView(raw, &vd, &tex->srv);
                            if(SUCCEEDED(hr)) {
                                tex->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                                if(!tex->defaultSampler) hr = E_OUTOFMEMORY;
                            }
                        }
                        if(FAILED(hr)) break;   // 만든 것은 tex 의 소멸자가 놓음
                        if(detail::keepsForRestore()) tex->recipe = makeUnique<TargetRecipe>(td, hasSrv ? &vd : nullptr);
                        tex->generation = ctx->generation;
                        ctx->live.link(tex.get());
                        if(body) p->bodyKept[t] = keep;
                        (body ? (isDepth ? p->msaaDepth : p->msaaColors[t]) : (isDepth ? p->depth : p->colors[t])) = Texture(tex.release());
                    }
                }
                if(FAILED(hr)) break;
                // 뷰: 그리는 면은 RTV·DSV, MSAA 결과는 셰이더 resolve 일 때만 RTV·DSV(평균 색은 ResolveSubresource 가 받음)
                // 텍스처 타깃은 배열 뷰 꼴로 (layer, mip) 하나(큐브·배열·2D 모두 — 2D 는 층 1 개짜리 배열)
                const uint32_t tLayer = isDepth ? dt.layer : o.color[t].layer, tMip = isDepth ? dt.mip : o.color[t].mip;
                if(isDepth && (role == 0 || shaderResolve)) {
                    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
                    vd.Format = toDxgiFormat(format);
                    vd.ViewDimension = body ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                    if(texTarget[t]) {
                        vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                        vd.Texture2DArray = { tMip, tLayer, 1 };
                    }
                    hr = ctx->device->CreateDepthStencilView(raw, &vd, role == 0 ? &p->dsv : &p->resultDsv);
                }
                else if(!isDepth && (role == 0 || shaderResolve)) {
                    D3D11_RENDER_TARGET_VIEW_DESC vd{};
                    vd.Format = toDxgiFormat(format);
                    vd.ViewDimension = body ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
                    if(texTarget[t]) {
                        vd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                        vd.Texture2DArray = { tMip, tLayer, 1 };
                    }
                    hr = ctx->device->CreateRenderTargetView(raw, &vd, role == 0 ? &p->rtvs[t] : &p->resultRtvs[t]);
                    if(SUCCEEDED(hr) && role == 0 && formatBaseType(format) != ShaderBaseType::FLOAT) {   // 정수 지우기 UAV(spec-04r G10c)
                        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                        ud.Format = vd.Format;
                        ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
                        ud.Texture2DArray = { tMip, tLayer, 1 };
                        hr = ctx->device->CreateUnorderedAccessView(raw, texTarget[t] ? &ud : nullptr, &p->clearUavs[t]);
                    }
                }
                // 셰이더 resolve 가 읽는 본체의 SRV(Texture2DMS)
                if(SUCCEEDED(hr) && body && shaderResolve) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                    vd.Format = srvFormat;
                    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                    hr = ctx->device->CreateShaderResourceView(raw, &vd, &p->bodySrvs[t]);
                }
            }
            if(SUCCEEDED(hr) && shaderResolve) {
                p->shaderKind[t] = !isDepth ? ResolveKit::COLOR_SAMPLE_ZERO : dt.resolve == DepthResolve::NEAREST ? ResolveKit::DEPTH_NEAREST
                    : dt.resolve == DepthResolve::FARTHEST ? ResolveKit::DEPTH_FARTHEST : ResolveKit::DEPTH_SAMPLE_ZERO;
                if(!ctx->resolve.prepare(ctx->device)) hr = E_FAIL;
            }
        }
        // 스텐실 읽기(spec-38 GB④): 사본(텍스처 타깃이면 그 텍스처의 것, 아니면 이 패스의 R8_UINT 하나)과 패스 끝 사본 그리기의 뷰 —
        // 원본은 깊이의 그 (층, 밉) 스텐실 면 보기, 대상은 사본의 같은 자리(둘 다 층 1 개짜리 2D 배열 뷰)
        if(SUCCEEDED(hr) && dt.stencilSampledAfter) {
            auto dti = static_cast<TextureObject*>(p->depth.get());
            const uint32_t sLayer = texTarget[DEPTH_T] ? dt.layer : 0, sMip = texTarget[DEPTH_T] ? dt.mip : 0;
            if(texTarget[DEPTH_T]) p->stencil = dti->stencilCopy;
            else if(revived) p->stencil = revived->stencil;
            else if(TextureObject* sc = createStencilCopy(o.width, o.height, 1, 1, false)) p->stencil = Texture(sc);
            if(!p->stencil) return {};   // 결과는 만드는 쪽이 남김
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Texture2DArray = { sMip, 1, sLayer, 1 };
            hr = ctx->device->CreateShaderResourceView(dti->texture, &sv, &p->stencilSrv);
            if(SUCCEEDED(hr)) {
                D3D11_RENDER_TARGET_VIEW_DESC rv{};
                rv.Format = DXGI_FORMAT_R8_UINT;
                rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                rv.Texture2DArray = { sMip, sLayer, 1 };
                hr = ctx->device->CreateRenderTargetView(static_cast<TextureObject*>(p->stencil.get())->texture, &rv, &p->stencilRtv);
            }
            if(SUCCEEDED(hr) && !ctx->resolve.prepare(ctx->device)) hr = E_FAIL;
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        RenderPass created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPass::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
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

    // D3D11 에는 표면 프리로테이션이 없습니다.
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
        if(!p || i >= p->colorCount || !(p->options.color[i].sampledAfter || p->options.color[i].texture)) return {};   // 텍스처 타깃(spec-38 GB①)은 늘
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
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 지금 파이프라인의 단계별 레지스터로 묶습니다(레지스터 단위로 이미 같은 것이
    // 묶여 있으면 생략). 파이프라인보다 먼저 정해도 되고, 파이프라인이 바뀌어 레지스터가 달라지면 그 레지스터에 다시 묶습니다
    // (Vulkan 의 "레이아웃이 바뀌어 풀리면 다시 묶음"과 같은 자리). 같은 파이프라인·같은 정점·인스턴스·인덱스 버퍼도 다시 묶지 않습니다.

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        const D3D11_VIEWPORT vp{ x, y, width, height, 0.0f, 1.0f };
        ctx->context->RSSetViewports(1, &vp);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_SCISSOR); cap.intArg("x", x).intArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::setScissor outside recording"); return; }
        // 화면 밖(음수 오프셋) 부분은 잘라 냄(Vulkan 과 같은 결과)
        int64_t left = x, top = y;
        const int64_t right = left + width, bottom = top + height;
        if(left < 0) left = 0;
        if(top < 0) top = 0;
        const D3D11_RECT sc{ LONG(left), LONG(top), LONG(yr::max(left, right)), LONG(yr::max(top, bottom)) };
        ctx->context->RSSetScissorRects(1, &sc);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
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
        ID3D11DeviceContext* c = ctx->context;
        c->IASetInputLayout(po->inputLayout);
        c->IASetPrimitiveTopology(po->topology);
        c->VSSetShader(po->vs, nullptr, 0);
        c->PSSetShader(po->ps, nullptr, 0);
        c->RSSetState(po->raster);
        c->OMSetDepthStencilState(po->depthStencil, po->stencilRef);
        c->OMSetBlendState(po->blend, po->blendFactor, 0xffffffffu);
        p->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

#if YR_GPU_CAPTURE
    namespace {
        /// 묶은 세트의 내용(spec-65 FC2): 유니폼 칸의 바이트는 지금, 고른 텍스처·저장 버퍼는 노드 끝에 뜨게 적어 둠.
        void captureBuffer(GpuCaptureToken at, const GpuCaptureContent& c, const BufferObject* b, uint64_t from);   // 아래 읽기 절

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
                if(b->shadow.size() < at + b->elementSize) captureBuffer(cap.at(), c, b, at);   // 고정 버퍼는 CPU 사본이 없어 GPU 에서
                else detail::gpuCaptureContentAdd(cap.at(), c, b->shadow.data() + at);
            }
        }
    }
#endif

    void RenderPass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // 동적 UBO, 이어서 동적 저장 버퍼마다 칸 번호 하나(세트를 만들 때의 순서). 칸 범위를 넘으면 알리고 이 바인딩을 버림(직전 것 유지)
        const uint32_t nu = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        const uint32_t n = nu + static_cast<uint32_t>(s->dynamicStorageBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("RenderPass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_INDICES) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.indexCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.indices[i] = dynamicIndices[i];
        }
        p->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    void RenderPass::push(const void* data, uint32_t size, uint32_t offset) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::push outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::push without a (matching) pipeline"); return; }
        const uint32_t pushSize = p->pipeline->pushSize;
        // 오프셋·크기 4 의 배수는 Vulkan 계약(D3D11 은 상관없지만 같은 규칙으로 알림)
        if(!data || size == 0 || offset % 4 || size % 4 || offset > pushSize || size > pushSize - offset) {
            YR_DEBUG_ALERT("RenderPass::push range", offset, "+", size, "does not fit the pipeline's push size", pushSize, "(or not 4-byte aligned)");
            return;
        }
        std::memcpy(ctx->pushShadow + offset, data, size);
        ctx->pushDirty = true;   // 그리기 직전에 올림
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::draw(const Mesh* mesh, uint32_t first, uint32_t count, const Mesh* instances, uint32_t firstInstance, uint32_t instanceCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.uintArg("first", first).uintArg("count", count).uintArg("firstInstance", firstInstance).uintArg("instanceCount", instanceCount);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::draw outside recording"); return; }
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
        const bool indexed = m && m->indexSize;
        if(!m && count == 0) { YR_DEBUG_ALERT("RenderPass::draw with a null mesh and count 0 — is this a mistake?"); return; }
        if(m) {
            const uint32_t avail = indexed ? m->indexCount : m->vertexCount;
            if(count == 0) count = avail > first ? avail - first : 0;
            if(first > avail || count > avail - first) {
                YR_DEBUG_ALERT("draw range", first, "+", count, "exceeds the mesh's", avail, indexed ? "indices" : "vertices");
                return;
            }
        }
        if(inst) {
            const uint32_t avail = inst->vertexCount;
            if(instanceCount == 0) instanceCount = avail > firstInstance ? avail - firstInstance : 0;
            if(firstInstance > avail || instanceCount > avail - firstInstance) {
                YR_DEBUG_ALERT("instance range", firstInstance, "+", instanceCount, "exceeds the instance mesh's", avail);
                return;
            }
        }
        else if(instanceCount == 0) { YR_DEBUG_ALERT("RenderPass::draw with instanceCount 0 and no instance mesh — is this a mistake?"); return; }
        if(count == 0 || instanceCount == 0) return;   // 비어 있는 갱신 가능 메시: 그릴 것 없음

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를, 단계마다 그 단계 셰이더의 레지스터로 ----
        // 먼저 모든 세트를 검사하고 동적 UBO 를 올린 뒤에 묶습니다. 11.1 링이 꽉 차 DISCARD 하면 같은 버퍼의 칸 자리가 모두 바뀌므로,
        // 앞 세트에서 같은 버퍼의 다른 칸 오프셋을 미리 정해 묶으면 낡은 자리를 가리키게 되기 때문입니다.
        ID3D11DeviceContext* c = ctx->context;
        BindCache& bc = ctx->bound;
        const uint64_t drawSerial = ++ctx->drawSerial;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프)는 알리고 건너뜀. 런타임이 조용히 SRV 를 null 로 바꾸기 전에 봅니다(세트가 바뀔 때만)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 묶는 것(RTV·DSV)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->dsv && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->rtvs[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
            // 동적 UBO(11.1): 고른 칸이 링에 없으면(update 뒤·첫 DISCARD 전) 끝에 NO_OVERWRITE 로 이어 씀.
            // 꽉 차면 DISCARD 로 새 메모리에 그림자 전체를 앞쪽에 두고 처음부터(GPU 가 읽는 옛 메모리는 드라이버가 남김)
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                    const uint32_t index = w.indices[i];
                    if(b->ringOffsets[index] != UINT32_MAX) continue;
                    const bool full = b->ringTail + b->elementStride > b->ringSize;
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT hr = c->Map(b->buffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                    if(FAILED(hr)) {
                        LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                        return;
                    }
                    if(full) {
                        const uint32_t base = b->elementStride * b->elementCount;
                        std::memcpy(mapped.pData, b->shadow.data(), base);
                        for(uint32_t k = 0; k < b->elementCount; ++k) b->ringOffsets[k] = b->elementStride * k;
                        b->ringTail = base;
                    }
                    else {
                        std::memcpy(static_cast<uint8_t*>(mapped.pData) + b->ringTail, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                        b->ringOffsets[index] = b->ringTail;
                        b->ringTail += b->elementStride;
                    }
                    c->Unmap(b->buffer, 0);
                }
                continue;
            }
            // 동적 UBO(11.0): 단일 CB 에 고른 칸을 옮김(이미 그 칸이 들어 있으면 생략). 한 그리기에서 같은 버퍼에 다른 칸은 불가
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t index = w.indices[i];
                if(b->drawSerial == drawSerial && b->drawIndex != index) {
                    YR_DEBUG_ALERT("one draw binds the same dynamic UBO with two indices (", b->drawIndex, "and", index, "); D3D11 11.0 holds one");
                    return;
                }
                b->drawSerial = drawSerial;
                b->drawIndex = index;
                if(b->loadedIndex == index) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                c->Unmap(b->buffer, 0);
                b->loadedIndex = index;
            }
        }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // 11.1: 동적 UBO 마다 고른 칸의 링 자리(시작 상수)와 칸 크기(상수 수, 칸 정렬 256 이라 16 의 배수)
            UINT dynFirst[RenderPassObject::MAX_DYNAMIC_INDICES]{}, dynNum[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                    dynFirst[i] = b->ringOffsets[w.indices[i]] / 16;
                    dynNum[i] = b->elementStride / 16;
                }
            }
            // 단계마다 레지스터 범위로(같은 것이 이미 묶여 있으면 생략)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                const uint8_t* reg = po->registers[st][s];
                const uint8_t ubo = reg[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)];
                if(ubo != SHADER_NO_REGISTER && !so.cbs.empty()) {
                    const UINT n = static_cast<UINT>(so.cbs.size());
                    if(std::memcmp(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(ubo, n, so.cbs.data());
                        else c->PSSetConstantBuffers(ubo, n, so.cbs.data());
                        std::memcpy(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t dyn = reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
                if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty() && ctx->cbOffsetting) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0
                        || std::memcmp(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT)) != 0) {
                        if(st == 0) ctx->context1->VSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        else ctx->context1->PSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                        std::memcpy(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT));
                    }
                }
                else if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty()) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        else c->PSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t tex = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)];
                if(tex != SHADER_NO_REGISTER && !so.srvs.empty()) {
                    const UINT n = static_cast<UINT>(so.srvs.size());
                    if(std::memcmp(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(tex, n, so.srvs.data());
                        else c->PSSetShaderResources(tex, n, so.srvs.data());
                        std::memcpy(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(tex) + n);
                    }
                }
                const uint8_t smp = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLER)];
                if(smp != SHADER_NO_REGISTER && !so.samplerStates.empty()) {
                    const UINT n = static_cast<UINT>(so.samplerStates.size());
                    if(std::memcmp(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*)) != 0) {
                        if(st == 0) c->VSSetSamplers(smp, n, so.samplerStates.data());
                        else c->PSSetSamplers(smp, n, so.samplerStates.data());
                        std::memcpy(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*));
                    }
                }
                // 저장 리소스(그래픽스 단계는 읽기만 — 파이프라인이 거름): 텍스처와 같은 SRV 칸(t). 동적 저장 버퍼는 고른 칸의 뷰
                ID3D11ShaderResourceView* dynSrvs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
                const size_t nu = so.dynamicUniformBuffers.size();
                for(size_t i = 0; i < so.dynamicStorageBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicStorageBuffers[i].get());
                    if(!b->elementView(w.indices[nu + i], false, &dynSrvs[i], nullptr)) return;
                }
                const struct { uint8_t reg; UINT n; ID3D11ShaderResourceView* const* views; } storageSrvs[] = {
                    { reg[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)], UINT(so.storageSrvs.size()), so.storageSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)], UINT(so.dynamicStorageBuffers.size()), dynSrvs },
                    { reg[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)], UINT(so.storageTextureSrvs.size()), so.storageTextureSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)], UINT(so.inputSrvs.size()), so.inputSrvs.data() },
                };
                for(const auto& v : storageSrvs) {
                    if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                    if(std::memcmp(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(v.reg, v.n, v.views);
                        else c->PSSetShaderResources(v.reg, v.n, v.views);
                        std::memcpy(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(v.reg) + v.n);
                    }
                }
            }
        }

        // ---- push: b0. 바뀌었으면 그림자를 통째로 올리고, 두 단계에 묶음 ----
        if(po->pushSize && ctx->cbOffsetting) {   // 11.1: 링 끝에 256 바이트 칸으로 이어 쓰고 그 오프셋으로. 꽉 차면 DISCARD 로 처음부터
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                const bool full = ctx->pushTail + 256 > PUSH_RING_SIZE;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                if(full) ctx->pushTail = 0;
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += 256;
                ctx->pushDirty = false;
            }
            const UINT first = ctx->pushOffset / 16, num = 16;   // 상수 수는 16 의 배수여야 함(128 바이트 = 8 개라 16 으로)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer && bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] == first) continue;
                if(st == 0) ctx->context1->VSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                else ctx->context1->PSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
                bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] = first;
            }
        }
        else if(po->pushSize) {   // 11.0: 128 바이트 CB 를 Map(WRITE_DISCARD)
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushDirty = false;
            }
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer) continue;
                if(st == 0) c->VSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                else c->PSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
            }
        }

        // ---- 버퍼: 같은 버퍼면 생략(갱신 가능 메시도 WRITE_DISCARD 라 객체는 그대로) ----
        if(m) {
            const UINT stride = m->vertexStride, offset = 0;
            if(m->buffer != p->boundVertex) {
                c->IASetVertexBuffers(0, 1, &m->buffer, &stride, &offset);
                p->boundVertex = m->buffer;
            }
            if(indexed && m->buffer != p->boundIndex) {
                c->IASetIndexBuffer(m->buffer, m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, m->indexOffset);
                p->boundIndex = m->buffer;
            }
        }
        if(inst && inst->buffer != p->boundInstance) {
            const UINT stride = inst->vertexStride, offset = 0;
            c->IASetVertexBuffers(1, 1, &inst->buffer, &stride, &offset);
            p->boundInstance = inst->buffer;
        }
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) c->DrawIndexedInstanced(count, instanceCount, first, 0, firstInstance);
        else c->DrawInstanced(count, instanceCount, first, firstInstance);
    }

    // 간접 그리기(spec-34 IBa): draw 와 같은 기록 + Draw(Indexed)InstancedIndirect. D3D11 은 한 번에 하나라 drawCount 가 넓어지면(IBb) 하나씩 부름.
    void RenderPass::drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, uint32_t drawCount, uint32_t stride, const Mesh* instances) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).uintArg("drawCount", drawCount).uintArg("stride", stride);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::drawIndirect outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirect without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: D3D 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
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
        const uint64_t argBytes = uint64_t(a->elementStride) * a->elementCount;
        if(offset % 4 || stride % 4 || stride < argSize || offset > argBytes || argBytes - offset < uint64_t(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirect: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", argBytes,
                "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를, 단계마다 그 단계 셰이더의 레지스터로 ----
        // 먼저 모든 세트를 검사하고 동적 UBO 를 올린 뒤에 묶습니다. 11.1 링이 꽉 차 DISCARD 하면 같은 버퍼의 칸 자리가 모두 바뀌므로,
        // 앞 세트에서 같은 버퍼의 다른 칸 오프셋을 미리 정해 묶으면 낡은 자리를 가리키게 되기 때문입니다.
        ID3D11DeviceContext* c = ctx->context;
        BindCache& bc = ctx->bound;
        const uint64_t drawSerial = ++ctx->drawSerial;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프)는 알리고 건너뜀. 런타임이 조용히 SRV 를 null 로 바꾸기 전에 봅니다(세트가 바뀔 때만)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 묶는 것(RTV·DSV)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->dsv && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->rtvs[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
            // 동적 UBO(11.1): 고른 칸이 링에 없으면(update 뒤·첫 DISCARD 전) 끝에 NO_OVERWRITE 로 이어 씀.
            // 꽉 차면 DISCARD 로 새 메모리에 그림자 전체를 앞쪽에 두고 처음부터(GPU 가 읽는 옛 메모리는 드라이버가 남김)
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                    const uint32_t index = w.indices[i];
                    if(b->ringOffsets[index] != UINT32_MAX) continue;
                    const bool full = b->ringTail + b->elementStride > b->ringSize;
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT hr = c->Map(b->buffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                    if(FAILED(hr)) {
                        LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                        return;
                    }
                    if(full) {
                        const uint32_t base = b->elementStride * b->elementCount;
                        std::memcpy(mapped.pData, b->shadow.data(), base);
                        for(uint32_t k = 0; k < b->elementCount; ++k) b->ringOffsets[k] = b->elementStride * k;
                        b->ringTail = base;
                    }
                    else {
                        std::memcpy(static_cast<uint8_t*>(mapped.pData) + b->ringTail, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                        b->ringOffsets[index] = b->ringTail;
                        b->ringTail += b->elementStride;
                    }
                    c->Unmap(b->buffer, 0);
                }
                continue;
            }
            // 동적 UBO(11.0): 단일 CB 에 고른 칸을 옮김(이미 그 칸이 들어 있으면 생략). 한 그리기에서 같은 버퍼에 다른 칸은 불가
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t index = w.indices[i];
                if(b->drawSerial == drawSerial && b->drawIndex != index) {
                    YR_DEBUG_ALERT("one draw binds the same dynamic UBO with two indices (", b->drawIndex, "and", index, "); D3D11 11.0 holds one");
                    return;
                }
                b->drawSerial = drawSerial;
                b->drawIndex = index;
                if(b->loadedIndex == index) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                c->Unmap(b->buffer, 0);
                b->loadedIndex = index;
            }
        }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // 11.1: 동적 UBO 마다 고른 칸의 링 자리(시작 상수)와 칸 크기(상수 수, 칸 정렬 256 이라 16 의 배수)
            UINT dynFirst[RenderPassObject::MAX_DYNAMIC_INDICES]{}, dynNum[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                    dynFirst[i] = b->ringOffsets[w.indices[i]] / 16;
                    dynNum[i] = b->elementStride / 16;
                }
            }
            // 단계마다 레지스터 범위로(같은 것이 이미 묶여 있으면 생략)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                const uint8_t* reg = po->registers[st][s];
                const uint8_t ubo = reg[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)];
                if(ubo != SHADER_NO_REGISTER && !so.cbs.empty()) {
                    const UINT n = static_cast<UINT>(so.cbs.size());
                    if(std::memcmp(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(ubo, n, so.cbs.data());
                        else c->PSSetConstantBuffers(ubo, n, so.cbs.data());
                        std::memcpy(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t dyn = reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
                if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty() && ctx->cbOffsetting) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0
                        || std::memcmp(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT)) != 0) {
                        if(st == 0) ctx->context1->VSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        else ctx->context1->PSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                        std::memcpy(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT));
                    }
                }
                else if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty()) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        else c->PSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t tex = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)];
                if(tex != SHADER_NO_REGISTER && !so.srvs.empty()) {
                    const UINT n = static_cast<UINT>(so.srvs.size());
                    if(std::memcmp(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(tex, n, so.srvs.data());
                        else c->PSSetShaderResources(tex, n, so.srvs.data());
                        std::memcpy(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(tex) + n);
                    }
                }
                const uint8_t smp = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLER)];
                if(smp != SHADER_NO_REGISTER && !so.samplerStates.empty()) {
                    const UINT n = static_cast<UINT>(so.samplerStates.size());
                    if(std::memcmp(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*)) != 0) {
                        if(st == 0) c->VSSetSamplers(smp, n, so.samplerStates.data());
                        else c->PSSetSamplers(smp, n, so.samplerStates.data());
                        std::memcpy(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*));
                    }
                }
                // 저장 리소스(그래픽스 단계는 읽기만 — 파이프라인이 거름): 텍스처와 같은 SRV 칸(t). 동적 저장 버퍼는 고른 칸의 뷰
                ID3D11ShaderResourceView* dynSrvs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
                const size_t nu = so.dynamicUniformBuffers.size();
                for(size_t i = 0; i < so.dynamicStorageBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicStorageBuffers[i].get());
                    if(!b->elementView(w.indices[nu + i], false, &dynSrvs[i], nullptr)) return;
                }
                const struct { uint8_t reg; UINT n; ID3D11ShaderResourceView* const* views; } storageSrvs[] = {
                    { reg[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)], UINT(so.storageSrvs.size()), so.storageSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)], UINT(so.dynamicStorageBuffers.size()), dynSrvs },
                    { reg[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)], UINT(so.storageTextureSrvs.size()), so.storageTextureSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)], UINT(so.inputSrvs.size()), so.inputSrvs.data() },
                };
                for(const auto& v : storageSrvs) {
                    if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                    if(std::memcmp(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(v.reg, v.n, v.views);
                        else c->PSSetShaderResources(v.reg, v.n, v.views);
                        std::memcpy(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(v.reg) + v.n);
                    }
                }
            }
        }

        // ---- push: b0. 바뀌었으면 그림자를 통째로 올리고, 두 단계에 묶음 ----
        if(po->pushSize && ctx->cbOffsetting) {   // 11.1: 링 끝에 256 바이트 칸으로 이어 쓰고 그 오프셋으로. 꽉 차면 DISCARD 로 처음부터
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                const bool full = ctx->pushTail + 256 > PUSH_RING_SIZE;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                if(full) ctx->pushTail = 0;
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += 256;
                ctx->pushDirty = false;
            }
            const UINT first = ctx->pushOffset / 16, num = 16;   // 상수 수는 16 의 배수여야 함(128 바이트 = 8 개라 16 으로)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer && bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] == first) continue;
                if(st == 0) ctx->context1->VSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                else ctx->context1->PSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
                bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] = first;
            }
        }
        else if(po->pushSize) {   // 11.0: 128 바이트 CB 를 Map(WRITE_DISCARD)
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushDirty = false;
            }
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer) continue;
                if(st == 0) c->VSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                else c->PSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
            }
        }

        // ---- 버퍼: 같은 버퍼면 생략(갱신 가능 메시도 WRITE_DISCARD 라 객체는 그대로) ----
        if(m) {
            const UINT stride = m->vertexStride, offset = 0;
            if(m->buffer != p->boundVertex) {
                c->IASetVertexBuffers(0, 1, &m->buffer, &stride, &offset);
                p->boundVertex = m->buffer;
            }
            if(indexed && m->buffer != p->boundIndex) {
                c->IASetIndexBuffer(m->buffer, m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, m->indexOffset);
                p->boundIndex = m->buffer;
            }
        }
        if(inst && inst->buffer != p->boundInstance) {
            const UINT stride = inst->vertexStride, offset = 0;
            c->IASetVertexBuffers(1, 1, &inst->buffer, &stride, &offset);
            p->boundInstance = inst->buffer;
        }
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); if(!cap.drawn()) return;)
        // 다중이 없어 하나씩(결과 같음)
        for(uint32_t i = 0; i < drawCount; ++i) {
            const UINT at = UINT(offset + uint64_t(stride) * i);
            if(indexed) c->DrawIndexedInstancedIndirect(a->buffer, at);
            else c->DrawInstancedIndirect(a->buffer, at);
        }
    }

    // 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같은 기록. D3D11 은 개수 버퍼가 없어 maxDrawCount 개를 하나씩 부릅니다.
    void RenderPass::drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                                       uint32_t maxDrawCount, uint32_t stride, const Mesh* instances) {
        const uint32_t drawCount = maxDrawCount;
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT_COUNT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).resourceArg("count", count).uintArg("countOffset", countOffset).uintArg("maxDrawCount", maxDrawCount).uintArg("stride", stride);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: D3D 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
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
        const uint64_t argBytes = uint64_t(a->elementStride) * a->elementCount;
        if(offset % 4 || stride % 4 || stride < argSize || offset > argBytes || argBytes - offset < uint64_t(stride) * (drawCount - 1) + argSize) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: args range", offset, "+", drawCount, "x", stride, "does not fit the buffer of", argBytes,
                "bytes (or not 4-byte aligned)");
            return;
        }
        BufferObject* cb = liveBuffer(count.get());
        if(!cb) return;
        if(!cb->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count is not an indirect storage buffer"); return; }
        const uint64_t countBytes = uint64_t(cb->elementStride) * cb->elementCount;
        if(countOffset % 4 || countOffset > countBytes || countBytes - countOffset < 4) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count offset", countOffset, "does not fit the buffer of", countBytes, "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를, 단계마다 그 단계 셰이더의 레지스터로 ----
        // 먼저 모든 세트를 검사하고 동적 UBO 를 올린 뒤에 묶습니다. 11.1 링이 꽉 차 DISCARD 하면 같은 버퍼의 칸 자리가 모두 바뀌므로,
        // 앞 세트에서 같은 버퍼의 다른 칸 오프셋을 미리 정해 묶으면 낡은 자리를 가리키게 되기 때문입니다.
        ID3D11DeviceContext* c = ctx->context;
        BindCache& bc = ctx->bound;
        const uint64_t drawSerial = ++ctx->drawSerial;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프)는 알리고 건너뜀. 런타임이 조용히 SRV 를 null 로 바꾸기 전에 봅니다(세트가 바뀔 때만)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 묶는 것(RTV·DSV)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->dsv && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->rtvs[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
            // 동적 UBO(11.1): 고른 칸이 링에 없으면(update 뒤·첫 DISCARD 전) 끝에 NO_OVERWRITE 로 이어 씀.
            // 꽉 차면 DISCARD 로 새 메모리에 그림자 전체를 앞쪽에 두고 처음부터(GPU 가 읽는 옛 메모리는 드라이버가 남김)
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                    const uint32_t index = w.indices[i];
                    if(b->ringOffsets[index] != UINT32_MAX) continue;
                    const bool full = b->ringTail + b->elementStride > b->ringSize;
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT hr = c->Map(b->buffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                    if(FAILED(hr)) {
                        LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                        return;
                    }
                    if(full) {
                        const uint32_t base = b->elementStride * b->elementCount;
                        std::memcpy(mapped.pData, b->shadow.data(), base);
                        for(uint32_t k = 0; k < b->elementCount; ++k) b->ringOffsets[k] = b->elementStride * k;
                        b->ringTail = base;
                    }
                    else {
                        std::memcpy(static_cast<uint8_t*>(mapped.pData) + b->ringTail, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                        b->ringOffsets[index] = b->ringTail;
                        b->ringTail += b->elementStride;
                    }
                    c->Unmap(b->buffer, 0);
                }
                continue;
            }
            // 동적 UBO(11.0): 단일 CB 에 고른 칸을 옮김(이미 그 칸이 들어 있으면 생략). 한 그리기에서 같은 버퍼에 다른 칸은 불가
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t index = w.indices[i];
                if(b->drawSerial == drawSerial && b->drawIndex != index) {
                    YR_DEBUG_ALERT("one draw binds the same dynamic UBO with two indices (", b->drawIndex, "and", index, "); D3D11 11.0 holds one");
                    return;
                }
                b->drawSerial = drawSerial;
                b->drawIndex = index;
                if(b->loadedIndex == index) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                c->Unmap(b->buffer, 0);
                b->loadedIndex = index;
            }
        }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // 11.1: 동적 UBO 마다 고른 칸의 링 자리(시작 상수)와 칸 크기(상수 수, 칸 정렬 256 이라 16 의 배수)
            UINT dynFirst[RenderPassObject::MAX_DYNAMIC_INDICES]{}, dynNum[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                    dynFirst[i] = b->ringOffsets[w.indices[i]] / 16;
                    dynNum[i] = b->elementStride / 16;
                }
            }
            // 단계마다 레지스터 범위로(같은 것이 이미 묶여 있으면 생략)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                const uint8_t* reg = po->registers[st][s];
                const uint8_t ubo = reg[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)];
                if(ubo != SHADER_NO_REGISTER && !so.cbs.empty()) {
                    const UINT n = static_cast<UINT>(so.cbs.size());
                    if(std::memcmp(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(ubo, n, so.cbs.data());
                        else c->PSSetConstantBuffers(ubo, n, so.cbs.data());
                        std::memcpy(bc.cbs[st] + ubo, so.cbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t dyn = reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
                if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty() && ctx->cbOffsetting) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0
                        || std::memcmp(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT)) != 0) {
                        if(st == 0) ctx->context1->VSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        else ctx->context1->PSSetConstantBuffers1(dyn, n, so.dynamicCbs.data(), dynFirst, dynNum);
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                        std::memcpy(bc.cbFirst[st] + dyn, dynFirst, n * sizeof(UINT));
                    }
                }
                else if(dyn != SHADER_NO_REGISTER && !so.dynamicCbs.empty()) {
                    const UINT n = static_cast<UINT>(so.dynamicCbs.size());
                    if(std::memcmp(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*)) != 0) {
                        if(st == 0) c->VSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        else c->PSSetConstantBuffers(dyn, n, so.dynamicCbs.data());
                        std::memcpy(bc.cbs[st] + dyn, so.dynamicCbs.data(), n * sizeof(ID3D11Buffer*));
                    }
                }
                const uint8_t tex = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)];
                if(tex != SHADER_NO_REGISTER && !so.srvs.empty()) {
                    const UINT n = static_cast<UINT>(so.srvs.size());
                    if(std::memcmp(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(tex, n, so.srvs.data());
                        else c->PSSetShaderResources(tex, n, so.srvs.data());
                        std::memcpy(bc.srvs[st] + tex, so.srvs.data(), n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(tex) + n);
                    }
                }
                const uint8_t smp = reg[static_cast<uint32_t>(ShaderResourceType::SAMPLER)];
                if(smp != SHADER_NO_REGISTER && !so.samplerStates.empty()) {
                    const UINT n = static_cast<UINT>(so.samplerStates.size());
                    if(std::memcmp(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*)) != 0) {
                        if(st == 0) c->VSSetSamplers(smp, n, so.samplerStates.data());
                        else c->PSSetSamplers(smp, n, so.samplerStates.data());
                        std::memcpy(bc.samplers[st] + smp, so.samplerStates.data(), n * sizeof(ID3D11SamplerState*));
                    }
                }
                // 저장 리소스(그래픽스 단계는 읽기만 — 파이프라인이 거름): 텍스처와 같은 SRV 칸(t). 동적 저장 버퍼는 고른 칸의 뷰
                ID3D11ShaderResourceView* dynSrvs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
                const size_t nu = so.dynamicUniformBuffers.size();
                for(size_t i = 0; i < so.dynamicStorageBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicStorageBuffers[i].get());
                    if(!b->elementView(w.indices[nu + i], false, &dynSrvs[i], nullptr)) return;
                }
                const struct { uint8_t reg; UINT n; ID3D11ShaderResourceView* const* views; } storageSrvs[] = {
                    { reg[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)], UINT(so.storageSrvs.size()), so.storageSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)], UINT(so.dynamicStorageBuffers.size()), dynSrvs },
                    { reg[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)], UINT(so.storageTextureSrvs.size()), so.storageTextureSrvs.data() },
                    { reg[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)], UINT(so.inputSrvs.size()), so.inputSrvs.data() },
                };
                for(const auto& v : storageSrvs) {
                    if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                    if(std::memcmp(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*)) != 0) {
                        if(st == 0) c->VSSetShaderResources(v.reg, v.n, v.views);
                        else c->PSSetShaderResources(v.reg, v.n, v.views);
                        std::memcpy(bc.srvs[st] + v.reg, v.views, v.n * sizeof(ID3D11ShaderResourceView*));
                        bc.srvEnd[st] = yr::max(bc.srvEnd[st], uint32_t(v.reg) + v.n);
                    }
                }
            }
        }

        // ---- push: b0. 바뀌었으면 그림자를 통째로 올리고, 두 단계에 묶음 ----
        if(po->pushSize && ctx->cbOffsetting) {   // 11.1: 링 끝에 256 바이트 칸으로 이어 쓰고 그 오프셋으로. 꽉 차면 DISCARD 로 처음부터
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                const bool full = ctx->pushTail + 256 > PUSH_RING_SIZE;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                if(full) ctx->pushTail = 0;
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += 256;
                ctx->pushDirty = false;
            }
            const UINT first = ctx->pushOffset / 16, num = 16;   // 상수 수는 16 의 배수여야 함(128 바이트 = 8 개라 16 으로)
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer && bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] == first) continue;
                if(st == 0) ctx->context1->VSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                else ctx->context1->PSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
                bc.cbFirst[st][SHADER_D3D11_PUSH_REGISTER] = first;
            }
        }
        else if(po->pushSize) {   // 11.0: 128 바이트 CB 를 Map(WRITE_DISCARD)
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                ctx->pushDirty = false;
            }
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                if(bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] == ctx->pushBuffer) continue;
                if(st == 0) c->VSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                else c->PSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
                bc.cbs[st][SHADER_D3D11_PUSH_REGISTER] = ctx->pushBuffer;
            }
        }

        // ---- 버퍼: 같은 버퍼면 생략(갱신 가능 메시도 WRITE_DISCARD 라 객체는 그대로) ----
        if(m) {
            const UINT stride = m->vertexStride, offset = 0;
            if(m->buffer != p->boundVertex) {
                c->IASetVertexBuffers(0, 1, &m->buffer, &stride, &offset);
                p->boundVertex = m->buffer;
            }
            if(indexed && m->buffer != p->boundIndex) {
                c->IASetIndexBuffer(m->buffer, m->indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, m->indexOffset);
                p->boundIndex = m->buffer;
            }
        }
        if(inst && inst->buffer != p->boundInstance) {
            const UINT stride = inst->vertexStride, offset = 0;
            c->IASetVertexBuffers(1, 1, &inst->buffer, &stride, &offset);
            p->boundInstance = inst->buffer;
        }
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); cap.indirect(count, countOffset, 4); if(!cap.drawn()) return;)
        // 개수 버퍼가 없어 count 를 보지 않고 늘 maxDrawCount 개를 하나씩(안 쓴 칸 0 은 쓰는 쪽 규약, spec-34 축 3)
        for(uint32_t i = 0; i < drawCount; ++i) {
            const UINT at = UINT(offset + uint64_t(stride) * i);
            if(indexed) c->DrawIndexedInstancedIndirect(a->buffer, at);
            else c->DrawInstancedIndirect(a->buffer, at);
        }
    }

#if YR_GPU_PROFILE
    // GPU 측정 구간(spec-29 GT ②a): 즉시 컨텍스트에 시각 질의
    void RenderPass::beginGpuScope(const char* name) {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->recording && ctx) rp->profile.begin(ctx->context, name);
    }
    void RenderPass::endGpuScope() {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->recording && ctx) rp->profile.end(ctx->context);
    }
#endif

    void RenderPass::record(const DrawItem& item) {
        auto p = static_cast<RenderPassObject*>(get());
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::record outside recording"); return; }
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
    // 복사·읽기 (spec-04n G8b)
    // =====================================================================
    //
    // 받는 쪽(CopyTarget)
    //   BUFFER : 텍셀 원본은 바인드 없는 DEFAULT 텍스처(원본과 같은 포맷 계열, 깊이는 TYPELESS), 버퍼 원본은 바인드 없는 DEFAULT 버퍼.
    //            D3D11 에는 텍스처 → 버퍼 복사가 없어, 셰이더에 묶지 않는 텍스처가 "선형 버퍼" 자리를 맡습니다(밖에서 보는 차이는 없음).
    //   TEXTURE: SRV 가 있는 DEFAULT 텍스처(깊이는 TYPELESS + R24_UNORM_X8·R32_FLOAT 보기).
    //   AUTO   : 깊이도 복사로 되므로 늘 BUFFER 입니다.
    // 깊이: D3D11 은 깊이 타깃에서 통째로만 복사합니다. 사각형이 타깃 전체면 한 번, 아니면 depthCopyScratch 로 통째 옮긴 뒤 사각형을
    //   옮깁니다(사용자 2026-11-07 — 변환 그리기 대신, 셰이더 없이 비트 정확). D24S8 의 깊이는 32비트 칸의 아래 24비트입니다.
    // 즉시 컨텍스트라 배리어·상태 추적이 없고 호출 순서가 곧 실행 순서입니다.
    // 읽기: 요청 때 원본 → STAGING 복사와 이벤트 쿼리를 바로 냅니다(기록 중인 노드 안이면 그 자리). 쿼리가 끝나면 펌프가 Map 해서
    //   행 간격을 풀고(D24 는 float 로) 콜백합니다.

    namespace {
        struct CopyTargetObject : D3D11Object {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            enum class Source : uint32_t { COLOR, DEPTH, TEXTURE, BUFFER };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;
            uint32_t width = 0, height = 0;
            uint32_t mip = 0;                                   // 저장 텍스처 원본의 밉(createCopyTarget, spec-04r G10b)
            uint64_t size = 0;                                  // 버퍼 원본의 바이트 수
            DXGI_FORMAT resourceFormat = DXGI_FORMAT_UNKNOWN;   // 텍셀 받는 쪽 리소스의 포맷(깊이는 TYPELESS)
            ID3D11Buffer* buffer{};                             // BUFFER + 버퍼 원본
            ID3D11Texture2D* image{};                           // BUFFER + 텍셀 원본
            Texture texture;                                    // TEXTURE

            ~CopyTargetObject() override { releaseGpu(); }
            void releaseGpu() override {
                release(image);
                release(buffer);
            }

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 만든 텍스처 객체를 *made 로 돌려줍니다(핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            HRESULT allocate(TextureObject** made) {
                if(source == Source::BUFFER) {
                    D3D11_BUFFER_DESC bd{};
                    bd.ByteWidth = static_cast<UINT>(size);
                    bd.Usage = D3D11_USAGE_DEFAULT;
                    return ctx->device->CreateBuffer(&bd, nullptr, &buffer);
                }
                const bool depth = source == Source::DEPTH;
                const bool d24 = format == TextureFormat::D24_UNORM_S8_UINT;
                resourceFormat = depth ? (d24 ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32_TYPELESS) : toDxgiFormat(format);
                D3D11_TEXTURE2D_DESC td{};
                td.Width = width;
                td.Height = height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = resourceFormat;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = kind == CopyTargetKind::TEXTURE ? D3D11_BIND_SHADER_RESOURCE : 0;
                if(kind == CopyTargetKind::BUFFER) return ctx->device->CreateTexture2D(&td, nullptr, &image);
                auto t = makeUnique<TextureObject>();
                t->width = width;
                t->height = height;
                t->engineFormat = format;
                HRESULT hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
                if(SUCCEEDED(hr)) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                    vd.Format = depth ? (d24 ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT) : resourceFormat;
                    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    vd.Texture2D.MipLevels = 1;
                    hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
                }
                if(SUCCEEDED(hr)) {
                    t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    if(!t->defaultSampler) hr = E_OUTOFMEMORY;
                }
                if(FAILED(hr)) return hr;   // t 의 소멸자가 놓음
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *made = t.release();
                return S_OK;
            }

            /// 텍셀 받는 쪽의 리소스(BUFFER 는 image, TEXTURE 는 그 텍스처).
            ID3D11Texture2D* imageResource() const {
                return kind == CopyTargetKind::TEXTURE ? static_cast<TextureObject*>(texture.get())->texture : image;
            }
        };

        /// 빈 핸들·옛 디바이스의 핸들이면 nullptr.
        CopyTargetObject* liveCopyTarget(detail::GfxObject* o) {
            auto c = static_cast<CopyTargetObject*>(o);
            return c && c->isCurrent() ? c : nullptr;
        }

        /// 복사 기록. 복사 노드·패스 노드의 일회성 복사·읽기가 함께 씁니다. 검사에 걸리면 알리고 false(기록 안 함).
        struct TransferRecording {
            /// 이미지 src(서브리소스 0, srcWidth × srcHeight)의 (x, y) 부터 w × h 를 dst 의 (0, 0) 으로 옮깁니다. depthTarget 이면 src 가
            /// 깊이 타깃이라 통째로만 옮길 수 있어, 사각형이 전체가 아니면 depthCopyScratch(scratchFormat, TYPELESS)를 거칩니다.
            /// 중간 텍스처를 만들지 못하면 알리고 false.
            /// 원본 서브리소스·z 조각은 subresource·z(저장 텍스처 원본의 (층, 밉)·3D 조각, spec-04r G10b — 그 밖은 0).
            static bool copyImage(ID3D11Resource* src, uint32_t srcWidth, uint32_t srcHeight, bool depthTarget, DXGI_FORMAT scratchFormat,
                uint32_t x, uint32_t y, uint32_t w, uint32_t h, ID3D11Resource* dst, UINT subresource = 0, uint32_t z = 0) {
                ID3D11DeviceContext* c = ctx->context;
                if(depthTarget) {
                    if(x == 0 && y == 0 && w == srcWidth && h == srcHeight) {
                        c->CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, nullptr);
                        return true;
                    }
                    D3D11_TEXTURE2D_DESC sd{};
                    if(ctx->depthCopyScratch) ctx->depthCopyScratch->GetDesc(&sd);
                    if(!ctx->depthCopyScratch || sd.Width != srcWidth || sd.Height != srcHeight || sd.Format != scratchFormat) {
                        release(ctx->depthCopyScratch);
                        D3D11_TEXTURE2D_DESC td{};
                        td.Width = srcWidth;
                        td.Height = srcHeight;
                        td.MipLevels = 1;
                        td.ArraySize = 1;
                        td.Format = scratchFormat;
                        td.SampleDesc.Count = 1;
                        td.Usage = D3D11_USAGE_DEFAULT;
                        const HRESULT hr = ctx->device->CreateTexture2D(&td, nullptr, &ctx->depthCopyScratch);
                        if(FAILED(hr)) {
                            LOGWITH("Failed to create the depth copy scratch texture:", static_cast<long>(hr));
                            return false;
                        }
                    }
                    c->CopySubresourceRegion(ctx->depthCopyScratch, 0, 0, 0, 0, src, 0, nullptr);
                    src = ctx->depthCopyScratch;
                }
                const D3D11_BOX box{ x, y, z, x + w, y + h, z + 1 };
                c->CopySubresourceRegion(dst, 0, 0, 0, 0, src, subresource, &box);
                return true;
            }

            /// 패스 색 타깃 i → 받는 쪽.
            static bool copyColor(RenderPassObject* rp, uint32_t i, CopyTargetObject* c, uint32_t x, uint32_t y) {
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
                return copyImage(t->texture, tw, th, false, DXGI_FORMAT_UNKNOWN, x, y, c->width, c->height, c->imageResource());
            }

            /// 패스 깊이 타깃 → 받는 쪽.
            static bool copyDepth(RenderPassObject* rp, CopyTargetObject* c, uint32_t x, uint32_t y) {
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
                return copyImage(t->texture, tw, th, true, c->resourceFormat, x, y, c->width, c->height, c->imageResource());
            }
        };

        // ---- 읽기 요청 하나(Graphics::readback 세 갈래가 함께 씀) ----
        struct ReadbackRequest {
            D3D11Context::ReadbackStaging staging;

            /// STAGING 리소스를 고르거나(텍스처는 포맷·크기가 같은 것, 버퍼는 bytes 이상 중 가장 작은 것) 만듭니다.
            HRESULT open(bool texture, DXGI_FORMAT format, uint32_t w, uint32_t h, uint64_t bytes) {
                Array<D3D11Context::ReadbackStaging>& pool = ctx->freeStaging;
                size_t best = pool.size();
                for(size_t i = 0; i < pool.size(); ++i) {
                    const D3D11Context::ReadbackStaging& s = pool[i];
                    if(s.texture != texture) continue;
                    if(texture ? (s.format == format && s.width == w && s.height == h)
                        : (s.bytes >= bytes && (best == pool.size() || s.bytes < pool[best].bytes))) {
                        best = i;
                        if(texture) break;
                    }
                }
                if(best < pool.size()) {
                    staging = pool[best];
                    pool.erase(pool.begin() + static_cast<ptrdiff_t>(best));
                    return S_OK;
                }
                staging.texture = texture;
                HRESULT hr;
                if(texture) {
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = w;
                    td.Height = h;
                    td.MipLevels = 1;
                    td.ArraySize = 1;
                    td.Format = format;
                    td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_STAGING;
                    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Texture2D* t{};
                    hr = ctx->device->CreateTexture2D(&td, nullptr, &t);
                    staging.resource = t;
                    staging.format = format;
                    staging.width = w;
                    staging.height = h;
                }
                else {
                    D3D11_BUFFER_DESC bd{};
                    bd.ByteWidth = static_cast<UINT>(yr::max<uint64_t>(bytes, 4));
                    bd.Usage = D3D11_USAGE_STAGING;
                    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ID3D11Buffer* b{};
                    hr = ctx->device->CreateBuffer(&bd, nullptr, &b);
                    staging.resource = b;
                    staging.bytes = bd.ByteWidth;
                }
                return hr;
            }

            /// 옮기기를 기록하지 못했을 때. 중간 리소스를 돌려놓고 실패 콜백을 예약합니다.
            ReadbackTicket cancel(ReadbackCallback callback, void* user, HRESULT hr) {
                ctx->freeStaging.pushBack(staging);
                detail::setGfxResult(toResult(hr), hr);
                return detail::failReadback(callback, user, toResult(hr));
            }

            /// 옮기는 복사 뒤에 이벤트 쿼리를 걸고 기다리는 읽기로 쌓아 표를 돌려줍니다. 실패하면 되돌리고 실패 콜백을 예약합니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, bool depth24, uint64_t skip = 0) {
                D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0 };
                ID3D11Query* query{};
                const HRESULT hr = ctx->device->CreateQuery(&qd, &query);
                if(FAILED(hr)) return cancel(callback, user, hr);
                ctx->context->End(query);
                ctx->context->Flush();   // 펌프가 DONOTFLUSH 로 묻으므로 여기서 GPU 로 보냄
                D3D11Context::PendingReadback p;
                p.ticket = detail::issueReadbackTicket();
                p.callback = callback;
                p.user = user;
                p.query = query;
                p.staging = staging;
                p.depth24 = depth24;
                p.skip = skip;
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
    // 노드 끝에서 STAGING 으로 옮기고 이벤트를 겁니다(읽기 요청과 같은 길). 사슬은 서브패스 사이를 끊지 않게 끝에서 한 번에 합니다.

    namespace {
        /// 자리를 잡고 받을 STAGING 리소스를 엽니다. 담을 것이 없으면(까닭만·상한) 0.
        uint32_t captureOpen(GpuCaptureToken at, const GpuCaptureContent& c, ReadbackRequest& q, bool texture, DXGI_FORMAT format, uint64_t bytes) {
            const uint32_t id = detail::gpuCaptureContentAdd(at, c);
            if(!id) return 0;
            const HRESULT hr = q.open(texture, format, c.width, c.height, bytes);
            if(SUCCEEDED(hr)) return id;
            ReadbackResult r;
            r.result = toResult(hr);
            detail::gpuCaptureArrived(r, reinterpret_cast<void*>(uintptr_t(id)));
            return 0;
        }

        /// 텍스처의 밉·층(3D 는 z 조각) 하나. 깊이도 그 서브리소스를 통째로 옮기므로 중간 텍스처가 필요 없습니다.
        void captureImage(GpuCaptureToken at, GpuCaptureContent c, const TextureObject* t, uint32_t mip, uint32_t layer) {
            const bool depth = isDepthFormat(t->engineFormat);
            c.mip = mip;
            c.layer = layer;
            c.width = yr::max(t->width >> mip, 1u);
            c.height = yr::max(t->height >> mip, 1u);
            c.format = detail::gpuCaptureFormatName(depth ? TextureFormat::D32_FLOAT : t->engineFormat);
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            if(!c.missing) {
                if(isCompressedFormat(t->engineFormat)) c.missing = "a compressed format";
                else if(t->stencilOnly) c.missing = "a stencil view";
                else if(t->volume) {
                    D3D11_TEXTURE3D_DESC td{};
                    t->volume->GetDesc(&td);
                    format = td.Format;
                }
                else {
                    D3D11_TEXTURE2D_DESC td{};
                    t->texture->GetDesc(&td);
                    format = td.Format;
                    if(td.SampleDesc.Count > 1) c.missing = "a multisampled image";
                }
            }
            if(!c.missing) c.size = uint64_t(c.width) * c.height * formatBytes(t->engineFormat);
            ReadbackRequest q;
            const uint32_t id = captureOpen(at, c, q, true, format, c.size);
            if(!id) return;
            if(t->volume) {
                const D3D11_BOX box{ 0, 0, layer, c.width, c.height, layer + 1 };
                ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, t->volume, mip, &box);
            }
            else ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, t->texture, mip + layer * t->mipLevels, nullptr);
            ReadbackResult meta;
            meta.width = c.width;
            meta.height = c.height;
            meta.rowBytes = c.width * formatBytes(t->engineFormat);
            meta.size = size_t(c.size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, t->engineFormat == TextureFormat::D24_UNORM_S8_UINT);
        }

        /// 버퍼의 from 부터 c.size 바이트. 처음부터 옮긴 뒤 건너뜁니다 — 작은 IMMUTABLE → STAGING 부분 복사에서 원본의 시작 자리를 무시하는
        /// 드라이버가 있음(Graphics::readback(StorageBuffer) 의 주석. WARP·DEFAULT 로의 복사는 맞음).
        void captureBuffer(GpuCaptureToken at, const GpuCaptureContent& c, const BufferObject* b, uint64_t from) {
            ReadbackRequest q;
            const uint32_t id = c.size || c.missing ? captureOpen(at, c, q, false, DXGI_FORMAT_UNKNOWN, from + c.size) : 0;
            if(!id) return;
            const D3D11_BOX box{ 0, 0, 0, UINT(from + c.size), 1, 1 };
            ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, b->buffer, 0, &box);
            ReadbackResult meta;
            meta.size = size_t(c.size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, false, from);
        }

        /// 노드가 쓴 고른 자원과 간접 인자(gpuCaptureTouched)를 뜨고 비웁니다. captureResource 의 gpuCaptureReadNow 이기도 합니다.
        void captureTouched() {
            Array<detail::GpuCaptureTouch> list;
            list.swap(detail::gpuCaptureTouched());
            if(!ctx || !ctx->device) return;
            for(const detail::GpuCaptureTouch& q : list) {
                GpuCaptureResource d;
                GpuCaptureContent c;
                c.resource = &d;
                if(q.texture) {
                    auto t = static_cast<const TextureObject*>(q.texture.get());
                    detail::gpuCaptureDescribe(q.texture, &d);
                    c.kind = GpuCaptureContentKind::TEXTURE;
                    if(!t->isCurrent()) c.missing = "the device was lost";
                    for(uint32_t m = 0; m < t->mipLevels; ++m) {
                        const uint32_t n = t->volume ? yr::max(t->depth >> m, 1u) : t->layers;
                        for(uint32_t l = 0; l < n; ++l) captureImage(q.at, c, t, m, l);
                    }
                    continue;
                }
                if(q.mesh) detail::gpuCaptureDescribe(q.mesh, &d);
                else detail::gpuCaptureDescribe(q.buffer, &d);
                auto b = static_cast<const BufferObject*>(q.mesh ? q.mesh.get() : q.buffer.get());
                if(!b->isCurrent()) c.missing = "the device was lost";
                if(q.mesh) {
                    c.kind = GpuCaptureContentKind::VERTICES;
                    c.size = uint64_t(b->vertexStride) * b->vertexCapacity;
                    captureBuffer(q.at, c, b, 0);
                    c.kind = GpuCaptureContentKind::INDICES;
                    c.format = b->indexSize == 2 ? "R16_UINT" : "R32_UINT";
                    c.offset = b->indexOffset;
                    c.size = uint64_t(b->indexSize) * b->indexCapacity;
                    captureBuffer(q.at, c, b, c.offset);
                }
                else {
                    c.kind = q.indirect ? GpuCaptureContentKind::INDIRECT : GpuCaptureContentKind::BUFFER;
                    c.offset = q.offset;
                    c.size = q.indirect ? q.size : uint64_t(b->elementStride) * b->elementCount;
                    captureBuffer(q.at, c, b, c.offset);
                }
            }
        }

        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]) {
            auto b = static_cast<const BufferObject*>(mesh.get());
            const uint32_t size[4] = { b->vertexCapacity, b->vertexStride, b->indexCapacity, b->indexSize };
            std::memcpy(out, size, sizeof(out));
        }

        /// 패스 노드의 끝(화면 포함). 사슬의 안쪽 패스는 부르지 않습니다.
        void capturePassContents(void* node, const RenderPassObject* rp) {
            const RenderPassCreationOptions& o = rp->options;
            for(uint32_t i = 0; i <= rp->colorCount; ++i) {
                const bool isDepth = i == rp->colorCount;
                if((isDepth ? o.depth.format : o.color[i].format) == TextureFormat::NONE && (isDepth || !rp->borrowedColor)) continue;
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
                const bool texture = static_cast<bool>(isDepth ? o.depth.texture : o.color[i].texture);   // 텍스처 타깃이면 그 (layer, mip)
                captureImage({ node, GPU_CAPTURE_NODE_LEVEL }, c, static_cast<const TextureObject*>(h.get()),
                    !texture ? 0 : isDepth ? o.depth.mip : o.color[i].mip, !texture ? 0 : isDepth ? o.depth.layer : o.color[i].layer);
            }
            captureTouched();
        }

        /// 사슬이 끝난 뒤: 남은 첨부와 서브패스들이 쓴 고른 자원.
        void captureChainContents(ChainObject* chain) {
            void* const node = chain->captureNode;
            chain->captureNode = nullptr;
            if(!node || chain->captureEpoch != detail::gpuCaptureEpoch()) return;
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
                captureImage({ node, GPU_CAPTURE_NODE_LEVEL }, c, static_cast<const TextureObject*>(h.get()), 0, 0);
            }
            captureTouched();
        }
    }
#endif

    // ---- 받는 쪽 만들기 ----

    CopyTarget Graphics::createColorCopyTarget(const RenderPass& pass, uint32_t colorIndex, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("color", colorIndex).uintArg("width", width).uintArg("height", height);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createDepthCopyTarget(const RenderPass& pass, CopyTargetKind kind, uint32_t width, uint32_t height) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("pass", pass).uintArg("width", width).uintArg("height", height);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 깊이도 복사로 됨(중간 텍스처를 거쳐도)
        c->format = format;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const Texture& texture, CopyTargetKind kind, uint32_t width, uint32_t height, uint32_t mip) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("texture", texture).uintArg("width", width).uintArg("height", height).uintArg("mip", mip);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        if(made) c->texture = Texture(made);
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    CopyTarget Graphics::createCopyTarget(const StorageBuffer& buffer, uint64_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.textArg("type", "copyTarget").resourceArg("buffer", buffer).uintArg("size", size);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        auto b = static_cast<const BufferObject*>(buffer.get());
        const uint64_t total = b ? uint64_t(b->elementStride) * b->elementCount : 0;
        if(!b || !b->isCurrent() || size % 4 || size > total) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::BUFFER;
        c->kind = CopyTargetKind::BUFFER;
        c->size = size ? size : total;
        TextureObject* made = nullptr;
        const HRESULT hr = c->allocate(&made);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        CopyTarget created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void CopyTarget::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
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

        ReadbackRequest q;
        const HRESULT hr = q.open(!buffer, c->resourceFormat, c->width, c->height, c->size);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        if(buffer) {
            const D3D11_BOX box{ 0, 0, 0, static_cast<UINT>(c->size), 1, 1 };
            ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, c->buffer, 0, &box);
        }
        else {
            ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, c->imageResource(), 0, nullptr);
        }
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, depth && c->format == TextureFormat::D24_UNORM_S8_UINT);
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
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(!t->storage || t->volume) {   // 3D 는 직접 원본이 아님(TransferPass::copy 의 z 조각으로, spec-04r G10b)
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

        D3D11_TEXTURE2D_DESC td{};
        t->texture->GetDesc(&td);
        ReadbackRequest q;
        const HRESULT hr = q.open(true, td.Format, width, height, 0);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        TransferRecording::copyImage(t->texture, t->width, t->height, false, DXGI_FORMAT_UNKNOWN, x, y, width, height, q.staging.resource);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", buffer).uintArg("offset", offset).uintArg("size", size);)
        if(!callback) return {};
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        auto b = static_cast<BufferObject*>(buffer.get());
        const uint64_t total = b ? uint64_t(b->elementStride) * b->elementCount : 0;
        if(!b || !b->isCurrent() || offset % 4 || size % 4 || offset >= total || size > total - offset) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(size == 0) size = total - offset;
        ReadbackResult meta;
        meta.size = static_cast<size_t>(size);

        // 작은 버퍼는 처음부터 옮긴 뒤 건너뜀 — 정점 용도의 작은 IMMUTABLE 버퍼를 STAGING 으로 부분 복사할 때 원본의 시작 자리를 무시하는
        // 드라이버가 있음(NVIDIA RTX 4070 SUPER, 2026-12-28: 64 바이트 이하는 틀리고 128 바이트부터 맞음. 4096 은 넉넉한 여유).
        const uint64_t skip = total <= 4096 ? offset : 0;
        ReadbackRequest q;
        const HRESULT hr = q.open(false, DXGI_FORMAT_UNKNOWN, 0, 0, skip + size);
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return detail::failReadback(callback, user, toResult(hr));
        }
        const D3D11_BOX box{ static_cast<UINT>(offset - skip), 0, 0, static_cast<UINT>(offset + size), 1, 1 };
        ctx->context->CopySubresourceRegion(q.staging.resource, 0, 0, 0, 0, b->buffer, 0, &box);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false, skip);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        // 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        // 쿼리가 실패(장치 제거)를 돌려주면 그 읽기는 DEVICE_LOST 입니다.
        Array<D3D11Context::PendingReadback> done;
        Array<D3D11Context::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            bool finished = v[i].lost;
            if(!finished && ctx->device) {
                const HRESULT hr = ctx->context->GetData(v[i].query, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(FAILED(hr)) {
                    v[i].lost = true;
                    if(isDeviceLost(hr)) detail::reportDeviceLost("readback", ctx->device->GetDeviceRemovedReason());
                }
                finished = hr != S_FALSE;
            }
            if(finished) {
                done.pushBack(v[i]);
                v.erase(v.begin() + static_cast<ptrdiff_t>(i));
            }
            else ++i;
        }
        Array<uint8_t> packed;
        for(D3D11Context::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            D3D11_MAPPED_SUBRESOURCE m{};
            bool mapped = false;
            if(p.lost) {
                res = ReadbackResult{};
                res.result = GfxResult::DEVICE_LOST;
            }
            else {
                const HRESULT hr = ctx->context->Map(p.staging.resource, 0, D3D11_MAP_READ, 0, &m);
                if(FAILED(hr)) {
                    res = ReadbackResult{};
                    res.result = toResult(hr);
                }
                else {
                    mapped = true;
                    const uint8_t* src = static_cast<const uint8_t*>(m.pData) + p.skip;
                    if(p.staging.texture && (m.RowPitch != res.rowBytes || p.depth24)) {   // 행 간격을 풀고, D24 는 float 로
                        packed.resize(res.size);
                        for(uint32_t y = 0; y < res.height; ++y) {
                            const uint8_t* row = src + size_t(y) * m.RowPitch;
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
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(mapped && ctx && ctx->device) ctx->context->Unmap(p.staging.resource, 0);
            release(p.query);
            if(p.staging.resource) {
                if(ctx && ctx->device && ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack(p.staging);   // 링: 넷까지
                else release(p.staging.resource);
            }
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
        ID3D11DeviceContext* c = ctx->context;
        const RenderPassCreationOptions& o = rp->options;
#if YR_GPU_PROFILE
        detail::GpuProfileNodeMark profileMark(c, GpuProfileKind::PASS, debugName());   // 이 함수 범위가 노드(spec-29 GT ②a)
        rp->profile.start(profileMark.id());
#endif

        // 1. 앞서 SRV 로 묶인 것을 풂(이 패스의 타깃이 입력에 남아 있으면 OM 에 묶을 때 런타임이 조용히 풀어 BindCache 가 어긋남)
        static ID3D11ShaderResourceView* const NULL_SRVS[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
        BindCache& bc = ctx->bound;
        if(bc.srvEnd[0]) c->VSSetShaderResources(0, bc.srvEnd[0], NULL_SRVS);
        if(bc.srvEnd[1]) c->PSSetShaderResources(0, bc.srvEnd[1], NULL_SRVS);
        for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
            yr::fill(bc.srvs[st], bc.srvs[st] + sizeof(bc.srvs[st]) / sizeof(bc.srvs[st][0]), nullptr);
            bc.srvEnd[st] = 0;
        }

        // 디바이스를 되살린 뒤(spec-62) 아직 그리지 않은 타깃을 이어 그리면(LOAD) 내용이 없으므로 지움 값으로 시작. 사슬의 첨부는 되살릴 때 지웠음
        uint32_t restart = 0;   // 비트 = 타깃 칸
        for(uint32_t t = 0; !rp->chain && t <= RenderPassObject::DEPTH_TARGET; ++t) {
            const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
            const Texture& face = isDepth ? (rp->msaaDepth ? rp->msaaDepth : rp->depth) : (rp->msaaColors[t] ? rp->msaaColors[t] : rp->colors[t]);
            auto ti = static_cast<TextureObject*>(face.get());
            if(!ti || ti->noContent.empty()) continue;
            const size_t at = !(isDepth ? o.depth.texture : o.color[t].texture) ? 0
                : size_t(isDepth ? o.depth.layer : o.color[t].layer) * ti->mipLevels + (isDepth ? o.depth.mip : o.color[t].mip);
            if(ti->noContent[at] && (isDepth ? o.depth.load : o.color[t].load) == LoadOp::LOAD) restart |= 1u << t;
            ti->noContent[at] = 0;
        }

        // 2. 타깃을 묶고 CLEAR 인 것을 지움(LOAD 는 할 일 없음, DONT_CARE 는 11.1 이면 DiscardView), 뷰포트·가위는 타깃 전체
        // 정수 색 타깃의 CLEAR 는 UAV 로 정수 그대로(spec-04r G10c), 묶기 전에
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(rp->clearUavs[i] && (o.color[i].load == LoadOp::CLEAR || ((restart >> i) & 1u))) c->ClearUnorderedAccessViewUint(rp->clearUavs[i], o.color[i].clearUint);
        }
        c->OMSetRenderTargets(rp->colorCount, rp->rtvs, rp->dsv);
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(!rp->rtvs[i]) continue;   // 사슬 서브패스가 쓰지 않는 칸
            if(rp->clearUavs[i]) continue;   // 위에서 지움
            if(o.color[i].load == LoadOp::CLEAR || ((restart >> i) & 1u)) c->ClearRenderTargetView(rp->rtvs[i], o.color[i].clear);
            else if(o.color[i].load == LoadOp::DONT_CARE && ctx->context1) ctx->context1->DiscardView(rp->rtvs[i]);
        }
        if(rp->dsv && (o.depth.load == LoadOp::CLEAR || ((restart >> RenderPassObject::DEPTH_TARGET) & 1u))) {
            const UINT flags = D3D11_CLEAR_DEPTH | (hasStencil(o.depth.format) ? D3D11_CLEAR_STENCIL : 0);
            c->ClearDepthStencilView(rp->dsv, flags, o.depth.clearDepth, static_cast<UINT8>(o.depth.clearStencil));
        }
        else if(rp->dsv && o.depth.load == LoadOp::DONT_CARE && ctx->context1) ctx->context1->DiscardView(rp->dsv);
        const D3D11_VIEWPORT vp{ 0.0f, 0.0f, float(o.width), float(o.height), 0.0f, 1.0f };
        c->RSSetViewports(1, &vp);
        const D3D11_RECT sc{ 0, 0, LONG(o.width), LONG(o.height) };
        c->RSSetScissorRects(1, &sc);

        // 3. 기록 콜백
#if YR_GPU_CAPTURE
        // 사슬 서브패스로 돌면 SubpassGraph 가 연 자리(닫기가 빈 채로 돌리는 서브패스는 없음)
        void* const captureNode = rp->chainRun ? ctx->captureSubpassNode : detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PASS, debugName(), false);
        detail::gpuCaptureTargets(captureNode, pass, o, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        rp->beginRecording();
        if(recorder) recorder->record(pass);
        rp->endRecording();

        // 4. MSAA(표본 수 > 1)면 결과로 resolve: 평균 색(STORE 인 것)은 ResolveSubresource, 색 SAMPLE_ZERO·깊이 결과는 셰이더 resolve
        //    (spec-04q G9b — 본체를 t0 의 Texture2DMS 로 읽고 결과에 전체 화면 삼각형 하나, 깊이는 SV_Depth). 그다음 버릴 것을 11.1 이면
        //    DiscardView(StoreOp::DISCARD, keepSamples 없는 MSAA 본체). 타깃을 풂(다음 노드가 SRV 로 읽을 수 있게)
        c->OMSetRenderTargets(0, nullptr, nullptr);
        bool shaderResolve = false;
        for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) shaderResolve = shaderResolve || rp->shaderKind[t] != RenderPassObject::NO_SHADER_RESOLVE;
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(!rp->msaaColors[i] || o.color[i].store != StoreOp::STORE || rp->shaderKind[i] != RenderPassObject::NO_SHADER_RESOLVE) continue;
            c->ResolveSubresource(static_cast<TextureObject*>(rp->colors[i].get())->texture, 0,
                static_cast<TextureObject*>(rp->msaaColors[i].get())->texture, 0, toDxgiFormat(o.color[i].format));
        }
        if(shaderResolve) {
            // 파이프라인 상태를 직접 바꾸므로 다음 패스의 beginRecording 이 파이프라인을 다시 묶습니다(패스마다 비움). SRV 칸 0 은 풀고 기억도 비움
            const ResolveKit& kit = ctx->resolve;
            c->IASetInputLayout(nullptr);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(kit.vs, nullptr, 0);
            c->RSSetState(kit.raster);
            c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
            for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
                const uint32_t kind = rp->shaderKind[t];
                if(kind == RenderPassObject::NO_SHADER_RESOLVE) continue;
                const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
                if(isDepth) c->OMSetRenderTargets(0, nullptr, rp->resultDsv);
                else c->OMSetRenderTargets(1, &rp->resultRtvs[t], nullptr);
                c->OMSetDepthStencilState(isDepth ? kit.depthWrite : kit.depthOff, 0);
                c->PSSetShader(kit.ps[kind], nullptr, 0);
                c->PSSetShaderResources(0, 1, &rp->bodySrvs[t]);
                c->Draw(3, 0);
                c->PSSetShaderResources(0, 1, NULL_SRVS);
                c->OMSetRenderTargets(0, nullptr, nullptr);
            }
            bc.srvs[1][0] = nullptr;
        }
        // 스텐실 읽기(spec-38 GB④): 스텐실 면 보기(G) → R8_UINT 사본의 같은 (층, 밉)에 전체 화면 삼각형 하나(셰이더 resolve 와 같은 꼴 —
        // 뷰포트는 열 때의 타깃 전체). 깊이를 버리기(DiscardView) 전에. 사본은 사용자 텍스처라 기록 중 세트가 SRV 로 묶었을 수 있어
        // (다른 층·밉을 읽는 등) 묶인 SRV 를 먼저 풂(1 과 같은 까닭 — RTV 로 묶을 때 런타임이 조용히 풀면 BindCache 가 어긋남)
        if(rp->stencilSrv) {
            if(bc.srvEnd[0]) c->VSSetShaderResources(0, bc.srvEnd[0], NULL_SRVS);
            if(bc.srvEnd[1]) c->PSSetShaderResources(0, bc.srvEnd[1], NULL_SRVS);
            for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
                yr::fill(bc.srvs[st], bc.srvs[st] + sizeof(bc.srvs[st]) / sizeof(bc.srvs[st][0]), nullptr);
                bc.srvEnd[st] = 0;
            }
            const ResolveKit& kit = ctx->resolve;
            c->IASetInputLayout(nullptr);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(kit.vs, nullptr, 0);
            c->RSSetState(kit.raster);
            c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
            c->OMSetDepthStencilState(kit.depthOff, 0);
            c->OMSetRenderTargets(1, &rp->stencilRtv, nullptr);
            c->PSSetShader(kit.stencilCopy, nullptr, 0);
            c->PSSetShaderResources(0, 1, &rp->stencilSrv);
            c->Draw(3, 0);
            c->PSSetShaderResources(0, 1, NULL_SRVS);
            c->OMSetRenderTargets(0, nullptr, nullptr);
        }
        if(ctx->context1) {
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                if(rp->rtvs[i] && (rp->msaaColors[i] ? !o.color[i].keepSamples : o.color[i].store == StoreOp::DISCARD)) ctx->context1->DiscardView(rp->rtvs[i]);
            }
            if(rp->dsv && (rp->msaaDepth ? !o.depth.keepSamples : o.depth.store == StoreOp::DISCARD)) ctx->context1->DiscardView(rp->dsv);
        }

        // 5. 일회성 복사(copyColorAfter·copyDepthAfter): 복사 노드와 같은 기록. 이 실행이 소비합니다
        if(!copyRequests.empty()) {
            Array<detail::PassCopyRequest> copies;
            copies.swap(copyRequests);
            for(const detail::PassCopyRequest& q : copies) {
                CopyTargetObject* t = liveCopyTarget(q.target.get());
                const bool isDepth = q.colorIndex == detail::PassCopyRequest::DEPTH;
                YR_CAPTURE(detail::GpuCaptureCommand cap(captureNode, isDepth ? GpuCaptureOp::COPY_DEPTH : GpuCaptureOp::COPY_COLOR);
                           cap.resourceArg("pass", pass); if(!isDepth) cap.uintArg("color", q.colorIndex);
                           cap.resourceArg("target", q.target).uintArg("x", q.x).uintArg("y", q.y);)
                [[maybe_unused]] const bool copied = isDepth ? TransferRecording::copyDepth(rp, t, q.x, q.y)
                                                             : TransferRecording::copyColor(rp, q.colorIndex, t, q.x, q.y);
                YR_CAPTURE(if(copied) cap.sent();)
            }
        }
        YR_CAPTURE(if(!rp->chainRun && detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   if(!rp->chainRun) detail::gpuCaptureNodeClose(captureNode);)
        drainDebugMessages();
    }

    // =====================================================================
    // 컴퓨트 패스·노드 (spec-04j G5e)
    // =====================================================================
    //
    // 즉시형이라 원시 함수가 그대로 CS 단계 호출입니다(Vulkan 처럼 정해 둔 세트를 디스패치 직전에 묶음). 디스패치 사이·노드 사이의
    // 메모리 위험은 런타임이 맞추므로 memoryBarrier 는 할 일이 없습니다. 런타임이 하지 않는 것은 묶음 충돌 정리뿐입니다 — 한 리소스를
    // 입력(SRV)과 출력(UAV)에 함께 묶을 수 없어, 겹치면 런타임이 조용히 입력 쪽을 null 로 바꿉니다(디버그 레이어는 경고). 그래서
    //   노드 시작: 정점·조각 단계에 SRV 로 묶인 것을 풂(이 노드가 UAV 로 묶을 리소스가 남아 있으면 BindCache 가 실제와 어긋남 — 패스 열기와 같음).
    //   디스패치마다: CS 의 UAV 를 먼저 풀고 SRV, 이어서 UAV 를 묶음(앞 디스패치가 쓴 것을 이번에 SRV 로 읽을 수 있게).
    //   노드 끝: CS 의 UAV·SRV 를 풂(다음 노드가 쓴 것을 SRV 로 읽을 수 있게). spec-04j §4-4 의 "UAV 묶음을 풀어 SRV 로" 자리입니다.
    // CS 묶음은 기억하지 않고 디스패치마다 다시 묶습니다(BindCache 는 정점·조각만).

    namespace {
        /// 컴퓨트 노드의 기록 상태(노드가 record 를 부르는 동안만, execute 의 지역 변수). ComputePass 의 state 가 이것을 가리킵니다.
        struct ComputeData {
            bool recording = false;
            const ComputePipelineObject* pipeline = nullptr;
            RenderPassObject::WantedSet wanted[SHADER_SET_COUNT];   // 패스와 같은 규칙(정해 두고 디스패치 직전에 묶음)
            uint32_t srvEnd = 0;   // CS 에 묶은 SRV 칸의 끝(노드 끝에 풂)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 노드의 목록 자리. 안 잡으면 nullptr
#endif
        };

        ID3D11ShaderResourceView* const NULL_SRVS[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
        ID3D11UnorderedAccessView* const NULL_UAVS[D3D11_PS_CS_UAV_REGISTER_COUNT]{};
    }

    void ComputePass::bindPipeline(const ComputePipeline& pipeline) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::bindPipeline outside recording"); return; }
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
        ctx->context->CSSetShader(po->cs, nullptr, 0);
        d->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::bindSet outside recording"); return; }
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
        if(n > RenderPassObject::MAX_DYNAMIC_INDICES) { YR_DEBUG_ALERT("too many dynamic buffers in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.indexCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(i < nu ? s->dynamicUniformBuffers[i].get() : s->dynamicStorageBuffers[i - nu].get());
            if(dynamicIndices[i] >= b->elementCount) {
                YR_DEBUG_ALERT("dynamic index", dynamicIndices[i], "out of range for a buffer of", b->elementCount, "elements");
                return;
            }
            w.indices[i] = dynamicIndices[i];
        }
        d->wanted[slot] = w;
        YR_CAPTURE(captureSet(cap, s, dynamicIndices); cap.sent();)
    }

    void ComputePass::push(const void* data, uint32_t size, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::PUSH); cap.uintArg("offset", offset).bytesArg("data", data, size);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::push outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::push without a pipeline"); return; }
        const uint32_t pushSize = d->pipeline->pushSize;
        if(!data || size == 0 || offset % 4 || size % 4 || offset > pushSize || size > pushSize - offset) {
            YR_DEBUG_ALERT("ComputePass::push range", offset, "+", size, "does not fit the pipeline's push size", pushSize, "(or not 4-byte aligned)");
            return;
        }
        std::memcpy(ctx->pushShadow + offset, data, size);
        ctx->pushDirty = true;   // 디스패치 직전에 올림
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::dispatch(uint32_t x, uint32_t y, uint32_t z) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH); cap.uintArg("x", x).uintArg("y", y).uintArg("z", z);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::dispatch outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatch without a pipeline — is this a mistake?"); return; }
        const uint32_t* maxGroups = ctx->gfxLimits.maxDispatchGroups;
        if(x == 0 || y == 0 || z == 0 || x > maxGroups[0] || y > maxGroups[1] || z > maxGroups[2]) {
            YR_DEBUG_ALERT("ComputePass::dispatch group count", x, y, z, "is 0 or exceeds the device limit", maxGroups[0], maxGroups[1], maxGroups[2]);
            return;
        }
        const ComputePipelineObject* po = d->pipeline;
        ID3D11DeviceContext* c = ctx->context;

        // ---- 세트: RenderPass::draw 와 같은 규칙. 먼저 모두 검사하고 동적 UBO 를 올린 뒤에 묶음(draw 의 주석) ----
        const uint64_t drawSerial = ++ctx->drawSerial;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 동적 UBO(11.1): 고른 칸이 링에 없으면 끝에 NO_OVERWRITE 로 이어 씀, 꽉 차면 DISCARD 로 처음부터(draw 와 같음)
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                    const uint32_t index = w.indices[i];
                    if(b->ringOffsets[index] != UINT32_MAX) continue;
                    const bool full = b->ringTail + b->elementStride > b->ringSize;
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT hr = c->Map(b->buffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                    if(FAILED(hr)) {
                        LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                        return;
                    }
                    if(full) {
                        const uint32_t base = b->elementStride * b->elementCount;
                        std::memcpy(mapped.pData, b->shadow.data(), base);
                        for(uint32_t k = 0; k < b->elementCount; ++k) b->ringOffsets[k] = b->elementStride * k;
                        b->ringTail = base;
                    }
                    else {
                        std::memcpy(static_cast<uint8_t*>(mapped.pData) + b->ringTail, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                        b->ringOffsets[index] = b->ringTail;
                        b->ringTail += b->elementStride;
                    }
                    c->Unmap(b->buffer, 0);
                }
                continue;
            }
            // 동적 UBO(11.0): 단일 CB 에 고른 칸을 옮김(draw 와 같음)
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t index = w.indices[i];
                if(b->drawSerial == drawSerial && b->drawIndex != index) {
                    YR_DEBUG_ALERT("one dispatch binds the same dynamic UBO with two indices (", b->drawIndex, "and", index, "); D3D11 11.0 holds one");
                    return;
                }
                b->drawSerial = drawSerial;
                b->drawIndex = index;
                if(b->loadedIndex == index) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                c->Unmap(b->buffer, 0);
                b->loadedIndex = index;
            }
        }
        // 앞 디스패치의 UAV·SRV 를 풂: 같은 노드 안에서 앞 디스패치가 읽기(SRV)로 묶은 버퍼를 이번에 쓰기(UAV)로 묶으면, 이번 파이프라인이 그 t 칸을
        // 다시 묶지 않는 한 SRV 가 남아 디버그 층이 「still bound on input」으로 그 SRV 를 강제로 비웁니다(동작은 같지만 디스패치마다 경고).
        c->CSSetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, NULL_UAVS, nullptr);
        if(d->srvEnd) { c->CSSetShaderResources(0, d->srvEnd, NULL_SRVS); d->srvEnd = 0; }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            const SetObject& so = *w.set;
            const uint8_t* reg = po->sets[s].d3d11Register;
            auto r = [&](ShaderResourceType t) { return reg[static_cast<uint32_t>(t)]; };
            // 상수 버퍼: 정적, 동적(11.1 은 고른 칸의 링 자리, 11.0 은 단일 CB)
            if(r(ShaderResourceType::STATIC_UBO) != SHADER_NO_REGISTER && !so.cbs.empty()) {
                c->CSSetConstantBuffers(r(ShaderResourceType::STATIC_UBO), UINT(so.cbs.size()), so.cbs.data());
            }
            if(r(ShaderResourceType::DYNAMIC_UBO) != SHADER_NO_REGISTER && !so.dynamicCbs.empty()) {
                const UINT n = UINT(so.dynamicCbs.size());
                if(ctx->cbOffsetting) {
                    UINT first[RenderPassObject::MAX_DYNAMIC_INDICES]{}, num[RenderPassObject::MAX_DYNAMIC_INDICES]{};
                    for(UINT i = 0; i < n; ++i) {
                        auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                        first[i] = b->ringOffsets[w.indices[i]] / 16;
                        num[i] = b->elementStride / 16;
                    }
                    ctx->context1->CSSetConstantBuffers1(r(ShaderResourceType::DYNAMIC_UBO), n, so.dynamicCbs.data(), first, num);
                }
                else {
                    c->CSSetConstantBuffers(r(ShaderResourceType::DYNAMIC_UBO), n, so.dynamicCbs.data());
                }
            }
            if(r(ShaderResourceType::SAMPLER) != SHADER_NO_REGISTER && !so.samplerStates.empty()) {
                c->CSSetSamplers(r(ShaderResourceType::SAMPLER), UINT(so.samplerStates.size()), so.samplerStates.data());
            }
            // 동적 저장 버퍼: 고른 칸의 뷰(셰이더가 읽기만 하면 SRV, 아니면 UAV)
            const bool dynamicWrites = !(so.layout.readonlyStorage & 2u);
            ID3D11ShaderResourceView* dynSrvs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            ID3D11UnorderedAccessView* dynUavs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const size_t nu = so.dynamicUniformBuffers.size();
            for(size_t i = 0; i < so.dynamicStorageBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicStorageBuffers[i].get());
                if(!b->elementView(w.indices[nu + i], dynamicWrites, &dynSrvs[i], &dynUavs[i])) return;
            }
            // SRV(t): 텍스처, 읽기만 하는 저장 버퍼·저장 텍스처
            const struct { uint8_t reg; UINT n; ID3D11ShaderResourceView* const* views; } srvLists[] = {
                { r(ShaderResourceType::SAMPLED_TEXTURE), UINT(so.srvs.size()), so.srvs.data() },
                { r(ShaderResourceType::STATIC_STORAGE), UINT(so.storageSrvs.size()), so.storageSrvs.data() },
                { r(ShaderResourceType::DYNAMIC_STORAGE), dynamicWrites ? 0u : UINT(so.dynamicStorageBuffers.size()), dynSrvs },
                { r(ShaderResourceType::STORAGE_TEXTURE), UINT(so.storageTextureSrvs.size()), so.storageTextureSrvs.data() },
            };
            for(const auto& v : srvLists) {
                if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                c->CSSetShaderResources(v.reg, v.n, v.views);
                d->srvEnd = yr::max(d->srvEnd, uint32_t(v.reg) + v.n);
            }
            // UAV(u): 쓰는 저장 버퍼·저장 텍스처
            const struct { uint8_t reg; UINT n; ID3D11UnorderedAccessView* const* views; } uavLists[] = {
                { r(ShaderResourceType::STATIC_STORAGE), UINT(so.storageUavs.size()), so.storageUavs.data() },
                { r(ShaderResourceType::DYNAMIC_STORAGE), dynamicWrites ? UINT(so.dynamicStorageBuffers.size()) : 0u, dynUavs },
                { r(ShaderResourceType::STORAGE_TEXTURE), UINT(so.storageTextureUavs.size()), so.storageTextureUavs.data() },
            };
            for(const auto& v : uavLists) {
                if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                c->CSSetUnorderedAccessViews(v.reg, v.n, v.views, nullptr);
            }
        }

        // ---- push: b0(draw 와 같은 올리기, CS 에 묶음) ----
        if(po->pushSize) {
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                const bool full = ctx->cbOffsetting && ctx->pushTail + 256 > PUSH_RING_SIZE;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, (!ctx->cbOffsetting || full) ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                if(full) ctx->pushTail = 0;
                const uint32_t at = ctx->cbOffsetting ? ctx->pushTail : 0;
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + at, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                if(ctx->cbOffsetting) {
                    ctx->pushOffset = ctx->pushTail;
                    ctx->pushTail += 256;
                }
                ctx->pushDirty = false;
            }
            if(ctx->cbOffsetting) {
                const UINT first = ctx->pushOffset / 16, num = 16;
                ctx->context1->CSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
            }
            else {
                c->CSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
            }
        }
        c->Dispatch(x, y, z);
        YR_CAPTURE(cap.sent();)
    }

    // 간접 디스패치(spec-34 IBa): dispatch 와 같은 기록 + DispatchIndirect.
    void ComputePass::dispatchIndirect(const StorageBuffer& args, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH_INDIRECT); cap.resourceArg("args", args).uintArg("offset", offset);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect without a pipeline — is this a mistake?"); return; }
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args is not an indirect storage buffer"); return; }
        const uint64_t argBytes = uint64_t(a->elementStride) * a->elementCount;
        if(offset % 4 || offset > argBytes || argBytes - offset < sizeof(DispatchIndirectArgs)) {
            YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args offset", offset, "does not fit the buffer of", argBytes, "bytes (or not 4-byte aligned)");
            return;
        }
        const ComputePipelineObject* po = d->pipeline;
        ID3D11DeviceContext* c = ctx->context;

        // ---- 세트: RenderPass::draw 와 같은 규칙. 먼저 모두 검사하고 동적 UBO 를 올린 뒤에 묶음(draw 의 주석) ----
        const uint64_t drawSerial = ++ctx->drawSerial;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 동적 UBO(11.1): 고른 칸이 링에 없으면 끝에 NO_OVERWRITE 로 이어 씀, 꽉 차면 DISCARD 로 처음부터(draw 와 같음)
            if(ctx->cbOffsetting) {
                for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                    auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                    const uint32_t index = w.indices[i];
                    if(b->ringOffsets[index] != UINT32_MAX) continue;
                    const bool full = b->ringTail + b->elementStride > b->ringSize;
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT hr = c->Map(b->buffer, 0, full ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                    if(FAILED(hr)) {
                        LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                        return;
                    }
                    if(full) {
                        const uint32_t base = b->elementStride * b->elementCount;
                        std::memcpy(mapped.pData, b->shadow.data(), base);
                        for(uint32_t k = 0; k < b->elementCount; ++k) b->ringOffsets[k] = b->elementStride * k;
                        b->ringTail = base;
                    }
                    else {
                        std::memcpy(static_cast<uint8_t*>(mapped.pData) + b->ringTail, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                        b->ringOffsets[index] = b->ringTail;
                        b->ringTail += b->elementStride;
                    }
                    c->Unmap(b->buffer, 0);
                }
                continue;
            }
            // 동적 UBO(11.0): 단일 CB 에 고른 칸을 옮김(draw 와 같음)
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t index = w.indices[i];
                if(b->drawSerial == drawSerial && b->drawIndex != index) {
                    YR_DEBUG_ALERT("one dispatch binds the same dynamic UBO with two indices (", b->drawIndex, "and", index, "); D3D11 11.0 holds one");
                    return;
                }
                b->drawSerial = drawSerial;
                b->drawIndex = index;
                if(b->loadedIndex == index) continue;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(b->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map a dynamic uniform buffer:", static_cast<long>(hr));
                    return;
                }
                std::memcpy(mapped.pData, b->shadow.data() + size_t(b->elementStride) * index, b->elementSize);
                c->Unmap(b->buffer, 0);
                b->loadedIndex = index;
            }
        }
        // 앞 디스패치의 UAV·SRV 를 풂: 같은 노드 안에서 앞 디스패치가 읽기(SRV)로 묶은 버퍼를 이번에 쓰기(UAV)로 묶으면, 이번 파이프라인이 그 t 칸을
        // 다시 묶지 않는 한 SRV 가 남아 디버그 층이 「still bound on input」으로 그 SRV 를 강제로 비웁니다(동작은 같지만 디스패치마다 경고).
        c->CSSetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, NULL_UAVS, nullptr);
        if(d->srvEnd) { c->CSSetShaderResources(0, d->srvEnd, NULL_SRVS); d->srvEnd = 0; }
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            const SetObject& so = *w.set;
            const uint8_t* reg = po->sets[s].d3d11Register;
            auto r = [&](ShaderResourceType t) { return reg[static_cast<uint32_t>(t)]; };
            // 상수 버퍼: 정적, 동적(11.1 은 고른 칸의 링 자리, 11.0 은 단일 CB)
            if(r(ShaderResourceType::STATIC_UBO) != SHADER_NO_REGISTER && !so.cbs.empty()) {
                c->CSSetConstantBuffers(r(ShaderResourceType::STATIC_UBO), UINT(so.cbs.size()), so.cbs.data());
            }
            if(r(ShaderResourceType::DYNAMIC_UBO) != SHADER_NO_REGISTER && !so.dynamicCbs.empty()) {
                const UINT n = UINT(so.dynamicCbs.size());
                if(ctx->cbOffsetting) {
                    UINT first[RenderPassObject::MAX_DYNAMIC_INDICES]{}, num[RenderPassObject::MAX_DYNAMIC_INDICES]{};
                    for(UINT i = 0; i < n; ++i) {
                        auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                        first[i] = b->ringOffsets[w.indices[i]] / 16;
                        num[i] = b->elementStride / 16;
                    }
                    ctx->context1->CSSetConstantBuffers1(r(ShaderResourceType::DYNAMIC_UBO), n, so.dynamicCbs.data(), first, num);
                }
                else {
                    c->CSSetConstantBuffers(r(ShaderResourceType::DYNAMIC_UBO), n, so.dynamicCbs.data());
                }
            }
            if(r(ShaderResourceType::SAMPLER) != SHADER_NO_REGISTER && !so.samplerStates.empty()) {
                c->CSSetSamplers(r(ShaderResourceType::SAMPLER), UINT(so.samplerStates.size()), so.samplerStates.data());
            }
            // 동적 저장 버퍼: 고른 칸의 뷰(셰이더가 읽기만 하면 SRV, 아니면 UAV)
            const bool dynamicWrites = !(so.layout.readonlyStorage & 2u);
            ID3D11ShaderResourceView* dynSrvs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            ID3D11UnorderedAccessView* dynUavs[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const size_t nu = so.dynamicUniformBuffers.size();
            for(size_t i = 0; i < so.dynamicStorageBuffers.size(); ++i) {
                auto b = static_cast<BufferObject*>(so.dynamicStorageBuffers[i].get());
                if(!b->elementView(w.indices[nu + i], dynamicWrites, &dynSrvs[i], &dynUavs[i])) return;
            }
            // SRV(t): 텍스처, 읽기만 하는 저장 버퍼·저장 텍스처
            const struct { uint8_t reg; UINT n; ID3D11ShaderResourceView* const* views; } srvLists[] = {
                { r(ShaderResourceType::SAMPLED_TEXTURE), UINT(so.srvs.size()), so.srvs.data() },
                { r(ShaderResourceType::STATIC_STORAGE), UINT(so.storageSrvs.size()), so.storageSrvs.data() },
                { r(ShaderResourceType::DYNAMIC_STORAGE), dynamicWrites ? 0u : UINT(so.dynamicStorageBuffers.size()), dynSrvs },
                { r(ShaderResourceType::STORAGE_TEXTURE), UINT(so.storageTextureSrvs.size()), so.storageTextureSrvs.data() },
            };
            for(const auto& v : srvLists) {
                if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                c->CSSetShaderResources(v.reg, v.n, v.views);
                d->srvEnd = yr::max(d->srvEnd, uint32_t(v.reg) + v.n);
            }
            // UAV(u): 쓰는 저장 버퍼·저장 텍스처
            const struct { uint8_t reg; UINT n; ID3D11UnorderedAccessView* const* views; } uavLists[] = {
                { r(ShaderResourceType::STATIC_STORAGE), UINT(so.storageUavs.size()), so.storageUavs.data() },
                { r(ShaderResourceType::DYNAMIC_STORAGE), dynamicWrites ? UINT(so.dynamicStorageBuffers.size()) : 0u, dynUavs },
                { r(ShaderResourceType::STORAGE_TEXTURE), UINT(so.storageTextureUavs.size()), so.storageTextureUavs.data() },
            };
            for(const auto& v : uavLists) {
                if(v.reg == SHADER_NO_REGISTER || v.n == 0) continue;
                c->CSSetUnorderedAccessViews(v.reg, v.n, v.views, nullptr);
            }
        }

        // ---- push: b0(draw 와 같은 올리기, CS 에 묶음) ----
        if(po->pushSize) {
            if(!ctx->pushBuffer) { YR_DEBUG_ALERT("no push constant buffer (creation failed)"); return; }
            if(ctx->pushDirty) {
                const bool full = ctx->cbOffsetting && ctx->pushTail + 256 > PUSH_RING_SIZE;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = c->Map(ctx->pushBuffer, 0, (!ctx->cbOffsetting || full) ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
                if(FAILED(hr)) {
                    LOGWITH("Failed to map the push constant buffer:", static_cast<long>(hr));
                    return;
                }
                if(full) ctx->pushTail = 0;
                const uint32_t at = ctx->cbOffsetting ? ctx->pushTail : 0;
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + at, ctx->pushShadow, sizeof(ctx->pushShadow));
                c->Unmap(ctx->pushBuffer, 0);
                if(ctx->cbOffsetting) {
                    ctx->pushOffset = ctx->pushTail;
                    ctx->pushTail += 256;
                }
                ctx->pushDirty = false;
            }
            if(ctx->cbOffsetting) {
                const UINT first = ctx->pushOffset / 16, num = 16;
                ctx->context1->CSSetConstantBuffers1(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer, &first, &num);
            }
            else {
                c->CSSetConstantBuffers(SHADER_D3D11_PUSH_REGISTER, 1, &ctx->pushBuffer);
            }
        }
        c->DispatchIndirect(a->buffer, offset);
        YR_CAPTURE(cap.indirect(args, offset, sizeof(DispatchIndirectArgs)); cap.sent();)
    }

    // 디스패치 사이 위험은 런타임이 맞춥니다(위 머리 주석).
    void ComputePass::memoryBarrier() {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::MEMORY_BARRIER);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::memoryBarrier outside recording"); return; }
        YR_CAPTURE(cap.sent();)
    }

    void ComputeGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a compute node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        ID3D11DeviceContext* c = ctx->context;
#if YR_GPU_PROFILE
        detail::GpuProfileNodeMark profileMark(c, GpuProfileKind::COMPUTE, debugName());
#endif

        // 1. 정점·조각 단계에 SRV 로 묶인 것을 풂(위 머리 주석, PassGraph::execute 와 같음)
        BindCache& bc = ctx->bound;
        if(bc.srvEnd[0]) c->VSSetShaderResources(0, bc.srvEnd[0], NULL_SRVS);
        if(bc.srvEnd[1]) c->PSSetShaderResources(0, bc.srvEnd[1], NULL_SRVS);
        for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
            yr::fill(bc.srvs[st], bc.srvs[st] + sizeof(bc.srvs[st]) / sizeof(bc.srvs[st][0]), nullptr);
            bc.srvEnd[st] = 0;
        }

        // 2. 기록 콜백
        ComputeData d;
        d.recording = true;
        YR_CAPTURE(d.captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::COMPUTE, debugName(), false);)
        if(recorder) {
            ComputePass pass(&d);
            recorder->record(pass);
        }
        d.recording = false;

        // 3. CS 의 UAV·SRV 를 풂(다음 노드가 이 노드가 쓴 것을 SRV 로 읽을 수 있게)
        c->CSSetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, NULL_UAVS, nullptr);
        if(d.srvEnd) c->CSSetShaderResources(0, d.srvEnd, NULL_SRVS);
        YR_CAPTURE(if(detail::gpuCaptureWants(d.captureNode)) captureTouched();
                   detail::gpuCaptureNodeClose(d.captureNode);)
        drainDebugMessages();
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8b)
    // =====================================================================
    //
    // 즉시형이라 기록 콜백의 복사가 그대로 즉시 컨텍스트 호출입니다(복사·읽기 절의 TransferRecording). 배리어·제출이 없습니다.

    namespace {
        /// 복사 노드의 기록 상태(execute 의 지역 변수). TransferPass 의 state 가 이것을 가리킵니다.
        struct TransferData {
            bool recording = false;
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 노드의 목록 자리. 안 잡으면 nullptr
#endif
        };
    }

    void TransferPass::copyColor(const RenderPass& pass, uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_COLOR); cap.resourceArg("pass", pass).uintArg("color", colorIndex).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::copyColor outside recording"); return; }
        [[maybe_unused]] const bool copied = TransferRecording::copyColor(static_cast<RenderPassObject*>(pass.get()), colorIndex, liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copyDepth(const RenderPass& pass, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_DEPTH); cap.resourceArg("pass", pass).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::copyDepth outside recording"); return; }
        [[maybe_unused]] const bool copied = TransferRecording::copyDepth(static_cast<RenderPassObject*>(pass.get()), liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copy(const Texture& texture, const CopyTarget& target, uint32_t x, uint32_t y, uint32_t layer, uint32_t mip) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_TEXTURE); cap.resourceArg("texture", texture).resourceArg("target", target).uintArg("x", x).uintArg("y", y).uintArg("layer", layer).uintArg("mip", mip);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale Texture handle"); return; }
        if(!t->storage) { YR_DEBUG_ALERT("TransferPass::copy: the texture is not a storage texture"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::TEXTURE || c->format != t->engineFormat || c->mip != mip) {
            YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage texture of this format and mip", mip); return;
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        const bool volume = t->volume != nullptr;
        const uint32_t slices = volume ? yr::max(1u, t->depth >> mip) : t->layers;   // 3D 는 z 조각, 그 밖은 층(spec-04r G10b)
        if(mip >= t->mipLevels || layer >= slices) { YR_DEBUG_ALERT("TransferPass::copy: layer", layer, "mip", mip, "out of range"); return; }
        if(x > mw || c->width > mw - x || y > mh || c->height > mh - y) {
            YR_DEBUG_ALERT("TransferPass::copy: rectangle", x, y, c->width, c->height, "exceeds the mip", mw, mh); return;
        }
        ID3D11Resource* src = volume ? static_cast<ID3D11Resource*>(t->volume) : static_cast<ID3D11Resource*>(t->texture);
        TransferRecording::copyImage(src, mw, mh, false, DXGI_FORMAT_UNKNOWN, x, y, c->width, c->height, c->imageResource(),
            volume ? mip : mip + layer * t->mipLevels, volume ? layer : 0u);   // 서브리소스 = 밉 + 층 × 밉 수(3D 는 밉, z 는 상자)
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t layerCount) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer).uintArg("layerCount", layerCount);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        if(t->mipLevels == 1) return;
        for(uint32_t i = firstLayer; !t->noContent.empty() && i < firstLayer + yr::min(layerCount, t->layers - firstLayer); ++i) {
            for(uint32_t mip = 1; mip < t->mipLevels; ++mip) t->noContent[size_t(i) * t->mipLevels + mip] = 0;
        }
        const uint32_t count = yr::min(layerCount, t->layers - firstLayer);
        if(firstLayer == 0 && count == t->layers) {   // 통째면 텍스처의 SRV 로
            ctx->context->GenerateMips(t->srv);
            return;
        }
        // 층 일부: 그 층들만 보는 2D 배열 뷰(모든 밉)를 잠깐 만들어 GenerateMips 의 범위로 씀(큐브도 면의 2D 배열 뷰를 받음)
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        t->srv->GetDesc(&vd);
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        vd.Texture2DArray = { 0, t->mipLevels, firstLayer, count };
        ID3D11ShaderResourceView* view = nullptr;
        const HRESULT hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &view);
        if(FAILED(hr)) { LOGWITH("TransferPass::generateMips: CreateShaderResourceView failed", static_cast<long>(hr)); return; }
        ctx->context->GenerateMips(view);
        release(view);
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::copy(const StorageBuffer& buffer, const CopyTarget& target, uint64_t offset) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_BUFFER); cap.resourceArg("buffer", buffer).resourceArg("target", target).uintArg("offset", offset);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto b = static_cast<BufferObject*>(buffer.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale StorageBuffer handle"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::BUFFER) { YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage buffer"); return; }
        const uint64_t total = uint64_t(b->elementStride) * b->elementCount;
        if(offset % 4 || offset > total || c->size > total - offset) {
            YR_DEBUG_ALERT("TransferPass::copy: range", offset, "+", c->size, "exceeds the buffer of", total, "bytes (or not 4-byte aligned)"); return;
        }
        const D3D11_BOX box{ static_cast<UINT>(offset), 0, 0, static_cast<UINT>(offset + c->size), 1, 1 };
        ctx->context->CopySubresourceRegion(c->buffer, 0, 0, 0, 0, b->buffer, 0, &box);
        YR_CAPTURE(cap.sent();)
    }

    void TransferGraph::execute() {
        if(!ctx || !ctx->device) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a transfer node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
#if YR_GPU_PROFILE
        detail::GpuProfileNodeMark profileMark(ctx->context, GpuProfileKind::TRANSFER, debugName());
#endif
        TransferData d;
        d.recording = true;
        YR_CAPTURE(d.captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::TRANSFER, debugName(), false);)
        if(recorder) {
            TransferPass pass(&d);
            recorder->record(pass);
        }
        YR_CAPTURE(if(detail::gpuCaptureWants(d.captureNode)) captureTouched();
                   detail::gpuCaptureNodeClose(d.captureNode); d.captureNode = nullptr;)
        d.recording = false;
        drainDebugMessages();
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U7, spec-04d G4a-2)
    // =====================================================================
    //
    // 스왑체인은 노드가 가집니다. 한 HWND 에 flip 모델 스왑체인은 하나뿐이므로 창 하나에 PresentGraph 를 둘 만들면 두 번째는
    // 생성에 실패하고 LOST 로 남습니다. 화면 패스는 스왑체인 백버퍼를 색 타깃 0 으로 하는 RenderPassObject 이고 원시 함수가
    // 오프스크린 패스와 같습니다. 다른 점은 셋입니다.
    //   - 색 타깃 0 의 RTV 는 백버퍼의 것을 프레임마다 빌려 넣습니다.
    //   - 구성(setPassOptions)의 색 타깃 0 은 불러오기·지울 값·저장만 쓰고(포맷은 스왑체인), 색 타깃 1~3 은 쓰지 않습니다.
    //   - 스왑체인을 다시 만들거나 크기를 바꿨거나 구성이 바뀌면 패스(깊이 타깃 포함)를 새로 만듭니다(놓으면 드라이버가 미루므로
    //     디바이스 유휴를 기다릴 필요가 없음).
    // 스왑체인 포맷은 B8G8R8A8_UNORM 입니다. flip 모델은 버퍼를 _SRGB 로 만들 수 없고 RTV 만 _SRGB 로 만들 수 있는데, Vulkan 도 지금
    // UNORM + SRGB_NONLINEAR 색 공간을 고르므로 UNORM 으로 맞춥니다(SRGB 화면이 필요해지면 두 백엔드를 함께 바꿈).

    namespace {
        /// 노드별 백엔드 상태의 공통 기반(PresentData 뿐). 디바이스를 놓을 때 목록으로 훑습니다(yr_gfx_node_data.h).
        using NodeData = detail::GfxNodeData;

        struct PresentData : NodeData {
            IDXGISwapChain1* swapchain{};
            ID3D11RenderTargetView* rtv{};
            HWND hwnd{};
            UINT width = 0, height = 0;
            UINT flags = 0;            // 스왑체인 생성 플래그. ResizeBuffers 에 그대로 넘깁니다
            uint32_t generation = 0;   // 만든 디바이스의 세대. 다르면 다시 만듭니다
            uint32_t serial = 0;       // 스왑체인을 만들거나 크기를 바꿀 때마다 +1. 화면 패스를 새로 만들 때를 가림
            // ---- 화면 패스. 깊이 타깃을 든 RenderPassObject 의 핸들 ----
            RenderPass screen;
            uint32_t screenSerial = 0;
            uint32_t screenOptionsVersion = 0;
            /// 구성의 표본 수를 백버퍼 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;

            void reset() {
                release(rtv);
                release(swapchain);
            }
            void releaseDeviceObjects() override {
                screen = RenderPass{};   // 다음 execute 가 스왑체인과 함께 다시 만듦
                reset();
            }
            ~PresentData() override { reset(); }
        };

        constexpr UINT BUFFER_COUNT = 2;
        constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_B8G8R8A8_UNORM;

        bool createRTV(PresentData& p) {
            ID3D11Texture2D* back{};
            if(FAILED(p.swapchain->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
            const HRESULT hr = ctx->device->CreateRenderTargetView(back, nullptr, &p.rtv);
            release(back);
            return SUCCEEDED(hr);
        }

        HRESULT buildSwapchain(PresentData& p, HWND hwnd, UINT width, UINT height) {
            p.reset();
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
            HRESULT hr = ctx->factory->CreateSwapChainForHwnd(ctx->device, hwnd, &sd, nullptr, nullptr, &p.swapchain);
            if(FAILED(hr)) {
                LOGWITH("CreateSwapChainForHwnd failed:", static_cast<long>(hr));
                return hr;
            }
            ctx->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);   // 전체화면 전환은 범위 밖
            p.hwnd = hwnd;
            p.width = width;
            p.height = height;
            p.flags = sd.Flags;
            p.generation = ctx->generation;
            ++p.serial;
            if(!createRTV(p)) {
                LOGWITH("Failed to create back buffer view");
                p.reset();
                return E_FAIL;
            }
            return S_OK;
        }

        bool resize(PresentData& p, UINT width, UINT height) {
            release(p.rtv);
            ctx->context->ClearState();   // 백버퍼 참조가 남아 있으면 ResizeBuffers 가 실패합니다
            ctx->bound = BindCache{};
            HRESULT hr = p.swapchain->ResizeBuffers(BUFFER_COUNT, width, height, FORMAT, p.flags);
            if(FAILED(hr)) {
                LOGWITH("ResizeBuffers failed:", static_cast<long>(hr));
                if(isDeviceLost(hr)) detail::reportDeviceLost("ResizeBuffers", ctx->device->GetDeviceRemovedReason());
                return false;
            }
            p.width = width;
            p.height = height;
            ++p.serial;
            return createRTV(p);
        }

        /// 창의 프레임버퍼 크기. 최소화 등으로 0 이면 false.
        bool framebufferSize(const detail::NativeHandle& h, UINT* width, UINT* height) {
            if(h.width <= 0 || h.height <= 0) return false;
            *width = static_cast<UINT>(h.width);
            *height = static_cast<UINT>(h.height);
            return true;
        }
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). D3D11 은 제출 순서가 곧 동기화라 비어 있습니다 ----
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<NodeData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // 노드 초기화 때 스왑체인을 만듭니다. 메인 창이고 DEVICE_REMOVED 로 실패하면 어댑터를 바꿔 다시
    // 시도합니다(위 "디바이스" 주석). 그 밖의 실패나 최소화로 못 만들면 execute 가 다시 시도합니다.
    // 화면 패스는 첫 execute 가 만듭니다(targetLayout 은 스왑체인 유무와 구성만으로 답함).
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
            const HRESULT hr = buildSwapchain(*p, static_cast<HWND>(h.hwnd), width, height);
            if(SUCCEEDED(hr) || !isMain || !isDeviceLost(hr)) break;
            LOGWITH("Swapchain creation reported device removal. Trying the next adapter");
            if(!switchAdapter()) break;
        }
        drainDebugMessages();
    }

    // 리사이즈는 프레임버퍼 크기(NativeHandle)를 매 프레임 비교해 잡습니다.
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
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        const HWND hwnd = static_cast<HWND>(h.hwnd);
        UINT width = 0, height = 0;
        if(!framebufferSize(h, &width, &height)) { status = SurfaceStatus::MINIMIZED; return; }

        if(!p) {
            p = new PresentData;
            data = p;
        }
        if(!p->swapchain || p->hwnd != hwnd || p->generation != ctx->generation) {
            const HRESULT hr = buildSwapchain(*p, hwnd, width, height);
            if(FAILED(hr)) {
                if(isDeviceLost(hr)) detail::reportDeviceLost("swapchain creation", ctx->device->GetDeviceRemovedReason());
                status = isDeviceLost(hr) ? SurfaceStatus::DEVICE_LOST : SurfaceStatus::LOST;
                drainDebugMessages();
                return;
            }
        }
        else if(p->width != width || p->height != height) {
            if(!resize(*p, width, height)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }
        ID3D11DeviceContext* c = ctx->context;

        // ---- 화면 패스: 스왑체인·크기·구성이 바뀌었으면 패스(깊이 타깃 포함)를 새로 ----
        // 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다. 깊이 이미지 생성은 Graphics::createRenderPass 와 같은 꼴입니다.
        if(!p->screen || p->screenSerial != p->serial || p->screenOptionsVersion != passOptionsVersion) {
            p->screen = RenderPass{};
            p->screenSerial = p->serial;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 스왑체인, 색 타깃 0 은 스왑체인, 1~3 은 없음. 잘못된 깊이 타깃은 알리고 깊이 없이 그림
            auto sp = makeUnique<RenderPassObject>();
            sp->screen = true;
            RenderPassCreationOptions& o = sp->options;
            o = *passOptions;
            o.width = p->width;
            o.height = p->height;
            o.color[0].format = TextureFormat::BGRA8_UNORM;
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
            // 표본 수(spec-04q G9a): MSAA 색 본체 → 백버퍼로 ResolveSubresource(flip 모델 스왑체인은 다중 표본이 될 수 없음).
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
            p->screenUnsupported = o.sampleCount > 1 && (!Graphics::supportsFormat(TextureFormat::BGRA8_UNORM, FormatUsage::COLOR_TARGET, o.sampleCount)
                || (dt.format != TextureFormat::NONE && !Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, o.sampleCount)));
            if(p->screenUnsupported) {
                LOGWITH("The device does not support", o.sampleCount, "samples for the screen pass; clearing and presenting without the recorder");
                o.sampleCount = 1;
            }
            const uint32_t samples = o.sampleCount;
            const bool msaa = samples > 1;
            const bool hasDepth = dt.format != TextureFormat::NONE;
            sp->colorCount = 1;
            sp->borrowedColor = !msaa;   // MSAA 면 rtvs[0] 은 자기 본체의 것
            sp->layout.color[0] = TextureFormat::BGRA8_UNORM;
            sp->layout.depthStencil = dt.format;

            // 깊이 타깃 이미지: 텍스처 객체로(sampledAfter 면 TYPELESS + 뷰를 나눔), 크기는 스왑체인과 같음
            HRESULT hr = S_OK;
            if(hasDepth) {
                DXGI_FORMAT texFormat = toDxgiFormat(dt.format), srvFormat = texFormat;
                if(dt.sampledAfter) {
                    if(dt.format == TextureFormat::D24_UNORM_S8_UINT) { texFormat = DXGI_FORMAT_R24G8_TYPELESS; srvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; }
                    else if(dt.format == TextureFormat::D32_FLOAT) { texFormat = DXGI_FORMAT_R32_TYPELESS; srvFormat = DXGI_FORMAT_R32_FLOAT; }
                }
                auto t = makeUnique<TextureObject>();
                t->width = p->width;
                t->height = p->height;
                t->engineFormat = dt.format;
                t->target = true;
                D3D11_TEXTURE2D_DESC td{};
                td.Width = p->width;
                td.Height = p->height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = texFormat;
                td.SampleDesc.Count = samples;
                td.SampleDesc.Quality = msaa ? D3D11_STANDARD_MULTISAMPLE_PATTERN : 0;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_DEPTH_STENCIL | (dt.sampledAfter ? D3D11_BIND_SHADER_RESOURCE : 0);
                hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
                if(SUCCEEDED(hr)) {
                    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
                    vd.Format = toDxgiFormat(dt.format);
                    vd.ViewDimension = msaa ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                    hr = ctx->device->CreateDepthStencilView(t->texture, &vd, &sp->dsv);
                }
                if(SUCCEEDED(hr) && dt.sampledAfter) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                    vd.Format = srvFormat;
                    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    vd.Texture2D.MipLevels = 1;
                    hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
                    if(SUCCEEDED(hr)) {
                        t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                        if(!t->defaultSampler) hr = E_OUTOFMEMORY;
                    }
                }
                if(SUCCEEDED(hr)) {
                    t->generation = ctx->generation;
                    ctx->live.link(t.get());
                    sp->depth = Texture(t.release());
                }
            }
            if(SUCCEEDED(hr) && msaa) {   // MSAA 색 본체(백버퍼 크기·포맷)와 그 RTV
                D3D11_TEXTURE2D_DESC td{};
                td.Width = p->width;
                td.Height = p->height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = FORMAT;
                td.SampleDesc.Count = samples;
                td.SampleDesc.Quality = D3D11_STANDARD_MULTISAMPLE_PATTERN;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_RENDER_TARGET;
                auto t = makeUnique<TextureObject>();
                t->width = p->width;
                t->height = p->height;
                t->engineFormat = TextureFormat::BGRA8_UNORM;
                t->target = true;
                hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
                if(SUCCEEDED(hr)) hr = ctx->device->CreateRenderTargetView(t->texture, nullptr, &sp->rtvs[0]);
                if(SUCCEEDED(hr)) {
                    t->generation = ctx->generation;
                    ctx->live.link(t.get());
                    sp->msaaColors[0] = Texture(t.release());
                }
            }
            if(FAILED(hr)) {   // 다음 프레임에 다시 시도. 만든 것은 소멸자가 놓음
                LOGWITH("Failed to create the screen pass:", static_cast<long>(hr));
                status = isDeviceLost(hr) ? SurfaceStatus::DEVICE_LOST : SurfaceStatus::LOST;
                drainDebugMessages();
                return;
            }
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        auto rp = static_cast<RenderPassObject*>(p->screen.get());
#if YR_GPU_PROFILE
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(c, GpuProfileKind::PRESENT, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(c, profileNode, false);
        rp->profile.start(profileNode);
        detail::gpuProfileLabelBegin(c, debugName(), GpuProfileKind::PRESENT);   // 패스 표시(③b)
#endif
        if(!rp->msaaColors[0]) rp->rtvs[0] = p->rtv;   // 백버퍼의 RTV 를 빌려 넣음(크기를 바꾸면 다시 만들어짐). MSAA 면 본체의 것
        const RenderPassCreationOptions& o = rp->options;

        // 패스 열기: 앞서 SRV 로 묶인 것을 풀고, 타깃을 묶고 CLEAR 인 것을 지움, 뷰포트·가위는 타깃 전체
        static ID3D11ShaderResourceView* const NULL_SRVS[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
        BindCache& bc = ctx->bound;
        if(bc.srvEnd[0]) c->VSSetShaderResources(0, bc.srvEnd[0], NULL_SRVS);
        if(bc.srvEnd[1]) c->PSSetShaderResources(0, bc.srvEnd[1], NULL_SRVS);
        for(uint32_t st = 0; st < BindCache::STAGES; ++st) {
            yr::fill(bc.srvs[st], bc.srvs[st] + sizeof(bc.srvs[st]) / sizeof(bc.srvs[st][0]), nullptr);
            bc.srvEnd[st] = 0;
        }
        c->OMSetRenderTargets(1, rp->rtvs, rp->dsv);
        if(o.color[0].load == LoadOp::CLEAR) c->ClearRenderTargetView(rp->rtvs[0], o.color[0].clear);
        else if(o.color[0].load == LoadOp::DONT_CARE && ctx->context1) ctx->context1->DiscardView(rp->rtvs[0]);
        if(rp->dsv && o.depth.load == LoadOp::CLEAR) {
            const UINT flags = D3D11_CLEAR_DEPTH | (hasStencil(o.depth.format) ? D3D11_CLEAR_STENCIL : 0);
            c->ClearDepthStencilView(rp->dsv, flags, o.depth.clearDepth, static_cast<UINT8>(o.depth.clearStencil));
        }
        else if(rp->dsv && o.depth.load == LoadOp::DONT_CARE && ctx->context1) ctx->context1->DiscardView(rp->dsv);
        const D3D11_VIEWPORT vp{ 0.0f, 0.0f, float(o.width), float(o.height), 0.0f, 1.0f };
        c->RSSetViewports(1, &vp);
        const D3D11_RECT sc{ 0, 0, LONG(o.width), LONG(o.height) };
        c->RSSetScissorRects(1, &sc);

        // 기록 콜백. 없으면 지우기만 하고 표시
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        rp->beginRecording();
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->endRecording();

        // 패스 닫기: MSAA 면 본체 → 백버퍼 resolve 뒤 본체를 버림(STORE 일 때. DISCARD 면 백버퍼를 버림). StoreOp::DISCARD 는 11.1 이면 DiscardView.
        // 타깃을 풂(sampledAfter 깊이를 다음 노드가 읽을 수 있게. flip 모델은 Present 가 백버퍼도 풂)
        if(rp->msaaColors[0] && o.color[0].store == StoreOp::STORE) {
            ID3D11Resource* back{};
            p->rtv->GetResource(&back);
            c->ResolveSubresource(back, 0, static_cast<TextureObject*>(rp->msaaColors[0].get())->texture, 0, FORMAT);
            release(back);
        }
        if(ctx->context1) {
            if(rp->msaaColors[0]) ctx->context1->DiscardView(rp->rtvs[0]);
            if(o.color[0].store == StoreOp::DISCARD) ctx->context1->DiscardView(p->rtv);
            if(rp->dsv && o.depth.store == StoreOp::DISCARD) ctx->context1->DiscardView(rp->dsv);
        }
        c->OMSetRenderTargets(0, nullptr, nullptr);
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   detail::gpuCaptureNodeClose(captureNode);)
#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(c);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(c, profileNode, true);
#endif

        const bool vsync = detail::windowGfx(w)->vsync;
        const UINT interval = vsync ? 1 : 0;
        const UINT presentFlags = (!vsync && ctx->tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
        HRESULT hr;
        {
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            hr = p->swapchain->Present(interval, presentFlags);
        }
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
        auto p = static_cast<const PresentData*>(data);
        TargetLayout t;
        t.color[0] = p && p->swapchain ? TextureFormat::BGRA8_UNORM : TextureFormat::NONE;
        t.depthStencil = passOptions->depth.format;
        t.samples = passOptions->sampleCount;
        return t;
    }

    uint32_t PresentGraph::passWidth() const {
        auto p = static_cast<const PresentData*>(data);
        return p && p->screen ? p->screen.width() : 0;
    }

    uint32_t PresentGraph::passHeight() const {
        auto p = static_cast<const PresentData*>(data);
        return p && p->screen ? p->screen.height() : 0;
    }

    uint32_t PresentGraph::passRotationQuarters() const {
        auto p = static_cast<const PresentData*>(data);
        return p && p->screen ? p->screen.rotationQuarters() : 0;
    }

    // =====================================================================
    // 저수준 접근 (spec-04l G6b, yr_gfx_d3d11.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 것을 AddRef 없이 그대로 돌려줍니다. 즉시형이라 잊기는 기억만 지우고(BindCache·패스의 파이프라인·버퍼),
    // 패스 쪽은 엔진이 패스를 열 때 한 번만 묶는 타깃을 다시 묶습니다.

    ID3D11Device* GfxLowLevel::getDevice() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->device : nullptr;
    }

    ID3D11DeviceContext* GfxLowLevel::getContext() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->context : nullptr;
    }

    ID3D11DeviceContext1* GfxLowLevel::getContext1() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->context1 : nullptr;
    }

    void GfxLowLevel::forgetState() {
        YR_GFX_TICK_ONLY();
        if(!ctx || !ctx->device) return;
        ctx->bound = BindCache{};
        // 원시로 묶은 SRV 가 남아 있을 수 있으니 다음 패스·컴퓨트 노드를 열 때 정점·픽셀 단계의 칸을 모두 풂
        for(uint32_t st = 0; st < BindCache::STAGES; ++st) ctx->bound.srvEnd[st] = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
    }

    ID3D11Texture2D* GfxLowLevel::getColorTexture(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorTexture index", i, "out of range; the pass has", p->colorCount, "color targets"); return nullptr; }
        if(!p->colors[i]) { YR_DEBUG_ALERT("GfxLowLevel::getColorTexture: the screen pass holds only the back buffer's RTV"); return nullptr; }
        return static_cast<const TextureObject*>(p->colors[i].get())->texture;
    }

    ID3D11RenderTargetView* GfxLowLevel::getRtv(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getRtv index", i, "out of range; the pass has", p->colorCount, "color targets"); return nullptr; }
        if(p->borrowedColor && i == 0 && !p->recording) { YR_DEBUG_ALERT("GfxLowLevel::getRtv of the screen pass outside recording"); return nullptr; }
        return p->rtvs[i];
    }

    ID3D11Texture2D* GfxLowLevel::getDepthTexture(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(!p->depth) { YR_DEBUG_ALERT("GfxLowLevel::getDepthTexture: the pass has no depth target"); return nullptr; }
        return static_cast<const TextureObject*>(p->depth.get())->texture;
    }

    ID3D11DepthStencilView* GfxLowLevel::getDsv(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(!p->dsv) { YR_DEBUG_ALERT("GfxLowLevel::getDsv: the pass has no depth target"); return nullptr; }
        return p->dsv;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->recording) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        p->boundVertex = p->boundInstance = p->boundIndex = nullptr;
        // 타깃은 엔진이 패스를 열 때 한 번만 묶으므로(PassGraph::execute) 여기서 다시 묶음
        ctx->context->OMSetRenderTargets(p->colorCount, p->rtvs, p->dsv);
    }

    void GfxLowLevel::forgetState(ComputePass& pass) {
        auto d = static_cast<ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->recording) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(ComputePass) outside recording"); return; }
        d->pipeline = nullptr;
    }

    ID3D11Buffer* GfxLowLevel::getBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return nullptr; }
        return b->buffer;
    }

    ID3D11Buffer* GfxLowLevel::getBuffer(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return nullptr; }
        return b->buffer;
    }

    ID3D11Buffer* GfxLowLevel::getBuffer(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->buffer;
    }

    uint32_t GfxLowLevel::getIndexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexCapacity ? b->indexOffset : 0;
    }

    ID3D11ShaderResourceView* GfxLowLevel::getSrv(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->srv;
    }

    ID3D11UnorderedAccessView* GfxLowLevel::getUav(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->uav;
    }

    ID3D11Texture2D* GfxLowLevel::getTexture(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->texture;
    }

    ID3D11ShaderResourceView* GfxLowLevel::getSrv(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->srv;
    }

    ID3D11UnorderedAccessView* GfxLowLevel::getUav(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->uav;
    }

    ID3D11SamplerState* GfxLowLevel::getSamplerState(const Sampler& sampler) {
        auto s = static_cast<const SamplerObject*>(sampler.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale Sampler handle"); return nullptr; }
        return s->state;
    }

    ID3D11VertexShader* GfxLowLevel::getVertexShader(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->vs;
    }

    ID3D11PixelShader* GfxLowLevel::getPixelShader(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->ps;
    }

    ID3D11InputLayout* GfxLowLevel::getInputLayout(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->inputLayout;
    }

    ID3D11RasterizerState* GfxLowLevel::getRasterizerState(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->raster;
    }

    ID3D11DepthStencilState* GfxLowLevel::getDepthStencilState(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->depthStencil;
    }

    ID3D11BlendState* GfxLowLevel::getBlendState(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->blend;
    }

    ID3D11ComputeShader* GfxLowLevel::getComputeShader(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        return p->cs;
    }

    uint8_t GfxLowLevel::getRegister(const Pipeline& pipeline, uint32_t stage, uint32_t set, ShaderResourceType type) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return SHADER_NO_REGISTER; }
        const uint32_t t = static_cast<uint32_t>(type);
        if(stage >= BindCache::STAGES || set >= SHADER_SET_COUNT || t >= SHADER_RESOURCE_TYPE_COUNT) {
            YR_DEBUG_ALERT("GfxLowLevel::getRegister out of range: stage", stage, "set", set, "type", t);
            return SHADER_NO_REGISTER;
        }
        return p->registers[stage][set][t];
    }
}

// =====================================================================
// 렌더 패스 사슬·서브패스 노드 (spec-06f S7a) — 폴백
// =====================================================================
//
// 엮지 않습니다(supports(SUBPASS) 거짓). 첨부는 텍스처이고, 서브패스마다 패스 하나(passes[k])를 사슬의 내부 노드(nodes[k])가 패스 노드
// 실행 그대로 돕니다. 서브패스 패스는 그 서브패스가 쓰는 첨부만 RTV·DSV 로 묶고(칸 = 첨부 번호, 빈칸은 null RTV), 불러오기·저장은
//   처음 쓰는(앞 서브패스가 쓰지도 읽지도 않은) 서브패스: 사슬의 load / 그 뒤: LOAD
//   뒤 서브패스가 쓰지도 읽지도 않는 마지막 서브패스: 사슬의 store(sampledAfter 면 STORE) / 그 앞: STORE
// 입니다. 입력으로 읽는 첨부는 SRV(셰이더의 텍스처 판 — 같은 픽셀 texelFetch)이고, 패스를 닫을 때 타깃을 풀므로 다음 서브패스가 읽습니다.
// 순서 알림은 엮인 백엔드와 같습니다(어긋나면 로그, 열린 사슬은 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫음).
namespace yr {
    namespace {
        void ChainObject::runSubpass(uint32_t k, PassRecorder* r) {
            auto rp = static_cast<RenderPassObject*>(passes[k].get());
            rp->chainRun = true;
            nodes[k]->run(r);
            rp->chainRun = false;
        }

        /// 앱이 쥔 서브패스 패스와 그것을 도는 내부 노드도 제자리에 둡니다.
        bool ChainObject::takeBody(D3D11Object* o) {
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
            for(uint32_t k = from; k < layout.subpassCount; ++k) runSubpass(k, nullptr);
            YR_CAPTURE(captureChainContents(this);)
        }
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
            IDXGIFactory2* fresh{};
            if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fresh)))) return DeviceRecreate::FAILED;
            release(ctx->factory);
            ctx->factory = fresh;
        }
        const size_t excluded = ctx->excluded.size();
        if(createDevice()) return DeviceRecreate::DONE;
        ctx->excluded.resize(excluded);   // 지금 못 만든 어댑터도 다음에 다시 해 보게
        return DeviceRecreate::FAILED;
    }

#ifndef NDEBUG
    // D3D11 에는 디바이스를 일부러 잃게 하는 공개 호출이 없어 보고만 합니다.
    bool detail::simulateDeviceLost() {
        if(!ctx || !ctx->device) return false;
        detail::reportDeviceLost("simulated", 0);
        return true;
    }
#endif

    // ---- 되살리기 (spec-62 3·4단계) ----
    // Vulkan 과 같은 꼴입니다(그쪽 머리말). 다른 자원 없이 만들 수 있는 것은 reviveGraphicsObjects 가, 다른 자원을 든 것은 그 자원이 모두
    // 살아난 뒤 reviveResourceSets 가 제자리에 다시 만듭니다. GPU 가 쓴 내용은 돌아오지 않습니다(TextureObject::noContent).

    bool detail::isLostObject(const GfxObject* o) noexcept { return o && !static_cast<const D3D11Object*>(o)->isCurrent(); }

    bool detail::moveIntoLost(GfxObject* lostObject, GfxObject* freshObject) {
        auto l = static_cast<D3D11Object*>(lostObject), f = static_cast<D3D11Object*>(freshObject);
        if(!l || !f || !(ctx && ctx->device) || l->isCurrent() || !f->isCurrent() || f->refs != 1 || !l->takeBody(f)) return false;
        ctx->live.revive(l, lost, ctx->generation);
        return true;
    }

    void detail::reviveGraphicsObjects() {
        if(!ctx || !ctx->device || !lost.head) return;
        Array<D3D11Object*> todo;   // 되살리면 목록에서 빠지므로 먼저 모음
        // 1. CPU 사본이 있는 버퍼와 0 으로 시작한 고정 버퍼.
        for(D3D11Object* o = lost.head; o; o = o->liveNext) {
            auto b = dynamic_cast<BufferObject*>(o);
            if(b && (!b->shadow.empty() || b->zeroed)) todo.pushBack(o);
        }
        for(D3D11Object* o : todo) {
            auto b = static_cast<BufferObject*>(o);
            const bool ring = b->dynamic && !b->storage;   // 동적 UBO: 내용은 그리기가 옮김
            if(ring) {   // 새 디바이스가 오프셋을 받는지에 따라 배치가 다름(createUniformBuffer 와 같음)
                b->ringSize = ctx->cbOffsetting ? static_cast<uint32_t>(b->shadow.size() + yr::max(b->shadow.size(), size_t(RING_TAIL_MIN))) : 0;
                b->ringTail = b->ringSize;
                b->ringOffsets.assign(ctx->cbOffsetting ? b->elementCount : 0, UINT32_MAX);
                b->desc.ByteWidth = ctx->cbOffsetting ? b->ringSize : (b->elementSize + 15) / 16 * 16;
                b->loadedIndex = UINT32_MAX;
                b->drawSerial = 0;
            }
            Array<uint8_t> bytes;
            if(!ring) {
                bytes.assign(b->desc.ByteWidth, 0);
                if(!b->shadow.empty()) std::memcpy(bytes.data(), b->shadow.data(), yr::min(b->shadow.size(), bytes.size()));
            }
            const D3D11_SUBRESOURCE_DATA init{ bytes.data(), 0, 0 };
            HRESULT hr = ctx->device->CreateBuffer(&b->desc, ring ? nullptr : &init, &b->buffer);
            if(SUCCEEDED(hr) && b->storage && !b->dynamic) {   // 버퍼 전체의 뷰(칸 뷰는 처음 쓸 때)
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                sd.Format = DXGI_FORMAT_R32_TYPELESS;
                sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
                sd.BufferEx.NumElements = b->elementSize / 4;
                sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
                hr = ctx->device->CreateShaderResourceView(b->buffer, &sd, &b->srv);
                if(SUCCEEDED(hr) && b->writable) {
                    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                    ud.Format = DXGI_FORMAT_R32_TYPELESS;
                    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                    ud.Buffer.NumElements = b->elementSize / 4;
                    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                    hr = ctx->device->CreateUnorderedAccessView(b->buffer, &ud, &b->uav);
                }
            }
            if(FAILED(hr)) {
                b->releaseGpu();
                setGfxResult(toResult(hr), hr);
                continue;
            }
            ctx->live.revive(o, lost, ctx->generation);
        }
        // 2. 샘플러. 옵션이 같은 잃은 것이 여럿일 수 있어, 있는 것을 돌려받지 않게 합치기 표를 잠시 비웁니다.
        todo.clear();
        for(D3D11Object* o = lost.head; o; o = o->liveNext) if(dynamic_cast<SamplerObject*>(o)) todo.pushBack(o);
        Array<D3D11Object*> table;
        table.swap(ctx->samplers);
        for(D3D11Object* o : todo) {
            const Sampler fresh = Graphics::createSampler(static_cast<SamplerObject*>(o)->options);
            if(fresh && moveIntoLost(o, fresh.get())) table.pushBack(o);
        }   // fresh 는 놓이며 표에서 스스로 빠짐
        table.swap(ctx->samplers);
        // 3. 재료가 있는 것(패스의 타깃 포함 — TargetRecipe). 렌더 타깃은 아직 그린 것이 없음.
        for(int order = 0; order < GfxRecipe::ORDERS; ++order) {
            todo.clear();
            for(D3D11Object* o = lost.head; o; o = o->liveNext) if(o->recipe && o->recipe->order == order) todo.pushBack(o);
            for(D3D11Object* o : todo) {
                if(o->isCurrent()) continue;   // 스텐실 사본은 그 깊이 텍스처와 함께 이미 살아났을 수 있음(TextureObject::takeBody)
                if(!o->recipe->remake(o)) continue;
                auto t = dynamic_cast<TextureObject*>(o);
                if(t && (t->target || t->renderTarget)) t->noContent.assign(size_t(t->layers) * t->mipLevels, 1);
            }
        }
    }

    void detail::reviveResourceSets() {
        if(!ctx || !ctx->device || !lost.head) return;
        Array<D3D11Object*> todo;
        // 1. 렌더 패스(텍스처 타깃은 주인이 다시 채울 수 있음)·사슬. 화면 패스는 화면 노드가 스스로, 사슬의 서브패스는 사슬과 함께.
        for(D3D11Object* o = lost.head; o; o = o->liveNext) {
            if(auto p = dynamic_cast<RenderPassObject*>(o)) {
                bool ok = !p->screen && !p->chain && !isLostObject(p->depth.get()) && !isLostObject(p->msaaDepth.get()) && !isLostObject(p->stencil.get());
                for(uint32_t i = 0; i < p->colorCount; ++i) ok = ok && !isLostObject(p->colors[i].get()) && !isLostObject(p->msaaColors[i].get());
                if(ok) todo.pushBack(o);
            }
            else if(auto c = dynamic_cast<ChainObject*>(o)) {
                bool ok = !isLostObject(c->depth.get());
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ok = ok && !isLostObject(c->colors[i].get()) && !isLostObject(c->results[i].get());
                if(ok) todo.pushBack(o);
            }
        }
        for(D3D11Object* o : todo) {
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
        // 2. 복사 받는 쪽(내용 없음). 원본과 무관하게 크기·포맷만으로.
        todo.clear();
        for(D3D11Object* o = lost.head; o; o = o->liveNext) if(dynamic_cast<CopyTargetObject*>(o)) todo.pushBack(o);
        for(D3D11Object* o : todo) {
            auto c = static_cast<CopyTargetObject*>(o);
            TextureObject* made = nullptr;
            const HRESULT hr = c->allocate(&made);
            if(FAILED(hr)) {
                setGfxResult(toResult(hr), hr);
                continue;
            }
            const bool ok = !made || moveIntoLost(c->texture.get(), made);
            if(made) made->dispose();   // 옮겼으면 빈 껍데기
            if(ok) ctx->live.revive(c, lost, ctx->generation);
        }
        // 3. 세트: 그리기 때 넘길 COM 포인터를 살아난 핸들에서 다시 모음(createShaderResourceSet 과 같은 순서).
        todo.clear();
        for(D3D11Object* o = lost.head; o; o = o->liveNext) {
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
            if(ok) todo.pushBack(o);
        }
        for(D3D11Object* o : todo) {
            auto s = static_cast<SetObject*>(o);
            for(size_t i = 0; i < s->cbs.size(); ++i) s->cbs[i] = static_cast<const BufferObject*>(s->uniformBuffers[i].get())->buffer;
            for(size_t i = 0; i < s->dynamicCbs.size(); ++i) s->dynamicCbs[i] = static_cast<const BufferObject*>(s->dynamicUniformBuffers[i].get())->buffer;
            for(size_t i = 0; i < s->srvs.size(); ++i) s->srvs[i] = static_cast<const TextureObject*>(s->textures[i].get())->srv;
            for(size_t i = 0; i < s->samplerStates.size(); ++i) s->samplerStates[i] = static_cast<const SamplerObject*>(s->samplers[i].get())->state;
            for(size_t i = 0; i < s->storageSrvs.size(); ++i) s->storageSrvs[i] = static_cast<const BufferObject*>(s->storageBuffers[i].get())->srv;
            for(size_t i = 0; i < s->storageUavs.size(); ++i) s->storageUavs[i] = static_cast<const BufferObject*>(s->storageBuffers[i].get())->uav;
            for(size_t i = 0; i < s->storageTextureSrvs.size(); ++i) {
                auto t = static_cast<const TextureObject*>(s->storageTextures[i].get());
                s->storageTextureSrvs[i] = t->mipSrvs.empty() ? t->srv : t->mipSrvs[s->storageMips[i]];
            }
            for(size_t i = 0; i < s->storageTextureUavs.size(); ++i) {
                auto t = static_cast<const TextureObject*>(s->storageTextures[i].get());
                const uint32_t mip = s->storageMips[i];
                s->storageTextureUavs[i] = mip == 0 ? t->uav : t->mipUavs[mip - 1];
            }
            for(size_t i = 0; i < s->inputSrvs.size(); ++i) s->inputSrvs[i] = static_cast<const TextureObject*>(s->inputAttachments[i].get())->srv;
            ctx->live.revive(s, lost, ctx->generation);
        }
    }

    void detail::flushGraphicsFrame() {
        if(!ctx || !ctx->device || !ctx->openChain) return;
        LOGWITH("the frame ended while a render pass chain ran only part of its subpasses; closing the chain");
        ctx->openChain->close();
    }

    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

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
        if(o.width > ctx->gfxLimits.maxTargetWidth || o.height > ctx->gfxLimits.maxTargetHeight) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TARGET_SIZE);
            return {};
        }
        constexpr uint32_t MAX_COLOR = TargetLayout::MAX_COLOR_TARGETS;
        // 사슬 MSAA(spec-04q G9c-b): 첨부는 다중 표본 본체, 입력은 Texture2DMS 를 표본마다(#pragma yr_input_multisample 셰이더), resolveMask 첨부는
        // 마지막으로 쓰는 서브패스 끝에 ResolveSubresource. 결과는 색 평균만, 본체를 남기거나 이어 쓰기(LOAD)·깊이 결과는 아직 없음(Vulkan 과 같음)
        const uint32_t samples = layout.samples;
        if(samples > 1) {
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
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
        uint32_t inputs = 0;   // 어느 서브패스든 입력으로 읽는 첨부(비트 MAX_COLOR = 깊이, CHAIN_INPUT_DEPTH_BIT)
        for(uint32_t k = 0; k < layout.subpassCount; ++k) inputs |= layout.subpasses[k].inputMask;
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

        auto c = makeUnique<ChainObject>();
        c->options = o;
        c->layout = layout;
        c->layoutId = detail::ChainLayout::intern(layout);

        // ---- 첨부 이미지: 텍스처 객체로(sampledAfter·입력이면 SRV 도, 깊이를 읽으면 TYPELESS — createRenderPass 와 같음) ----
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
            const bool sampledAfter = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);   // 표본 > 1 이면 결과가 읽힘(아래)
            const bool sampled = sampledAfter || ((inputs >> a) & 1u);   // 깊이는 a = MAX_COLOR(깊이 입력)
            DXGI_FORMAT texFormat = toDxgiFormat(format), srvFormat = texFormat;
            if(isDepth && sampled) {
                if(format == TextureFormat::D24_UNORM_S8_UINT) { texFormat = DXGI_FORMAT_R24G8_TYPELESS; srvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; }
                else if(format == TextureFormat::D32_FLOAT) { texFormat = DXGI_FORMAT_R32_TYPELESS; srvFormat = DXGI_FORMAT_R32_FLOAT; }
            }
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->engineFormat = format;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = o.width;
            td.Height = o.height;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = texFormat;
            td.SampleDesc.Count = samples;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = (isDepth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | (sampled ? D3D11_BIND_SHADER_RESOURCE : 0);
            t->target = true;
            hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            if(SUCCEEDED(hr) && sampled) {
                vd.Format = srvFormat;
                vd.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
                vd.Texture2D.MipLevels = 1;
                hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
            }
            if(SUCCEEDED(hr) && sampledAfter) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) hr = E_OUTOFMEMORY;
            }
            if(FAILED(hr)) break;   // 만든 것은 t·c 의 소멸자가 놓음
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(td, sampled ? &vd : nullptr);
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            (isDepth ? c->depth : c->colors[a]) = Texture(t.release());
        }
        // ---- resolve 결과(표본 > 1, layout.resolveMask): 단일 표본 색 텍스처(sampledAfter 면 SRV·기본 샘플러) ----
        for(uint32_t a = 0; a < MAX_COLOR && SUCCEEDED(hr); ++a) {
            if(!((layout.resolveMask >> a) & 1u)) continue;
            if(revived) {
                c->results[a] = revived->results[a];
                continue;
            }
            const bool sampledAfter = o.color[a].sampledAfter;
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->engineFormat = o.color[a].format;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = o.width;
            td.Height = o.height;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = toDxgiFormat(o.color[a].format);
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_RENDER_TARGET | (sampledAfter ? D3D11_BIND_SHADER_RESOURCE : 0);
            t->target = true;
            hr = ctx->device->CreateTexture2D(&td, nullptr, &t->texture);
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
            if(SUCCEEDED(hr) && sampledAfter) {
                vd.Format = td.Format;
                vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                vd.Texture2D.MipLevels = 1;
                hr = ctx->device->CreateShaderResourceView(t->texture, &vd, &t->srv);
            }
            if(SUCCEEDED(hr) && sampledAfter) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) hr = E_OUTOFMEMORY;
            }
            if(FAILED(hr)) break;
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(td, sampledAfter ? &vd : nullptr);
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            c->results[a] = Texture(t.release());
        }
        uint32_t lastWrite[MAX_COLOR];   // 색 첨부 a 를 마지막으로 쓰는 서브패스(resolve 자리)
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            lastWrite[a] = UINT32_MAX;
            for(uint32_t k = 0; k < layout.subpassCount; ++k) if((layout.subpasses[k].colorMask >> a) & 1u) lastWrite[a] = k;
        }

        // ---- 서브패스마다 패스: 그 서브패스가 쓰는 첨부의 RTV·DSV, 불러오기·저장은 절 머리의 규칙 ----
        for(uint32_t k = 0; k < layout.subpassCount && SUCCEEDED(hr); ++k) {
            const detail::ChainLayout::Subpass& sp = layout.subpasses[k];
            uint32_t earlier = 0, later = 0;   // 앞·뒤 서브패스가 쓰거나 읽는 색 첨부
            bool depthEarlier = false, depthLater = false;
            for(uint32_t j = 0; j < layout.subpassCount; ++j) {
                const uint32_t uses = layout.subpasses[j].colorMask | layout.subpasses[j].inputMask;
                const bool depthUse = layout.subpasses[j].depth != SubpassDepth::NONE;
                if(j < k) { earlier |= uses; depthEarlier = depthEarlier || depthUse; }
                if(j > k) { later |= uses; depthLater = depthLater || depthUse; }
            }
            auto p = makeUnique<RenderPassObject>();
            p->options.width = o.width;
            p->options.height = o.height;
            p->options.sampleCount = samples;
            for(uint32_t a = 0; a < MAX_COLOR && SUCCEEDED(hr); ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                if(!((sp.colorMask >> a) & 1u)) continue;
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                if(samples > 1) {
                    // 표본 > 1: 본체는 뒤 서브패스가 쓰거나 읽으면 남김(keepSamples — DiscardView 안 함), 마지막으로 쓰는 서브패스면 패스 끝에 결과로
                    // resolve(msaaColors = 본체, colors = 결과, store STORE). 그 밖은 msaaColors 가 없어 resolve 하지 않음
                    ct.keepSamples = ((later >> a) & 1u) != 0;
                    const bool resolveHere = ((layout.resolveMask >> a) & 1u) && lastWrite[a] == k;
                    ct.store = resolveHere || ((later >> a) & 1u) ? StoreOp::STORE : StoreOp::DISCARD;
                    if(resolveHere) {
                        p->msaaColors[a] = c->colors[a];
                        p->colors[a] = c->results[a];
                    }
                }
                else { ct.store = ((later >> a) & 1u) || ct.sampledAfter ? StoreOp::STORE : o.color[a].store; }
                hr = ctx->device->CreateRenderTargetView(static_cast<TextureObject*>(c->colors[a].get())->texture, nullptr, &p->rtvs[a]);
            }
            p->options.depth = dt;
            p->depth = c->depth;
            // 깊이 입력(INPUT)은 DSV 를 붙이지 않고 세트의 SRV 로 읽음
            if(SUCCEEDED(hr) && (sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY)) {
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
                D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
                vd.Format = toDxgiFormat(dt.format);
                vd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                hr = ctx->device->CreateDepthStencilView(static_cast<TextureObject*>(c->depth.get())->texture, &vd, &p->dsv);
            }
            if(FAILED(hr)) break;
            p->colorCount = MAX_COLOR;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->chain = c.get();
            p->generation = ctx->generation;
            ctx->live.link(p.get());
            c->passes[k] = RenderPass(p.release());
            c->nodes[k] = makeUnique<ChainPassGraph>(c->passes[k]);
        }
        if(FAILED(hr)) {
            detail::setGfxResult(toResult(hr), hr);
            return {};
        }
        // 되살린 사슬: 이어 그리는(LOAD) 첨부는 내용이 없으므로 지움 값으로(그것을 쓰는 서브패스의 뷰로)
        for(uint32_t a = 0; revived && a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            if((isDepth ? dt.format : o.color[a].format) == TextureFormat::NONE) continue;
            for(uint32_t k = 0; (isDepth ? dt.load : o.color[a].load) == LoadOp::LOAD && k < layout.subpassCount; ++k) {
                auto w = static_cast<const RenderPassObject*>(c->passes[k].get());
                if(isDepth ? !w->dsv : !w->rtvs[a]) continue;
                if(isDepth) {
                    ctx->context->ClearDepthStencilView(w->dsv, D3D11_CLEAR_DEPTH | (hasStencil(dt.format) ? D3D11_CLEAR_STENCIL : 0),
                        dt.clearDepth, static_cast<UINT8>(dt.clearStencil));
                }
                else ctx->context->ClearRenderTargetView(w->rtvs[a], o.color[a].clear);
                break;
            }
            static_cast<TextureObject*>((isDepth ? c->depth : c->colors[a]).get())->noContent.clear();
        }
        c->generation = ctx->generation;
        ctx->live.link(c.get());
        detail::setGfxResult(GfxResult::OK);
        RenderPassChain created(c.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void RenderPassChain::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<D3D11Object*>(get())->dispose();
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
        // ---- 열린 사슬 표시(마지막 서브패스면 닫힘) 뒤 서브패스 하나를 패스로 ----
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
        detail::GpuProfileNodeMark profileMark(ctx->context, GpuProfileKind::SUBPASS, debugName());
        if(auto sp = static_cast<RenderPassObject*>(c->passes[subpass].get())) sp->profile.start(profileMark.id());
#endif
#if YR_GPU_CAPTURE
        ctx->captureSubpassNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::SUBPASS, debugName(), false);
        if(subpass == 0) c->captureNode = nullptr;
        if(detail::gpuCaptureWants(ctx->captureSubpassNode)) {
            c->captureNode = ctx->captureSubpassNode;
            c->captureEpoch = detail::gpuCaptureEpoch();
        }
#endif
        c->runSubpass(subpass, recorder);
        YR_CAPTURE(if(c->next == 0) captureChainContents(c);
                   detail::gpuCaptureNodeClose(ctx->captureSubpassNode); ctx->captureSubpassNode = nullptr;)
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
            nameObj(n, GpuDebugObjectType::BUFFER, buffer);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, srv);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, uav);
            for(ID3D11ShaderResourceView* v : elementSrvs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);   // 칸 뷰는 처음 쓸 때 만들어 그 뒤 것은 빠짐
            for(ID3D11UnorderedAccessView* v : elementUavs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
        }
        void SamplerObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SAMPLER, state);
        }
        void TextureObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::TEXTURE, texture);
            nameObj(n, GpuDebugObjectType::TEXTURE, volume);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, srv);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, uav);
            for(ID3D11UnorderedAccessView* v : mipUavs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
            for(ID3D11ShaderResourceView* v : mipSrvs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
        }
        void ShaderModuleObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SHADER, shader);
        }
        void PipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, inputLayout);   // 래스터·깊이·블렌드 상태는 같은 설명이면 런타임이 같은 객체를 줘 다른 파이프라인과 겹침
        }
        void ComputePipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, cs);
        }
        void RenderPassObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
            for(const Texture& t : msaaColors) nameTarget(t, n);
            nameTarget(msaaDepth, n);
            for(ID3D11RenderTargetView* v : rtvs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, dsv);
            for(ID3D11RenderTargetView* v : resultRtvs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, resultDsv);
            for(ID3D11UnorderedAccessView* v : clearUavs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
            for(ID3D11ShaderResourceView* v : bodySrvs) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
        }
        void CopyTargetObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::BUFFER, buffer);
            nameObj(n, GpuDebugObjectType::TEXTURE, image);
            nameTarget(texture, n);
        }
    }

    void detail::gfxDebugNameChanged(GfxObject* o) noexcept { static_cast<D3D11Object*>(o)->applyDebugName(o->debugName.cStr()); }
#endif
}
