#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d12.h>
#include <dxgi1_6.h>
#define GLFW_INCLUDE_NONE
#include "../../../externals/glfw/include/GLFW/glfw3.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace yr {
    const char* backendName() noexcept { return "d3d12"; }

    namespace {
        /// COM 객체를 놓고 nullptr 로 둡니다.
        template<class T> void release(T*& p) {
            if(p) { p->Release(); p = nullptr; }
        }
    }

    // ---- 디바이스 (설계 03 U5/U11) -----------------------------------------------------------
    //
    // D3D11 과 같은 규칙입니다. 어댑터는 소프트웨어를 빼고 전용 비디오 메모리가 가장 많은 것(같으면 열거 순).
    // 메인 창의 present 노드가 초기화될 때 스왑체인 생성이 DEVICE_REMOVED 로 실패하면 그 어댑터를 빼고
    // 디바이스를 다시 만듭니다(GPU 를 살려둔 채 잠그는 휴대용 기기 대응).
    //
    // 큐 하나(DIRECT)와 그 큐의 펜스 하나. 펜스 값은 제출마다 올라가고, 슬롯·유휴 대기는 이 값으로 합니다.
    namespace {
        struct D3D12Context {
            IDXGIFactory4* factory{};
            ID3D12Device* device{};          // switchAdapter 가 후보를 다 쓰면 nullptr
            ID3D12CommandQueue* queue{};
            ID3D12Fence* fence{};
            uint64_t fenceValue = 0;         // 마지막으로 신호를 건 값
            LUID adapter{};
            std::vector<LUID> excluded;      // 디바이스나 스왑체인을 만들 수 없었던 어댑터
            uint32_t generation = 0;         // 디바이스를 만들 때마다 +1
            bool tearing = false;            // DXGI_FEATURE_PRESENT_ALLOW_TEARING (설계 03 §2.4)
            bool debugLayer = false;
#ifndef NDEBUG
            ID3D12InfoQueue* infoQueue{};
#endif
            void releaseDevice() {
#ifndef NDEBUG
                release(infoQueue);
#endif
                release(fence);
                release(queue);
                release(device);
                fenceValue = 0;
            }
            ~D3D12Context() {
                releaseDevice();
                release(factory);
            }
        };
        D3D12Context* ctx{};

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

        /// 큐에 신호를 걸고 그 값을 돌려줍니다.
        uint64_t signal() {
            ctx->queue->Signal(ctx->fence, ++ctx->fenceValue);
            return ctx->fenceValue;
        }

        /// 펜스가 value 에 이를 때까지 기다립니다. 이벤트 없이 부르면 그 자리에서 막힙니다.
        void waitFence(uint64_t value) {
            if(ctx->fence->GetCompletedValue() < value) ctx->fence->SetEventOnCompletion(value, nullptr);
        }

        void waitIdle() {
            if(ctx && ctx->device && ctx->queue && ctx->fence) waitFence(signal());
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

        /// 남은 후보로 디바이스·큐·펜스를 만듭니다. 만들 수 없는 어댑터는 후보에서 빼고 다음으로 넘어갑니다.
        bool createDevice() {
            for(;;) {
                IDXGIAdapter1* adapter = pickAdapter();
                if(!adapter) {
                    LOGWITH("No usable hardware adapter for D3D12");
                    return false;
                }
                DXGI_ADAPTER_DESC1 desc{};
                adapter->GetDesc1(&desc);
                const HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&ctx->device));
                release(adapter);
                const std::string name = std::filesystem::path(desc.Description).u8string();
                bool ok = SUCCEEDED(hr);
                if(ok) {
                    D3D12_COMMAND_QUEUE_DESC qd{};
                    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
                    ok = SUCCEEDED(ctx->device->CreateCommandQueue(&qd, IID_PPV_ARGS(&ctx->queue)))
                        && SUCCEEDED(ctx->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&ctx->fence)));
                }
                if(!ok) {
                    LOGWITH("D3D12 device creation failed on", name, static_cast<long>(hr));
                    ctx->releaseDevice();
                    ctx->excluded.push_back(desc.AdapterLuid);
                    continue;
                }
                ctx->adapter = desc.AdapterLuid;
                ++ctx->generation;
#ifndef NDEBUG
                if(ctx->debugLayer) ctx->device->QueryInterface(IID_PPV_ARGS(&ctx->infoQueue));
#endif
                LOGWITH("D3D12", name, "dedicated MB", desc.DedicatedVideoMemory >> 20, "tearing", ctx->tearing);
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
        waitIdle();
#ifndef NDEBUG
        // 아직 살아 있는 객체를 보고합니다. 디바이스와 이 컨텍스트가 쥔 것 외에 나오면 누수입니다.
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
            HRESULT hr = ctx->factory->CreateSwapChainForHwnd(ctx->queue, hwnd, &sd, nullptr, nullptr, &sc1);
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

        bool framebufferSize(const detail::NativeHandle& h, UINT& width, UINT& height) {
            int w = 0, hh = 0;
            glfwGetFramebufferSize(static_cast<GLFWwindow*>(h.glfwWindow), &w, &hh);
            if(w <= 0 || hh <= 0) return false;
            width = static_cast<UINT>(w);
            height = static_cast<UINT>(hh);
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
        if(!h.hwnd || !framebufferSize(h, width, height)) return;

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

    // 리사이즈는 프레임버퍼 크기(GLFW)를 매 프레임 비교해 잡고, 크기를 바꾼 프레임도 그대로 표시합니다(D3D11 과 같음).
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
        if(!framebufferSize(h, width, height)) { status = SurfaceStatus::MINIMIZED; return; }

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
        ctx->queue->ExecuteCommandLists(1, lists);

        const bool vsync = detail::windowGfx(w)->vsync;
        const UINT interval = vsync ? 1 : 0;
        const UINT presentFlags = (!vsync && ctx->tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
        const HRESULT hr = p->swapchain->Present(interval, presentFlags);
        s.fenceValue = signal();
        p->slot = (p->slot + 1) % SLOTS;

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
}
