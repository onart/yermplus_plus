#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#endif
#include "../../../externals/vulkan/vulkan.h"   // glfw3.h 보다 먼저 와야 GLFW 가 Vulkan 함수를 선언합니다
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
#   define GLFW_INCLUDE_NONE
#   include "../../../externals/glfw/include/GLFW/glfw3.h"
#endif

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

static_assert(VK_HEADER_VERSION >= 204, "externals/vulkan 헤더가 예상보다 오래되었습니다.");

namespace yr {
    const char* backendName() noexcept { return "vulkan"; }

    // ---- 디바이스 (설계 03 U5/U8) ------------------------------------------------------------
    //
    // 플랫폼 공용입니다. 플랫폼 분기는 인스턴스 확장 목록(instanceExtensions)과 표면 생성(createSurface)뿐.
    //
    // GPU 는 구 vulkan_2 의 기준으로 고릅니다: 타입(discrete > virtual > integrated)이 먼저, 그다음 기능
    // (ASTC/BC/ETC2/테셀레이션/지오메트리) 비트. 같으면 열거 순. 그래픽스 큐와 VK_KHR_swapchain 이 없으면
    // 후보에서 빠집니다.
    //
    // **present 는 그래픽스 큐 계열로 합니다.** 그 계열이 표면을 지원하는지는 표면을 만들 때
    // (PresentGraph::createSwapchain) 검사하고, 메인 창에서 지원하지 않으면 D3D11 처럼 그 GPU 를 후보에서
    // 빼고 디바이스를 다시 만듭니다(switchDevice). 구 vulkan_2 는 present 지원을 실제로 검사하지 않았습니다.
    namespace {
        const char* const VALIDATION_LAYER = "VK_LAYER_KHRONOS_validation";
        const char* const DEVICE_EXTENSIONS[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

        struct VulkanContext {
            VkInstance instance{};
            VkDebugUtilsMessengerEXT messenger{};   // 디버그 빌드에서 검증 레이어가 있을 때만
            VkPhysicalDevice gpu{};                 // switchDevice 가 후보를 다 쓰면 VK_NULL_HANDLE
            VkDevice device{};
            uint32_t graphicsFamily = 0;            // present 도 이 계열로 합니다
            VkQueue graphicsQueue{};
            std::vector<VkPhysicalDevice> excluded; // 디바이스를 만들 수 없었거나 메인 창에 present 할 수 없었던 GPU
            uint32_t generation = 0;                // 디바이스를 만들 때마다 +1

            void destroyDevice() {
                if(device) {
                    vkDeviceWaitIdle(device);
                    vkDestroyDevice(device, nullptr);
                }
                device = VK_NULL_HANDLE;
                graphicsQueue = VK_NULL_HANDLE;
                gpu = VK_NULL_HANDLE;
            }
            ~VulkanContext() {
                destroyDevice();
                if(messenger) {
                    auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
                    if(destroy) destroy(instance, messenger, nullptr);
                }
                if(instance) vkDestroyInstance(instance, nullptr);
            }
        };
        VulkanContext* ctx{};

        bool hasLayer(const char* name) {
            uint32_t n = 0;
            vkEnumerateInstanceLayerProperties(&n, nullptr);
            std::vector<VkLayerProperties> v(n);
            vkEnumerateInstanceLayerProperties(&n, v.data());
            for(auto& l : v) if(std::strcmp(l.layerName, name) == 0) return true;
            return false;
        }

        bool hasInstanceExtension(const char* name) {
            uint32_t n = 0;
            vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> v(n);
            vkEnumerateInstanceExtensionProperties(nullptr, &n, v.data());
            for(auto& e : v) if(std::strcmp(e.extensionName, name) == 0) return true;
            return false;
        }

        bool hasDeviceExtension(VkPhysicalDevice gpu, const char* name) {
            uint32_t n = 0;
            vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> v(n);
            vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, v.data());
            for(auto& e : v) if(std::strcmp(e.extensionName, name) == 0) return true;
            return false;
        }

