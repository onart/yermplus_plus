#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include <webgpu/webgpu.h>
#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace yr {
    const char* backendName() noexcept { return "webgpu"; }

    namespace {
        std::string str(WGPUStringView s) {
            if(!s.data) return {};
            return std::string(s.data, s.length == WGPU_STRLEN ? std::strlen(s.data) : s.length);
        }
    }

    // ---- 디바이스 (설계 03 U5/U13) -----------------------------------------------------------
    //
    // 이 백엔드는 브라우저 전용입니다(네이티브 Dawn·wgpu-native 에 붙일 계획 없음).
    //
    // 어댑터·디바이스 요청은 비동기입니다. ASYNCIFY 를 쓰지 않으므로 init 은 요청만 걸고 바로
    // 돌아가고, 결과는 다음 이벤트 루프 차례 이후 콜백으로 옵니다(AllowSpontaneous: 브라우저의
    // Promise 가 풀릴 때 곧바로 부름). 웹은 메인 스레드 하나라 콜백은 이벤트 루프 경계에서만 오고
    // 우리 코드 도중에 끼어들지 않습니다. 그래서 AllowProcessEvents(+ wgpuInstanceProcessEvents)와
    // 사실상 같고, 부를 함수가 없는 쪽을 골랐습니다. 네이티브라면 다른 스레드에서 올 수 있어 달라집니다.
    // 디바이스가 생기기 전의 present 노드는 LOST 로 답합니다.
    // 요청이 실패하거나 디바이스를 잃으면 DEVICE_LOST 로 답하고 복구하지 않습니다(설계 03 §3.4).
    //
    // 어댑터는 성능 우선으로 요청합니다. 실제 고르는 것은 브라우저라 다른 백엔드의 어댑터 제외·전환은 없습니다.
    namespace {
        struct WebGPUContext {
            WGPUInstance instance{};
            WGPUAdapter adapter{};
            WGPUDevice device{};       // 준비 전에는 nullptr
            WGPUQueue queue{};
            uint32_t generation = 0;   // 디바이스를 받을 때마다 +1. 옛 디바이스로 설정한 표면을 가려냄
            bool failed = false;       // 어댑터·디바이스 요청 실패
            bool lost = false;         // 디바이스 소실

            ~WebGPUContext() {
                if(queue) wgpuQueueRelease(queue);
                if(device) wgpuDeviceRelease(device);
                if(adapter) wgpuAdapterRelease(adapter);
                if(instance) wgpuInstanceRelease(instance);
            }
        };
        WebGPUContext* ctx{};

        /// init 마다 +1, free 때도 +1. 콜백이 userdata 로 받은 값과 다르면 이미 버린 요청의 응답입니다.
        uintptr_t requestSerial = 0;

        bool isCurrent(void* serial) { return ctx && reinterpret_cast<uintptr_t>(serial) == requestSerial; }

        void onDeviceLost(WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) return;
            if(reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) return;
            LOGWITH("WebGPU device lost:", static_cast<int>(reason), str(message));
            ctx->lost = true;
        }

        void onUncapturedError(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*) {
            LOGWITH("WebGPU error:", static_cast<int>(type), str(message));
        }

        void onDevice(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) {
                if(device) wgpuDeviceRelease(device);
                return;
            }
            if(status != WGPURequestDeviceStatus_Success || !device) {
                LOGWITH("Failed to get WebGPU device:", static_cast<int>(status), str(message));
                ctx->failed = true;
                return;
            }
            ctx->device = device;
            ctx->queue = wgpuDeviceGetQueue(device);
            ++ctx->generation;
            LOGWITH("WebGPU device ready");
        }

        void onAdapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) {
                if(adapter) wgpuAdapterRelease(adapter);
                return;
            }
            if(status != WGPURequestAdapterStatus_Success || !adapter) {
                LOGWITH("Failed to get WebGPU adapter:", static_cast<int>(status), str(message));
                ctx->failed = true;
                return;
            }
            ctx->adapter = adapter;

            WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
            if(wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
                LOGWITH("WebGPU adapter:", str(info.vendor), str(info.architecture), str(info.description));
                wgpuAdapterInfoFreeMembers(info);
            }

            WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
            desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
            desc.deviceLostCallbackInfo.callback = onDeviceLost;
            desc.deviceLostCallbackInfo.userdata1 = serial;
            desc.uncapturedErrorCallbackInfo.callback = onUncapturedError;

            WGPURequestDeviceCallbackInfo cb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
            cb.mode = WGPUCallbackMode_AllowSpontaneous;
            cb.callback = onDevice;
            cb.userdata1 = serial;
            wgpuAdapterRequestDevice(adapter, &desc, cb);
        }
    }

    bool Graphics::init() {
        if(ctx) return true;
        if(!EM_ASM_INT({ return navigator.gpu ? 1 : 0; })) {
            LOGWITH("WebGPU is not available in this browser");
            return false;
        }
        auto owner = std::make_unique<WebGPUContext>();
        owner->instance = wgpuCreateInstance(nullptr);
        if(!owner->instance) {
            LOGWITH("Failed to create WebGPU instance");
            return false;
        }
        ctx = owner.release();

        void* serial = reinterpret_cast<void*>(++requestSerial);
        WGPURequestAdapterOptions opt = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        opt.powerPreference = WGPUPowerPreference_HighPerformance;
        WGPURequestAdapterCallbackInfo cb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowSpontaneous;
        cb.callback = onAdapter;
        cb.userdata1 = serial;
        wgpuInstanceRequestAdapter(ctx->instance, &opt, cb);
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        ++requestSerial;   // 아직 오지 않은 응답은 버리게 함
        delete ctx;
        ctx = nullptr;
    }

    // WebGPU 는 CPU 가 GPU 를 막고 기다리는 수단이 없습니다(onSubmittedWorkDone 은 비동기).
    // 대신 쓰는 중인 객체를 놓아도 구현이 GPU 작업이 끝날 때까지 살려 두므로, 해제 전에 기다릴 필요가 없습니다.
    void Graphics::waitDeviceIdle() {}

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 큐 하나 + 제출 순서라 동기화 객체가 없습니다 -------
    namespace {
        struct PresentData {
            WGPUSurface surface{};
            WGPUTextureFormat format = WGPUTextureFormat_Undefined;
            uint32_t width = 0, height = 0;
            uint32_t generation = 0;   // 설정에 쓴 디바이스의 세대. 0 = 설정 안 됨. 다르면 다시 설정

            ~PresentData() {
                if(!surface) return;
                if(generation) wgpuSurfaceUnconfigure(surface);
                wgpuSurfaceRelease(surface);
            }
        };

        bool canvasSize(const char* canvas, uint32_t& width, uint32_t& height) {
            int w = 0, h = 0;
            emscripten_get_canvas_element_size(canvas, &w, &h);
            width = static_cast<uint32_t>(w > 0 ? w : 0);
            height = static_cast<uint32_t>(h > 0 ? h : 0);
            return width && height;
        }

        /// 지금 디바이스로 표면을 설정합니다. 포맷은 브라우저 선호 포맷(능력 목록의 첫 번째)입니다.
        void configure(PresentData& p, uint32_t width, uint32_t height) {
            if(p.format == WGPUTextureFormat_Undefined) {
                WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
                if(wgpuSurfaceGetCapabilities(p.surface, ctx->adapter, &caps) == WGPUStatus_Success && caps.formatCount) {
                    p.format = caps.formats[0];
                }
                wgpuSurfaceCapabilitiesFreeMembers(caps);
                if(p.format == WGPUTextureFormat_Undefined) p.format = WGPUTextureFormat_BGRA8Unorm;
            }
            WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
            config.device = ctx->device;
            config.format = p.format;
            config.usage = WGPUTextureUsage_RenderAttachment;
            config.width = width;
            config.height = height;
            config.alphaMode = WGPUCompositeAlphaMode_Opaque;
            config.presentMode = WGPUPresentMode_Fifo;   // 웹은 이것뿐(vsync 무시)
            wgpuSurfaceConfigure(p.surface, &config);
            p.width = width;
            p.height = height;
            p.generation = ctx->generation;
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U13) ----------------------------------------------------------
    // 표면은 노드가 가집니다. 표면 자체는 인스턴스만 있으면 만들 수 있으므로 노드 초기화 때 만들고,
    // 설정(configure)은 디바이스가 준비된 뒤 execute 가 합니다.
    void PresentGraph::createSwapchain() {
        if(!ctx || data) return;
        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!h.canvas) return;

        WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
        source.selector = WGPUStringView{ h.canvas, WGPU_STRLEN };
        WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
        desc.nextInChain = &source.chain;

        auto p = std::make_unique<PresentData>();
        p->surface = wgpuInstanceCreateSurface(ctx->instance, &desc);
        if(!p->surface) {
            LOGWITH("Failed to create WebGPU surface");
            return;
        }
        data = p.release();
    }

    // present 는 암묵입니다(rAF 콜백이 끝나면 브라우저가 합성). 탭이 숨으면 rAF 가 멈춰 불리지 않습니다.
    void PresentGraph::execute() {
        if(!ctx) { status = SurfaceStatus::LOST; return; }
        if(ctx->failed || ctx->lost) { status = SurfaceStatus::DEVICE_LOST; return; }
        if(!ctx->device) { status = SurfaceStatus::LOST; return; }   // 아직 준비 중

        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!h.canvas) { status = SurfaceStatus::LOST; return; }
        createSwapchain();
        auto p = static_cast<PresentData*>(data);
        if(!p) { status = SurfaceStatus::LOST; return; }

        uint32_t width = 0, height = 0;
        if(!canvasSize(h.canvas, width, height)) { status = SurfaceStatus::MINIMIZED; return; }
        if(p->generation != ctx->generation || p->width != width || p->height != height) configure(*p, width, height);

        WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(p->surface, &st);
        SurfaceStatus result = SurfaceStatus::READY;
        switch(st.status) {
            case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
                break;
            case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
                p->generation = 0;   // 다음 프레임에 다시 설정
                result = SurfaceStatus::SUBOPTIMAL;
                break;
            case WGPUSurfaceGetCurrentTextureStatus_Outdated:
                if(st.texture) wgpuTextureRelease(st.texture);
                p->generation = 0;
                status = SurfaceStatus::RECREATED;
                return;
            case WGPUSurfaceGetCurrentTextureStatus_Lost:
                if(st.texture) wgpuTextureRelease(st.texture);
                delete p;            // 다음 프레임에 표면부터 다시 만듦
                data = nullptr;
                status = SurfaceStatus::LOST;
                return;
            default:                 // Timeout, Error
                if(st.texture) wgpuTextureRelease(st.texture);
                LOGWITH("WebGPU getCurrentTexture:", static_cast<int>(st.status));
                status = SurfaceStatus::LOST;
                return;
        }

        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        WGPUTextureView view = wgpuTextureCreateView(st.texture, nullptr);
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);

        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = WGPUColor{ 0.1, 0.2, 0.3, 1.0 };
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);

        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(ctx->queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(encoder);
        wgpuTextureViewRelease(view);
        wgpuTextureRelease(st.texture);

        status = result;
    }
}
