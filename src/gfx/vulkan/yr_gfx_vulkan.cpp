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
#if defined(YR_PLATFORM_ANDROID)
#   include <android/native_window.h>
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
        /// 창에 지금 표면을 붙일 대상이 있는가. android 는 TERM_WINDOW ~ INIT_WINDOW 사이에 없습니다.
        bool hasSurface(const detail::NativeHandle& h) {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            return h.glfwWindow != nullptr;
#elif defined(YR_PLATFORM_ANDROID)
            return h.window != nullptr;
#endif
        }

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
        constexpr uint32_t SLOTS = Graphics::FRAMES_IN_FLIGHT;

        /// 프레임 슬롯. 슬롯의 펜스가 끝나면 그 슬롯의 명령 버퍼와 acquire 세마포어를 다시 씁니다(설계 03 §2.3).
        struct Slot {
            VkCommandBuffer cmd{};
            VkFence fence{};          // 생성 시 신호 상태
            VkSemaphore acquired{};   // acquire 가 신호, 이 슬롯의 제출이 대기
        };

        struct PresentData {
            VkSurfaceKHR surface{};
            uint32_t surfaceGeneration = 0;   // 표면을 만든 창 표면 세대(NativeHandle). 다르면 다시 만듦

            // ---- 디바이스에 딸린 것. deviceGeneration 이 ctx->generation 과 같을 때만 유효 ----
            uint32_t deviceGeneration = 0;
            VkCommandPool pool{};
            Slot slots[SLOTS]{};
            uint32_t slot = 0;

            VkSwapchainKHR swapchain{};
            std::vector<VkImage> images;
            std::vector<VkSemaphore> rendered;   // 이미지마다 하나. 제출이 신호, present 가 대기.
                                                 // 그 이미지가 다시 acquire 되면 다시 씀(설계 03 §2.3)
            uint32_t builtWidth = 0, builtHeight = 0;   // 스왑체인을 만들 때의 프레임버퍼 크기
            VkExtent2D extent{};                        // 스왑체인 이미지 크기. 90/270 도 회전이면 화면과 가로세로가 바뀜
            VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
                                                        // preTransform. 그리는 쪽이 이만큼 돌려서 그려야 함(프리로테이션)
            bool vsync = true;        // 창 설정(WindowGfx). present 노드가 자기 차례마다 읽어 둠
            bool builtVsync = true;   // 지금 스왑체인을 만들 때의 vsync. 다르면 다시 만듦(설계 03 §2.4)
            bool canClear = false;   // 스왑체인 이미지에 TRANSFER_DST 를 쓸 수 있음
            bool outdated = false;   // SUBOPTIMAL 등으로 다음 프레임에 다시 만들 것

            bool deviceObjectsValid() const {
                return ctx && ctx->device && pool && deviceGeneration == ctx->generation;
            }

            /// 이미지별 세마포어와 스왑체인을 놓습니다. 디바이스가 쉬고 있어야 합니다.
            void destroySwapchain() {
                if(deviceObjectsValid()) {
                    for(VkSemaphore sm : rendered) vkDestroySemaphore(ctx->device, sm, nullptr);
                    if(swapchain) vkDestroySwapchainKHR(ctx->device, swapchain, nullptr);
                }
                rendered.clear();
                images.clear();
                swapchain = VK_NULL_HANDLE;
            }

            /// 디바이스에 딸린 것을 전부 놓습니다. 디바이스가 이미 바뀌었으면(switchDevice) 옛 디바이스와
            /// 함께 사라졌으므로 핸들만 비웁니다.
            void destroyDeviceObjects() {
                if(deviceObjectsValid()) {
                    vkDeviceWaitIdle(ctx->device);
                    destroySwapchain();
                    for(Slot& sl : slots) {
                        if(sl.fence) vkDestroyFence(ctx->device, sl.fence, nullptr);
                        if(sl.acquired) vkDestroySemaphore(ctx->device, sl.acquired, nullptr);
                    }
                    vkDestroyCommandPool(ctx->device, pool, nullptr);   // 명령 버퍼도 함께
                }
                rendered.clear();
                images.clear();
                swapchain = VK_NULL_HANDLE;
                for(Slot& sl : slots) sl = Slot{};
                pool = VK_NULL_HANDLE;
                slot = 0;
                outdated = false;
            }

            void destroySurface() {
                // 인스턴스가 먼저 사라졌으면(Graphics::free 뒤 파괴) 표면도 이미 무효입니다.
                if(surface && ctx && ctx->instance) vkDestroySurfaceKHR(ctx->instance, surface, nullptr);
                surface = VK_NULL_HANDLE;
            }

            ~PresentData() {
                destroyDeviceObjects();   // 스왑체인이 표면보다 먼저
                destroySurface();
            }
        };

        /// 지금 디바이스의 present 큐(= 그래픽스 큐 계열)가 이 표면에 present 할 수 있는가.
        bool canPresent(VkSurfaceKHR surface) {
            VkBool32 ok = VK_FALSE;
            return vkGetPhysicalDeviceSurfaceSupportKHR(ctx->gpu, ctx->graphicsFamily, surface, &ok) == VK_SUCCESS && ok;
        }

        /// 표면을 (다시) 만듭니다. 이미 지금 창 표면 세대의 것이면 그대로.
        /// 다시 만들 때는 옛 표면에 묶인 스왑체인부터 놓습니다.
        /// 창에 표면이 없으면(android TERM_WINDOW 뒤) 옛 표면과 스왑체인을 놓고 false.
        /// TERM_WINDOW 콜백 안에서 정리하지 않고 여기로 미루는 이유는 yr_gui_mobile.cpp 의 surfaceLostCallback 참고.
        bool ensureSurface(PresentData& p, const detail::NativeHandle& h) {
            const bool present = hasSurface(h);
            if(present && p.surface && p.surfaceGeneration == h.surfaceGeneration) return true;
            if(p.swapchain && p.deviceObjectsValid()) {
                vkDeviceWaitIdle(ctx->device);
                p.destroySwapchain();
            }
            p.destroySurface();
            if(!present) return false;
            const VkResult r = createSurface(h, &p.surface);
            if(r != VK_SUCCESS) {
                LOGWITH("Failed to create Vulkan surface:", static_cast<int>(r));
                p.surface = VK_NULL_HANDLE;
                return false;
            }
            p.surfaceGeneration = h.surfaceGeneration;
            return true;
        }

        /// 명령 풀, 슬롯별 명령 버퍼·펜스·세마포어. 지금 디바이스 것이면 그대로.
        bool ensureDeviceObjects(PresentData& p) {
            if(p.deviceObjectsValid()) return true;
            p.destroyDeviceObjects();   // 옛 디바이스 것이면 핸들만 비움

            VkCommandPoolCreateInfo pi{};
            pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pi.queueFamilyIndex = ctx->graphicsFamily;
            if(vkCreateCommandPool(ctx->device, &pi, nullptr, &p.pool) != VK_SUCCESS) {
                p.pool = VK_NULL_HANDLE;
                return false;
            }
            p.deviceGeneration = ctx->generation;

            VkCommandBuffer cmds[SLOTS]{};
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = p.pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = SLOTS;
            bool ok = vkAllocateCommandBuffers(ctx->device, &ai, cmds) == VK_SUCCESS;

            VkFenceCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            for(uint32_t i = 0; ok && i < SLOTS; ++i) {
                p.slots[i].cmd = cmds[i];
                ok = vkCreateFence(ctx->device, &fi, nullptr, &p.slots[i].fence) == VK_SUCCESS
                    && vkCreateSemaphore(ctx->device, &si, nullptr, &p.slots[i].acquired) == VK_SUCCESS;
            }
            if(!ok) {
                LOGWITH("Failed to create per-frame Vulkan objects");
                p.destroyDeviceObjects();
                return false;
            }
            return true;
        }

        /// vsync 켬 = FIFO. 끔 = IMMEDIATE → MAILBOX → FIFO(설계 03 §2.4, tearing 허용 쪽). FIFO 만 스펙 보장.
        VkPresentModeKHR choosePresentMode(VkSurfaceKHR surface, bool vsync) {
            if(vsync) return VK_PRESENT_MODE_FIFO_KHR;
            uint32_t n = 0;
            vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->gpu, surface, &n, nullptr);
            std::vector<VkPresentModeKHR> v(n);
            vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->gpu, surface, &n, v.data());
            for(VkPresentModeKHR want : { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR }) {
                for(VkPresentModeKHR m : v) if(m == want) return m;
            }
            return VK_PRESENT_MODE_FIFO_KHR;
        }

        VkSurfaceFormatKHR chooseFormat(VkSurfaceKHR surface) {
            uint32_t n = 0;
            vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, surface, &n, nullptr);
            std::vector<VkSurfaceFormatKHR> v(n);
            vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, surface, &n, v.data());
            if(v.empty() || (v.size() == 1 && v[0].format == VK_FORMAT_UNDEFINED)) {
                return { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
            }
            for(VkFormat want : { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM }) {
                for(auto& f : v) {
                    if(f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return f;
                }
            }
            return v[0];
        }

        /// 스왑체인을 (다시) 만듭니다. 옛 것이 있으면 oldSwapchain 으로 넘기고 놓습니다.
        /// 다시 만들 때는 호출자가 디바이스 유휴를 기다린 뒤 부릅니다.
        /// 표면 크기가 0(최소화)이면 VK_NOT_READY.
        VkResult buildSwapchain(PresentData& p, uint32_t width, uint32_t height) {
            VkSurfaceCapabilitiesKHR caps{};
            VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx->gpu, p.surface, &caps);
            if(r != VK_SUCCESS) return r;

            // 프리로테이션: 표면의 지금 회전을 그대로 preTransform 으로 줍니다. IDENTITY 로 두면 합성기가 대신
            // 돌리는데, android 10 이상은 그때 present 마다 SUBOPTIMAL 을 돌려줘 재생성이 끝나지 않습니다.
            // 이미지는 회전 전(기기 기본 방향) 기준 크기라, 90/270 도면 창 크기의 가로세로를 바꿔 씁니다.
            // android 의 currentExtent 는 직전 스왑체인 버퍼 크기를 따라가 회전 중엔 어느 방향일지 정해져 있지 않으므로
            // 쓰지 않습니다(실측: 돌린 직후 2208x1840, 돌린 채 표면을 새로 붙이면 1840x2208). 스펙이 요구하는 것은
            // min~max 범위뿐이고, 데스크톱은 min = max = currentExtent 라 결과가 같습니다.
            VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;
            if(!(caps.supportedTransforms & transform)) transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            const bool swapAxes = (transform & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR
                | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR)) != 0;

            const uint32_t w = swapAxes ? height : width, h = swapAxes ? width : height;
            VkExtent2D extent;
            extent.width = w < caps.minImageExtent.width ? caps.minImageExtent.width
                : (w > caps.maxImageExtent.width ? caps.maxImageExtent.width : w);
            extent.height = h < caps.minImageExtent.height ? caps.minImageExtent.height
                : (h > caps.maxImageExtent.height ? caps.maxImageExtent.height : h);
            if(extent.width == 0 || extent.height == 0) return VK_NOT_READY;

            uint32_t count = caps.minImageCount > 3 ? caps.minImageCount : 3;
            if(caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;

            const VkSurfaceFormatKHR format = chooseFormat(p.surface);
            const bool canClear = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;

            VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            if(!(caps.supportedCompositeAlpha & alpha)) {
                for(uint32_t b = 1; b; b <<= 1) {
                    if(caps.supportedCompositeAlpha & b) { alpha = static_cast<VkCompositeAlphaFlagBitsKHR>(b); break; }
                }
            }

            VkSwapchainCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
            info.surface = p.surface;
            info.minImageCount = count;
            info.imageFormat = format.format;
            info.imageColorSpace = format.colorSpace;
            info.imageExtent = extent;
            info.imageArrayLayers = 1;
            info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (canClear ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0);
            info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;   // present 도 그래픽스 계열
            info.preTransform = transform;
            info.compositeAlpha = alpha;
            info.presentMode = choosePresentMode(p.surface, p.vsync);
            info.clipped = VK_TRUE;
            info.oldSwapchain = p.swapchain;

            VkSwapchainKHR created{};
            r = vkCreateSwapchainKHR(ctx->device, &info, nullptr, &created);
            if(r != VK_SUCCESS) {
                LOGWITH("vkCreateSwapchainKHR failed:", static_cast<int>(r));
                return r;
            }
            p.destroySwapchain();   // 옛 스왑체인(oldSwapchain 으로 넘겨 은퇴)과 이미지별 세마포어
            p.swapchain = created;

            uint32_t n = 0;
            vkGetSwapchainImagesKHR(ctx->device, created, &n, nullptr);
            p.images.resize(n);
            vkGetSwapchainImagesKHR(ctx->device, created, &n, p.images.data());
            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            p.rendered.assign(n, VK_NULL_HANDLE);
            for(VkSemaphore& sm : p.rendered) {
                if(vkCreateSemaphore(ctx->device, &si, nullptr, &sm) != VK_SUCCESS) {
                    LOGWITH("Failed to create present semaphores");
                    p.destroySwapchain();
                    return VK_ERROR_OUT_OF_HOST_MEMORY;
                }
            }
            p.builtWidth = width;
            p.builtHeight = height;
            p.extent = extent;
            p.transform = transform;
            p.builtVsync = p.vsync;
            p.canClear = canClear;
            p.outdated = false;
            return VK_SUCCESS;
        }

        /// 디바이스 유휴를 기다린 뒤 스왑체인을 다시 만듭니다.
        VkResult rebuildSwapchain(PresentData& p, uint32_t width, uint32_t height) {
            vkDeviceWaitIdle(ctx->device);
            return buildSwapchain(p, width, height);
        }

        /// 그리는 노드가 아직 없으므로 고정색으로 지우고 present 용 레이아웃으로 넘깁니다.
        /// 처음 얻은 이미지는 UNDEFINED 라 전이 없이 present 하면 검증 오류입니다(설계 03 §2.2).
        void record(VkCommandBuffer cmd, VkImage image, bool canClear) {
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);

            VkImageMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.srcAccessMask = 0;

            if(canClear) {
                b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &b);
                const VkClearColorValue color{ { 0.1f, 0.3f, 0.2f, 1.0f } };
                vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &b.subresourceRange);
                b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            }
            b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            b.dstAccessMask = 0;
            vkCmdPipelineBarrier(cmd, canClear ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            vkEndCommandBuffer(cmd);
        }

        /// 창의 프레임버퍼 크기. 최소화 등으로 0 이면 false.
        bool framebufferSize(const detail::NativeHandle& h, uint32_t& width, uint32_t& height) {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
            int w = 0, hh = 0;
            glfwGetFramebufferSize(static_cast<GLFWwindow*>(h.glfwWindow), &w, &hh);
            if(w <= 0 || hh <= 0) return false;
            width = static_cast<uint32_t>(w);
            height = static_cast<uint32_t>(hh);
            return true;
#elif defined(YR_PLATFORM_ANDROID)
            if(!h.window) return false;
            const int w = ANativeWindow_getWidth(static_cast<ANativeWindow*>(h.window));
            const int hh = ANativeWindow_getHeight(static_cast<ANativeWindow*>(h.window));
            if(w <= 0 || hh <= 0) return false;
            width = static_cast<uint32_t>(w);
            height = static_cast<uint32_t>(hh);
            return true;
#endif
        }
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U8/U9) --------------------------------------------------------

    // 노드 초기화 때 표면과 스왑체인을 만듭니다. 메인 창인데 지금 GPU 가 이 표면에 present 할 수 없거나
    // 스왑체인 생성이 DEVICE_LOST 로 실패하면 그 GPU 를 후보에서 빼고 디바이스를 다시 만듭니다
    // (위 "디바이스" 주석, D3D11 과 같은 흐름). 그 밖의 실패나 최소화면 execute 가 다시 시도합니다.
    void PresentGraph::createSwapchain() {
        if(!ctx || !ctx->device) return;
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = new PresentData;
        data = p;
        if(!ensureSurface(*p, h)) return;   // android 표면 없음 등

        const bool isMain = detail::WindowInternal::value(w) == detail::WindowInternal::value(Window::getMainWindow());
        for(;;) {
            if(!canPresent(p->surface)) {
                if(!isMain) {
                    LOGWITH("This GPU cannot present to the window");
                    return;
                }
                LOGWITH("This GPU cannot present to the main window. Trying the next GPU");
                if(!switchDevice()) return;
                continue;
            }
            if(!ensureDeviceObjects(*p)) return;
            uint32_t width = 0, height = 0;
            if(!framebufferSize(h, width, height)) return;   // 최소화

            p->vsync = detail::windowGfx(w)->vsync;
            const VkResult r = buildSwapchain(*p, width, height);
            if(r != VK_ERROR_DEVICE_LOST || !isMain) return;
            LOGWITH("Swapchain creation reported device loss. Trying the next GPU");
            p->destroyDeviceObjects();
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
        if(!ensureDeviceObjects(*p)) { status = SurfaceStatus::LOST; return; }

        uint32_t width = 0, height = 0;
        if(!framebufferSize(h, width, height)) { status = SurfaceStatus::MINIMIZED; return; }
        p->vsync = detail::windowGfx(getWindow())->vsync;

        auto failed = [&](VkResult r) {
            if(r == VK_NOT_READY) status = SurfaceStatus::MINIMIZED;
            else if(r == VK_ERROR_DEVICE_LOST) status = SurfaceStatus::DEVICE_LOST;
            else status = SurfaceStatus::LOST;
        };

        if(!p->swapchain) {   // 처음 만듦(초기화 때 못 만든 경우)
            const VkResult r = buildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
        }
        else if(p->outdated || width != p->builtWidth || height != p->builtHeight || p->vsync != p->builtVsync) {
            // 리사이즈·SUBOPTIMAL·vsync 변경: 다시 만들고 이 프레임은 건너뜀
            const VkResult r = rebuildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
            status = SurfaceStatus::RECREATED;
            return;
        }

        Slot& sl = p->slots[p->slot];
        VkResult r = vkWaitForFences(ctx->device, 1, &sl.fence, VK_TRUE, UINT64_MAX);
        if(r != VK_SUCCESS) { failed(r); return; }

        uint32_t index = 0;
        r = vkAcquireNextImageKHR(ctx->device, p->swapchain, UINT64_MAX, sl.acquired, VK_NULL_HANDLE, &index);
        if(r == VK_ERROR_OUT_OF_DATE_KHR) {   // 세마포어는 신호되지 않음
            r = rebuildSwapchain(*p, width, height);
            if(r != VK_SUCCESS) { failed(r); return; }
            status = SurfaceStatus::RECREATED;
            return;
        }
        if(r == VK_ERROR_SURFACE_LOST_KHR) {   // 다음 프레임에 표면부터 다시
            vkDeviceWaitIdle(ctx->device);
            p->destroySwapchain();
            p->destroySurface();
            status = SurfaceStatus::LOST;
            return;
        }
        if(r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { failed(r); return; }
        const bool suboptimal = r == VK_SUBOPTIMAL_KHR;   // 이미지는 얻었으므로 이번엔 표시

        vkResetFences(ctx->device, 1, &sl.fence);
        record(sl.cmd, p->images[index], p->canClear);

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &sl.acquired;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &sl.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &p->rendered[index];
        r = vkQueueSubmit(ctx->graphicsQueue, 1, &submit, sl.fence);
        if(r != VK_SUCCESS) { failed(r); return; }

        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &p->rendered[index];
        present.swapchainCount = 1;
        present.pSwapchains = &p->swapchain;
        present.pImageIndices = &index;
        r = vkQueuePresentKHR(ctx->graphicsQueue, &present);
        p->slot = (p->slot + 1) % SLOTS;

        switch(r) {
            case VK_SUCCESS:
                status = suboptimal ? SurfaceStatus::SUBOPTIMAL : SurfaceStatus::READY;
                p->outdated = suboptimal;
                break;
            case VK_SUBOPTIMAL_KHR:
                status = SurfaceStatus::SUBOPTIMAL;
                p->outdated = true;
                break;
            case VK_ERROR_OUT_OF_DATE_KHR:   // 표시되지 않음. 바로 다시 만들고 이 프레임은 건너뛴 것으로
                r = rebuildSwapchain(*p, width, height);
                if(r != VK_SUCCESS) { failed(r); return; }
                status = SurfaceStatus::RECREATED;
                break;
            case VK_ERROR_SURFACE_LOST_KHR:
                vkDeviceWaitIdle(ctx->device);
                p->destroySwapchain();
                p->destroySurface();
                status = SurfaceStatus::LOST;
                break;
            default:
                failed(r);
                break;
        }
    }
}