        // ---- 플랫폼 분기 1: 인스턴스 확장 ------------------------------------------------
        std::vector<const char*> instanceExtensions() {
            std::vector<const char*> ext;
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            uint32_t n = 0;
            const char** names = glfwGetRequiredInstanceExtensions(&n);
            if(!names) LOGWITH("glfwGetRequiredInstanceExtensions returned nothing. Is Vulkan available?");
            for(uint32_t i = 0; i < n; ++i) ext.push_back(names[i]);
#elif defined(YR_PLATFORM_ANDROID)
            ext.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            ext.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#else
#   error "Vulkan 백엔드가 지원하지 않는 플랫폼입니다."
#endif
            return ext;
        }

        // ---- 플랫폼 분기 2: 표면 생성 ---------------------------------------------------
        VkResult createSurface(const detail::NativeHandle& h, VkSurfaceKHR* surface) {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            if(!h.glfwWindow) return VK_ERROR_SURFACE_LOST_KHR;
            return glfwCreateWindowSurface(ctx->instance, static_cast<GLFWwindow*>(h.glfwWindow), nullptr, surface);
#elif defined(YR_PLATFORM_ANDROID)
            if(!h.window) return VK_ERROR_SURFACE_LOST_KHR;   // TERM_WINDOW ~ INIT_WINDOW
            VkAndroidSurfaceCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            info.window = static_cast<ANativeWindow*>(h.window);
            return vkCreateAndroidSurfaceKHR(ctx->instance, &info, nullptr, surface);
#endif
        }

#ifndef NDEBUG
        VKAPI_ATTR VkBool32 VKAPI_CALL onDebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
            LOGWITH("Vulkan", severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error:" : "warning:", data->pMessage);
            return VK_FALSE;
        }
#endif

        bool createInstance() {
            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.pApplicationName = "YERM";
            app.pEngineName = "YERM";
            app.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
            app.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
            app.apiVersion = VK_API_VERSION_1_0;

            std::vector<const char*> ext = instanceExtensions();
            std::vector<const char*> layers;
#ifndef NDEBUG
            // 검증 레이어(Vulkan SDK)가 없는 PC 에서는 없이 갑니다.
            const bool debug = hasLayer(VALIDATION_LAYER) && hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            if(debug) {
                layers.push_back(VALIDATION_LAYER);
                ext.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
            else {
                LOGWITH("Vulkan validation layer unavailable, continuing without it");
            }
            VkDebugUtilsMessengerCreateInfoEXT dbg{};
            dbg.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            dbg.pfnUserCallback = onDebugMessage;
#endif
            VkInstanceCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            info.pApplicationInfo = &app;
            info.enabledExtensionCount = static_cast<uint32_t>(ext.size());
            info.ppEnabledExtensionNames = ext.data();
            info.enabledLayerCount = static_cast<uint32_t>(layers.size());
            info.ppEnabledLayerNames = layers.data();
#ifndef NDEBUG
            if(debug) info.pNext = &dbg;   // 인스턴스 생성·파괴 중 메시지도 받음
#endif
            const VkResult r = vkCreateInstance(&info, nullptr, &ctx->instance);
            if(r != VK_SUCCESS) {
                LOGWITH("vkCreateInstance failed:", static_cast<int>(r));
                ctx->instance = VK_NULL_HANDLE;
                return false;
            }
#ifndef NDEBUG
            if(debug) {
                auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                    vkGetInstanceProcAddr(ctx->instance, "vkCreateDebugUtilsMessengerEXT"));
                if(create) create(ctx->instance, &dbg, nullptr, &ctx->messenger);
            }
#endif
            return true;
        }

        /// 구 vulkan_2 의 assessPhysicalDevice 와 같은 점수.
        uint64_t assess(VkPhysicalDevice gpu) {
            VkPhysicalDeviceProperties props;
            VkPhysicalDeviceFeatures features;
            vkGetPhysicalDeviceProperties(gpu, &props);
            vkGetPhysicalDeviceFeatures(gpu, &features);
            uint64_t score = 0;
            switch(props.deviceType) {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   score |= 1ULL << 63; break;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    score |= 1ULL << 62; break;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score |= 1ULL << 61; break;
                default: break;   // CPU, OTHER
            }
            if(features.textureCompressionASTC_LDR) score |= 1ULL << 54;
            if(features.textureCompressionBC)       score |= 1ULL << 53;
            if(features.textureCompressionETC2)     score |= 1ULL << 52;
            if(features.tessellationShader)         score |= 1ULL << 51;
            if(features.geometryShader)             score |= 1ULL << 50;
            return score;
        }

