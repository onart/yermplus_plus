#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#   define NOMINMAX
#endif
#include <d3d11.h>
#include <dxgi1_5.h>
#define GLFW_INCLUDE_NONE
#include "../../../externals/glfw/include/GLFW/glfw3.h"

#include <filesystem>
#include <iterator>
#include <thread>

namespace yr {
    const char* backendName() noexcept { return "d3d11"; }

    namespace {
        /// COM 객체를 놓고 nullptr 로 둡니다.
        template<class T> void release(T*& p) {
            if(p) { p->Release(); p = nullptr; }
        }
    }

    // ---- 디바이스 (설계 03 U5/U7) ------------------------------------------------------------
    namespace {
        struct D3D11Context {
            ID3D11Device* device{};
            ID3D11DeviceContext* context{};
            IDXGIFactory2* factory{};
            bool tearing = false;   // DXGI_FEATURE_PRESENT_ALLOW_TEARING. vsync 끔에 씁니다(설계 03 §2.4)
#ifndef NDEBUG
            ID3D11InfoQueue* infoQueue{};   // 디버그 레이어가 있을 때만
#endif
            ~D3D11Context() {
#ifndef NDEBUG
                release(infoQueue);
#endif
                release(factory);
                release(context);
                release(device);
            }
        };
        D3D11Context* ctx{};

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
                    LOGWITH("D3D11 debug:", static_cast<int>(msg->Severity), msg->pDescription);
                }
                ::operator delete(msg);
            }
            q->ClearStoredMessages();
#endif
        }

        HRESULT createDevice(UINT flags) {
            const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
            return D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                &ctx->device, nullptr, &ctx->context);
        }

        /// 디바이스를 만든 어댑터. 호출자가 Release 합니다.
        IDXGIAdapter* deviceAdapter() {
            IDXGIDevice* dxgiDevice{};
            IDXGIAdapter* adapter{};
            if(SUCCEEDED(ctx->device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
                dxgiDevice->GetAdapter(&adapter);
            }
            release(dxgiDevice);
            return adapter;
        }
    }

    bool Graphics::init() {
        if(ctx) return true;
        ctx = new D3D11Context;

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifndef NDEBUG
        // 디버그 레이어(그래픽 도구 선택적 기능)가 없는 PC 에서는 실패하므로 없이 다시 시도합니다.
        HRESULT hr = createDevice(flags | D3D11_CREATE_DEVICE_DEBUG);
        if(FAILED(hr)) {
            LOGWITH("D3D11 debug layer unavailable, continuing without it");
            hr = createDevice(flags);
        }
#else
        HRESULT hr = createDevice(flags);
#endif
        if(FAILED(hr)) {
            LOGWITH("D3D11CreateDevice failed:", static_cast<long>(hr));
            free();
            return false;
        }

        // 스왑체인은 디바이스를 만든 어댑터의 팩토리로 만들어야 합니다.
        IDXGIAdapter* adapter = deviceAdapter();
        if(!adapter || FAILED(adapter->GetParent(IID_PPV_ARGS(&ctx->factory)))) {
            LOGWITH("Failed to get DXGI factory");
            release(adapter);
            free();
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

#ifndef NDEBUG
        ctx->device->QueryInterface(IID_PPV_ARGS(&ctx->infoQueue));   // 디버그 레이어가 없으면 실패하고 비어 있음
#endif
        DXGI_ADAPTER_DESC desc{};
        adapter->GetDesc(&desc);
        release(adapter);
        LOGWITH("D3D11", std::filesystem::path(desc.Description).u8string(), "tearing", ctx->tearing);
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        waitDeviceIdle();
        if(ctx->context) ctx->context->ClearState();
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
        while(ctx->context->GetData(query, &done, sizeof(done), 0) == S_FALSE) {
            std::this_thread::yield();
        }
        release(query);
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). D3D11 은 제출 순서가 곧 동기화라 비어 있습니다 ----
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    namespace {
        struct PresentData {
            IDXGISwapChain1* swapchain{};
            ID3D11RenderTargetView* rtv{};
            HWND hwnd{};
            UINT width = 0, height = 0;
            UINT flags = 0;   // 스왑체인 생성 플래그. ResizeBuffers 에 그대로 넘깁니다

            void reset() {
                release(rtv);
                release(swapchain);
            }
            ~PresentData() { reset(); }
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

        bool createSwapchain(PresentData& p, HWND hwnd, UINT width, UINT height) {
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
                return false;
            }
            ctx->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);   // 전체화면 전환은 범위 밖
            p.hwnd = hwnd;
            p.width = width;
            p.height = height;
            p.flags = sd.Flags;
            if(!createRTV(p)) {
                LOGWITH("Failed to create back buffer view");
                p.reset();
                return false;
            }
            return true;
        }

        bool resize(PresentData& p, UINT width, UINT height) {
            release(p.rtv);
            ctx->context->ClearState();   // 백버퍼 참조가 남아 있으면 ResizeBuffers 가 실패합니다
            HRESULT hr = p.swapchain->ResizeBuffers(BUFFER_COUNT, width, height, FORMAT, p.flags);
            if(FAILED(hr)) {
                LOGWITH("ResizeBuffers failed:", static_cast<long>(hr));
                return false;
            }
            p.width = width;
            p.height = height;
            return createRTV(p);
        }

        bool isDeviceLost(HRESULT hr) {
            return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U7) -----------------------------------------------------------
    // 스왑체인은 노드가 가집니다. 한 HWND 에 flip 모델 스왑체인은 하나뿐이므로 창 하나에
    // PresentGraph 를 둘 만들면 두 번째는 생성에 실패하고 LOST 로 남습니다.
    // 리사이즈는 프레임버퍼 크기(GLFW)를 매 프레임 비교해 잡습니다.
    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = static_cast<PresentData*>(data);
        if(!ctx || !h.hwnd) {
            if(p) { delete p; data = nullptr; }   // 창이 사라졌으면 스왑체인도 놓음
            status = SurfaceStatus::LOST;
            return;
        }

        const HWND hwnd = static_cast<HWND>(h.hwnd);
        int fbWidth = 0, fbHeight = 0;
        glfwGetFramebufferSize(static_cast<GLFWwindow*>(h.glfwWindow), &fbWidth, &fbHeight);
        if(fbWidth <= 0 || fbHeight <= 0) { status = SurfaceStatus::MINIMIZED; return; }
        const UINT width = static_cast<UINT>(fbWidth);
        const UINT height = static_cast<UINT>(fbHeight);

        if(!p) {
            p = new PresentData;
            data = p;
        }
        if(!p->swapchain || p->hwnd != hwnd) {
            p->reset();
            if(!createSwapchain(*p, hwnd, width, height)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }
        else if(p->width != width || p->height != height) {
            if(!resize(*p, width, height)) { status = SurfaceStatus::LOST; drainDebugMessages(); return; }
        }

        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        const float color[4] = { 0.3f, 0.1f, 0.2f, 1.0f };
        ctx->context->ClearRenderTargetView(p->rtv, color);

        const bool vsync = detail::windowGfx(w)->vsync;
        const UINT interval = vsync ? 1 : 0;
        const UINT presentFlags = (!vsync && ctx->tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
        const HRESULT hr = p->swapchain->Present(interval, presentFlags);
        if(isDeviceLost(hr)) {
            LOGWITH("D3D11 device lost:", static_cast<long>(ctx->device->GetDeviceRemovedReason()));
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