        /// 그래픽스 큐 계열. 없으면 false.
        bool findGraphicsFamily(VkPhysicalDevice gpu, uint32_t& family) {
            uint32_t n = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
            std::vector<VkQueueFamilyProperties> v(n);
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, v.data());
            for(uint32_t i = 0; i < n; ++i) {
                if(v[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { family = i; return true; }
            }
            return false;
        }

        bool isExcluded(VkPhysicalDevice gpu) {
            for(VkPhysicalDevice e : ctx->excluded) if(e == gpu) return true;
            return false;
        }

        /// 남은 후보 중 점수가 가장 높은 GPU(같으면 열거 순). 없으면 VK_NULL_HANDLE.
        VkPhysicalDevice pickGpu(uint32_t& family) {
            uint32_t n = 0;
            vkEnumeratePhysicalDevices(ctx->instance, &n, nullptr);
            std::vector<VkPhysicalDevice> gpus(n);
            vkEnumeratePhysicalDevices(ctx->instance, &n, gpus.data());
            VkPhysicalDevice best{};
            uint64_t bestScore = 0;
            for(VkPhysicalDevice gpu : gpus) {
                uint32_t f = 0;
                if(isExcluded(gpu) || !findGraphicsFamily(gpu, f)) continue;
                bool ok = true;
                for(const char* e : DEVICE_EXTENSIONS) ok = ok && hasDeviceExtension(gpu, e);
                if(!ok) continue;
                const uint64_t score = assess(gpu);
                if(!best || score > bestScore) {
                    best = gpu;
                    bestScore = score;
                    family = f;
                }
            }
            return best;
        }

        /// 남은 후보로 디바이스를 만듭니다. 만들 수 없는 GPU 는 후보에서 빼고 다음으로 넘어갑니다.
        bool createDevice() {
            for(;;) {
                uint32_t family = 0;
                VkPhysicalDevice gpu = pickGpu(family);
                if(!gpu) {
                    LOGWITH("No usable GPU for Vulkan");
                    return false;
                }
                VkPhysicalDeviceProperties props;
                vkGetPhysicalDeviceProperties(gpu, &props);

                const float priority = 1.0f;
                VkDeviceQueueCreateInfo q{};
                q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                q.queueFamilyIndex = family;
                q.queueCount = 1;
                q.pQueuePriorities = &priority;

                // 구 vulkan_2 와 같이, 있으면 켜는 기능들
                VkPhysicalDeviceFeatures available;
                vkGetPhysicalDeviceFeatures(gpu, &available);
                VkPhysicalDeviceFeatures wanted{};
                wanted.textureCompressionASTC_LDR = available.textureCompressionASTC_LDR;
                wanted.textureCompressionBC = available.textureCompressionBC;
                wanted.textureCompressionETC2 = available.textureCompressionETC2;
                wanted.tessellationShader = available.tessellationShader;
                wanted.geometryShader = available.geometryShader;

                VkDeviceCreateInfo info{};
                info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
                info.queueCreateInfoCount = 1;
                info.pQueueCreateInfos = &q;
                info.pEnabledFeatures = &wanted;
                info.enabledExtensionCount = static_cast<uint32_t>(sizeof(DEVICE_EXTENSIONS) / sizeof(DEVICE_EXTENSIONS[0]));
                info.ppEnabledExtensionNames = DEVICE_EXTENSIONS;

                const VkResult r = vkCreateDevice(gpu, &info, nullptr, &ctx->device);
                if(r != VK_SUCCESS) {
                    LOGWITH("vkCreateDevice failed on", props.deviceName, static_cast<int>(r));
                    ctx->device = VK_NULL_HANDLE;
                    ctx->excluded.push_back(gpu);
                    continue;
                }
                ctx->gpu = gpu;
                ctx->graphicsFamily = family;
                vkGetDeviceQueue(ctx->device, family, 0, &ctx->graphicsQueue);
                ++ctx->generation;
                LOGWITH("Vulkan", props.deviceName, "type", static_cast<int>(props.deviceType), "queue family", family);
                return true;
            }
        }

        /// 지금 GPU 를 후보에서 빼고 다음 GPU 로 디바이스를 다시 만듭니다.
        bool switchDevice() {
            ctx->excluded.push_back(ctx->gpu);
            ctx->destroyDevice();
            return createDevice();
        }
    }

    bool Graphics::init() {
        if(ctx) return true;
        // 아래 도우미들이 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다.
        // 실패하면 ctx 만 비우고 돌아가고(owner 가 정리), 다 성공하면 owner 가 소유를 놓습니다.
        auto owner = std::make_unique<VulkanContext>();
        ctx = owner.get();
        if(!createInstance() || !createDevice()) {
            ctx = nullptr;
            return false;
        }
        owner.release();
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        delete ctx;
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        if(ctx && ctx->device) vkDeviceWaitIdle(ctx->device);
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    // data 는 지금은 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    namespace {
        struct PresentData {
            VkSurfaceKHR surface{};
            uint32_t surfaceGeneration = 0;   // 표면을 만든 창 표면 세대(NativeHandle). 다르면 다시 만듦

            void destroy() {
                // 인스턴스가 먼저 사라졌으면(Graphics::free 뒤 파괴) 표면도 이미 무효입니다.
                if(surface && ctx && ctx->instance) vkDestroySurfaceKHR(ctx->instance, surface, nullptr);
                surface = VK_NULL_HANDLE;
            }
            ~PresentData() { destroy(); }
        };

        /// 지금 디바이스의 present 큐(= 그래픽스 큐 계열)가 이 표면에 present 할 수 있는가.
        bool canPresent(VkSurfaceKHR surface) {
            VkBool32 ok = VK_FALSE;
            return vkGetPhysicalDeviceSurfaceSupportKHR(ctx->gpu, ctx->graphicsFamily, surface, &ok) == VK_SUCCESS && ok;
        }

        /// 표면을 (다시) 만듭니다. 이미 지금 창 표면 세대의 것이면 그대로.
        bool ensureSurface(PresentData& p, const detail::NativeHandle& h) {
            if(p.surface && p.surfaceGeneration == h.surfaceGeneration) return true;
            p.destroy();
            const VkResult r = createSurface(h, &p.surface);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to create Vulkan surface:", static_cast<int>(r));
                p.surface = VK_NULL_HANDLE;
                return false;
            }
            p.surfaceGeneration = h.surfaceGeneration;
            return true;
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U8) -----------------------------------------------------------
    // 지금은 표면까지입니다. 스왑체인·acquire/present 는 U9.

    // 노드 초기화 때 표면을 만들고 present 지원을 검사합니다. 메인 창인데 지금 GPU 가 이 표면에
    // present 할 수 없으면 그 GPU 를 후보에서 빼고 디바이스를 다시 만듭니다(위 "디바이스" 주석).
    void PresentGraph::createSwapchain() {
        if(!ctx || !ctx->device) return;
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = new PresentData;
        data = p;
        if(!ensureSurface(*p, h)) return;   // android 표면 없음 등. execute 가 다시 시도

        const bool isMain = detail::WindowInternal::value(w) == detail::WindowInternal::value(Window::getMainWindow());
        while(!canPresent(p->surface)) {
            if(!isMain) {
                LOGWITH("This GPU cannot present to the window");
                return;
            }
            LOGWITH("This GPU cannot present to the main window. Trying the next GPU");
            if(!switchDevice()) return;
        }
    }

    void PresentGraph::execute() {
        auto p = static_cast<PresentData*>(data);
        if(!ctx) { status = SurfaceStatus::LOST; return; }
        if(!ctx->device) { status = SurfaceStatus::DEVICE_LOST; return; }   // 쓸 GPU 가 남지 않음
        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!p) {
            p = new PresentData;
            data = p;
        }
        if(!ensureSurface(*p, h)) { status = SurfaceStatus::LOST; return; }
        status = SurfaceStatus::LOST;   // 스왑체인 전(U9)이라 아직 표시하지 않습니다
    }
}
