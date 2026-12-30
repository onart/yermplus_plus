#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_log.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../../platform/yr_gui_internal.h"
#include "../../shaders/yr_shader_blob.h"
#include "../../../externals/glad/glad.h" // 어떤 GL 헤더보다 먼저 와야 합니다.
#define GLFW_INCLUDE_NONE                  // GL 선언은 glad 가 합니다
#include "../../../externals/glfw/include/GLFW/glfw3.h"
#include "yr_gfx_gl.h"   // 저수준 접근(GfxLowLevel)
// 셰이더 resolve 빌트인(spec-04q G9b, src/shaders/gfx)
#include "gfx/msaa_resolve_vert_yrsh.h"
#include "gfx/msaa_resolve_color_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_nearest_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_sample0_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_farthest_frag_yrsh.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include "../../core/yr_unique_ptr.h"
#include "../../core/yr_string.h"
#include "../../core/yr_algorithm.h"
#include "../../core/yr_array.h"

// glad 는 GL 4.0 + 확장으로 만들어져 있어 4.4 코어에만 있는 상수가 빠져 있습니다.
#ifndef GL_MAX_VERTEX_ATTRIB_STRIDE
#   define GL_MAX_VERTEX_ATTRIB_STRIDE 0x82E5
#endif

namespace yr {
    const char* backendName() noexcept { return "opengl3"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::GLSL)); }

    namespace {
        // ---- 리소스 객체 공통 -------------------------------------------------------------------
        //
        // GL 에는 지연 해제가 없습니다(D3D11 과 같은 계약, spec-04e). 마지막 참조가 놓이면 그 자리에서 glDelete* 를 부릅니다 —
        // GPU 가 아직 쓰는 중이어도 안전하고 실제 해제는 드라이버가 미룹니다. 큐 제출 번호·배리어는 없습니다(명령이 순서대로 실행됨).
        // 모든 GL 호출은 tick 스레드에서 메인 창 컨텍스트가 현재인 채로 합니다(다른 창은 표시할 때만 잠깐 바꿈).

        struct GLObject : detail::GfxObject {
            GLObject* livePrev = nullptr;   // LiveList
            GLObject* liveNext = nullptr;
            uint32_t generation = 0;        // 만든 디바이스 세대
            /// 살아 있는 목록에 넣을 때 매기는 번호(디바이스 안에서 겹치지 않음). GL 이름은 지운 뒤 다시 쓰일 수 있어,
            /// 바인딩 기억(BindCache, VAO 의 버퍼)은 이름이 아니라 이 번호로 같은지 봅니다.
            uint64_t serial = 0;

            virtual ~GLObject() = default;
            /// GL 객체를 지우고 이름을 0 으로 둡니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다.
            virtual void releaseGpu() = 0;
#if YR_GPU_PROFILE
            /// 디버그 이름(spec-29 GT ③b): 지금 있는 원래 핸들 모두에 n 을 닮(종류마다 덮어씀 — 원래 객체가 없는 종류는 그대로).
            virtual void applyDebugName(const char*) {}
#endif
            /// 지금 디바이스의 것인가. free 뒤면 GPU 쪽은 이미 놓였습니다(아래 ctx 뒤에 정의).
            bool isCurrent() const;
            /// 마지막 참조가 놓였을 때(핸들의 disposeValue). 살아 있는 목록에서 빼고 지웁니다.
            void dispose();
        };

        /// 핸들이 살아 있는 리소스(침입형 양방향 목록). 디바이스를 놓을 때 남은 것의 GPU 쪽을 강제로 놓는 데 씁니다.
        struct LiveList {
            GLObject* head = nullptr;
            uint32_t count = 0;
            uint64_t issued = 0;   // 마지막으로 매긴 serial

            void link(GLObject* o) {
                o->serial = ++issued;
                o->livePrev = nullptr;
                o->liveNext = head;
                if(head) head->livePrev = o;
                head = o;
                ++count;
            }
            void unlink(GLObject* o) {
                if(o->livePrev) o->livePrev->liveNext = o->liveNext;
                else head = o->liveNext;
                if(o->liveNext) o->liveNext->livePrev = o->livePrev;
                o->livePrev = o->liveNext = nullptr;
                --count;
            }
        };

        /// GL 의 고정 상태 중 파이프라인이 정하는 것. 파이프라인이 값으로 들고, 묶을 때 컨텍스트가 기억하는 지금 값과 다른 것만 넣습니다.
        struct FixedState {
            bool cull = false;
            GLenum cullFace = GL_BACK;
            GLenum frontFace = GL_CCW;
            bool depthTest = false;
            bool depthWrite = true;
            GLenum depthFunc = GL_LESS;
            float biasConstant = 0.0f, biasSlope = 0.0f, biasClamp = 0.0f;   // 둘 다 0 이면 GL_POLYGON_OFFSET_FILL 끔
            bool stencilTest = false;
            struct StencilFace {
                GLenum func = GL_ALWAYS;
                GLint reference = 0;
                GLuint compareMask = 0xffffffffu;
                GLuint writeMask = 0xffffffffu;
                GLenum fail = GL_KEEP, depthFail = GL_KEEP, pass = GL_KEEP;
            } stencil[2];   // 0 앞면, 1 뒷면
            struct Blend {
                bool enable = false;
                GLenum srcColor = GL_ONE, dstColor = GL_ZERO, srcAlpha = GL_ONE, dstAlpha = GL_ZERO;
                GLenum colorOp = GL_FUNC_ADD, alphaOp = GL_FUNC_ADD;
                uint8_t writeMask = COLOR_WRITE_ALL;   // COLOR_WRITE_* (색 지우기도 따르므로 지우기 앞에서 엶)
            } blend[TargetLayout::MAX_COLOR_TARGETS];
            float blendColor[4]{};
            bool alphaToCoverage = false;   // GL_SAMPLE_ALPHA_TO_COVERAGE(표본 수 1 인 파이프라인은 늘 거짓)
        };

        /// 지금 묶여 있는 UBO 지점·텍스처 유닛(리소스의 serial 과 오프셋). 같은 것이 이미 묶여 있으면 다시 부르지 않습니다.
        /// 지점·유닛은 셰이더에 구운 규칙(yr_shader_format.h)이 세트 자리로 정하므로, 파이프라인이 바뀌어도 같은 세트는 같은 자리입니다.
        /// push 지점(SHADER_GL_PUSH_BINDING)은 디바이스를 만들 때 한 번 묶고 여기서 다루지 않습니다.
        /// 저장 버퍼 지점·이미지 유닛(G5e)은 파이프라인마다 0 부터 차례로 매기므로(yr_shader_format.h) 같은 자리라도 파이프라인마다 다른
        /// 세트가 들 수 있어, 리소스(serial)·오프셋·접근으로 같은지 봅니다. 엔진이 쓰는 칸 수는 STORAGE_POINTS·IMAGE_UNITS 까지입니다.
        struct BindCache {
            static constexpr uint32_t UBO_POINTS = 1 + SHADER_SET_COUNT * SHADER_GL_UBO_SET_STRIDE;
            static constexpr uint32_t UNITS = SHADER_SET_COUNT * SHADER_GL_TEXTURE_SET_STRIDE;
            static constexpr uint32_t STORAGE_POINTS = 32;
            static constexpr uint32_t IMAGE_UNITS = 32;
            uint64_t ubos[UBO_POINTS]{};
            uint32_t uboOffsets[UBO_POINTS]{};   // 통째로 묶었으면 UINT32_MAX
            uint64_t textures[UNITS]{};
            uint64_t samplers[UNITS]{};
            uint64_t ssbos[STORAGE_POINTS]{};
            uint32_t ssboOffsets[STORAGE_POINTS]{};   // 통째로 묶었으면 UINT32_MAX
            uint64_t images[IMAGE_UNITS]{};
            GLenum imageAccess[IMAGE_UNITS]{};
            uint32_t imageMips[IMAGE_UNITS]{};   // 묶은 밉(spec-04r G10)
        };
    }

    // ---- 디바이스 (설계 03 U5/U6) ------------------------------------------------------------
    //
    // 컨텍스트는 창과 함께 GLFW 가 만들어 둡니다(4.6 core, 디버그 빌드는 디버그 컨텍스트). 여기서는 메인 창 컨텍스트를 tick 스레드에
    // 붙이고 함수 포인터를 읽은 뒤 엔진이 쓰는 전역 상태를 정합니다. 컨텍스트 자체는 창 파괴와 함께 사라집니다.
    //   - glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE): 규약 STANDARD(yr_gfx.h). 깊이 0~1 이라 역 Z 의 정밀도가 삽니다.
    //     UPPER_LEFT 는 뷰포트 안에서 상을 위아래로 뒤집어 NDC y = +1 이 메모리 0 행에 오게 합니다(ARB_clip_control). 그래서 렌더 타깃의
    //     행 순서가 D3D·Vulkan 과 같고, 뷰포트·가위의 y 는 메모리 행(위에서부터) 그대로이며, gl_FragCoord.y 도 메모리 행입니다.
    //     앞면 판정도 같이 뒤집혀 감김 설정은 그대로 넣습니다(사양 14.6.1).
    //   - 가위는 늘 켭니다(패스를 열 때 타깃 전체로 두고 setScissor 로 좁힘 — D3D11 과 같은 이유). 지우기·blit 도 가위를 따릅니다.
    //   - 큐브 경계 이음(SEAMLESS)은 늘 켭니다(Vulkan·D3D 와 같게). sRGB 타깃의 쓰기 변환(FRAMEBUFFER_SRGB)도 늘 켜고, 화면으로
    //     옮기는 blit 동안만 끕니다.
    namespace {
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

        struct GLContext {
            uint32_t generation = 0;
            // ---- 한도 ----
            GLint maxTextureSize = 0, maxCubeSize = 0, maxArrayLayers = 0, max3DSize = 0, maxFramebufferWidth = 0, maxFramebufferHeight = 0;
            GLint maxSamples = 0;   // GL_MAX_SAMPLES(MSAA 타깃 표본 수 상한 — 포맷마다는 GL_SAMPLES 로 따로 봄)
            GLint uboAlignment = 256, maxUboSize = 0, maxUboBindings = 0, maxUnits = 0;
            GLint maxStageUbos[2]{}, maxStageUnits[2]{};   // 0 정점, 1 조각
            GLint maxVertexAttribs = 0, maxAttribStride = 0, maxAttribOffset = 0;
            bool indirectFallback = false;   // YR_INDIRECT_FALLBACK=1(시험, spec-34 IBb): 다중·개수를 끄고 하나씩·최대 수로
            GLint maxDualSource = 0;
            float maxAnisotropy = 1.0f;
            // 컴퓨트·저장 리소스(G5e). 단계 칸은 0 정점, 1 조각, 2 컴퓨트
            GLint ssboAlignment = 256, maxSsboSize = 0, maxSsboBindings = 0, maxImageUnits = 0;
            GLint maxStageSsbos[3]{}, maxStageImages[3]{}, maxStageUbos2 = 0, maxStageUnits2 = 0;
            GLint maxWorkGroups[3]{};
            GfxLimits gfxLimits{};           // Graphics::limits(spec-19). 생성·기록 검사도 이 칸을 봅니다(init 이 위 값들로 채움)
            uint32_t debugMessages = 0;      // KHR_debug 로 받은 메시지 수(실측용)
#if YR_GPU_CAPTURE
            void* captureSubpassNode = nullptr;   // SubpassGraph 가 서브패스를 돌리는 동안 그 노드의 캡처 자리(spec-65 FC)
#endif
            // ---- 리소스 ----
            LiveList live;
            Array<GLObject*> samplers;   // 같은 옵션이면 다시 씀(놓일 때 빼냄)
            /// push 상수의 UBO(SHADER_GL_PUSH_BINDING). 바뀌었으면 그리기 직전에 그림자를 통째로 올립니다.
            GLuint pushBuffer = 0;
            uint8_t pushShadow[SHADER_PUSH_CONSTANT_MAX]{};
            bool pushDirty = true;
            BindCache bound;
            /// 지금 GL 에 들어 있는 고정 상태. stateKnown 이 거짓이면 다음 bindPipeline 이 전부 넣습니다(같은 컨텍스트로 다시 init 한 경우 등).
            FixedState state;
            bool stateKnown = false;
            GLuint program = 0;              // 지금 쓰는 프로그램·VAO(같으면 다시 부르지 않음)
            GLuint vao = 0;
            /// 셰이더 resolve(spec-04q G9b — 깊이 모드 전부, 색 SAMPLE_ZERO): 종류마다 프로그램(전체 화면 삼각형 + 본체를 유닛 0 의
            /// sampler2DMS 로 읽음)과 빈 VAO. 처음 쓸 때 만듦(ResolveKit::Kind 순).
            static constexpr uint32_t RESOLVE_KINDS = 4;
            GLuint resolvePrograms[RESOLVE_KINDS]{};
            GLuint resolveVao = 0;
            // ---- 읽기(spec-04n G8b): 요청마다 원본을 읽기용 버퍼(PBO)로 옮기고 펜스를 겁니다 ----
            struct ReadbackStaging {
                GLuint buffer = 0;
                uint64_t capacity = 0;
            };
            struct PendingReadback {
                uint64_t ticket = 0;
                ReadbackCallback callback = nullptr;
                void* user = nullptr;
                GLsync fence = nullptr;                    // 옮기기 뒤에 건 펜스. 지나면 콜백
                ReadbackStaging staging;                   // lost 면 비어 있음
                bool lost = false;                         // 디바이스를 놓았음 → DEVICE_LOST 로 콜백
                bool depth24 = false;                      // D24 정수(32비트 칸의 위 24비트, GL_UNSIGNED_INT_24_8) → float32 로 풀어 줌
                ReadbackResult meta;                       // data 를 뺀 결과(크기·포맷)
            };
            Array<ReadbackStaging> freeStaging;      // 다시 쓸 읽기용 버퍼(링, 넷까지)
            Array<PendingReadback> readbacks;        // 요청 순서
            /// 서브패스 일부만 돈 렌더 패스 사슬(yr_gfx_pass.h 사슬 절). 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫습니다.
            ChainObject* openChain = nullptr;
            RenderPassChain openChainRef;   // 열려 있는 동안 사슬을 살려 둠

            /// 핸들이 아직 살아 있는 리소스의 GPU 쪽을 놓습니다(종료 순서상 Updator::finalize 가 뒤라 Updatee 가 쥔 것 등).
            /// 핸들은 빈 껍데기가 되고, 놓일 때 CPU 쪽만 지웁니다(세대가 달라 isCurrent 가 거짓).
            void releaseResources() {
                openChain = nullptr;
                openChainRef = RenderPassChain{};   // 마지막 참조면 여기서 놓임(아직 살아 있는 목록에 있음)
                if(live.count) {
                    LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                    for(GLObject* o = live.head; o; o = o->liveNext) o->releaseGpu();
                    live = LiveList{};
                }
                // 읽기: 기다리던 것은 결과 없이 DEVICE_LOST 로 콜백합니다(다음 펌프 또는 Graphics::free).
                for(ReadbackStaging& s : freeStaging) glDeleteBuffers(1, &s.buffer);
                freeStaging.clear();
                for(PendingReadback& p : readbacks) {
                    if(p.fence) glDeleteSync(p.fence);
                    if(p.staging.buffer) glDeleteBuffers(1, &p.staging.buffer);
                    p.fence = nullptr;
                    p.staging = ReadbackStaging{};
                    p.lost = true;
                }
                samplers.clear();
                if(pushBuffer) glDeleteBuffers(1, &pushBuffer);
                pushBuffer = 0;
                bound = BindCache{};
                stateKnown = false;
                program = vao = 0;
                for(GLuint& r : resolvePrograms) {
                    if(r) glDeleteProgram(r);
                    r = 0;
                }
                if(resolveVao) glDeleteVertexArrays(1, &resolveVao);
                resolveVao = 0;
            }
        };
        GLContext* ctx{};
        uint32_t lastGeneration = 0;   // init 마다 +1(옛 디바이스의 핸들을 가려냄)

        bool GLObject::isCurrent() const { return ctx && generation == ctx->generation; }

        void GLObject::dispose() {
            if(isCurrent()) ctx->live.unlink(this);   // 아니면 디바이스와 함께 이미 빠지고 GPU 쪽도 놓임
            delete this;
        }

        /// KHR_debug 메시지를 로그로 옮깁니다(동기 출력이라 문제를 일으킨 호출 안에서 불림). 알림 등급은 끕니다(init).
        void APIENTRY debugMessage(GLenum, GLenum type, GLuint id, GLenum severity, GLsizei, const GLchar* message, const void*) {
            if(ctx) ++ctx->debugMessages;
            const char* level = severity == GL_DEBUG_SEVERITY_HIGH ? "high" : severity == GL_DEBUG_SEVERITY_MEDIUM ? "medium" : "low";
            // 오류 종류(GL_DEBUG_TYPE_ERROR)는 엔진이 막지 못한 잘못된 사용이므로 알리고 셉니다(gfxValidationErrorCount — gputest 가 실패로 봄). 나머지는 로그만.
            if(type == GL_DEBUG_TYPE_ERROR) YR_GFX_VALIDATION_ERROR("GL debug:", level, "type", type, "id", id, message);
            else LOGWITH("GL debug:", level, "type", type, "id", id, message);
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
        Window& w = Window::getMainWindow();
        if(!w.isValid()) return false;
        w.setMainThread();
        if(!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
            LOGWITH("Failed to load GL functions");
            return false;
        }
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if(major < 4 || (major == 4 && minor < 6)) {   // 4.0 경로는 남기지 않습니다(spec-04e). 창 생성이 4.6 을 요구하므로 보통 여기 오지 않음
            LOGWITH("GL 4.6 is required, got", major, ".", minor);
            return false;
        }
        // 4.1 이후 코어 함수는 glad 가 확장 이름으로만 읽습니다(4.0 + 확장으로 만든 glad). 드라이버가 그 확장을 목록에 두지 않으면
        // 비어 있으므로 쓰는 것을 다 확인합니다.
        const struct { const void* fn; const char* name; } required[] = {
            { reinterpret_cast<const void*>(glad_glClipControl), "glClipControl" },
            { reinterpret_cast<const void*>(glad_glCreateBuffers), "glCreateBuffers" },
            { reinterpret_cast<const void*>(glad_glNamedBufferStorage), "glNamedBufferStorage" },
            { reinterpret_cast<const void*>(glad_glNamedBufferSubData), "glNamedBufferSubData" },
            { reinterpret_cast<const void*>(glad_glInvalidateBufferData), "glInvalidateBufferData" },
            { reinterpret_cast<const void*>(glad_glCreateTextures), "glCreateTextures" },
            { reinterpret_cast<const void*>(glad_glTextureStorage2D), "glTextureStorage2D" },
            { reinterpret_cast<const void*>(glad_glTextureSubImage2D), "glTextureSubImage2D" },
            { reinterpret_cast<const void*>(glad_glTextureSubImage3D), "glTextureSubImage3D" },
            { reinterpret_cast<const void*>(glad_glBindTextureUnit), "glBindTextureUnit" },
            { reinterpret_cast<const void*>(glad_glCreateSamplers), "glCreateSamplers" },
            { reinterpret_cast<const void*>(glad_glGetInternalformativ), "glGetInternalformativ" },
            { reinterpret_cast<const void*>(glad_glCreateVertexArrays), "glCreateVertexArrays" },
            { reinterpret_cast<const void*>(glad_glVertexArrayVertexBuffer), "glVertexArrayVertexBuffer" },
            { reinterpret_cast<const void*>(glad_glVertexArrayElementBuffer), "glVertexArrayElementBuffer" },
            { reinterpret_cast<const void*>(glad_glVertexArrayAttribFormat), "glVertexArrayAttribFormat" },
            { reinterpret_cast<const void*>(glad_glVertexArrayAttribIFormat), "glVertexArrayAttribIFormat" },
            { reinterpret_cast<const void*>(glad_glVertexArrayAttribBinding), "glVertexArrayAttribBinding" },
            { reinterpret_cast<const void*>(glad_glVertexArrayBindingDivisor), "glVertexArrayBindingDivisor" },
            { reinterpret_cast<const void*>(glad_glEnableVertexArrayAttrib), "glEnableVertexArrayAttrib" },
            { reinterpret_cast<const void*>(glad_glCreateFramebuffers), "glCreateFramebuffers" },
            { reinterpret_cast<const void*>(glad_glNamedFramebufferTexture), "glNamedFramebufferTexture" },
            { reinterpret_cast<const void*>(glad_glNamedFramebufferDrawBuffers), "glNamedFramebufferDrawBuffers" },
            { reinterpret_cast<const void*>(glad_glNamedFramebufferReadBuffer), "glNamedFramebufferReadBuffer" },
            { reinterpret_cast<const void*>(glad_glNamedFramebufferDrawBuffer), "glNamedFramebufferDrawBuffer" },
            { reinterpret_cast<const void*>(glad_glCheckNamedFramebufferStatus), "glCheckNamedFramebufferStatus" },
            { reinterpret_cast<const void*>(glad_glClearNamedFramebufferfv), "glClearNamedFramebufferfv" },
            { reinterpret_cast<const void*>(glad_glClearNamedFramebufferfi), "glClearNamedFramebufferfi" },
            { reinterpret_cast<const void*>(glad_glClearNamedFramebufferuiv), "glClearNamedFramebufferuiv" },
            { reinterpret_cast<const void*>(glad_glClearNamedFramebufferiv), "glClearNamedFramebufferiv" },
            { reinterpret_cast<const void*>(glad_glInvalidateNamedFramebufferData), "glInvalidateNamedFramebufferData" },
            { reinterpret_cast<const void*>(glad_glBlitNamedFramebuffer), "glBlitNamedFramebuffer" },
            { reinterpret_cast<const void*>(glad_glViewportIndexedf), "glViewportIndexedf" },
            { reinterpret_cast<const void*>(glad_glDrawArraysInstancedBaseInstance), "glDrawArraysInstancedBaseInstance" },
            { reinterpret_cast<const void*>(glad_glDrawElementsInstancedBaseVertexBaseInstance), "glDrawElementsInstancedBaseVertexBaseInstance" },
            { reinterpret_cast<const void*>(glad_glDispatchCompute), "glDispatchCompute" },
            { reinterpret_cast<const void*>(glad_glDrawArraysIndirect), "glDrawArraysIndirect" },
            { reinterpret_cast<const void*>(glad_glDrawElementsIndirect), "glDrawElementsIndirect" },
            { reinterpret_cast<const void*>(glad_glMultiDrawArraysIndirect), "glMultiDrawArraysIndirect" },
            { reinterpret_cast<const void*>(glad_glMultiDrawElementsIndirect), "glMultiDrawElementsIndirect" },
            { reinterpret_cast<const void*>(glad_glMultiDrawArraysIndirectCount), "glMultiDrawArraysIndirectCount" },
            { reinterpret_cast<const void*>(glad_glMultiDrawElementsIndirectCount), "glMultiDrawElementsIndirectCount" },
            { reinterpret_cast<const void*>(glad_glDispatchComputeIndirect), "glDispatchComputeIndirect" },
            { reinterpret_cast<const void*>(glad_glMemoryBarrier), "glMemoryBarrier" },
            { reinterpret_cast<const void*>(glad_glBindImageTexture), "glBindImageTexture" },
            { reinterpret_cast<const void*>(glad_glShaderStorageBlockBinding), "glShaderStorageBlockBinding" },
            { reinterpret_cast<const void*>(glad_glGetProgramResourceIndex), "glGetProgramResourceIndex" },
            { reinterpret_cast<const void*>(glad_glProgramUniform1i), "glProgramUniform1i" },
            { reinterpret_cast<const void*>(glad_glClearTexImage), "glClearTexImage" },
            { reinterpret_cast<const void*>(glad_glGetTextureSubImage), "glGetTextureSubImage" },
            { reinterpret_cast<const void*>(glad_glCopyImageSubData), "glCopyImageSubData" },
            { reinterpret_cast<const void*>(glad_glCopyNamedBufferSubData), "glCopyNamedBufferSubData" },
            { reinterpret_cast<const void*>(glad_glMapNamedBufferRange), "glMapNamedBufferRange" },
            { reinterpret_cast<const void*>(glad_glUnmapNamedBuffer), "glUnmapNamedBuffer" },
            { reinterpret_cast<const void*>(glad_glTextureStorage2DMultisample), "glTextureStorage2DMultisample" },
        };
        for(const auto& r : required) {
            if(!r.fn) {
                LOGWITH("GL 4.6 function not loaded (the driver does not list its extension):", r.name);
                return false;
            }
        }

        // 아래가 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다(실패하면 ctx 만 비우고 owner 가 정리).
        auto owner = makeUnique<GLContext>();
        ctx = owner.get();
        ctx->generation = ++lastGeneration;

        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &ctx->maxTextureSize);
        glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE, &ctx->maxCubeSize);
        glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &ctx->maxArrayLayers);
        glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &ctx->max3DSize);
        glGetIntegerv(GL_MAX_FRAMEBUFFER_WIDTH, &ctx->maxFramebufferWidth);
        glGetIntegerv(GL_MAX_FRAMEBUFFER_HEIGHT, &ctx->maxFramebufferHeight);
        glGetIntegerv(GL_MAX_SAMPLES, &ctx->maxSamples);
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &ctx->uboAlignment);
        glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &ctx->maxUboSize);
        glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &ctx->maxUboBindings);
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &ctx->maxUnits);
        glGetIntegerv(GL_MAX_VERTEX_UNIFORM_BLOCKS, &ctx->maxStageUbos[0]);
        glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_BLOCKS, &ctx->maxStageUbos[1]);
        glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &ctx->maxStageUnits[0]);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &ctx->maxStageUnits[1]);
        glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &ctx->maxVertexAttribs);
        glGetIntegerv(GL_MAX_VERTEX_ATTRIB_STRIDE, &ctx->maxAttribStride);
        glGetIntegerv(GL_MAX_VERTEX_ATTRIB_RELATIVE_OFFSET, &ctx->maxAttribOffset);
        glGetIntegerv(GL_MAX_DUAL_SOURCE_DRAW_BUFFERS, &ctx->maxDualSource);
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &ctx->maxAnisotropy);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &ctx->ssboAlignment);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &ctx->maxSsboSize);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &ctx->maxSsboBindings);
        glGetIntegerv(GL_MAX_IMAGE_UNITS, &ctx->maxImageUnits);
        glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &ctx->maxStageSsbos[0]);
        glGetIntegerv(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &ctx->maxStageSsbos[1]);
        glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &ctx->maxStageSsbos[2]);
        glGetIntegerv(GL_MAX_VERTEX_IMAGE_UNIFORMS, &ctx->maxStageImages[0]);
        glGetIntegerv(GL_MAX_FRAGMENT_IMAGE_UNIFORMS, &ctx->maxStageImages[1]);
        glGetIntegerv(GL_MAX_COMPUTE_IMAGE_UNIFORMS, &ctx->maxStageImages[2]);
        glGetIntegerv(GL_MAX_COMPUTE_UNIFORM_BLOCKS, &ctx->maxStageUbos2);
        glGetIntegerv(GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS, &ctx->maxStageUnits2);
        for(GLuint i = 0; i < 3; ++i) glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &ctx->maxWorkGroups[i]);
        if(ctx->ssboAlignment <= 0) ctx->ssboAlignment = 256;
        ctx->maxSsboBindings = yr::min<GLint>(ctx->maxSsboBindings, BindCache::STORAGE_POINTS);
        ctx->maxImageUnits = yr::min<GLint>(ctx->maxImageUnits, BindCache::IMAGE_UNITS);
        if(ctx->uboAlignment <= 0) ctx->uboAlignment = 256;
        if(ctx->maxAnisotropy < 1.0f) ctx->maxAnisotropy = 1.0f;
        // ---- 장치 한도 표(spec-19 GfxLimits). 생성·기록 검사가 이 칸을 봅니다 ----
        {
            GfxLimits& g = ctx->gfxLimits;
            g = GfxLimits{};
            GLint64 ssboBlock = 0;
            glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &ssboBlock);   // 2^31 을 넘을 수 있어 64 비트로
            g.maxStorageBufferBinding = uint64_t(yr::max<GLint64>(ssboBlock, 0));
            g.maxStorageBufferTotal = UINT32_MAX;   // 엔진의 버퍼 크기 상한(GL 에는 질의가 없음)
            g.maxUniformBufferBinding = uint32_t(yr::max(ctx->maxUboSize, 0));
            g.minStorageBufferOffsetAlignment = uint32_t(ctx->ssboAlignment);
            g.minUniformBufferOffsetAlignment = uint32_t(ctx->uboAlignment);
            g.maxTexture2D = uint32_t(yr::max(ctx->maxTextureSize, 0));
            g.maxTexture3D = uint32_t(yr::max(ctx->max3DSize, 0));
            g.maxTextureCube = uint32_t(yr::max(ctx->maxCubeSize, 0));
            g.maxTextureArrayLayers = uint32_t(yr::max(ctx->maxArrayLayers, 0));
            g.maxTargetWidth = uint32_t(yr::max(yr::min(ctx->maxTextureSize, ctx->maxFramebufferWidth), 0));   // 타깃은 텍스처이기도 함
            g.maxTargetHeight = uint32_t(yr::max(yr::min(ctx->maxTextureSize, ctx->maxFramebufferHeight), 0));
            for(uint32_t samples = 1; samples <= 8; samples *= 2) {   // GL_MAX_SAMPLES 까지(포맷마다는 GL_SAMPLES — supportsFormat)
                if(GLint(samples) <= yr::max(ctx->maxSamples, 1)) {
                    g.colorSampleCounts |= samples;
                    g.depthSampleCounts |= samples;
                }
            }
            GLint workSize[3]{}, invocations = 0, shared = 0;
            for(GLuint i = 0; i < 3; ++i) glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, i, &workSize[i]);
            glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
            glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &shared);
            for(uint32_t a = 0; a < 3; ++a) {
                g.maxDispatchGroups[a] = uint32_t(yr::max(ctx->maxWorkGroups[a], 0));
                g.maxWorkgroupSize[a] = uint32_t(yr::max(workSize[a], 0));
            }
            g.maxWorkgroupInvocations = uint32_t(yr::max(invocations, 0));
            g.maxWorkgroupSharedBytes = uint32_t(yr::max(shared, 0));
            g.maxAnisotropy = yr::max(1u, uint32_t(ctx->maxAnisotropy));
            g.maxVertexAttributes = uint32_t(yr::max(ctx->maxVertexAttribs, 0));
            g.maxVertexStride = uint32_t(yr::max(ctx->maxAttribStride, 0));
            g.maxDrawIndirectCount = uint32_t(INT32_MAX);   // drawcount 는 GLsizei(spec-34 IBb)
            {   // 시험용 YR_INDIRECT_FALLBACK=1: 다중·개수를 끔
#if defined(_MSC_VER)
                char* e = nullptr;
                size_t len = 0;
                ctx->indirectFallback = _dupenv_s(&e, &len, "YR_INDIRECT_FALLBACK") == 0 && e && e[0] == '1';
                std::free(e);
#else
                const char* e = std::getenv("YR_INDIRECT_FALLBACK");
                ctx->indirectFallback = e && e[0] == '1';
#endif
                if(ctx->indirectFallback) LOGWITH("YR_INDIRECT_FALLBACK: multi-draw and count-buffer indirect draws use the fallback");
            }
        }
        // 구운 규칙의 지점·유닛이 들어가는가(4.6 최소 보장 84·80 이면 늘 들어감)
        if(ctx->maxUboBindings < GLint(BindCache::UBO_POINTS) || ctx->maxUnits < GLint(BindCache::UNITS)) {
            LOGWITH("GL limits are below the binding rule: uniform buffer bindings", ctx->maxUboBindings, "texture units", ctx->maxUnits);
            ctx = nullptr;
            return false;
        }

        GLint flags = 0;
        glGetIntegerv(GL_CONTEXT_FLAGS, &flags);
        if((flags & GL_CONTEXT_FLAG_DEBUG_BIT) && glad_glDebugMessageCallback && glad_glDebugMessageControl) {
            glEnable(GL_DEBUG_OUTPUT);
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            glDebugMessageCallback(debugMessage, nullptr);
            glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DEBUG_SEVERITY_NOTIFICATION, 0, nullptr, GL_FALSE);
        }

        glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
        glEnable(GL_SCISSOR_TEST);
        glDisable(GL_DITHER);   // 기본 켜짐(GL 1.0 유산). 다른 백엔드엔 디더가 없어 끔 — 구현에 따라 8비트 지우기·쓰기를 흩뜨림(GLES 절과 같음)
        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);   // 원본 행 사이에 패딩 없음(yr_gfx_resource.h)
        glPixelStorei(GL_PACK_ALIGNMENT, 1);     // 읽기(복사·읽기 절)도 행 사이 패딩 없이 꽉 채움

        glCreateBuffers(1, &ctx->pushBuffer);
        glNamedBufferStorage(ctx->pushBuffer, SHADER_PUSH_CONSTANT_MAX, nullptr, GL_DYNAMIC_STORAGE_BIT);
        glBindBufferBase(GL_UNIFORM_BUFFER, SHADER_GL_PUSH_BINDING, ctx->pushBuffer);
        ctx->pushDirty = true;

        LOGWITH("GL", reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
            "debug", (flags & GL_CONTEXT_FLAG_DEBUG_BIT) != 0, "ubo align", ctx->uboAlignment, "ubo bindings", ctx->maxUboBindings,
            "texture units", ctx->maxUnits, "dual source", ctx->maxDualSource);
        owner.release();
#if YR_GPU_PROFILE
        {   // GPU 측정 모듈에 GL 함수 주소 얻기(주 컨텍스트가 현재 — spec-29 GT ②a)
            GpuProfileHost host;
            host.glGetProcAddress = [](const char* name) -> void* { return reinterpret_cast<void*>(glfwGetProcAddress(name)); };
            detail::gpuProfileDeviceCreated(host);
        }
#endif
        YR_CAPTURE(detail::gpuCaptureReadNow = captureTouched; detail::gpuCaptureMeshSize = captureMeshSize;)
        return true;
    }

    void Graphics::free() {
        if(!ctx) return;
        // 기다리던 읽기는 꼭 한 번 콜백합니다: 유휴를 기다려 끝난 것은 결과와 함께.
        glFinish();
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의를 컨텍스트보다 먼저(spec-29 GT ②a)
        ctx->releaseResources();
        if(glad_glDebugMessageCallback) glDebugMessageCallback(nullptr, nullptr);
        LOGWITH("GL debug messages:", ctx->debugMessages);
        delete ctx;
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        if(ctx) glFinish();
    }

    // =====================================================================
    // 리소스 (spec-04e G4b-1: G2b~G2g 를 따라감, DSA)
    // =====================================================================
    //
    // 만드는 즉시 내용이 들어갑니다(업로드 묶음은 할 일이 없고 isUploaded 는 늘 true). 저장소는 불변(glNamedBufferStorage)이고,
    // 갱신 가능한 버퍼는 DYNAMIC_STORAGE 로 만들어 glNamedBufferSubData 로 고칩니다. GPU 가 아직 읽는 중에 고쳐도 드라이버가 이름 바꾸기·
    // 복사를 맡습니다(D3D11 의 WRITE_DISCARD 와 같은 자리, 사용자 2026-10-24). 생성 실패는 직전 오류를 비운 뒤 glGetError 로 봅니다.

    namespace {
        struct GLFormat {
            GLenum internal;   // 저장소 포맷
            GLenum format;     // 올릴 때 성분 배치
            GLenum type;       // 올릴 때 성분 타입
        };

        /// 엔진 포맷 → GL 포맷. BGRA8 은 저장소가 RGBA8 이고 올릴 때만 GL_BGRA 로 바꿔 읽습니다. NONE·열거형 밖이면 internal 이 0.
        /// 압축 포맷은 internal 만 쓰고(glCompressedTextureSubImage*), BC 는 코어(RGTC 3.0·BPTC 4.2), ETC2·EAC 는 코어 4.3,
        /// ASTC 는 KHR_texture_compression_astc_ldr 입니다. 장치가 되는지는 glGetInternalformativ 가 답합니다.
        GLFormat toGLFormat(TextureFormat format) {
            switch(format) {
                case TextureFormat::NONE: return { 0, 0, 0 };
                case TextureFormat::RGBA8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
                case TextureFormat::RGBA8_SRGB: return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE };
                case TextureFormat::BGRA8_UNORM: return { GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE };
                case TextureFormat::BGRA8_SRGB: return { GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE };
                case TextureFormat::R8_UNORM: return { GL_R8, GL_RED, GL_UNSIGNED_BYTE };
                case TextureFormat::RG8_UNORM: return { GL_RG8, GL_RG, GL_UNSIGNED_BYTE };
                case TextureFormat::RGBA16_FLOAT: return { GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT };
                case TextureFormat::RG16_FLOAT: return { GL_RG16F, GL_RG, GL_HALF_FLOAT };
                case TextureFormat::R32_FLOAT: return { GL_R32F, GL_RED, GL_FLOAT };
                case TextureFormat::R32_UINT: return { GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT };
                case TextureFormat::R32_SINT: return { GL_R32I, GL_RED_INTEGER, GL_INT };
                case TextureFormat::RG32_UINT: return { GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT };
                case TextureFormat::RGBA32_UINT: return { GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT };
                case TextureFormat::D24_UNORM_S8_UINT: return { GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8 };
                case TextureFormat::D32_FLOAT: return { GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT };
                case TextureFormat::BC4_UNORM: return { GL_COMPRESSED_RED_RGTC1, 0, 0 };
                case TextureFormat::BC7_UNORM: return { GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 0, 0 };
                case TextureFormat::BC7_SRGB: return { GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_ARB, 0, 0 };
                case TextureFormat::EAC_R11_UNORM: return { GL_COMPRESSED_R11_EAC, 0, 0 };
                case TextureFormat::ETC2_RGBA8_UNORM: return { GL_COMPRESSED_RGBA8_ETC2_EAC, 0, 0 };
                case TextureFormat::ETC2_RGBA8_SRGB: return { GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, 0, 0 };
                case TextureFormat::ASTC_4X4_UNORM: return { GL_COMPRESSED_RGBA_ASTC_4x4_KHR, 0, 0 };
                case TextureFormat::ASTC_4X4_SRGB: return { GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR, 0, 0 };
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return { 0, 0, 0 };
        }

        /// Mesh·UniformBuffer·StorageBuffer 공용.
        /// 메시: 정점(+ 4 바이트 정렬한 인덱스) 한 버퍼. VAO 에서 정점 버퍼와 인덱스 버퍼로 같은 것을 묶습니다.
        /// 저장 버퍼(G5e): 동적이면 칸마다 GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT 로 정렬한 칸 전부이고, 그리기·디스패치 때
        ///   glBindBufferRange 로 고른 칸을 묶습니다(동적 UBO 와 같음). 갱신은 UBO 와 같이 그 범위만 glNamedBufferSubData.
        /// 유니폼 버퍼: 정적이면 칸 하나(16 의 배수로 늘림), 동적이면 칸마다 GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 로 정렬한 칸 전부.
        ///   동적 UBO 는 그리기 때 glBindBufferRange 로 고른 칸을 그대로 묶으므로(D3D11 11.0 같은 옮기기가 없음) 그림자가 필요 없습니다.
        struct BufferObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint buffer = 0;
            bool fixed = true;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0, vertexCount = 0;
            uint32_t indexSize = 0, indexCapacity = 0, indexCount = 0;
            // 배치(spec-34 IBa): 인덱스가 버퍼 맨 앞이고 정점이 그 뒤(4 바이트 정렬)입니다. 간접 인덱스 그리기(glDrawElementsIndirect)는
            // 인자의 firstIndex 를 요소 버퍼 바이트 0 부터 세고 묶기에 오프셋이 없어서입니다(다른 백엔드는 정점 먼저 — 묶기에 오프셋이 있음).
            uint32_t indexOffset = 0;   // 인덱스 영역 시작. GL 은 늘 0
            uint32_t vertexOffset = 0;  // 정점 영역 시작(인덱스가 있으면 인덱스 뒤 4 바이트 정렬, 없으면 0)
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            uint32_t bindSize = 0;      // 동적 UBO 칸을 묶을 크기(칸 크기를 16 의 배수로, 칸 간격 이하)
            bool dynamic = false;
            // 저장 버퍼
            bool storage = false;
            bool writable = false;
            bool indirect = false;      // 간접 인자로 읽을 수 있음(DRAW_INDIRECT·DISPATCH_INDIRECT 버퍼로 묶음, spec-34 IBa)

            ~BufferObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(buffer) glDeleteBuffers(1, &buffer);
                buffer = 0;
            }
        };
    }

    void Graphics::beginUploadBatch() {}   // GL 은 만드는 즉시 내용이 들어갑니다
    void Graphics::endUploadBatch() {}

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
        const size_t indexBytes = size_t(b->indexSize) * b->indexCapacity;
        size_t size = 0;
        if(o.gpuWritable) {
            // 컴퓨트가 쓰는 메시(spec-58 AN4): 셰이더가 MeshByteLayout 대로 쓰므로 정점 먼저, 그 뒤 4 바이트로 올린 인덱스(Graphics::meshStorage
            // 가 같은 버퍼를 쓰는 저장 칸 하나로). 크기는 4 의 배수.
            b->vertexOffset = 0;
            b->indexOffset = static_cast<uint32_t>((vertexBytes + 3) / 4 * 4);
            size = (b->indexOffset + indexBytes + 3) / 4 * 4;
            if(size > ctx->gfxLimits.maxStorageBufferBinding) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
                return {};
            }
            b->storage = true;
            b->writable = true;
            b->elementSize = b->elementStride = b->bindSize = uint32_t(size);
            b->elementCount = 1;
        }
        else {
            b->indexOffset = 0;
            b->vertexOffset = static_cast<uint32_t>((indexBytes + 3) / 4 * 4);
            size = b->vertexOffset + vertexBytes;
        }
        b->vertexCount = o.vertices || o.gpuWritable ? o.vertexCount : 0;
        b->indexCount = o.indices || (o.gpuWritable && indexed) ? o.indexCount : 0;   // gpuWritable 은 컴퓨트가 쓰니 가득으로 셈

        // 처음 내용(고정이면 필수). 인덱스와 정점을 한 덩어리로 모읍니다(보통은 인덱스 먼저 — BufferObject 의 배치).
        Array<uint8_t> bytes;
        if(o.vertices || o.gpuWritable) {   // gpuWritable 이고 vertices 가 없으면 정점 자리는 0
            bytes.assign(size, 0);
            if(o.vertices) std::memcpy(bytes.data() + b->vertexOffset, o.vertices, vertexBytes);
            if(o.indices) std::memcpy(bytes.data() + b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
        }
        while(glGetError() != GL_NO_ERROR) {}
        glCreateBuffers(1, &b->buffer);
        glNamedBufferStorage(b->buffer, GLsizeiptr(size), bytes.empty() ? nullptr : bytes.data(), o.fixed ? 0 : GL_DYNAMIC_STORAGE_BIT);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 이름은 b 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        Mesh created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Mesh::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
    }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("vertexCount", vertexCount).uintArg("indexCount", indexCount);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        // 내용을 통째로 바꾸므로 먼저 버립니다(드라이버가 GPU 가 읽는 옛 내용을 기다리지 않고 새 메모리를 줄 수 있음)
        glInvalidateBufferData(b->buffer);
        if(vertexCount) glNamedBufferSubData(b->buffer, b->vertexOffset, GLsizeiptr(b->vertexStride) * vertexCount, vertices);
        if(indexCount) glNamedBufferSubData(b->buffer, b->indexOffset, GLsizeiptr(b->indexSize) * indexCount, indices);
        b->vertexCount = vertexCount;
        b->indexCount = indexCount;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || (vertexCount && !vertices) || (indexCount && !indices)
            || (vertexCount && (vertexCount > b->vertexCount || firstVertex > b->vertexCount - vertexCount))
            || (indexCount && (indexCount > b->indexCount || firstIndex > b->indexCount - indexCount))) return false;
        // 바꾸지 않은 부분은 그대로 남아야 하므로 버리지 않고 그 범위만 씁니다(UniformBuffer::update 와 같음)
        if(vertexCount) glNamedBufferSubData(b->buffer, GLintptr(b->vertexOffset) + GLintptr(b->vertexStride) * firstVertex, GLsizeiptr(b->vertexStride) * vertexCount, vertices);
        if(indexCount) glNamedBufferSubData(b->buffer, GLintptr(b->indexOffset) + GLintptr(b->indexSize) * firstIndex, GLsizeiptr(b->indexSize) * indexCount, indices);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        auto b = static_cast<const BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        return true;   // 만드는 즉시 들어감
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.size > ctx->gfxLimits.maxUniformBufferBinding) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        const uint32_t align = ctx->gfxLimits.minUniformBufferOffsetAlignment;
        const uint32_t padded = (o.size + 15) / 16 * 16;   // std140 블록 크기는 16 의 배수
        b->elementStride = o.dynamic ? (o.size + align - 1) / align * align : padded;
        b->elementCount = o.count;
        b->bindSize = yr::min(padded, b->elementStride);
        const size_t size = size_t(b->elementStride) * o.count;
        if(size > UINT32_MAX) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }
        // 처음 내용: initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride. 없으면 0
        Array<uint8_t> init(size, 0);
        if(o.initialData) {
            for(uint32_t i = 0; i < o.count; ++i) {
                std::memcpy(init.data() + size_t(b->elementStride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
            }
        }
        while(glGetError() != GL_NO_ERROR) {}
        glCreateBuffers(1, &b->buffer);
        glNamedBufferStorage(b->buffer, GLsizeiptr(size), init.data(), o.fixed ? 0 : GL_DYNAMIC_STORAGE_BIT);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        UniformBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void UniformBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
    }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        // 바꾸지 않은 부분은 그대로 남아야 하므로 버리지 않고 그 범위만 씁니다(이전 내용을 읽는 그리기는 드라이버가 지켜 줌)
        glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * index + offset, size, data);
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool UniformBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        // update 와 같이 그 범위만 씁니다. 원본 간격이 칸 간격과 같으면 한 번, 다르면 칸마다
        const auto src = static_cast<const uint8_t*>(data);
        if(srcStride == b->elementStride) {
            glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * first, GLsizeiptr(b->elementStride) * (count - 1) + b->elementSize, src);
            return true;
        }
        for(uint32_t i = 0; i < count; ++i) {
            glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * (first + i), b->elementSize, src + size_t(srcStride) * i);
        }
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        auto b = static_cast<const BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        return true;
    }

    // ---- 저장 버퍼 (spec-04j G5e) -----------------------------------------------------------------

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
        const uint32_t align = ctx->gfxLimits.minStorageBufferOffsetAlignment;
        b->elementStride = o.dynamic ? (o.size + align - 1) / align * align : o.size;
        b->elementCount = o.count;
        b->bindSize = o.size;
        const size_t size = size_t(b->elementStride) * o.count;
        if(uint64_t(size) > ctx->gfxLimits.maxStorageBufferTotal) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
            return {};
        }
        // 처음 내용: initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride. 없으면 0
        Array<uint8_t> init(size, 0);
        if(o.initialData) {
            for(uint32_t i = 0; i < o.count; ++i) {
                std::memcpy(init.data() + size_t(b->elementStride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
            }
        }
        while(glGetError() != GL_NO_ERROR) {}
        glCreateBuffers(1, &b->buffer);
        glNamedBufferStorage(b->buffer, GLsizeiptr(size), init.data(), o.fixed ? 0 : GL_DYNAMIC_STORAGE_BIT);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        StorageBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void StorageBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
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
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * index + offset, size, data);   // UniformBuffer::update 와 같음
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool StorageBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        if(b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        // UniformBuffer::updateRange 와 같음
        const auto src = static_cast<const uint8_t*>(data);
        if(srcStride == b->elementStride) {
            glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * first, GLsizeiptr(b->elementStride) * (count - 1) + b->elementSize, src);
            YR_CAPTURE(cap.sent();)
            return true;
        }
        for(uint32_t i = 0; i < count; ++i) {
            glNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * (first + i), b->elementSize, src + size_t(srcStride) * i);
        }
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool StorageBuffer::isUploaded() const {
        auto b = static_cast<const BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return false;
        }
        return true;
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04e G4b-1, G2d 를 따라감)
    // =====================================================================

    namespace {
        struct SamplerObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint sampler = 0;
            SamplerCreationOptions options;   // 같은 옵션이면 이 객체를 다시 씀

            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(sampler) glDeleteSamplers(1, &sampler);
                sampler = 0;
            }
        };

        /// 텍스처. 렌더 타깃이면 sampledAfter 일 때만 sampled 가 참이고(세트에 넣을 수 있음), 첨부는 패스의 FBO 가 합니다.
        /// 저장 텍스처(G5e)는 이미지 유닛에 저장소 포맷 그대로 묶습니다(glBindImageTexture).
        struct TextureObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint texture = 0;
            uint32_t width = 0, height = 0;
            bool sampled = false;
            bool storage = false;
            bool layered = false;      // TEXTURE_3D(이미지 유닛에 layered 로 묶음, 복사·읽기 원본 아님)
            bool arrayType = false;    // TEXTURE_2D_ARRAY(이미지 유닛에 layered 로 묶음, image2DArray 대조 — spec-04r G10)
            uint32_t mipLevels = 1;
            uint32_t layers = 1, depth = 1;   // 층 수(배열)·z 칸 수(3D) — 복사 원본의 범위(spec-04r G10b)
            TextureFormat engineFormat = TextureFormat::NONE;   // 저장 텍스처 자리의 포맷 한정자와 대조
            GLenum internalFormat = 0;
            bool keptSamples = false;  // 패스의 MSAA 본체(GL_TEXTURE_2D_MULTISAMPLE)를 keepSamples 로 만듦(LOAD·공유 가능, spec-04q G9b)
            bool renderTarget = false; // TextureCreationOptions::renderTarget(spec-38 GB①) — 패스 FBO 에 (layer, mip) 하나를 붙임
            bool cubeType = false;     // CUBE(층 6 — 면을 층으로 붙임)
            bool generateMips = false; // TextureCreationOptions::generateMips(spec-38 GB②) — TransferPass::generateMips 를 받음
            bool updatable = false;    // TextureCreationOptions::updatable(spec-38 GB③) — Texture::updateRegion 을 받음
            bool stencilSampledAfter = false;   // TextureCreationOptions::stencilSampledAfter(spec-38 GB④) — Texture::stencil() 을 받음
            /// 스텐실 보기(spec-38 GB④): texture 는 owner 의 텍스처 뷰(glTextureView — 모든 층·밉, GL_DEPTH_STENCIL_TEXTURE_MODE 가
            /// GL_STENCIL_INDEX 라 usampler 가 스텐실을 .r 로 읽음)이고 이 객체가 그 이름을 지웁니다. owner 의 참조를 쥐어 원래 텍스처가 함께 삽니다.
            /// 세트에는 정수(UINT) 텍스처로 들어갑니다.
            bool stencilOnly = false;
            Texture owner;
            /// 이 텍스처의 스텐실 보기(Texture::stencil 이 처음에 만들고 다시 돌려줌). 참조를 쥐지 않습니다(보기가 이것을 쥐므로 고리) —
            /// 보기의 마지막 참조가 놓일 때 Texture::disposeValue 가 비웁니다.
            TextureObject* stencilView = nullptr;
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠

            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(texture) glDeleteTextures(1, &texture);
                texture = 0;
            }
        };

        /// owner(D24S8 불변 저장소, 표본 1 — 패스의 깊이 타깃이나 stencilSampledAfter 텍스처)의 스텐실 보기(spec-38 GB④). 뷰 종류는 owner 가
        /// 2D 면 2D, 2D 배열·큐브면 2D 배열(큐브는 면 6 층 — 정수 텍스처는 HLSL·WGSL 에서 큐브로 읽을 길이 없어 모든 백엔드가 같은 꼴),
        /// 기본 샘플러는 가장 가까운 점(정수 — 거르는 샘플러면 불완전). 참조 하나를 든 객체를 돌려주고(부르는 쪽이
        /// Texture 로 감쌈), 실패하면 nullptr(결과는 남김).
        TextureObject* createStencilView(const Texture& owner) {
            auto ot = static_cast<const TextureObject*>(owner.get());
            auto t = makeUnique<TextureObject>();
            t->width = ot->width;
            t->height = ot->height;
            t->mipLevels = ot->mipLevels;
            t->layers = ot->layers;
            t->arrayType = ot->arrayType || ot->layers > 1;   // 큐브도 2D 배열
            t->internalFormat = ot->internalFormat;
            t->engineFormat = ot->engineFormat;
            t->sampled = true;
            t->stencilOnly = true;
            t->owner = owner;
            t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{ Filter::NEAREST, Filter::NEAREST, Filter::NEAREST });
            if(!t->defaultSampler) return nullptr;   // 결과는 createSampler 가 남김
            while(glGetError() != GL_NO_ERROR) {}
            // 뷰 이름은 glGenTextures 로(glCreateTextures 로 만든 이름은 glTextureView 가 받지 않음 — TransferPass::generateMips 와 같음)
            glGenTextures(1, &t->texture);
            const GLenum target = t->arrayType ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
            glTextureView(t->texture, target, ot->texture, ot->internalFormat, 0, ot->mipLevels, 0, ot->layers);
            glTextureParameteri(t->texture, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
            const GLenum err = glGetError();
            if(err != GL_NO_ERROR) {   // 만든 이름은 t 의 소멸자가 지움
                detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.maxAnisotropy == 0 || !(o.minLod <= o.maxLod)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 같은 옵션이면 있는 것을 돌려줍니다(엔진의 합치기). 만드는 쪽이 카운터를 올려서 넘깁니다.
        for(GLObject* v : ctx->samplers) {
            auto s = static_cast<SamplerObject*>(v);
            if(s->options == o) {
                ++s->refs;
                detail::setGfxResult(GfxResult::OK);
                Sampler created(s);
                YR_CAPTURE(cap.resourceArg("resource", created).sent();)
                return created;
            }
        }

        // 열거형 → GL 값 표. 칸 수는 열거형의 마지막 값으로 맞춥니다. 축소 필터는 [축소][밉] 조합입니다.
        constexpr GLenum MAG_FILTERS[] = { GL_NEAREST, GL_LINEAR };
        constexpr GLenum MIN_FILTERS[2][2] = { { GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR }, { GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR } };
        constexpr GLenum ADDRESS_MODES[] = { GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE };
        constexpr GLenum COMPARE_OPS[] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
        static_assert(std::size(MAG_FILTERS) == static_cast<size_t>(Filter::LINEAR) + 1, "Filter");
        static_assert(std::size(ADDRESS_MODES) == static_cast<size_t>(AddressMode::CLAMP_TO_EDGE) + 1, "AddressMode");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        if(static_cast<size_t>(o.magFilter) >= std::size(MAG_FILTERS) || static_cast<size_t>(o.minFilter) >= std::size(MAG_FILTERS)
            || static_cast<size_t>(o.mipFilter) >= std::size(MAG_FILTERS)
            || static_cast<size_t>(o.addressU) >= std::size(ADDRESS_MODES) || static_cast<size_t>(o.addressV) >= std::size(ADDRESS_MODES)
            || static_cast<size_t>(o.addressW) >= std::size(ADDRESS_MODES)
            || (o.compare && static_cast<size_t>(o.compareOp) >= std::size(COMPARE_OPS))) {
            YR_DEBUG_ALERT("enum value out of range in SamplerCreationOptions");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto s = makeUnique<SamplerObject>();
        s->options = o;
        while(glGetError() != GL_NO_ERROR) {}
        glCreateSamplers(1, &s->sampler);
        const GLuint g = s->sampler;
        glSamplerParameteri(g, GL_TEXTURE_MAG_FILTER, GLint(MAG_FILTERS[static_cast<size_t>(o.magFilter)]));
        glSamplerParameteri(g, GL_TEXTURE_MIN_FILTER, GLint(MIN_FILTERS[static_cast<size_t>(o.minFilter)][static_cast<size_t>(o.mipFilter)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_S, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressU)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_T, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressV)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_R, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressW)]));
        glSamplerParameterf(g, GL_TEXTURE_MIN_LOD, o.minLod);
        glSamplerParameterf(g, GL_TEXTURE_MAX_LOD, o.maxLod);
        // 이방성은 장치 상한으로 줄입니다(4.6 코어). 필터는 주어진 대로 둡니다(Vulkan 과 같음).
        glSamplerParameterf(g, GL_TEXTURE_MAX_ANISOTROPY, float(yr::min(o.maxAnisotropy, ctx->gfxLimits.maxAnisotropy)));
        if(o.compare) {
            glSamplerParameteri(g, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glSamplerParameteri(g, GL_TEXTURE_COMPARE_FUNC, GLint(COMPARE_OPS[static_cast<size_t>(o.compareOp)]));
        }
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        auto s = static_cast<GLObject*>(get());
        if(s->isCurrent()) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(yr::find(v.begin(), v.end(), s));
        }
        s->dispose();
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        const GLFormat format = toGLFormat(o.format);
        const uint32_t blockBytes = formatBytes(o.format);   // 비압축은 텍셀 하나
        const uint32_t blockW = formatBlockWidth(o.format), blockH = formatBlockHeight(o.format);
        const bool compressed = isCompressedFormat(o.format);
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
        if(format.internal == 0 || o.width == 0 || o.height == 0 || (!o.data && !o.storage && !o.renderTarget && !o.updatable)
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
        // 스텐실 읽기(spec-38 GB④): renderTarget 인 D24S8 만(GL_STENCIL_INDEX 텍스처 뷰)
        if(o.stencilSampledAfter && (!o.renderTarget || o.format != TextureFormat::D24_UNORM_S8_UINT)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(o.renderTarget && !supportsFormat(o.format, depthFormat ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, depthFormat ? GfxReason::FORMAT_DEPTH_TARGET : GfxReason::FORMAT_COLOR_TARGET);
            return {};
        }
        // 밉 생성(spec-38 GB②): 2D·큐브·2D 배열, glGenerateTextureMipmap 이 되는 포맷만
        if(o.generateMips && (volume || !supportsFormat(o.format, FormatUsage::GENERATE_MIPS))) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MIP_GENERATION);
            return {};
        }
        if(volume && compressed) {   // 3D 압축은 받지 않음(yr_gfx_resource.h TEXTURE_3D)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        const uint32_t maxDim = cube ? ctx->gfxLimits.maxTextureCube : volume ? ctx->gfxLimits.maxTexture3D : ctx->gfxLimits.maxTexture2D;
        if(o.width > maxDim || o.height > maxDim || (volume && o.depth > maxDim) || (array && o.arrayLayers > ctx->gfxLimits.maxTextureArrayLayers)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_SIZE);
            return {};
        }
        const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : array ? GL_TEXTURE_2D_ARRAY : volume ? GL_TEXTURE_3D : GL_TEXTURE_2D;
        GLint support = GL_NONE;
        glGetInternalformativ(target, format.internal, GL_FRAGMENT_TEXTURE, 1, &support);
        if(support == GL_NONE || !supportsFormat(o.format, FormatUsage::SAMPLED)) {   // 뒤는 ASTC 확장(supportsFormat 주석)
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
        t->sampled = true;
        t->storage = o.storage;
        t->layered = volume;
        t->arrayType = array;
        t->cubeType = cube;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->stencilSampledAfter = o.stencilSampledAfter;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : array ? o.arrayLayers : 1;
        t->depth = volume ? o.depth : 1;
        t->engineFormat = o.format;
        t->internalFormat = format.internal;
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

        // 원본은 면(층)마다 밉 0, 1, … 순서. 큐브는 DSA 에서 층 6 개짜리로 다루므로 면을 z 로 줍니다(배열은 층을 z 로).
        // 행 0 이 GL 의 t = 0 행이 되어, UPPER_LEFT 로 그린 타깃과 같은 행 순서입니다(위에서부터).
        while(glGetError() != GL_NO_ERROR) {}
        glCreateTextures(target, 1, &t->texture);
        if(array) glTextureStorage3D(t->texture, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height), GLsizei(o.arrayLayers));
        else if(volume) glTextureStorage3D(t->texture, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height), GLsizei(o.depth));
        else glTextureStorage2D(t->texture, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height));
        const uint32_t layers = cube ? 6 : array ? o.arrayLayers : 1;
        const bool layered = cube || array;
        const uint8_t* src = static_cast<const uint8_t*>(o.data);
        // 밉 생성(generateMips)이면 원본은 층마다 밉 0 만이고 올린 뒤 glGenerateTextureMipmap 으로 나머지를 채웁니다.
        const uint32_t dataMips = o.generateMips ? 1 : o.mipLevels;
        // 데이터 없는 압축 갱신 가능 텍스처(spec-38 GB③)는 glClearTexImage 를 받지 않아 0 블록을 올립니다(압축은 3D·밉 생성이 없음).
        Array<uint8_t> zeros;
        if(!src && o.updatable && compressed) {
            size_t total = 0;
            for(uint32_t mip = 0; mip < o.mipLevels; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip);
                total += size_t((w + blockW - 1) / blockW) * ((h + blockH - 1) / blockH) * blockBytes;
            }
            zeros.assign(total * layers, uint8_t(0));
            src = zeros.data();
        }
        // 데이터 없는 저장·갱신 가능 텍스처는 모든 밉을 0 으로 시작(spec-04r G10, spec-38 GB③). 그 밖의 패스 타깃은 내용이 정해지지 않음
        for(uint32_t mip = 0; !src && (!o.renderTarget || o.updatable) && mip < o.mipLevels; ++mip) {
            glClearTexImage(t->texture, GLint(mip), format.format, format.type, nullptr);
        }
        if(volume) {   // 밉마다 z 조각을 한 번에(압축 없음)
            for(uint32_t mip = 0; mip < o.mipLevels && src; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip), d = yr::max(1u, o.depth >> mip);
                glTextureSubImage3D(t->texture, GLint(mip), 0, 0, 0, GLsizei(w), GLsizei(h), GLsizei(d), format.format, format.type, src);
                src += size_t(w) * h * d * blockBytes;
            }
        }
        for(uint32_t layer = 0; layer < layers && src && !volume; ++layer) {
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip);
                const size_t bytes = size_t((w + blockW - 1) / blockW) * ((h + blockH - 1) / blockH) * blockBytes;
                if(compressed) {   // 크기는 텍셀 그대로, 데이터는 블록 단위(4 보다 작은 밉도 블록 하나)
                    if(layered) glCompressedTextureSubImage3D(t->texture, GLint(mip), 0, 0, GLint(layer), GLsizei(w), GLsizei(h), 1,
                        format.internal, GLsizei(bytes), src);
                    else glCompressedTextureSubImage2D(t->texture, GLint(mip), 0, 0, GLsizei(w), GLsizei(h), format.internal, GLsizei(bytes), src);
                }
                else {
                    if(layered) glTextureSubImage3D(t->texture, GLint(mip), 0, 0, GLint(layer), GLsizei(w), GLsizei(h), 1, format.format, format.type, src);
                    else glTextureSubImage2D(t->texture, GLint(mip), 0, 0, GLsizei(w), GLsizei(h), format.format, format.type, src);
                }
                src += bytes;
            }
        }
        if(o.generateMips && o.data && o.mipLevels > 1) glGenerateTextureMipmap(t->texture);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 이름은 t 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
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
        auto t = static_cast<TextureObject*>(get());
        if(t->stencilOnly) {   // 원래 텍스처가 이 보기를 다시 돌려주지 않게(spec-38 GB④)
            auto o = static_cast<TextureObject*>(t->owner.get());
            if(o->stencilView == t) o->stencilView = nullptr;
        }
        t->dispose();
    }

    Texture Texture::stencil() const {
        auto t = static_cast<TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            YR_DEBUG_ALERT("texture handle is empty or belongs to a destroyed device");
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

    // 부분 갱신(spec-38 GB③): glTexture(Compressed)SubImage — GL 명령 흐름 순서가 곧 큐 순서라 앞서 낸 그리기는 이전 내용, 뒤의 것은 새 내용을
    // 봅니다(드라이버가 원본을 복사해 둠). 큐브·배열은 층을 z 로(DSA), 3D 는 z 조각. 행 사이가 빈틈 없지 않으면 빈틈 없이 옮겨 담아 줍니다
    // (압축 포맷은 UNPACK_ROW_LENGTH 로 블록 행 간격을 줄 수 없음).
    bool Texture::updateRegion(const void* data, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_REGION); cap.resourceArg("resource", *this).uintArg("layer", layer).uintArg("mip", mip).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        auto t = static_cast<const TextureObject*>(get());
        if(!t || !t->isCurrent()) {
            YR_DEBUG_ALERT("texture handle is empty or belongs to a destroyed device");
            return false;
        }
        uint32_t rowSize = 0, rows = 0;
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, t->layered,
                layer, mip, x, y, width, height, rowBytes, &rowSize, &rows)) {
            return false;
        }
        const uint8_t* src = static_cast<const uint8_t*>(data);
        Array<uint8_t> packed;
        if(rowBytes && rowBytes != rowSize) {
            packed.resize(size_t(rowSize) * rows);
            for(uint32_t r = 0; r < rows; ++r) std::memcpy(packed.data() + size_t(r) * rowSize, src + size_t(rowBytes) * r, rowSize);
            src = packed.data();
        }
        if(t->storage) glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);   // 앞선 이미지 저장(컴퓨트) 뒤에 덮음
        const GLFormat format = toGLFormat(t->engineFormat);
        const bool z = t->layered || t->arrayType || t->cubeType;   // DSA 의 큐브는 층 6 개짜리
        if(isCompressedFormat(t->engineFormat)) {
            const GLsizei bytes = GLsizei(size_t(rowSize) * rows);
            if(z) glCompressedTextureSubImage3D(t->texture, GLint(mip), GLint(x), GLint(y), GLint(layer), GLsizei(width), GLsizei(height), 1, format.internal, bytes, src);
            else glCompressedTextureSubImage2D(t->texture, GLint(mip), GLint(x), GLint(y), GLsizei(width), GLsizei(height), format.internal, bytes, src);
        }
        else if(z) glTextureSubImage3D(t->texture, GLint(mip), GLint(x), GLint(y), GLint(layer), GLsizei(width), GLsizei(height), 1, format.format, format.type, src);
        else glTextureSubImage2D(t->texture, GLint(mip), GLint(x), GLint(y), GLsizei(width), GLsizei(height), format.format, format.type, src);
        YR_CAPTURE(cap.sent();)
        return true;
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
            YR_DEBUG_ALERT("texture handle is empty or belongs to a destroyed device");
            return false;
        }
        return true;
    }

    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx) return false;
        const GLFormat f = toGLFormat(format);
        if(f.internal == 0) return false;
        // 표본 수 1 밖은 타깃 둘만(엔진 셰이더가 다중 표본 텍스처를 샘플링하는 길은 없음). MSAA 타깃은 다중 표본 텍스처라
        // 그 대상의 포맷별 표본 수 목록(GL_SAMPLES)에 있어야 합니다. 렌더 가능 여부는 아래 표본 1 질의가 봅니다.
        if(samples != 1) {
            if(samples != 2 && samples != 4 && samples != 8) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(formatBaseType(format) != ShaderBaseType::FLOAT) return false;   // 정수 MSAA 는 없음(resolve 가 평균, spec-04r G10c)
            if(GLint(samples) > ctx->maxSamples) return false;
            GLint n = 0;
            glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE, f.internal, GL_NUM_SAMPLE_COUNTS, 1, &n);
            GLint counts[16]{};
            glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE, f.internal, GL_SAMPLES, yr::min<GLint>(n, 16), counts);
            bool found = false;
            for(GLint i = 0; i < yr::min<GLint>(n, 16); ++i) found = found || counts[i] == GLint(samples);
            if(!found) return false;
        }
        GLint v = 0;
        switch(usage) {
            case FormatUsage::SAMPLED:
                // ASTC 는 확장이 없어도 질의가 지원이라 답하는 드라이버가 있어(NVIDIA, 만들면 GL 오류 — 2026-11-06 실측) 확장을 먼저 봅니다.
                if((format == TextureFormat::ASTC_4X4_UNORM || format == TextureFormat::ASTC_4X4_SRGB) && !GLAD_GL_KHR_texture_compression_astc_ldr) {
                    return false;
                }
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_FRAGMENT_TEXTURE, 1, &v);
                return v != GL_NONE;
            case FormatUsage::COLOR_TARGET:
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_COLOR_RENDERABLE, 1, &v);
                return v == GL_TRUE && !isDepthFormat(format) && !isCompressedFormat(format);

            case FormatUsage::DEPTH_TARGET:
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_DEPTH_RENDERABLE, 1, &v);
                return v == GL_TRUE;
            // 이미지 저장(쓰기만), 읽고 쓰기는 이미지 읽기까지. 저장 텍스처도 늘 샘플링할 수 있게 만드므로 SAMPLED 도 봅니다(Vulkan 과 같음).
            case FormatUsage::STORAGE:
            case FormatUsage::STORAGE_READ_WRITE: {
                // 셰이더 이미지 포맷(ShaderImageFormat)에 있는 것만. 장치가 되더라도 나머지(BGRA8·D32 등)는 엔진 셰이더로 묶을 수 없어 저수준 몫(G6)
                if(format != TextureFormat::RGBA8_UNORM && format != TextureFormat::R8_UNORM && format != TextureFormat::RG8_UNORM
                    && format != TextureFormat::RGBA16_FLOAT && format != TextureFormat::R32_FLOAT && format != TextureFormat::R32_UINT
                    && format != TextureFormat::R32_SINT && format != TextureFormat::RG32_UINT) return false;
                GLint sampled = GL_NONE, store = GL_NONE, load = GL_NONE;
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_FRAGMENT_TEXTURE, 1, &sampled);
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_SHADER_IMAGE_STORE, 1, &store);
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_SHADER_IMAGE_LOAD, 1, &load);
                return sampled != GL_NONE && store != GL_NONE && (usage == FormatUsage::STORAGE || load != GL_NONE);
            }
            // 밉 생성(spec-38 GB②)은 glGenerateTextureMipmap — 밉을 만들 수 있고(GL_MIPMAP) 거를 수 있으며 색 렌더 가능. 압축·정수·깊이는 늘 거짓
            case FormatUsage::GENERATE_MIPS: {
                if(isCompressedFormat(format) || isDepthFormat(format) || formatBaseType(format) != ShaderBaseType::FLOAT) return false;
                // GL_MIPMAP·GL_COLOR_RENDERABLE 은 GL_TRUE/GL_FALSE, GL_FILTER 는 GL_FULL_SUPPORT·GL_CAVEAT_SUPPORT·GL_NONE 을 돌려줌
                GLint mipmap = GL_FALSE, filter = GL_NONE, renderable = GL_FALSE;
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_MIPMAP, 1, &mipmap);
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_FILTER, 1, &filter);
                glGetInternalformativ(GL_TEXTURE_2D, f.internal, GL_COLOR_RENDERABLE, 1, &renderable);
                return mipmap == GL_TRUE && filter != GL_NONE && renderable == GL_TRUE;
            }
        }
        YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
        return false;
    }

    // =====================================================================
    // 셰이더 모듈 (spec-04e G4b-1, G2e 를 따라감)
    // =====================================================================
    //
    // 컨테이너의 GLSL 460 을 단계별 셰이더 객체로 컴파일해 둡니다. 바인딩 지점·텍스처 유닛은 굽는 도구가 셰이더에 적었으므로
    // (yr_shader_format.h) 링크 뒤 할 일이 없고, 엔진은 같은 규칙으로 세트를 그 자리에 묶습니다.

    namespace {
        struct ShaderModuleObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint shader = 0;
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            Array<ShaderVertexInput> vertexInputs;
            Array<ShaderCombinedPair> pairs;   // 결합 쌍 표(파이프라인이 유닛마다 텍스처·샘플러를 정할 때 씀)
            uint32_t inputAttachmentMask = 0;        // YR_INPUT_ATTACHMENTS 의 마스크(조각 셰이더, 없으면 0)
            bool inputMultisample = false;        // #pragma yr_input_multisample 판(spec-04q G9c — 표본 > 1 사슬 전용)

            ~ShaderModuleObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(shader) glDeleteShader(shader);
                shader = 0;
            }
        };
    }

    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
        const ShaderStage stage = blob.stage();
        constexpr GLenum SHADER_TYPES[] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, GL_GEOMETRY_SHADER, GL_TESS_CONTROL_SHADER,
            GL_TESS_EVALUATION_SHADER, GL_COMPUTE_SHADER };
        static_assert(std::size(SHADER_TYPES) == static_cast<size_t>(ShaderStage::COMPUTE) + 1, "ShaderStage");
        if(static_cast<size_t>(stage) >= std::size(SHADER_TYPES)) {   // ShaderBlob::open 이 이미 거름
            detail::setGfxResult(GfxResult::BAD_SHADER, static_cast<int64_t>(ShaderBlob::Result::CORRUPT));
            return {};
        }
        // ray query 셰이더(#pragma yr_ray_query)는 이 백엔드에 없습니다(GfxFeature::RAY_QUERY 의 원인과 같음).
        if(blob.rayQuery()) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }
        size_t codeSize = 0;
        const char* code = static_cast<const char*>(blob.code(ShaderTarget::GLSL, &codeSize));
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::GLSL)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): glsl");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB, GfxReason::BLOB_STRIPPED);
            }
            else { detail::setGfxResult(GfxResult::NO_SHADER_BLOB); }
            return {};
        }

        auto m = makeUnique<ShaderModuleObject>();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) m->sets[s] = *blob.setLayout(s);
        m->pushSize = blob.pushConstantSize();
        uint32_t pairCount = 0;
        const ShaderCombinedPair* pairs = blob.combinedPairs(&pairCount);
        m->pairs.assign(pairs, pairCount);
        // 단계 한도: UBO 블록 수(push 포함), 텍스처 유닛 수, 저장 블록 수, 이미지 수. 정점·조각·컴퓨트만 봅니다(나머지 단계는 파이프라인
        // 인터페이스가 아직 없음).
        if(stage == ShaderStage::VERTEX || stage == ShaderStage::FRAGMENT || stage == ShaderStage::COMPUTE) {
            const uint32_t st = stage == ShaderStage::VERTEX ? 0 : stage == ShaderStage::FRAGMENT ? 1 : 2;
            uint32_t ubos = m->pushSize ? 1 : 0, units = 0, ssbos = 0, images = 0;
            for(const ShaderSetLayout& l : m->sets) {
                ubos += uint32_t(l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)]) + l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
                units += uint32_t(l.count[static_cast<uint32_t>(ShaderResourceType::COMBINED_SAMPLER)]) + l.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)]
                    + l.count[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)];
                ssbos += uint32_t(l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)]) + l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)];
                images += l.count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)];
            }
            const uint32_t maxUbos = uint32_t(st == 2 ? ctx->maxStageUbos2 : ctx->maxStageUbos[st]);
            const uint32_t maxUnits = uint32_t(st == 2 ? ctx->maxStageUnits2 : ctx->maxStageUnits[st]);
            if(ubos > maxUbos || units > maxUnits || ssbos > uint32_t(ctx->maxStageSsbos[st]) || images > uint32_t(ctx->maxStageImages[st])) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
                return {};
            }
        }

        m->shader = glCreateShader(SHADER_TYPES[static_cast<size_t>(stage)]);
        const GLint length = GLint(codeSize);
        glShaderSource(m->shader, 1, &code, &length);
        glCompileShader(m->shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(m->shader, GL_COMPILE_STATUS, &ok);
        if(ok != GL_TRUE) {   // 도구가 glslang 으로 검사했으므로 드라이버 차이·버그입니다
            GLint logLength = 0;
            glGetShaderiv(m->shader, GL_INFO_LOG_LENGTH, &logLength);
            String log(size_t(yr::max(logLength, 1)), '\0');
            glGetShaderInfoLog(m->shader, GLsizei(log.size()), nullptr, log.data());
            LOGWITH("GL shader compile failed:", log.cStr());
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(GL_INVALID_OPERATION));
            return {};
        }
        m->stage = stage;
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();
        uint32_t inputCount = 0;
        const ShaderVertexInput* inputs = blob.vertexInputs(&inputCount);
        m->vertexInputs.assign(inputs, inputCount);

        m->generation = ctx->generation;
        ctx->live.link(m.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderModule created(m.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    // 파이프라인은 링크한 프로그램만 쥐므로(셰이더 객체는 링크 뒤 뗌) 모듈 핸들은 곧바로 놓아도 됩니다.
    void ShaderModule::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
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
    // 그래픽스 파이프라인 (spec-04e G4b-1, G2f 를 따라감)
    // =====================================================================
    //
    // GL 에는 상태 객체가 없으니 파이프라인 = 링크한 프로그램 + 정점 형식 VAO + 고정 상태 값입니다. 묶을 때 컨텍스트가 기억하는 지금 값과
    // 다른 고정 상태만 넣습니다(spec-04e §3). VAO 는 정점 형식과 함께 지금 묶인 버퍼도 들므로 버퍼 생략 판정은 파이프라인이 기억합니다.
    // 텍스처 유닛마다 어느 세트의 어느 텍스처·샘플러를 묶을지는 두 단계의 결합 쌍 표를 합쳐 정합니다.

    namespace {
        /// 텍스처 유닛 하나에 묶을 것. 샘플러가 없는 짝(texelFetch 등)은 텍스처의 기본 샘플러를 묶습니다(샘플링 상태를 보지 않음).
        struct UnitBinding {
            uint8_t unit;
            uint8_t textureSet;
            uint16_t textureIndex;   // 세트의 텍스처 칸
            uint8_t samplerSet;      // SHADER_NO_REGISTER 면 샘플러 없는 짝
            bool input = false;      // 입력 첨부(사슬 폴백의 텍스처 판): textureIndex 는 세트의 입력 첨부 칸
            uint16_t samplerIndex = 0;   // 세트의 샘플러 칸(샘플러 변수가 여럿이면 그 변수의 원소, GL 블롭에는 샘플러 배열이 없음)
        };

        struct SetObject;

        /// 파이프라인(그래픽스·컴퓨트)의 저장 버퍼 지점·이미지 유닛(G5e). 굽기 규칙에 자리가 없어(yr_shader_format.h) 링크 뒤 세트 순서대로
        /// 0 부터 차례로 매깁니다(사용자 2026-10-25): 세트마다 정적 저장 버퍼, 동적 저장 버퍼, 저장 텍스처 순.
        struct StorageBindings {
            uint8_t point[SHADER_SET_COUNT][2]{};   // [세트][0 정적, 1 동적] 저장 버퍼의 첫 지점
            uint8_t unit[SHADER_SET_COUNT]{};       // 세트의 저장 텍스처 첫 이미지 유닛
            GLenum access[SHADER_SET_COUNT]{};      // 세트의 저장 텍스처 접근(glBindImageTexture)

            /// 링크한 program 의 저장 블록·이미지 유니폼(이름 yr_s<세트>_b<바인딩>, 배열이면 [k])에 자리를 매깁니다. 한도를 넘으면 false.
            /// 쓰이지 않아 빠진 것(GL_INVALID_INDEX·위치 -1)도 자리는 차지합니다(세트 쪽 순서와 맞춤).
            bool assign(GLuint program, const ShaderSetLayout* sets, const bool* declared) {
                uint32_t points = 0, units = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    points += uint32_t(sets[s].count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)])
                        + sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)];
                    units += sets[s].count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)];
                }
                if(points > uint32_t(ctx->maxSsboBindings) || units > uint32_t(ctx->maxImageUnits)) return false;
                constexpr GLenum ACCESS[] = { GL_READ_WRITE, GL_READ_ONLY, GL_WRITE_ONLY };
                static_assert(std::size(ACCESS) == static_cast<size_t>(ShaderStorageAccess::WRITE_ONLY) + 1, "ShaderStorageAccess");
                uint32_t nextPoint = 0, nextUnit = 0;
                for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                    if(!declared[s]) continue;
                    const ShaderSetLayout& l = sets[s];
                    uint32_t binding = 0;   // 타이트 팩 바인딩 번호
                    for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) {
                        const uint32_t n = l.count[t];
                        if(n == 0) continue;
                        const ShaderResourceType type = static_cast<ShaderResourceType>(t);
                        const String base = "yr_s" + String::number(s) + "_b" + String::number(binding);
                        if(type == ShaderResourceType::STATIC_STORAGE || type == ShaderResourceType::DYNAMIC_STORAGE) {
                            point[s][type == ShaderResourceType::DYNAMIC_STORAGE ? 1 : 0] = uint8_t(nextPoint);
                            for(uint32_t k = 0; k < n; ++k) {
                                const String name = n > 1 ? base + "[" + String::number(k) + "]" : base.clone();
                                const GLuint index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.cStr());
                                if(index != GL_INVALID_INDEX) glShaderStorageBlockBinding(program, index, nextPoint);
                                ++nextPoint;
                            }
                        }
                        else if(type == ShaderResourceType::STORAGE_TEXTURE) {
                            unit[s] = uint8_t(nextUnit);
                            access[s] = l.storageTextureAccess < std::size(ACCESS) ? ACCESS[l.storageTextureAccess] : GL_READ_WRITE;
                            for(uint32_t k = 0; k < n; ++k) {
                                const String name = n > 1 ? base + "[" + String::number(k) + "]" : base.clone();
                                const GLint location = glGetUniformLocation(program, name.cStr());
                                if(location >= 0) glProgramUniform1i(program, location, GLint(nextUnit));
                                ++nextUnit;
                            }
                        }
                        ++binding;
                        // 텍스처·샘플러 변수가 여럿이면 그만큼 바인딩이 더 있습니다(yr_shader_format.h "바인딩 모델")
                        const uint32_t splits = type == ShaderResourceType::SAMPLED_TEXTURE ? l.textureSplits
                            : type == ShaderResourceType::SAMPLER ? l.samplerSplits : 0u;
                        for(uint32_t e = 1; e < SHADER_SPLIT_ELEMENT_MAX; ++e) binding += (splits >> e) & 1u;
                    }
                }
                return true;
            }

            /// 선언한 세트마다 정해 둔 세트(sets[s])의 저장 리소스를 매긴 자리에 묶습니다. 동적 저장 버퍼의 칸은 indices[s] 의 동적 UBO 다음
            /// 칸 번호입니다. 같은 것이 이미 묶여 있으면 생략합니다(BindCache). 정의는 세트 절 뒤.
            void bind(const bool* declared, const SetObject* const* sets, const uint32_t* const* indices) const;
        };

        struct PipelineObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint program = 0;
            GLuint vao = 0;
            GLenum topology = GL_TRIANGLES;
            FixedState state;
            TargetLayout targets;                    // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)
            uint32_t pushSize = 0;                   // 단계 중 큰 쪽
            bool declared[SHADER_SET_COUNT]{};       // 어느 단계든 선언한 세트(빈 레이아웃이 아닌 것)
            ShaderSetLayout sets[SHADER_SET_COUNT]{};   // 단계를 합친 레이아웃(세트와 대조)
            Array<UnitBinding> units;
            StorageBindings storage;                 // 읽기만 하는 저장 리소스(그래픽스 단계의 쓰기는 거름)
            // ---- VAO 에 지금 묶인 버퍼(serial). 같으면 다시 묶지 않음 ----
            uint64_t boundVertex = 0, boundInstance = 0, boundIndex = 0;

            ~PipelineObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(program) glDeleteProgram(program);
                if(vao) glDeleteVertexArrays(1, &vao);
                program = vao = 0;
            }
        };
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

        // ---- 셰이더: 정점 필수, 프래그먼트는 생략 가능(깊이만 그리기 — GL 코어는 조각 셰이더 없는 프로그램을 링크함) ----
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
        // 표본 수: 1·2·4·8 만, 사슬 서브패스는 1 만(G9c). 포맷마다의 지원은 아래 포맷 검사에서(GL_MAX_SAMPLES 를 넘으면 MULTISAMPLE)
        if(tl.samples != 1 && tl.samples != 2 && tl.samples != 4 && tl.samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1(사슬 서브패스는 빈칸 포함 — 빈칸은 그리기 버퍼 GL_NONE)
        uint32_t realColors = 0;
        uint32_t firstColor = UINT32_MAX;
        bool gap = false;
        for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const TextureFormat f = tl.color[i];
            if(f == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if((gap && !chain) || isDepthFormat(f) || toGLFormat(f).internal == 0) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & tl.samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
            colorCount = i + 1;
            ++realColors;
            if(firstColor == UINT32_MAX) firstColor = i;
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
                detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & tl.samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                return {};
            }
        }

        // ---- 정점 입력: 흐름 0 = 정점(VAO 바인딩 0), 흐름 1 = 인스턴스(바인딩 1, 나눔 1). GL 은 8·16비트 3성분·정규화 32비트 정수도 됨 ----
        constexpr GLenum VERTEX_TYPES[] = { GL_FLOAT, GL_BYTE, GL_SHORT, GL_INT, GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT };
        constexpr uint32_t COMPONENT_BYTES[] = { 4, 1, 2, 4, 1, 2, 4 };
        static_assert(std::size(VERTEX_TYPES) == static_cast<size_t>(VertexType::U32) + 1, "VertexType");
        static_assert(std::size(COMPONENT_BYTES) == static_cast<size_t>(VertexType::U32) + 1, "VertexType");
        constexpr uint32_t MAX_ATTRS = 32;   // location 표의 칸(장치 한도 maxVertexAttribs 는 따로 봄, 최소 16)
        const VertexAttribute* byLocation[MAX_ATTRS]{};   // 셰이더 입력 대조용
        const VertexAttribute* streamAttrs[2] = { o.vertexAttributes, o.instanceAttributes };
        const uint32_t streamCounts[2] = { o.vertexAttributeCount, o.instanceAttributeCount };
        const uint32_t streamStrides[2] = { o.vertexStride, o.instanceStride };
        uint32_t attrCount = 0;
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = streamAttrs[stream];
            const uint32_t count = streamCounts[stream];
            const uint32_t stride = streamStrides[stream];
            if(count == 0) continue;
            if(!list || stride == 0) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(stride > ctx->gfxLimits.maxVertexStride || attrCount + count > ctx->gfxLimits.maxVertexAttributes) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                return {};
            }
            for(uint32_t i = 0; i < count; ++i) {
                const VertexAttribute& a = list[i];
                const uint32_t type = static_cast<uint32_t>(a.type);
                if(type >= std::size(VERTEX_TYPES) || a.components < 1 || a.components > 4 || a.location >= MAX_ATTRS
                    || byLocation[a.location] || a.offset + a.components * COMPONENT_BYTES[type] > stride) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(a.location >= uint32_t(ctx->maxVertexAttribs) || a.offset > uint32_t(ctx->maxAttribOffset)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                    return {};
                }
                byLocation[a.location] = &a;
            }
            attrCount += count;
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

        // ---- 고정 상태: 열거형 → GL 값 표(칸 수는 열거형의 마지막 값으로 맞춤) ----
        constexpr GLenum TOPOLOGIES[] = { GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP };
        constexpr GLenum CULL_FACES[] = { GL_BACK, GL_BACK, GL_FRONT, GL_FRONT_AND_BACK };   // NONE 은 컬링을 끄고 면은 자리만
        constexpr GLenum COMPARE_OPS[] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
        constexpr GLenum STENCIL_OPS[] = { GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP };
        constexpr GLenum BLEND_OPS[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX };
        constexpr GLenum BLEND_FACTORS[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
            GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR,
            GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_SRC_ALPHA_SATURATE, GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR, GL_SRC1_ALPHA,
            GL_ONE_MINUS_SRC1_ALPHA };
        static_assert(std::size(TOPOLOGIES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
        static_assert(std::size(CULL_FACES) == static_cast<size_t>(Culling::ALL) + 1, "Culling");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        static_assert(std::size(STENCIL_OPS) == static_cast<size_t>(StencilOp::MINUS1_WRAP) + 1, "StencilOp");
        static_assert(std::size(BLEND_OPS) == static_cast<size_t>(BlendOperator::MAXIMUM) + 1, "BlendOperator");
        static_assert(std::size(BLEND_FACTORS) == static_cast<size_t>(BlendFactor::ONE_MINUS_SRC1_ALPHA) + 1, "BlendFactor");

        const DepthStencilTesting& ds = o.depthStencil;
        bool enumsValid = static_cast<size_t>(o.topology) < std::size(TOPOLOGIES) && static_cast<size_t>(o.cullMode) < std::size(CULL_FACES)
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
                && static_cast<size_t>(b.srcColorFactor) < std::size(BLEND_FACTORS) && static_cast<size_t>(b.dstColorFactor) < std::size(BLEND_FACTORS)
                && static_cast<size_t>(b.srcAlphaFactor) < std::size(BLEND_FACTORS) && static_cast<size_t>(b.dstAlphaFactor) < std::size(BLEND_FACTORS);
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
        // 저장 리소스: 그래픽스 단계는 읽기만(정점·조각 셰이더의 쓰기는 범위 밖 — 노드 사이 넘김이 컴퓨트 노드에만 있음)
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

        auto p = makeUnique<PipelineObject>();
        FixedState& fs = p->state;
        // 감김은 그대로 넣습니다(yr_gfx_resource.h 머리 주석. UPPER_LEFT 가 앞면 판정을 같이 뒤집음 — 위 디바이스 주석)
        fs.cull = o.cullMode != Culling::NONE;
        fs.cullFace = CULL_FACES[static_cast<size_t>(o.cullMode)];
        fs.frontFace = o.frontFace == FrontFace::CLOCKWISE ? GL_CW : GL_CCW;
        // 깊이 타깃이 없는 배치에서는 GL 이 깊이·스텐실 시험을 하지 않습니다(상태는 그대로 둠). GL 은 깊이 시험을 끄면 쓰기도 하지 않음(Vulkan 과 같음)
        fs.depthTest = ds.depthTest;
        fs.depthWrite = ds.depthWrite;
        fs.depthFunc = COMPARE_OPS[static_cast<size_t>(ds.comparison)];
        fs.biasConstant = ds.depthBiasConstant;
        fs.biasSlope = ds.depthBiasSlope;
        fs.biasClamp = ds.depthBiasClamp;
        fs.stencilTest = ds.stencilTest;
        const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
        for(int i = 0; i < 2; ++i) {   // GL 은 앞·뒷면 기준값·마스크를 따로 둠(D3D11 과 달리 STENCIL_FACES_DIFFER 없음)
            fs.stencil[i].func = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
            fs.stencil[i].reference = GLint(works[i]->reference);
            fs.stencil[i].compareMask = works[i]->compareMask;
            fs.stencil[i].writeMask = works[i]->writeMask;
            fs.stencil[i].fail = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
            fs.stencil[i].depthFail = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
            fs.stencil[i].pass = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
        }
        // 블렌드: 덮어쓰기면 끔. 타깃마다 따로(4.0 의 glBlendFuncSeparatei·glColorMaski 등), SRC1 인자(이중 소스)는 색 타깃이 장치 한도(보통 1) 이하일 때만
        bool dualSource = false;
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) continue;   // 사슬 서브패스의 빈칸(그리기 버퍼 GL_NONE)
            const AlphaBlend& b = o.alphaBlend[i];
            if(b != AlphaBlend::overwrite() && formatBaseType(tl.color[i]) != ShaderBaseType::FLOAT) {   // 정수 타깃은 블렌딩 없음(spec-04r G10c)
                LOGWITH("Pipeline: color target", i, "has an integer format; blending must be off");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::INTEGER_BLEND);
                return {};
            }
            if(o.colorWriteMask[i] & ~COLOR_WRITE_ALL) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            for(BlendFactor f : { b.srcColorFactor, b.dstColorFactor, b.srcAlphaFactor, b.dstAlphaFactor }) {
                dualSource |= f == BlendFactor::SRC1_COLOR || f == BlendFactor::ONE_MINUS_SRC1_COLOR
                    || f == BlendFactor::SRC1_ALPHA || f == BlendFactor::ONE_MINUS_SRC1_ALPHA;
            }
            FixedState::Blend& fb = fs.blend[i];
            fb.enable = b != AlphaBlend::overwrite();
            fb.srcColor = BLEND_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            fb.dstColor = BLEND_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            fb.srcAlpha = BLEND_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            fb.dstAlpha = BLEND_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            fb.colorOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            fb.alphaOp = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            fb.writeMask = o.colorWriteMask[i];
        }
        if(dualSource && (realColors > uint32_t(ctx->maxDualSource) || firstColor != 0)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
        }
        for(int i = 0; i < 4; ++i) fs.blendColor[i] = o.blendConstant[i];
        fs.alphaToCoverage = o.alphaToCoverage && tl.samples > 1;   // 표본 1 에서는 무시(spec-04q Q5)

        // ---- 레이아웃: 단계마다 같은 세트를 같게 선언했는가, push 크기는 단계 중 큰 쪽 ----
        const ShaderModuleObject* modules[2] = { vsm, fsm };
        for(const ShaderModuleObject* m : modules) {
            if(!m) continue;
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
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
            }
            p->pushSize = yr::max(p->pushSize, m->pushSize);
        }
        if(p->pushSize > SHADER_PUSH_CONSTANT_MAX) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        // ---- 텍스처 유닛: 두 단계의 결합 쌍을 굽기 규칙의 유닛으로 합침. 한 유닛에 다른 샘플러 둘이면 MISMATCH ----
        for(const ShaderModuleObject* m : modules) {
            if(!m) continue;
            for(const ShaderCombinedPair& pair : m->pairs) {
                // 입력 첨부(텍스처 판)의 짝: 바인딩이 타이트 팩에서 입력 첨부 자리(앞의 비지 않은 타입 수)이고, 유닛은 그 세트의 텍스처 칸 뒤
                const ShaderSetLayout& ts = m->sets[pair.textureSet];
                uint32_t inputBinding = 0;
                for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT); ++t) inputBinding += ts.count[t] ? 1u : 0u;
                const bool input = ts.count[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)] && pair.textureBinding == inputBinding;
                // 변수가 여럿인 세트(yr_shader_format.h "바인딩 모델"): 바인딩에서 그 텍스처·샘플러 변수의 첫 원소를 셉니다.
                uint32_t textureFirst = 0, samplerFirst = 0;
                {
                    uint32_t b = 0;
                    for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE); ++t) b += ts.count[t] ? 1u : 0u;
                    for(uint32_t e = 1, j = pair.textureBinding > b ? pair.textureBinding - b : 0u; e < SHADER_SPLIT_ELEMENT_MAX && j > 0; ++e) {
                        if((ts.textureSplits >> e) & 1u) { textureFirst = e; --j; }
                    }
                }
                if(pair.samplerSet != SHADER_NO_REGISTER) {
                    const ShaderSetLayout& ss = m->sets[pair.samplerSet];
                    uint32_t b = 0;
                    for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::SAMPLER); ++t) b += ss.count[t] ? 1u : 0u;
                    for(uint32_t e = 1; e < SHADER_SPLIT_ELEMENT_MAX; ++e) b += (ss.textureSplits >> e) & 1u;
                    for(uint32_t e = 1, j = pair.samplerBinding > b ? pair.samplerBinding - b : 0u; e < SHADER_SPLIT_ELEMENT_MAX && j > 0; ++e) {
                        if((ss.samplerSplits >> e) & 1u) { samplerFirst = e; --j; }
                    }
                }
                const uint32_t first = input ? 0u : textureFirst;
                const uint32_t base = uint32_t(pair.textureSet) * SHADER_GL_TEXTURE_SET_STRIDE
                    + ts.count[static_cast<uint32_t>(ShaderResourceType::COMBINED_SAMPLER)]
                    + (input ? ts.count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)] : 0u) + first;
                for(uint32_t k = 0; k < pair.arraySize; ++k) {
                    UnitBinding u{ uint8_t(base + k), pair.textureSet, uint16_t(first + k), pair.samplerSet, input, uint16_t(samplerFirst) };
                    auto it = yr::findIf(p->units.begin(), p->units.end(), [&](const UnitBinding& e) { return e.unit == u.unit; });
                    if(it == p->units.end()) {
                        p->units.pushBack(u);
                    }
                    else if(it->samplerSet == SHADER_NO_REGISTER) {
                        it->samplerSet = u.samplerSet;   // 샘플러 없는 짝은 다른 단계의 실제 샘플러를 따름
                        it->samplerIndex = u.samplerIndex;
                    }
                    else if(u.samplerSet != SHADER_NO_REGISTER && (u.samplerSet != it->samplerSet || u.samplerIndex != it->samplerIndex)) {
                        LOGWITH("Pipeline layout mismatch: texture", k, "of set", uint32_t(pair.textureSet),
                            "is paired with samplers of different sets in the vertex and fragment shaders");
                        detail::setGfxResult(GfxResult::MISMATCH, GfxReason::TEXTURE_SAMPLER_PAIR);
                        return {};
                    }
                }
            }
        }

        // ---- 생성: 프로그램 링크(셰이더 객체는 링크 뒤 뗌), VAO ----
        while(glGetError() != GL_NO_ERROR) {}
        p->program = glCreateProgram();
        glAttachShader(p->program, vsm->shader);
        if(fsm) glAttachShader(p->program, fsm->shader);
        glLinkProgram(p->program);
        glDetachShader(p->program, vsm->shader);
        if(fsm) glDetachShader(p->program, fsm->shader);
        GLint linked = GL_FALSE;
        glGetProgramiv(p->program, GL_LINK_STATUS, &linked);
        if(linked != GL_TRUE) {
            GLint logLength = 0;
            glGetProgramiv(p->program, GL_INFO_LOG_LENGTH, &logLength);
            String log(size_t(yr::max(logLength, 1)), '\0');
            glGetProgramInfoLog(p->program, GLsizei(log.size()), nullptr, log.data());
            LOGWITH("GL program link failed:", log.cStr());
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(GL_INVALID_OPERATION));
            return {};
        }
        if(!p->storage.assign(p->program, p->sets, p->declared)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        glCreateVertexArrays(1, &p->vao);
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = streamAttrs[stream];
            for(uint32_t i = 0; i < streamCounts[stream]; ++i) {
                const VertexAttribute& a = list[i];
                const GLenum type = VERTEX_TYPES[static_cast<size_t>(a.type)];
                glEnableVertexArrayAttrib(p->vao, a.location);
                // 실수·정규화는 실수로, 정규화하지 않은 정수는 정수로 읽음(셰이더 쪽 기본 타입과 위에서 대조함)
                if(a.type == VertexType::F32 || a.normalized) glVertexArrayAttribFormat(p->vao, a.location, GLint(a.components), type, a.normalized ? GL_TRUE : GL_FALSE, a.offset);
                else glVertexArrayAttribIFormat(p->vao, a.location, GLint(a.components), type, a.offset);
                glVertexArrayAttribBinding(p->vao, a.location, stream);
            }
        }
        if(o.instanceAttributeCount) glVertexArrayBindingDivisor(p->vao, 1, 1);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 것은 p 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        p->topology = TOPOLOGIES[static_cast<size_t>(o.topology)];
        p->targets = tl;
        p->vertexStride = o.vertexAttributeCount ? o.vertexStride : 0;
        p->instanceStride = o.instanceAttributeCount ? o.instanceStride : 0;
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        Pipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Pipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
    }

    // =====================================================================
    // 컴퓨트 파이프라인 (spec-04j G5e)
    // =====================================================================
    //
    // 컴퓨트 셰이더 하나를 링크한 프로그램입니다. UBO·텍스처 자리는 구운 규칙 그대로이고, 저장 리소스는 그래픽스와 같이 링크 뒤 매깁니다.

    namespace {
        struct ComputePipelineObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint program = 0;
            uint32_t pushSize = 0;
            bool declared[SHADER_SET_COUNT]{};
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            Array<UnitBinding> units;   // 결합 쌍마다(그래픽스 파이프라인과 같은 꼴)
            StorageBindings storage;

            ~ComputePipelineObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(program) glDeleteProgram(program);
                program = 0;
            }
        };
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
        p->pushSize = csm->pushSize;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            p->sets[s] = csm->sets[s];
            for(uint16_t c : p->sets[s].count) p->declared[s] |= c != 0;
        }
        // 텍스처 유닛: 결합 쌍을 굽기 규칙의 유닛으로(createPipeline 의 단계 하나 몫)
        for(const ShaderCombinedPair& pair : csm->pairs) {
            // 변수가 여럿인 세트(yr_shader_format.h "바인딩 모델"): 바인딩에서 그 텍스처·샘플러 변수의 첫 원소를 셉니다.
            uint32_t textureFirst = 0, samplerFirst = 0;
            {
                uint32_t b = 0;
                for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE); ++t) b += csm->sets[pair.textureSet].count[t] ? 1u : 0u;
                for(uint32_t e = 1, j = pair.textureBinding > b ? pair.textureBinding - b : 0u; e < SHADER_SPLIT_ELEMENT_MAX && j > 0; ++e) {
                    if((csm->sets[pair.textureSet].textureSplits >> e) & 1u) { textureFirst = e; --j; }
                }
            }
            if(pair.samplerSet != SHADER_NO_REGISTER) {
                const ShaderSetLayout& ss = csm->sets[pair.samplerSet];
                uint32_t b = 0;
                for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::SAMPLER); ++t) b += ss.count[t] ? 1u : 0u;
                for(uint32_t e = 1; e < SHADER_SPLIT_ELEMENT_MAX; ++e) b += (ss.textureSplits >> e) & 1u;
                for(uint32_t e = 1, j = pair.samplerBinding > b ? pair.samplerBinding - b : 0u; e < SHADER_SPLIT_ELEMENT_MAX && j > 0; ++e) {
                    if((ss.samplerSplits >> e) & 1u) { samplerFirst = e; --j; }
                }
            }
            const uint32_t base = uint32_t(pair.textureSet) * SHADER_GL_TEXTURE_SET_STRIDE
                + csm->sets[pair.textureSet].count[static_cast<uint32_t>(ShaderResourceType::COMBINED_SAMPLER)] + textureFirst;
            for(uint32_t k = 0; k < pair.arraySize; ++k) {
                const UnitBinding u{ uint8_t(base + k), pair.textureSet, uint16_t(textureFirst + k), pair.samplerSet, false, uint16_t(samplerFirst) };
                if(yr::findIf(p->units.begin(), p->units.end(), [&](const UnitBinding& e) { return e.unit == u.unit; }) == p->units.end()) p->units.pushBack(u);
            }
        }
        while(glGetError() != GL_NO_ERROR) {}
        p->program = glCreateProgram();
        glAttachShader(p->program, csm->shader);
        glLinkProgram(p->program);
        glDetachShader(p->program, csm->shader);
        GLint linked = GL_FALSE;
        glGetProgramiv(p->program, GL_LINK_STATUS, &linked);
        if(linked != GL_TRUE) {
            GLint logLength = 0;
            glGetProgramiv(p->program, GL_INFO_LOG_LENGTH, &logLength);
            String log(size_t(yr::max(logLength, 1)), '\0');
            glGetProgramInfoLog(p->program, GLsizei(log.size()), nullptr, log.data());
            LOGWITH("GL compute program link failed:", log.cStr());
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(GL_INVALID_OPERATION));
            return {};
        }
        if(!p->storage.assign(p->program, p->sets, p->declared)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        p->generation = ctx->generation;
        ctx->live.link(p.get());
        detail::setGfxResult(GfxResult::OK);
        ComputePipeline created(p.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ComputePipeline::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04e G4b-1, G2g 를 따라감)
    // =====================================================================
    //
    // GL 에는 세트가 없습니다. 세트 = 타입별 리소스 목록이고, 묶는 자리는 굽기 규칙이 세트 번호로 정합니다(RenderPass::draw).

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
        /// 그 서브패스가 쓰는 첨부만 붙인 FBO 를 든 RenderPassObject(passes[k], 칸 = 첨부 번호, 빈칸은 그리기 버퍼 GL_NONE)와 그것을 도는
        /// 내부 노드(nodes[k])를 둡니다. 입력으로 읽는 첨부는 텍스처 유닛으로 같은 픽셀을 읽습니다(셰이더의 텍스처 판).
        struct ChainObject : GLObject {
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];   // 첨부(표본 > 1 이면 다중 표본 텍스처 본체 — 입력은 sampler2DMS)
            Texture results[TargetLayout::MAX_COLOR_TARGETS];  // 표본 > 1: resolve 결과(layout.resolveMask — 마지막으로 쓰는 서브패스의 resolveFbo)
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
            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };

        /// 불변 세트. 묶은 리소스의 참조를 쥐고, 그리기 때 넘길 GL 이름·serial 을 같은 순서로 모아 둡니다.
        struct SetObject : GLObject {
            ShaderSetLayout layout{};                         // 타입별 개수·읽기 전용 표시(파이프라인과 대조)
            Array<UniformBuffer> uniformBuffers;        // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers; // DYNAMIC_UBO 자리
            Array<Texture> textures;                    // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                    // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<StorageBuffer> storageBuffers;        // STATIC_STORAGE 자리
            Array<StorageBuffer> dynamicStorageBuffers; // DYNAMIC_STORAGE 자리
            Array<Texture> storageTextures;             // STORAGE_TEXTURE 자리
            Array<uint32_t> storageMips;                // 위와 나란한 밉(storageTextureMips, spec-04r G10)
            Array<Texture> inputAttachments;            // INPUT_ATTACHMENT 자리(사슬 첨부 — 폴백은 같은 픽셀 텍스처 읽기)
            bool writesStorage = false;                       // 셰이더가 쓰는 저장 자리가 있음(컴퓨트 노드가 끝에서 넘김)

            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };

        void StorageBindings::bind(const bool* declared, const SetObject* const* sets, const uint32_t* const* indices) const {
            BindCache& bc = ctx->bound;
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                if(!declared[s]) continue;
                const SetObject& so = *sets[s];
                const size_t nu = so.dynamicUniformBuffers.size();
                for(uint32_t pass = 0; pass < 2; ++pass) {
                    const Array<StorageBuffer>& list = pass ? so.dynamicStorageBuffers : so.storageBuffers;
                    uint32_t p = point[s][pass];
                    for(size_t i = 0; i < list.size(); ++i, ++p) {
                        auto b = static_cast<const BufferObject*>(list[i].get());
                        const uint32_t offset = pass ? b->elementStride * indices[s][nu + i] : UINT32_MAX;
                        if(bc.ssbos[p] == b->serial && bc.ssboOffsets[p] == offset) continue;
                        if(pass) glBindBufferRange(GL_SHADER_STORAGE_BUFFER, p, b->buffer, offset, b->bindSize);
                        else glBindBufferBase(GL_SHADER_STORAGE_BUFFER, p, b->buffer);
                        bc.ssbos[p] = b->serial;
                        bc.ssboOffsets[p] = offset;
                    }
                }
                uint32_t u = unit[s];
                for(size_t k = 0; k < so.storageTextures.size(); ++k) {   // 밉 하나, 배열·3D 는 층 통째(spec-04r G10)
                    auto t = static_cast<const TextureObject*>(so.storageTextures[k].get());
                    const uint32_t mip = so.storageMips[k];
                    if(bc.images[u] != t->serial || bc.imageAccess[u] != access[s] || bc.imageMips[u] != mip) {
                        glBindImageTexture(u, t->texture, GLint(mip), t->layered || t->arrayType ? GL_TRUE : GL_FALSE, 0, access[s], t->internalFormat);
                        bc.images[u] = t->serial;
                        bc.imageAccess[u] = access[s];
                        bc.imageMips[u] = mip;
                    }
                    ++u;
                }
            }
        }
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
                if(!b || !b->isCurrent() || b->elementSize == 0 || b->storage) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "UBO slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::UBO_DYNAMIC_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).pushBack(*list[i]);
            }
        }
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !t->isCurrent() || !t->sampled) {   // sampledAfter 가 아닌 렌더 타깃(그런 핸들은 꺼낼 길이 없음)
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
                s->writesStorage = s->writesStorage || slotWrites;
            }
        }
        // 저장 텍스처: storage 로 만든 것이고 포맷이 셰이더의 포맷 한정자와 같아야 함(ShaderImageFormat 순서의 엔진 포맷)
        constexpr TextureFormat IMAGE_FORMATS[] = { TextureFormat::NONE, TextureFormat::RGBA8_UNORM, TextureFormat::R8_UNORM,
            TextureFormat::RG8_UNORM, TextureFormat::RGBA16_FLOAT, TextureFormat::R32_FLOAT, TextureFormat::R32_UINT, TextureFormat::R32_SINT,
            TextureFormat::RG32_UINT };
        static_assert(std::size(IMAGE_FORMATS) == static_cast<size_t>(ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
        const TextureFormat imageFormat = desc.storageTextureFormat < std::size(IMAGE_FORMATS) ? IMAGE_FORMATS[desc.storageTextureFormat] : TextureFormat::NONE;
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
        }
        s->writesStorage = s->writesStorage
            || (o.storageTextureCount && desc.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY));
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            if((inputMask >> a) & 1u) s->inputAttachments.pushBack(chain->colors[a]);
        }
        if(inputMask & detail::CHAIN_INPUT_DEPTH_BIT) {   // 깊이 입력: 배열의 마지막 칸(텍스처로 읽음)
            s->inputAttachments.pushBack(chain->depth);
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
        static_cast<GLObject*>(get())->dispose();
    }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다(Vulkan·D3D11 과 같음). 컴퓨트·저장 리소스는 4.6 코어라 늘 있습니다. 병렬 기록은 없습니다.
    bool Graphics::isDeviceReady() { return ctx != nullptr; }

    const GfxLimits& Graphics::limits() {
        static const GfxLimits NONE{};
        if(!ctx) return NONE;
        return ctx->gfxLimits;
    }

    bool Graphics::supports(GfxFeature feature) {
        if(!ctx) return false;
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
            // 다중 표본 텍스처(sampler2DMS)를 읽는 셰이더 resolve(깊이는 늘, 색은 표본 0)
            case GfxFeature::DEPTH_RESOLVE_MODES: return true;
            case GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO: return true;
            case GfxFeature::STORAGE_TEXTURE_3D: return true;
            case GfxFeature::CHAIN_MULTISAMPLE: return true;   // spec-04q G9c-b: sampler2DMS 를 표본마다(gl_SampleID) 읽는 셰이더 + blit resolve
            case GfxFeature::MULTI_DRAW_INDIRECT: return !ctx->indirectFallback;   // glMultiDraw*Indirect(4.3 코어)
            case GfxFeature::DRAW_INDIRECT_COUNT: return !ctx->indirectFallback;   // glMultiDraw*IndirectCount(4.6 코어)
            case GfxFeature::INDIRECT_FIRST_INSTANCE: return true;                  // baseInstance(4.2 코어)
            case GfxFeature::TEXTURE_TABLE: return false;   // 자원 표는 Vulkan·D3D12 만(spec-34 IBc 축 7)
            case GfxFeature::STENCIL_SAMPLING: return true;   // GL_STENCIL_INDEX 텍스처 뷰(4.3, spec-38 GB④)
        }
        YR_DEBUG_ALERT("unknown GfxFeature", static_cast<uint32_t>(feature));
        return false;
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04e G4b-2, G3 를 따라감)
    // =====================================================================
    //
    // 즉시형이라 기록해 두지 않고 원시 함수가 그대로 GL 호출입니다. 명령 버퍼·제출·노드 사이 동기화는 없습니다(GL 은 명령이 순서대로 실행되고,
    // 앞 패스가 그린 텍스처를 뒤 그리기가 샘플링하는 것은 FBO 를 바꾸는 것만으로 정의됨).
    //   열기: FBO 를 묶고 뷰포트·가위를 타깃 전체로, DONT_CARE 타깃은 glInvalidateNamedFramebufferData, CLEAR 는 지움(지우기는 깊이·스텐실
    //         쓰기 마스크와 가위를 따르므로 마스크를 열어 둠). LOAD 는 할 일 없음.
    //   닫기: StoreOp::DISCARD 인 타깃은 glInvalidateNamedFramebufferData(D3D11 의 DiscardView 자리, 타일 GPU 에서 이득). STORE 는 할 일 없음.
    // 같은 패스 안에서 자기 타깃을 읽는 세트는 GL 에서 정의되지 않은 동작(피드백 루프)이라 그리기 때 알리고 건너뜁니다.

    namespace {
        /// 패스. 타깃 이미지를 텍스처 객체로 만들어 Texture 핸들로 쥐고(sampledAfter 면 colorTarget 이 그대로 돌려줌) FBO 에 붙입니다.
        /// 화면 패스(PresentGraph)도 같은 꼴이고, 노드가 색 타깃 0 을 기본 프레임버퍼로 옮깁니다.
        struct RenderPassObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            Texture stencil;                           // stencilSampledAfter(spec-38 GB④): depth 의 스텐실 보기(텍스처 타깃이면 그 텍스처의 stencil())
            /// 그리는 FBO. 표본 수 > 1(spec-04q G9a·G9b)이면 다중 표본 텍스처(msaaColors·msaaDepth — keepSamples 가 없으면 닫을 때 버림)가 붙고,
            /// colors·depth 는 resolveFbo 에 붙은 단일 표본 결과입니다(깊이는 store STORE·sampledAfter·copySource 일 때만). 평균 색은 패스 끝
            /// glBlitNamedFramebuffer, 색 SAMPLE_ZERO·깊이는 셰이더 resolve(본체를 sampler2DMS 로 읽어 결과에 전체 화면 삼각형)입니다.
            /// 타깃 공유(shareFrom)면 빌린 텍스처의 참조를 쥐고 이 패스의 FBO 에 붙입니다.
            static constexpr uint32_t DEPTH_TARGET = TargetLayout::MAX_COLOR_TARGETS;
            static constexpr uint32_t NO_SHADER_RESOLVE = UINT32_MAX;
            GLuint fbo = 0;
            GLuint resolveFbo = 0;
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            uint32_t shaderKind[TargetLayout::MAX_COLOR_TARGETS + 1]{ NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE, NO_SHADER_RESOLVE,
                NO_SHADER_RESOLVE };   // ResolveKit 순(색 표본 0, 깊이 가장 가까움·표본 0·가장 멂)
            static_assert(TargetLayout::MAX_COLOR_TARGETS + 1 == 5, "shaderKind initializer");
            /// 사슬 서브패스의 패스(사슬 절): 칸 = 첨부 번호이고 FBO 에는 그 서브패스가 쓰는 것만 붙음(chainWrites·chainDepth).
            /// 사슬의 내부 노드만 돌립니다(chainRun).
            const ChainObject* chain = nullptr;
            uint32_t chainWrites = 0;
            bool chainDepth = false;
            bool chainRun = false;
            bool screen = false;                       // 화면 패스(PresentGraph) — 공유할 수 없음
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_INDICES = 32;   // 세트 하나의 동적 버퍼 수 상한(Vulkan 과 같음). 동적 UBO 다음 동적 저장 버퍼
            /// bindSet 이 정한 것. 그리기 직전에 지금 파이프라인이 선언한 자리만 묶습니다(파이프라인보다 먼저 정해도 됨).
            struct WantedSet {
                SetObject* set = nullptr;
                uint32_t indexCount = 0;
                uint32_t indices[MAX_DYNAMIC_INDICES]{};
            };
            bool recording = false;
            PipelineObject* pipeline = nullptr;
            WantedSet wanted[SHADER_SET_COUNT];
            const SetObject* checked[SHADER_SET_COUNT]{};   // 자기 타깃을 읽는지(피드백 루프) 이미 본 세트

            /// 노드가 패스를 연 뒤 record 를 부르기 전에. 기록 상태를 비웁니다.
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
            }

            /// record 가 끝난 뒤. 밖에서 원시 함수를 부르면 알리도록 하고, 세트 포인터를 남기지 않습니다.
            void endRecording() {
                recording = false;
                pipeline = nullptr;
                YR_CAPTURE(captureNode = nullptr;)
                for(WantedSet& w : wanted) w = WantedSet{};
                for(const SetObject*& c : checked) c = nullptr;
            }

            ~RenderPassObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(fbo) glDeleteFramebuffers(1, &fbo);
                if(resolveFbo) glDeleteFramebuffers(1, &resolveFbo);
                fbo = resolveFbo = 0;   // 본체 텍스처는 핸들이 놓음
            }
        };
    }

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
            if(gap || isDepthFormat(c.format) || toGLFormat(c.format).internal == 0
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
            for(uint32_t i = 0; i < colorCount + (hasDepth ? 1 : 0); ++i) {
                const bool isDepth = i == colorCount;
                if(!supportsFormat(isDepth ? dt.format : o.color[i].format, isDepth ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, (ctx->gfxLimits.colorSampleCounts & samples) ? GfxReason::FORMAT_MULTISAMPLE : GfxReason::MULTISAMPLE);
                    return {};
                }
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

        // ---- 타깃 공유(spec-04q G9b): 원본 패스의 그리는 면(표본 1 이면 텍스처, MSAA 면 keepSamples 로 만든 본체)을 빌림 ----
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
            if(ok && !msaa) ok = !(isDepth ? dt.sampledAfter : o.color[t].sampledAfter) || ti->sampled;   // 복사 원본은 따로 할 일이 없음
            // 스텐실 읽기(spec-38 GB④): 원본도 그 표시로 만들었어야 함(다른 백엔드와 같은 규칙 — 원본이 스텐실을 남김)
            if(ok && isDepth && dt.stencilSampledAfter) ok = src->options.depth.stencilSampledAfter;
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            borrowed[t] = *image;
        }

        // ---- MSAA 의 LOAD·resolve(spec-04q G9b): LOAD 는 본체가 남아 있을 때만(자기 본체 keepSamples, 빌린 본체는 위에서 봄).
        //      깊이 결과는 늘 셰이더 resolve(blit 은 표본을 구현이 고름), 색은 평균이면 blit·표본 0 이면 셰이더 ----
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

        // ---- 타깃: 타깃마다 그리는 면(표본 1 이면 텍스처, MSAA 면 다중 표본 텍스처 — 고정 표본 위치)을 그리는 FBO 에, MSAA 결과를 resolveFbo 에.
        //      빌린 것은 참조만 늘리고 이 패스의 FBO 에 붙임. 깊이 텍스처는 샘플링하면 깊이 값을 돌려줌(DEPTH_STENCIL_TEXTURE_MODE 기본).
        //      copySource 는 할 일이 없습니다(G5 의 읽기 때 씀) ----
        while(glGetError() != GL_NO_ERROR) {}
        glCreateFramebuffers(1, &p->fbo);
        if(msaa) glCreateFramebuffers(1, &p->resolveFbo);
        GLenum drawBuffers[TargetLayout::MAX_COLOR_TARGETS]{};
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const TextureFormat format = isDepth ? dt.format : o.color[t].format;
            const bool sampled = isDepth ? dt.sampledAfter : o.color[t].sampledAfter;
            const GLenum attachment = !isDepth ? GL_COLOR_ATTACHMENT0 + t : hasStencil(format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
            if(!isDepth) drawBuffers[t] = attachment;
            for(uint32_t role = 0; role < 2; ++role) {   // 0 = 그리는 면, 1 = MSAA 결과
                if(role == 1 && (!msaa || (isDepth && !depthResult))) continue;
                const bool body = msaa && role == 0;
                Texture& slot = isDepth ? (body ? p->msaaDepth : p->depth) : (body ? p->msaaColors[t] : p->colors[t]);
                if(texTarget[t]) {   // 텍스처 타깃(spec-38 GB①, 표본 1 이라 role 0 만): 사용자 텍스처의 (layer, mip) 하나를 붙임(큐브는 면이 층)
                    slot = isDepth ? dt.texture : o.color[t].texture;
                    auto ti = static_cast<const TextureObject*>(slot.get());
                    const GLint mip = GLint(isDepth ? dt.mip : o.color[t].mip);
                    if(ti->cubeType || ti->arrayType) glNamedFramebufferTextureLayer(p->fbo, attachment, ti->texture, mip, GLint(isDepth ? dt.layer : o.color[t].layer));
                    else glNamedFramebufferTexture(p->fbo, attachment, ti->texture, mip);
                    continue;
                }
                if(role == 0 && borrowed[t]) slot = borrowed[t];
                else {
                    auto tex = makeUnique<TextureObject>();
                    tex->width = o.width;
                    tex->height = o.height;
                    tex->internalFormat = toGLFormat(format).internal;
                    tex->engineFormat = format;
                    tex->sampled = !body && sampled;
                    tex->keptSamples = body && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                    if(tex->sampled) {   // 정수 타깃은 가장 가까운 점(spec-04r G10c — 거르는 샘플러면 GL 정수 텍스처가 불완전)
                        tex->defaultSampler = Graphics::createSampler(formatBaseType(format) != ShaderBaseType::FLOAT
                            ? SamplerCreationOptions{ Filter::NEAREST, Filter::NEAREST, Filter::NEAREST } : SamplerCreationOptions{});
                        if(!tex->defaultSampler) return {};   // 결과는 createSampler 가 남김
                    }
                    if(body) {
                        glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE, 1, &tex->texture);
                        glTextureStorage2DMultisample(tex->texture, GLsizei(samples), tex->internalFormat, GLsizei(o.width), GLsizei(o.height), GL_TRUE);
                    }
                    else {
                        glCreateTextures(GL_TEXTURE_2D, 1, &tex->texture);
                        glTextureStorage2D(tex->texture, 1, tex->internalFormat, GLsizei(o.width), GLsizei(o.height));
                    }
                    tex->generation = ctx->generation;
                    ctx->live.link(tex.get());
                    slot = Texture(tex.release());
                }
                glNamedFramebufferTexture(role == 1 ? p->resolveFbo : p->fbo, attachment, static_cast<const TextureObject*>(slot.get())->texture, 0);
            }
            // 셰이더 resolve 의 종류와 그 프로그램(처음 쓸 때 컨텍스트에 만듦 — 구운 GLSL 460)
            if(msaa && (isDepth ? depthResult : o.color[t].resolve == ColorResolve::SAMPLE_ZERO)) {
                const uint32_t kind = !isDepth ? 0u : dt.resolve == DepthResolve::NEAREST ? 1u : dt.resolve == DepthResolve::SAMPLE_ZERO ? 2u : 3u;
                p->shaderKind[t] = kind;
                if(!ctx->resolvePrograms[kind]) {
                    const unsigned char* const blobData[GLContext::RESOLVE_KINDS] = { msaa_resolve_color_frag_yrsh, msaa_resolve_depth_nearest_frag_yrsh,
                        msaa_resolve_depth_sample0_frag_yrsh, msaa_resolve_depth_farthest_frag_yrsh };
                    const size_t blobSize[GLContext::RESOLVE_KINDS] = { msaa_resolve_color_frag_yrsh_size, msaa_resolve_depth_nearest_frag_yrsh_size,
                        msaa_resolve_depth_sample0_frag_yrsh_size, msaa_resolve_depth_farthest_frag_yrsh_size };
                    ShaderBlob vsBlob, fsBlob;
                    size_t vsSize = 0, fsSize = 0;
                    const void* vsCode = ShaderBlob::open(msaa_resolve_vert_yrsh, msaa_resolve_vert_yrsh_size, &vsBlob) == ShaderBlob::Result::OK
                        ? vsBlob.code(ShaderTarget::GLSL, &vsSize) : nullptr;
                    const void* fsCode = ShaderBlob::open(blobData[kind], blobSize[kind], &fsBlob) == ShaderBlob::Result::OK ? fsBlob.code(ShaderTarget::GLSL, &fsSize) : nullptr;
                    GLuint program = 0;
                    if(vsCode && fsCode) {
                        GLuint shaders[2] = { glCreateShader(GL_VERTEX_SHADER), glCreateShader(GL_FRAGMENT_SHADER) };
                        const GLchar* codes[2] = { static_cast<const GLchar*>(vsCode), static_cast<const GLchar*>(fsCode) };
                        const GLint lengths[2] = { GLint(vsSize), GLint(fsSize) };
                        program = glCreateProgram();
                        GLint compiled = GL_TRUE;
                        for(int k = 0; k < 2; ++k) {
                            glShaderSource(shaders[k], 1, &codes[k], &lengths[k]);
                            glCompileShader(shaders[k]);
                            GLint ok = GL_FALSE;
                            glGetShaderiv(shaders[k], GL_COMPILE_STATUS, &ok);
                            compiled = compiled && ok;
                            glAttachShader(program, shaders[k]);
                        }
                        GLint linked = GL_FALSE;
                        if(compiled) {
                            glLinkProgram(program);
                            glGetProgramiv(program, GL_LINK_STATUS, &linked);
                        }
                        for(GLuint s : shaders) glDeleteShader(s);   // 프로그램에 붙어 있는 동안은 남음
                        if(!linked) {
                            LOGWITH("The MSAA resolve program failed to compile or link; kind", kind);
                            glDeleteProgram(program);
                            program = 0;
                        }
                    }
                    if(!program) {
                        detail::setGfxResult(GfxResult::BACKEND_ERROR);
                        return {};
                    }
                    ctx->resolvePrograms[kind] = program;
                    if(!ctx->resolveVao) glCreateVertexArrays(1, &ctx->resolveVao);
                }
            }
        }
        if(colorCount) glNamedFramebufferDrawBuffers(p->fbo, GLsizei(colorCount), drawBuffers);
        else glNamedFramebufferDrawBuffer(p->fbo, GL_NONE);
        glNamedFramebufferReadBuffer(p->fbo, colorCount ? GL_COLOR_ATTACHMENT0 : GL_NONE);
        if(msaa) {   // 결과 FBO: resolve 때 칸마다 그리기 버퍼를 바꿈. 읽기 버퍼는 칸 0(화면 패스의 표시 blit 이 읽음)
            if(colorCount) glNamedFramebufferDrawBuffers(p->resolveFbo, GLsizei(colorCount), drawBuffers);
            else glNamedFramebufferDrawBuffer(p->resolveFbo, GL_NONE);
            glNamedFramebufferReadBuffer(p->resolveFbo, colorCount ? GL_COLOR_ATTACHMENT0 : GL_NONE);
        }
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 것은 p 와 텍스처 핸들이 놓음
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        const GLenum status = glCheckNamedFramebufferStatus(p->fbo, GL_DRAW_FRAMEBUFFER);
        const GLenum resolveStatus = msaa && (colorCount || depthResult) ? glCheckNamedFramebufferStatus(p->resolveFbo, GL_DRAW_FRAMEBUFFER) : GL_FRAMEBUFFER_COMPLETE;
        if(status != GL_FRAMEBUFFER_COMPLETE || resolveStatus != GL_FRAMEBUFFER_COMPLETE) {   // 포맷 조합은 위에서 물었으므로 드라이버 사정입니다
            LOGWITH("GL framebuffer incomplete:", status, resolveStatus);
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(status != GL_FRAMEBUFFER_COMPLETE ? status : resolveStatus));
            return {};
        }
        // 스텐실 보기(spec-38 GB④): 텍스처 타깃이면 그 텍스처의 것(층·밉 통째), 아니면 깊이 텍스처(빌린 것 포함)의 것
        if(dt.stencilSampledAfter) {
            if(texTarget[DEPTH_T]) p->stencil = dt.texture.stencil();
            else if(TextureObject* sv = createStencilView(p->depth)) p->stencil = Texture(sv);
            if(!p->stencil) return {};   // 결과는 만드는 쪽이 남김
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
        static_cast<GLObject*>(get())->dispose();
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

    // GL 에는 표면 프리로테이션이 없습니다.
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
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 굽기 규칙의 자리(세트 s 의 UBO 지점·텍스처 유닛)로 묶습니다. 자리마다 이미 같은 것이
    // 묶여 있으면 생략하고(BindCache), 같은 세트는 파이프라인이 바뀌어도 같은 자리라 다시 묶을 일이 없습니다.
    // 뷰포트·가위의 y 는 UPPER_LEFT 라 메모리 행(위에서부터) 그대로 넣습니다.

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        glViewportIndexedf(0, x, y, width, height);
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
        glScissor(GLint(left), GLint(top), GLsizei(yr::max<int64_t>(0, right - left)), GLsizei(yr::max<int64_t>(0, bottom - top)));
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
        auto po = static_cast<PipelineObject*>(pipeline.get());
        if(!po || !po->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return; }
        if(po->targets != p->layout) {   // 타깃 배치가 다른 파이프라인: 알리고 이후 그리기를 건너뜀
            YR_DEBUG_ALERT("pipeline target layout does not match the pass");
            p->pipeline = nullptr;
            return;
        }
        if(p->pipeline == po) {
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;   // 같은 파이프라인은 생략
        }
        if(ctx->program != po->program) {
            glUseProgram(po->program);
            ctx->program = po->program;
        }
        if(ctx->vao != po->vao) {
            glBindVertexArray(po->vao);
            ctx->vao = po->vao;
        }
        // 고정 상태: 지금 값과 다른 것만(stateKnown 이 거짓이면 전부)
        const bool all = !ctx->stateKnown;
        FixedState& cur = ctx->state;
        const FixedState& want = po->state;
        if(all || cur.cull != want.cull) { if(want.cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); }
        if(all || cur.cullFace != want.cullFace) glCullFace(want.cullFace);
        if(all || cur.frontFace != want.frontFace) glFrontFace(want.frontFace);
        if(all || cur.depthTest != want.depthTest) { if(want.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
        if(all || cur.depthWrite != want.depthWrite) glDepthMask(want.depthWrite ? GL_TRUE : GL_FALSE);
        if(all || cur.depthFunc != want.depthFunc) glDepthFunc(want.depthFunc);
        {
            // glPolygonOffset(기울기, 상수). clamp 는 glPolygonOffsetClamp(4.6 코어, glad 는 확장 이름으로 읽어 없으면 비어 있음 — 그때 무시)
            const bool cb = cur.biasConstant != 0.0f || cur.biasSlope != 0.0f, wb = want.biasConstant != 0.0f || want.biasSlope != 0.0f;
            if(all || cb != wb) { if(wb) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL); }
            if(wb && (all || cur.biasConstant != want.biasConstant || cur.biasSlope != want.biasSlope || cur.biasClamp != want.biasClamp)) {
                if(glad_glPolygonOffsetClamp) glPolygonOffsetClamp(want.biasSlope, want.biasConstant, want.biasClamp);
                else glPolygonOffset(want.biasSlope, want.biasConstant);
            }
        }
        if(all || cur.stencilTest != want.stencilTest) { if(want.stencilTest) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST); }
        const GLenum faces[2] = { GL_FRONT, GL_BACK };
        for(int i = 0; i < 2; ++i) {
            const FixedState::StencilFace& c = cur.stencil[i];
            const FixedState::StencilFace& w = want.stencil[i];
            if(all || c.func != w.func || c.reference != w.reference || c.compareMask != w.compareMask) glStencilFuncSeparate(faces[i], w.func, w.reference, w.compareMask);
            if(all || c.writeMask != w.writeMask) glStencilMaskSeparate(faces[i], w.writeMask);
            if(all || c.fail != w.fail || c.depthFail != w.depthFail || c.pass != w.pass) glStencilOpSeparate(faces[i], w.fail, w.depthFail, w.pass);
        }
        for(GLuint i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const FixedState::Blend& c = cur.blend[i];
            const FixedState::Blend& w = want.blend[i];
            if(all || c.enable != w.enable) { if(w.enable) glEnablei(GL_BLEND, i); else glDisablei(GL_BLEND, i); }
            if(all || c.srcColor != w.srcColor || c.dstColor != w.dstColor || c.srcAlpha != w.srcAlpha || c.dstAlpha != w.dstAlpha) {
                glBlendFuncSeparatei(i, w.srcColor, w.dstColor, w.srcAlpha, w.dstAlpha);
            }
            if(all || c.colorOp != w.colorOp || c.alphaOp != w.alphaOp) glBlendEquationSeparatei(i, w.colorOp, w.alphaOp);
            if(all || c.writeMask != w.writeMask) {
                glColorMaski(i, (w.writeMask & COLOR_WRITE_R) != 0, (w.writeMask & COLOR_WRITE_G) != 0, (w.writeMask & COLOR_WRITE_B) != 0, (w.writeMask & COLOR_WRITE_A) != 0);
            }
        }
        if(all || std::memcmp(cur.blendColor, want.blendColor, sizeof(want.blendColor)) != 0) {
            glBlendColor(want.blendColor[0], want.blendColor[1], want.blendColor[2], want.blendColor[3]);
        }
        if(all || cur.alphaToCoverage != want.alphaToCoverage) {
            if(want.alphaToCoverage) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE); else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        }
        cur = want;
        ctx->stateKnown = true;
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
                // CPU 사본을 두지 않으므로 GPU 에서 바로 읽음(기다림 — 잡는 프레임에만)
                Array<uint8_t> bytes;
                bytes.resize(b->elementSize);
                glGetNamedBufferSubData(b->buffer, GLintptr(b->elementStride) * c.element, GLsizeiptr(b->elementSize), bytes.data());
                detail::gpuCaptureContentAdd(cap.at(), c, bytes.data());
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
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return; }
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
        // 오프셋·크기 4 의 배수는 Vulkan 계약(GL 은 상관없지만 같은 규칙으로 알림)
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
        PipelineObject* po = p->pipeline;

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
        BufferObject* m = mesh ? static_cast<BufferObject*>(mesh->get()) : nullptr;
        BufferObject* inst = instances ? static_cast<BufferObject*>(instances->get()) : nullptr;
        if((mesh && (!m || !m->isCurrent())) || (instances && (!inst || !inst->isCurrent()))) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return;
        }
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

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를 먼저 모두 검사한 뒤 묶음(검사에서 빠지면 아무것도 바꾸지 않음) ----
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프 — GL 에서 정의되지 않은 동작)는 알리고 건너뜀(세트가 바뀔 때만 봄)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 FBO 에 붙은 것은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
        }
        BindCache& bc = ctx->bound;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // UBO: 지점 1 + s × 16 부터 정적, 이어서 동적(고른 칸을 glBindBufferRange 로)
            uint32_t point = 1 + s * SHADER_GL_UBO_SET_STRIDE;
            for(const UniformBuffer& u : so.uniformBuffers) {
                auto b = static_cast<const BufferObject*>(u.get());
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != UINT32_MAX) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, point, b->buffer);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = UINT32_MAX;
                }
                ++point;
            }
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t offset = b->elementStride * w.indices[i];
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != offset) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, point, b->buffer, offset, b->bindSize);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = offset;
                }
                ++point;
            }
        }
        // 텍스처 유닛: 파이프라인이 합친 결합 쌍마다 그 세트의 텍스처와 짝 샘플러(없으면 텍스처의 기본 샘플러)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *p->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>((u.input ? ts.inputAttachments : ts.textures)[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : p->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                glBindTextureUnit(u.unit, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }
        // 저장 리소스(읽기만): 파이프라인이 매긴 지점·유닛으로
        {
            const SetObject* sets[SHADER_SET_COUNT]{};
            const uint32_t* indices[SHADER_SET_COUNT]{};
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                sets[s] = p->wanted[s].set;
                indices[s] = p->wanted[s].indices;
            }
            po->storage.bind(po->declared, sets, indices);
        }

        // ---- push: 바뀌었으면 그림자를 통째로 올림(지점은 디바이스를 만들 때 묶음) ----
        if(po->pushSize && ctx->pushDirty) {
            glNamedBufferSubData(ctx->pushBuffer, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            ctx->pushDirty = false;
        }

        // ---- 버퍼: 이 파이프라인의 VAO 에 같은 버퍼가 묶여 있으면 생략. 정점·인덱스는 같은 버퍼 ----
        if(m) {
            if(m->serial != po->boundVertex) {
                glVertexArrayVertexBuffer(po->vao, 0, m->buffer, GLintptr(m->vertexOffset), GLsizei(m->vertexStride));
                po->boundVertex = m->serial;
            }
            if(indexed && m->serial != po->boundIndex) {
                glVertexArrayElementBuffer(po->vao, m->buffer);
                po->boundIndex = m->serial;
            }
        }
        if(inst && inst->serial != po->boundInstance) {
            glVertexArrayVertexBuffer(po->vao, 1, inst->buffer, 0, GLsizei(inst->vertexStride));
            po->boundInstance = inst->serial;
        }
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) {
            const GLenum type = m->indexSize == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
            const uintptr_t offset = m->indexOffset + uintptr_t(first) * m->indexSize;
            glDrawElementsInstancedBaseVertexBaseInstance(po->topology, GLsizei(count), type, reinterpret_cast<const void*>(offset),
                GLsizei(instanceCount), 0, firstInstance);
        }
        else {
            glDrawArraysInstancedBaseInstance(po->topology, GLint(first), GLsizei(count), GLsizei(instanceCount), firstInstance);
        }
    }

    // 간접 그리기(spec-34 IBa): draw 와 같은 기록 + glDraw*Indirect(인자 버퍼를 DRAW_INDIRECT 로 묶음). 인덱스는 버퍼 맨 앞이라 인자의
    // firstIndex 가 그대로 맞습니다(BufferObject 의 배치).
    void RenderPass::drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, uint32_t drawCount, uint32_t stride, const Mesh* instances) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).uintArg("drawCount", drawCount).uintArg("stride", stride);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::drawIndirect outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirect without a (matching) pipeline — is this a mistake?"); return; }
        PipelineObject* po = p->pipeline;

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
        BufferObject* m = mesh ? static_cast<BufferObject*>(mesh->get()) : nullptr;
        BufferObject* inst = instances ? static_cast<BufferObject*>(instances->get()) : nullptr;
        if((mesh && (!m || !m->isCurrent())) || (instances && (!inst || !inst->isCurrent()))) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return;
        }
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
        auto a = static_cast<BufferObject*>(args.get());
        if(!a || !a->isCurrent()) { YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device"); return; }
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

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를 먼저 모두 검사한 뒤 묶음(검사에서 빠지면 아무것도 바꾸지 않음) ----
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프 — GL 에서 정의되지 않은 동작)는 알리고 건너뜀(세트가 바뀔 때만 봄)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 FBO 에 붙은 것은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
        }
        BindCache& bc = ctx->bound;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // UBO: 지점 1 + s × 16 부터 정적, 이어서 동적(고른 칸을 glBindBufferRange 로)
            uint32_t point = 1 + s * SHADER_GL_UBO_SET_STRIDE;
            for(const UniformBuffer& u : so.uniformBuffers) {
                auto b = static_cast<const BufferObject*>(u.get());
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != UINT32_MAX) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, point, b->buffer);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = UINT32_MAX;
                }
                ++point;
            }
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t offset = b->elementStride * w.indices[i];
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != offset) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, point, b->buffer, offset, b->bindSize);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = offset;
                }
                ++point;
            }
        }
        // 텍스처 유닛: 파이프라인이 합친 결합 쌍마다 그 세트의 텍스처와 짝 샘플러(없으면 텍스처의 기본 샘플러)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *p->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>((u.input ? ts.inputAttachments : ts.textures)[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : p->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                glBindTextureUnit(u.unit, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }
        // 저장 리소스(읽기만): 파이프라인이 매긴 지점·유닛으로
        {
            const SetObject* sets[SHADER_SET_COUNT]{};
            const uint32_t* indices[SHADER_SET_COUNT]{};
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                sets[s] = p->wanted[s].set;
                indices[s] = p->wanted[s].indices;
            }
            po->storage.bind(po->declared, sets, indices);
        }

        // ---- push: 바뀌었으면 그림자를 통째로 올림(지점은 디바이스를 만들 때 묶음) ----
        if(po->pushSize && ctx->pushDirty) {
            glNamedBufferSubData(ctx->pushBuffer, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            ctx->pushDirty = false;
        }

        // ---- 버퍼: 이 파이프라인의 VAO 에 같은 버퍼가 묶여 있으면 생략. 정점·인덱스는 같은 버퍼 ----
        if(m) {
            if(m->serial != po->boundVertex) {
                glVertexArrayVertexBuffer(po->vao, 0, m->buffer, GLintptr(m->vertexOffset), GLsizei(m->vertexStride));
                po->boundVertex = m->serial;
            }
            if(indexed && m->serial != po->boundIndex) {
                glVertexArrayElementBuffer(po->vao, m->buffer);
                po->boundIndex = m->serial;
            }
        }
        if(inst && inst->serial != po->boundInstance) {
            glVertexArrayVertexBuffer(po->vao, 1, inst->buffer, 0, GLsizei(inst->vertexStride));
            po->boundInstance = inst->serial;
        }
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); if(!cap.drawn()) return;)
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, a->buffer);
        const GLenum type = indexed && m->indexSize == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        if(!ctx->indirectFallback) {
            if(indexed) glMultiDrawElementsIndirect(po->topology, type, reinterpret_cast<const void*>(uintptr_t(offset)), GLsizei(drawCount), GLsizei(stride));
            else glMultiDrawArraysIndirect(po->topology, reinterpret_cast<const void*>(uintptr_t(offset)), GLsizei(drawCount), GLsizei(stride));
        }
        else {   // 하나씩(시험 폴백)
            for(uint32_t i = 0; i < drawCount; ++i) {
                const void* at = reinterpret_cast<const void*>(uintptr_t(offset) + uintptr_t(stride) * i);
                if(indexed) glDrawElementsIndirect(po->topology, type, at);
                else glDrawArraysIndirect(po->topology, at);
            }
        }
    }

    // 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같은 기록 + glMultiDraw*IndirectCount(4.6 코어, 개수는 GL_PARAMETER_BUFFER).
    void RenderPass::drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                                       uint32_t maxDrawCount, uint32_t stride, const Mesh* instances) {
        const uint32_t drawCount = maxDrawCount;
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT_COUNT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).resourceArg("count", count).uintArg("countOffset", countOffset).uintArg("maxDrawCount", maxDrawCount).uintArg("stride", stride);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount without a (matching) pipeline — is this a mistake?"); return; }
        PipelineObject* po = p->pipeline;

        // ---- 메시: 파이프라인의 흐름과 대조(정점 흐름이 있으면 메시 필수·간격 같음, 인스턴스 메시는 인덱스 없음) ----
        BufferObject* m = mesh ? static_cast<BufferObject*>(mesh->get()) : nullptr;
        BufferObject* inst = instances ? static_cast<BufferObject*>(instances->get()) : nullptr;
        if((mesh && (!m || !m->isCurrent())) || (instances && (!inst || !inst->isCurrent()))) {
            YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device");
            return;
        }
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
        auto a = static_cast<BufferObject*>(args.get());
        if(!a || !a->isCurrent()) { YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device"); return; }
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
        auto cb = static_cast<BufferObject*>(count.get());
        if(!cb || !cb->isCurrent()) { YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device"); return; }
        if(!cb->indirect) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count is not an indirect storage buffer"); return; }
        const uint64_t countBytes = uint64_t(cb->elementStride) * cb->elementCount;
        if(countOffset % 4 || countOffset > countBytes || countBytes - countOffset < 4) {
            YR_DEBUG_ALERT("RenderPass::drawIndirectCount: count offset", countOffset, "does not fit the buffer of", countBytes, "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: 파이프라인이 선언한 자리마다 정해 둔 세트를 먼저 모두 검사한 뒤 묶음(검사에서 빠지면 아무것도 바꾸지 않음) ----
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프 — GL 에서 정의되지 않은 동작)는 알리고 건너뜀(세트가 바뀔 때만 봄)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 FBO 에 붙은 것은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
        }
        BindCache& bc = ctx->bound;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = p->wanted[s];
            const SetObject& so = *w.set;
            // UBO: 지점 1 + s × 16 부터 정적, 이어서 동적(고른 칸을 glBindBufferRange 로)
            uint32_t point = 1 + s * SHADER_GL_UBO_SET_STRIDE;
            for(const UniformBuffer& u : so.uniformBuffers) {
                auto b = static_cast<const BufferObject*>(u.get());
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != UINT32_MAX) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, point, b->buffer);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = UINT32_MAX;
                }
                ++point;
            }
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t offset = b->elementStride * w.indices[i];
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != offset) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, point, b->buffer, offset, b->bindSize);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = offset;
                }
                ++point;
            }
        }
        // 텍스처 유닛: 파이프라인이 합친 결합 쌍마다 그 세트의 텍스처와 짝 샘플러(없으면 텍스처의 기본 샘플러)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *p->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>((u.input ? ts.inputAttachments : ts.textures)[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : p->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                glBindTextureUnit(u.unit, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }
        // 저장 리소스(읽기만): 파이프라인이 매긴 지점·유닛으로
        {
            const SetObject* sets[SHADER_SET_COUNT]{};
            const uint32_t* indices[SHADER_SET_COUNT]{};
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                sets[s] = p->wanted[s].set;
                indices[s] = p->wanted[s].indices;
            }
            po->storage.bind(po->declared, sets, indices);
        }

        // ---- push: 바뀌었으면 그림자를 통째로 올림(지점은 디바이스를 만들 때 묶음) ----
        if(po->pushSize && ctx->pushDirty) {
            glNamedBufferSubData(ctx->pushBuffer, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            ctx->pushDirty = false;
        }

        // ---- 버퍼: 이 파이프라인의 VAO 에 같은 버퍼가 묶여 있으면 생략. 정점·인덱스는 같은 버퍼 ----
        if(m) {
            if(m->serial != po->boundVertex) {
                glVertexArrayVertexBuffer(po->vao, 0, m->buffer, GLintptr(m->vertexOffset), GLsizei(m->vertexStride));
                po->boundVertex = m->serial;
            }
            if(indexed && m->serial != po->boundIndex) {
                glVertexArrayElementBuffer(po->vao, m->buffer);
                po->boundIndex = m->serial;
            }
        }
        if(inst && inst->serial != po->boundInstance) {
            glVertexArrayVertexBuffer(po->vao, 1, inst->buffer, 0, GLsizei(inst->vertexStride));
            po->boundInstance = inst->serial;
        }
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); cap.indirect(count, countOffset, 4); if(!cap.drawn()) return;)
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, a->buffer);
        const GLenum type = indexed && m->indexSize == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        if(!ctx->indirectFallback) {   // 개수는 PARAMETER_BUFFER 의 countOffset
            glBindBuffer(GL_PARAMETER_BUFFER, cb->buffer);
            if(indexed) glMultiDrawElementsIndirectCount(po->topology, type, reinterpret_cast<const void*>(uintptr_t(offset)), GLintptr(countOffset), GLsizei(maxDrawCount), GLsizei(stride));
            else glMultiDrawArraysIndirectCount(po->topology, reinterpret_cast<const void*>(uintptr_t(offset)), GLintptr(countOffset), GLsizei(maxDrawCount), GLsizei(stride));
        }
        else {   // 시험 폴백: count 를 보지 않고 maxDrawCount 개를 하나씩
            for(uint32_t i = 0; i < drawCount; ++i) {
                const void* at = reinterpret_cast<const void*>(uintptr_t(offset) + uintptr_t(stride) * i);
                if(indexed) glDrawElementsIndirect(po->topology, type, at);
                else glDrawArraysIndirect(po->topology, at);
            }
        }
    }

#if YR_GPU_PROFILE
    // GPU 측정 구간(spec-29 GT ②a): 현재 컨텍스트에 시각 질의
    void RenderPass::beginGpuScope(const char* name) {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->recording) rp->profile.begin(GPU_PROFILE_IMMEDIATE, name);
    }
    void RenderPass::endGpuScope() {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->recording) rp->profile.end(GPU_PROFILE_IMMEDIATE);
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
            if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("DrawItem has an empty or stale set"); return; }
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
    //   BUFFER : 버퍼 객체. 텍셀 원본은 glGetTextureSubImage 를 그 버퍼(GL_PIXEL_PACK_BUFFER)로 받아 꽉 찬 행으로 담습니다(GL_PACK_ALIGNMENT 1).
    //            성분 배치는 엔진 포맷 그대로이고(BGRA8 은 GL_BGRA), D24S8 은 GL_UNSIGNED_INT_24_8(32비트 칸의 위 24비트가 깊이),
    //            D32F 는 float 입니다.
    //   TEXTURE: 원본과 같은 저장소 포맷의 텍스처로 glCopyImageSubData(깊이도 됨).
    //   AUTO   : 깊이도 직접 읽히므로 늘 BUFFER 입니다.
    // UPPER_LEFT 라 텍스처 메모리 0 행이 위라 행 순서가 Vulkan·D3D 와 같습니다. 즉시형이라 호출 순서가 실행 순서이고, 컴퓨트가 쓴 것은
    //   컴퓨트 노드 끝의 glMemoryBarrier(버퍼·텍스처 갱신 비트 포함)가 복사에 넘깁니다.
    // 읽기: 요청 때 원본 → 읽기용 버퍼 복사와 펜스(glFenceSync)를 바로 냅니다. 펜스가 지나면 펌프가 맵해서(D24 는 float 로) 콜백합니다.

    namespace {
        struct CopyTargetObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            enum class Source : uint32_t { COLOR, DEPTH, TEXTURE, BUFFER };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;
            uint32_t width = 0, height = 0;
            uint32_t mip = 0;       // 저장 텍스처 원본의 밉(createCopyTarget, spec-04r G10b)
            uint64_t size = 0;      // BUFFER 의 바이트 수(텍셀 원본은 꽉 찬 w × h × 텍셀 바이트)
            GLuint buffer = 0;      // BUFFER
            Texture texture;        // TEXTURE

            ~CopyTargetObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(buffer) glDeleteBuffers(1, &buffer);
                buffer = 0;
            }

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 만든 텍스처 객체를 *made 로 돌려줍니다(핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            /// 실패하면 GL 오류(0 이면 성공).
            GLenum allocate(TextureObject** made) {
                while(glGetError() != GL_NO_ERROR) {}
                if(kind == CopyTargetKind::BUFFER) {
                    if(source != Source::BUFFER) size = uint64_t(width) * height * formatBytes(format);
                    glCreateBuffers(1, &buffer);
                    glNamedBufferStorage(buffer, GLsizeiptr(size), nullptr, 0);
                    return glGetError();
                }
                auto t = makeUnique<TextureObject>();
                t->width = width;
                t->height = height;
                t->sampled = true;
                t->engineFormat = format;
                t->internalFormat = toGLFormat(format).internal;
                t->defaultSampler = Graphics::createSampler(formatBaseType(format) != ShaderBaseType::FLOAT
                    ? SamplerCreationOptions{ Filter::NEAREST, Filter::NEAREST, Filter::NEAREST } : SamplerCreationOptions{});
                if(!t->defaultSampler) return GL_OUT_OF_MEMORY;
                glCreateTextures(GL_TEXTURE_2D, 1, &t->texture);
                glTextureStorage2D(t->texture, 1, t->internalFormat, GLsizei(width), GLsizei(height));
                const GLenum err = glGetError();
                if(err != GL_NO_ERROR) return err;   // t 의 소멸자가 놓음
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *made = t.release();
                return GL_NO_ERROR;
            }
        };

        /// 빈 핸들·옛 디바이스의 핸들이면 nullptr.
        CopyTargetObject* liveCopyTarget(detail::GfxObject* o) {
            auto c = static_cast<CopyTargetObject*>(o);
            return c && c->isCurrent() ? c : nullptr;
        }

        /// 복사 기록. 복사 노드·패스 노드의 일회성 복사·읽기가 함께 씁니다. 검사에 걸리면 알리고 false(기록 안 함).
        struct TransferRecording {
            /// 텍스처 src(밉 level, 엔진 포맷 format)의 (x, y, z) 부터 w × h × 1 을 버퍼 dst 의 0 부터 꽉 찬 행으로 받습니다. z 는 배열의 층·3D 의
            /// z 조각(저장 텍스처 원본만 0 이 아님, spec-04r G10b).
            static void readImage(GLuint src, TextureFormat format, uint32_t x, uint32_t y, uint32_t w, uint32_t h, GLuint dst, GLint level = 0, GLint z = 0) {
                const GLFormat f = toGLFormat(format);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, dst);
                glGetTextureSubImage(src, level, GLint(x), GLint(y), z, GLsizei(w), GLsizei(h), 1, f.format, f.type,
                    GLsizei(uint64_t(w) * h * formatBytes(format)), nullptr);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            }

            /// 받는 쪽으로의 텍셀 복사 하나. 받는 쪽의 출처·포맷·크기가 맞는지는 부르는 쪽이 봤습니다.
            /// srcTarget·level·z 는 원본의 타깃(GL_TEXTURE_2D·2D_ARRAY·3D)·밉·층/z 조각(저장 텍스처 원본, spec-04r G10b — 그 밖은 기본값).
            static void copyImageToTarget(GLuint src, uint32_t x, uint32_t y, CopyTargetObject* c, GLenum srcTarget = GL_TEXTURE_2D, GLint level = 0, GLint z = 0) {
                if(c->kind == CopyTargetKind::BUFFER) {
                    readImage(src, c->format, x, y, c->width, c->height, c->buffer, level, z);
                    return;
                }
                auto t = static_cast<TextureObject*>(c->texture.get());
                glCopyImageSubData(src, srcTarget, level, GLint(x), GLint(y), z, t->texture, GL_TEXTURE_2D, 0, 0, 0, 0,
                    GLsizei(c->width), GLsizei(c->height), 1);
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
                copyImageToTarget(static_cast<TextureObject*>(rp->colors[i].get())->texture, x, y, c);
                return true;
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
                copyImageToTarget(static_cast<TextureObject*>(rp->depth.get())->texture, x, y, c);
                return true;
            }
        };

        // ---- 읽기 요청 하나(Graphics::readback 세 갈래가 함께 씀) ----
        struct ReadbackRequest {
            GLContext::ReadbackStaging staging;

            /// need 바이트가 드는 읽기용 버퍼를 고릅니다(없으면 만듦). 실패하면 GL 오류.
            GLenum open(uint64_t need) {
                while(glGetError() != GL_NO_ERROR) {}   // submit 이 옮기기의 오류만 보게
                Array<GLContext::ReadbackStaging>& pool = ctx->freeStaging;
                size_t best = pool.size();
                for(size_t i = 0; i < pool.size(); ++i) {
                    if(pool[i].capacity >= need && (best == pool.size() || pool[i].capacity < pool[best].capacity)) best = i;
                }
                if(best < pool.size()) {
                    staging = pool[best];
                    pool.erase(pool.begin() + static_cast<ptrdiff_t>(best));
                    return GL_NO_ERROR;
                }
                staging.capacity = yr::max<uint64_t>(need, 4);
                glCreateBuffers(1, &staging.buffer);
                glNamedBufferStorage(staging.buffer, GLsizeiptr(staging.capacity), nullptr, GL_MAP_READ_BIT | GL_CLIENT_STORAGE_BIT);
                const GLenum err = glGetError();
                if(err != GL_NO_ERROR) {
                    glDeleteBuffers(1, &staging.buffer);
                    staging = GLContext::ReadbackStaging{};
                }
                return err;
            }

            /// 옮기기 뒤에 펜스를 걸고 기다리는 읽기로 쌓아 표를 돌려줍니다. 옮기기에서 GL 오류가 났으면 되돌리고 실패 콜백을 예약합니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, bool depth24) {
                const GLenum err = glGetError();
                GLsync fence = err == GL_NO_ERROR ? glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0) : nullptr;
                if(!fence) {
                    ctx->freeStaging.pushBack(staging);
                    const GfxResult r = err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR;
                    detail::setGfxResult(r, int64_t(err));
                    return detail::failReadback(callback, user, r);
                }
                glFlush();   // 펌프가 기다리지 않고 묻으므로 여기서 GPU 로 보냄
                GLContext::PendingReadback p;
                p.ticket = detail::issueReadbackTicket();
                p.callback = callback;
                p.user = user;
                p.fence = fence;
                p.staging = staging;
                p.depth24 = depth24;
                p.meta = meta;
                ctx->readbacks.pushBack(p);
                detail::setGfxResult(GfxResult::OK);
                return { p.ticket };
            }
        };
    }

#if YR_GPU_CAPTURE
    // ---- 프레임 캡처의 내용(spec-65 FC3) ----
    // 노드 끝에서 읽기용 버퍼로 옮기고 펜스를 겁니다(읽기 요청과 같은 길). 사슬은 서브패스 사이를 끊지 않게 끝에서 한 번에 합니다.

    namespace {
        /// 자리를 잡고 받을 버퍼를 엽니다. 담을 것이 없으면(까닭만·상한) 0.
        uint32_t captureOpen(GpuCaptureToken at, const GpuCaptureContent& c, ReadbackRequest& q) {
            const uint32_t id = detail::gpuCaptureContentAdd(at, c);
            if(!id || q.open(c.size) == GL_NO_ERROR) return id;
            ReadbackResult r;
            r.result = GfxResult::OUT_OF_DEVICE_MEMORY;
            detail::gpuCaptureArrived(r, reinterpret_cast<void*>(uintptr_t(id)));
            return 0;
        }

        /// 텍스처의 밉·층(3D 는 z 조각) 하나.
        void captureImage(GpuCaptureToken at, GpuCaptureContent c, const TextureObject* t, uint32_t mip, uint32_t layer) {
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
            if(!c.missing) c.size = uint64_t(c.width) * c.height * formatBytes(t->engineFormat);
            ReadbackRequest q;
            const uint32_t id = captureOpen(at, c, q);
            if(!id) return;
            TransferRecording::readImage(t->texture, t->engineFormat, 0, 0, c.width, c.height, q.staging.buffer, GLint(mip), GLint(layer));
            ReadbackResult meta;
            meta.width = c.width;
            meta.height = c.height;
            meta.size = size_t(c.size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, t->engineFormat == TextureFormat::D24_UNORM_S8_UINT);
        }

        void captureBuffer(GpuCaptureToken at, GpuCaptureContent c, const BufferObject* b, uint64_t base, uint64_t offset, uint64_t size) {
            c.offset = offset;
            c.size = size;
            ReadbackRequest q;
            const uint32_t id = size ? captureOpen(at, c, q) : 0;
            if(!id) return;
            glCopyNamedBufferSubData(b->buffer, q.staging.buffer, GLintptr(base + offset), 0, GLsizeiptr(size));
            ReadbackResult meta;
            meta.size = size_t(size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, false);
        }

        /// 노드가 쓴 고른 자원과 간접 인자(gpuCaptureTouched)를 뜨고 비웁니다. captureResource 의 gpuCaptureReadNow 이기도 합니다.
        void captureTouched() {
            Array<detail::GpuCaptureTouch> list;
            list.swap(detail::gpuCaptureTouched());
            if(!ctx) return;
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
                        const uint32_t n = t->layered ? yr::max(t->depth >> m, 1u) : t->layers;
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
                    captureBuffer(q.at, c, b, b->vertexOffset, 0, uint64_t(b->vertexStride) * b->vertexCapacity);
                    c.kind = GpuCaptureContentKind::INDICES;
                    c.format = b->indexSize == 2 ? "R16_UINT" : "R32_UINT";
                    captureBuffer(q.at, c, b, b->indexOffset, 0, uint64_t(b->indexSize) * b->indexCapacity);
                }
                else {
                    c.kind = q.indirect ? GpuCaptureContentKind::INDIRECT : GpuCaptureContentKind::BUFFER;
                    captureBuffer(q.at, c, b, 0, q.offset, q.indirect ? q.size : uint64_t(b->elementStride) * b->elementCount);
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
                if((isDepth ? o.depth.format : o.color[i].format) == TextureFormat::NONE && (isDepth || !rp->screen)) continue;
                const Texture& h = isDepth ? rp->depth : rp->colors[i];
                GpuCaptureResource d;
                GpuCaptureContent c;
                c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                c.slot = isDepth ? 0 : i;
                if((isDepth ? o.depth.store : o.color[i].store) == StoreOp::DISCARD) c.missing = "discarded at the end of the pass";
                if(!h || (rp->screen && !isDepth)) {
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
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        auto rp = static_cast<const RenderPassObject*>(pass.get());
        if(!rp || !rp->isCurrent() || colorIndex >= TargetLayout::MAX_COLOR_TARGETS || static_cast<uint32_t>(kind) > static_cast<uint32_t>(CopyTargetKind::AUTO)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorIndex >= rp->colorCount || !rp->colors[colorIndex] || !rp->options.color[colorIndex].copySource) {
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
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 읽히므로 버퍼
        c->format = format;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        const GLenum err = c->allocate(&made);
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        if(!ctx) {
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
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 깊이도 직접 읽힘
        c->format = format;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        const GLenum err = c->allocate(&made);
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        if(!ctx) {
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
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 직접 읽히므로 버퍼
        c->format = t->engineFormat;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        const GLenum err = c->allocate(&made);
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        if(!ctx) {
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
        const GLenum err = c->allocate(&made);
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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
        static_cast<GLObject*>(get())->dispose();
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
        if(!ctx) {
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

        const uint64_t need = buffer ? c->size : uint64_t(c->width) * c->height * formatBytes(c->format);
        ReadbackRequest q;
        const GLenum err = q.open(need);
        if(err != GL_NO_ERROR) {
            const GfxResult r = err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR;
            detail::setGfxResult(r, int64_t(err));
            return detail::failReadback(callback, user, r);
        }
        if(c->kind == CopyTargetKind::BUFFER) glCopyNamedBufferSubData(c->buffer, q.staging.buffer, 0, 0, GLsizeiptr(need));
        else TransferRecording::readImage(static_cast<TextureObject*>(c->texture.get())->texture, c->format, 0, 0, c->width, c->height, q.staging.buffer);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, depth && c->format == TextureFormat::D24_UNORM_S8_UINT);
    }

    ReadbackTicket Graphics::readback(const Texture& texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
        ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", texture).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!callback) return {};
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(!t->storage || t->layered) {   // 3D 는 직접 원본이 아님(TransferPass::copy 의 z 조각으로, spec-04r G10b)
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

        ReadbackRequest q;
        const GLenum err = q.open(meta.size);
        if(err != GL_NO_ERROR) {
            const GfxResult r = err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR;
            detail::setGfxResult(r, int64_t(err));
            return detail::failReadback(callback, user, r);
        }
        TransferRecording::readImage(t->texture, t->engineFormat, x, y, width, height, q.staging.buffer);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", buffer).uintArg("offset", offset).uintArg("size", size);)
        if(!callback) return {};
        if(!ctx) {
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

        ReadbackRequest q;
        const GLenum err = q.open(size);
        if(err != GL_NO_ERROR) {
            const GfxResult r = err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR;
            detail::setGfxResult(r, int64_t(err));
            return detail::failReadback(callback, user, r);
        }
        glCopyNamedBufferSubData(b->buffer, q.staging.buffer, GLintptr(offset), 0, GLsizeiptr(size));
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, false);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        // 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        Array<GLContext::PendingReadback> done;
        Array<GLContext::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            bool finished = v[i].lost;
            if(!finished) {
                const GLenum s = glClientWaitSync(v[i].fence, 0, 0);
                if(s == GL_WAIT_FAILED) v[i].lost = true;
                finished = s != GL_TIMEOUT_EXPIRED;
            }
            if(finished) {
                done.pushBack(v[i]);
                v.erase(v.begin() + static_cast<ptrdiff_t>(i));
            }
            else ++i;
        }
        Array<uint8_t> packed;
        for(GLContext::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            bool mapped = false;
            if(p.lost) {
                res = ReadbackResult{};
                res.result = GfxResult::DEVICE_LOST;
            }
            else {
                const void* m = glMapNamedBufferRange(p.staging.buffer, 0, GLsizeiptr(res.size ? res.size : 4), GL_MAP_READ_BIT);
                if(!m) {
                    res = ReadbackResult{};
                    res.result = GfxResult::BACKEND_ERROR;
                }
                else {
                    mapped = true;
                    const uint8_t* src = static_cast<const uint8_t*>(m);
                    if(p.depth24) {   // D24 정수(위 24비트) → float
                        packed.resize(res.size);
                        for(size_t i = 0; i < res.size / 4; ++i) {
                            uint32_t bits;
                            std::memcpy(&bits, src + i * 4, 4);
                            const float f = float(bits >> 8) / 16777215.0f;
                            std::memcpy(packed.data() + i * 4, &f, 4);
                        }
                        src = packed.data();
                    }
                    res.data = src;
                }
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(mapped && ctx) glUnmapNamedBuffer(p.staging.buffer);
            if(p.fence && ctx) glDeleteSync(p.fence);
            if(p.staging.buffer && ctx) {
                if(ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack(p.staging);   // 링: 넷까지
                else glDeleteBuffers(1, &p.staging.buffer);
            }
        }
    }

    // ---- 패스 노드 ----

    void PassGraph::execute() {
        if(!ctx) return;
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
#if YR_GPU_PROFILE
        // 이 함수 범위가 노드(spec-29 GT ②a). 사슬 서브패스로 도는 안쪽 패스는 바깥 SubpassGraph 가 잼
        detail::GpuProfileNodeMark profileMark(rp->chainRun ? nullptr : GPU_PROFILE_IMMEDIATE, GpuProfileKind::PASS, debugName());
        if(!rp->chainRun) rp->profile.start(profileMark.id());
#endif
        const RenderPassCreationOptions& o = rp->options;

        // 1. FBO 를 묶고 뷰포트·가위는 타깃 전체(지우기도 가위를 따름)
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
        glViewport(0, 0, GLsizei(o.width), GLsizei(o.height));
        glScissor(0, 0, GLsizei(o.width), GLsizei(o.height));

        // 2. DONT_CARE 는 버리고, CLEAR 는 지움(깊이·스텐실 지우기는 쓰기 마스크를 따르므로 열어 둠)
        GLenum dontCare[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        GLsizei dontCareCount = 0;
        const GLenum depthAttachment = hasStencil(o.depth.format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
        // 색 지우기는 색 쓰기 마스크를 따르므로 열어 둠(전역 함수가 모든 타깃에 넣음)
        {
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
        }
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(o.color[i].load == LoadOp::CLEAR) {   // 정수 타깃은 정수 그대로(spec-04r G10c, R32_SINT 는 비트 그대로)
                const ShaderBaseType bt = formatBaseType(o.color[i].format);
                if(bt == ShaderBaseType::UINT) glClearNamedFramebufferuiv(rp->fbo, GL_COLOR, GLint(i), o.color[i].clearUint);
                else if(bt == ShaderBaseType::INT) {
                    GLint v[4];
                    std::memcpy(v, o.color[i].clearUint, sizeof(v));
                    glClearNamedFramebufferiv(rp->fbo, GL_COLOR, GLint(i), v);
                }
                else glClearNamedFramebufferfv(rp->fbo, GL_COLOR, GLint(i), o.color[i].clear);
            }
            else if(o.color[i].load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = GL_COLOR_ATTACHMENT0 + i;
        }
        const bool hasDepthTarget = rp->depth || rp->msaaDepth;   // MSAA 깊이는 텍스처 핸들 없이 그리는 FBO 에만 있음
        if(hasDepthTarget && o.depth.load == LoadOp::CLEAR) {
            if(!ctx->state.depthWrite || !ctx->stateKnown) {
                glDepthMask(GL_TRUE);
                ctx->state.depthWrite = true;
            }
            if(hasStencil(o.depth.format)) {
                if(ctx->state.stencil[0].writeMask != 0xffffffffu || !ctx->stateKnown) {   // 스텐실 지우기는 앞면 쓰기 마스크를 따름
                    glStencilMaskSeparate(GL_FRONT, 0xffffffffu);
                    ctx->state.stencil[0].writeMask = 0xffffffffu;
                }
                glClearNamedFramebufferfi(rp->fbo, GL_DEPTH_STENCIL, 0, o.depth.clearDepth, GLint(o.depth.clearStencil));
            }
            else {
                glClearNamedFramebufferfv(rp->fbo, GL_DEPTH, 0, &o.depth.clearDepth);
            }
        }
        else if(hasDepthTarget && o.depth.load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = depthAttachment;
        if(dontCareCount) glInvalidateNamedFramebufferData(rp->fbo, dontCareCount, dontCare);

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

        // 4. MSAA(표본 수 > 1)면 STORE 인 색 타깃을 본체 → 결과로 blit(resolve, 평균). blit 은 가위·색 쓰기 마스크를 따르므로 전체·열림으로 두고,
        //    결과 FBO 의 그리기 버퍼를 그 칸 하나로 바꿔 칸마다 합니다(같은 크기·같은 포맷이라 GL_NEAREST). 뒤에 본체(깊이 포함)를 버림
        if(rp->resolveFbo) {
            glScissor(0, 0, GLsizei(o.width), GLsizei(o.height));
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
            GLenum drawBuffers[TargetLayout::MAX_COLOR_TARGETS]{};
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                drawBuffers[i] = GL_COLOR_ATTACHMENT0 + i;
                if(o.color[i].store != StoreOp::STORE || rp->shaderKind[i] != RenderPassObject::NO_SHADER_RESOLVE) continue;
                glNamedFramebufferReadBuffer(rp->fbo, GL_COLOR_ATTACHMENT0 + i);
                glNamedFramebufferDrawBuffer(rp->resolveFbo, GL_COLOR_ATTACHMENT0 + i);
                glBlitNamedFramebuffer(rp->fbo, rp->resolveFbo, 0, 0, GLint(o.width), GLint(o.height), 0, 0, GLint(o.width), GLint(o.height),
                    GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
            // 셰이더 resolve(spec-04q G9b — 색 SAMPLE_ZERO·깊이): 결과 FBO 에 본체를 유닛 0 의 sampler2DMS 로 읽는 전체 화면 삼각형 하나.
            // 색은 그 칸만 그리기 버퍼로(깊이 시험 끔), 깊이는 그리기 버퍼 없이 늘 통과·쓰기(gl_FragDepth). 고정 상태를 직접 바꾸므로
            // stateKnown 을 끄고(다음 bindPipeline 이 전부 넣음) 유닛 0 기억을 비웁니다.
            bool shaderResolve = false;
            for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) shaderResolve = shaderResolve || rp->shaderKind[t] != RenderPassObject::NO_SHADER_RESOLVE;
            if(shaderResolve) {
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->resolveFbo);
                glViewport(0, 0, GLsizei(o.width), GLsizei(o.height));
                glDisable(GL_CULL_FACE);
                glDisable(GL_BLEND);
                glDisable(GL_POLYGON_OFFSET_FILL);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
                glDepthFunc(GL_ALWAYS);
                glDepthMask(GL_TRUE);
                glBindVertexArray(ctx->resolveVao);
                ctx->vao = ctx->resolveVao;
                for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
                    const uint32_t kind = rp->shaderKind[t];
                    if(kind == RenderPassObject::NO_SHADER_RESOLVE) continue;
                    const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
                    if(isDepth) {
                        glNamedFramebufferDrawBuffer(rp->resolveFbo, GL_NONE);
                        glEnable(GL_DEPTH_TEST);
                    }
                    else {
                        glNamedFramebufferDrawBuffer(rp->resolveFbo, GL_COLOR_ATTACHMENT0 + t);
                        glDisable(GL_DEPTH_TEST);
                    }
                    glUseProgram(ctx->resolvePrograms[kind]);
                    ctx->program = ctx->resolvePrograms[kind];
                    glBindTextureUnit(0, static_cast<const TextureObject*>((isDepth ? rp->msaaDepth : rp->msaaColors[t]).get())->texture);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                }
                glBindTextureUnit(0, 0);
                ctx->bound.textures[0] = 0;
                ctx->stateKnown = false;
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
            }
            if(rp->colorCount) {
                glNamedFramebufferReadBuffer(rp->fbo, GL_COLOR_ATTACHMENT0);
                glNamedFramebufferDrawBuffers(rp->resolveFbo, GLsizei(rp->colorCount), drawBuffers);
            }
        }

        // 5. 버림: 그리는 FBO 는 StoreOp::DISCARD 인 것(MSAA 면 keepSamples 없는 본체), 결과는 DISCARD 인 것만
        GLenum discard[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        GLsizei discardCount = 0;
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(rp->resolveFbo ? !o.color[i].keepSamples : o.color[i].store == StoreOp::DISCARD) discard[discardCount++] = GL_COLOR_ATTACHMENT0 + i;
        }
        // 스텐실 읽기(spec-38 GB④, 표본 1 만)면 스텐실은 남기고 깊이만 버림
        if(hasDepthTarget && (rp->resolveFbo ? !o.depth.keepSamples : o.depth.store == StoreOp::DISCARD)) {
            discard[discardCount++] = o.depth.stencilSampledAfter ? GLenum(GL_DEPTH_ATTACHMENT) : depthAttachment;
        }
        if(discardCount) glInvalidateNamedFramebufferData(rp->fbo, discardCount, discard);
        if(rp->resolveFbo) {
            discardCount = 0;
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                if(o.color[i].store == StoreOp::DISCARD) discard[discardCount++] = GL_COLOR_ATTACHMENT0 + i;
            }
            if(discardCount) glInvalidateNamedFramebufferData(rp->resolveFbo, discardCount, discard);
        }

        // 6. 일회성 복사(copyColorAfter·copyDepthAfter): 복사 노드와 같은 기록. 이 실행이 소비합니다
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
    }

    // =====================================================================
    // 컴퓨트 패스·노드 (spec-04j G5e)
    // =====================================================================
    //
    // 즉시형이라 원시 함수가 그대로 GL 호출입니다(정해 둔 세트를 디스패치 직전에 묶음 — 패스와 같은 규칙과 BindCache).
    // GL 은 셰이더의 저장 쓰기(SSBO·이미지)를 뒤 읽기에 보이게 하려면 glMemoryBarrier 가 있어야 합니다(다른 쓰기와 달리 암묵 동기화가 없음).
    //   디스패치 사이: 콜백의 memoryBarrier 가 SHADER_STORAGE·SHADER_IMAGE_ACCESS 비트로 칩니다(yr_gfx_pass.h).
    //   노드 끝: 쓰는 저장 자리가 든 세트로 디스패치했으면 뒤 노드의 읽기 꼴(저장 버퍼·이미지, 텍스처 샘플링, 유니폼)에 맞는 비트로 한 번.

    namespace {
        /// 컴퓨트 노드의 기록 상태(노드가 record 를 부르는 동안만, execute 의 지역 변수). ComputePass 의 state 가 이것을 가리킵니다.
        struct ComputeData {
            bool recording = false;
            ComputePipelineObject* pipeline = nullptr;
            RenderPassObject::WantedSet wanted[SHADER_SET_COUNT];   // 패스와 같은 규칙(정해 두고 디스패치 직전에 묶음)
            bool wrote = false;   // 쓰는 저장 자리가 든 세트로 디스패치함 → 노드 끝에서 넘김
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 노드의 목록 자리. 안 잡으면 nullptr
#endif
        };
    }

    void ComputePass::bindPipeline(const ComputePipeline& pipeline) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::bindPipeline outside recording"); return; }
        auto po = static_cast<ComputePipelineObject*>(pipeline.get());
        if(!po || !po->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return; }
        if(d->pipeline == po) {
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;   // 같은 파이프라인은 생략
        }
        if(ctx->program != po->program) {
            glUseProgram(po->program);
            ctx->program = po->program;
        }
        d->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("ComputePass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return; }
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
        const uint32_t* maxCount = ctx->gfxLimits.maxDispatchGroups;
        if(x == 0 || y == 0 || z == 0 || x > maxCount[0] || y > maxCount[1] || z > maxCount[2]) {
            YR_DEBUG_ALERT("ComputePass::dispatch group count", x, y, z, "is 0 or exceeds the device limit", maxCount[0], maxCount[1], maxCount[2]);
            return;
        }
        ComputePipelineObject* po = d->pipeline;

        // ---- 세트: RenderPass::draw 와 같은 규칙(먼저 모두 검사한 뒤 묶음) ----
        bool wrote = false;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            wrote = wrote || so.writesStorage;
        }
        BindCache& bc = ctx->bound;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            const SetObject& so = *w.set;
            // UBO: 지점 1 + s × 16 부터 정적, 이어서 동적(draw 와 같음)
            uint32_t point = 1 + s * SHADER_GL_UBO_SET_STRIDE;
            for(const UniformBuffer& u : so.uniformBuffers) {
                auto b = static_cast<const BufferObject*>(u.get());
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != UINT32_MAX) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, point, b->buffer);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = UINT32_MAX;
                }
                ++point;
            }
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t offset = b->elementStride * w.indices[i];
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != offset) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, point, b->buffer, offset, b->bindSize);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = offset;
                }
                ++point;
            }
        }
        // 텍스처 유닛: 결합 쌍마다(draw 와 같음)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *d->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>(ts.textures[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : d->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                glBindTextureUnit(u.unit, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }
        // 저장 리소스: 파이프라인이 매긴 지점·유닛으로
        const SetObject* sets[SHADER_SET_COUNT]{};
        const uint32_t* indices[SHADER_SET_COUNT]{};
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            sets[s] = d->wanted[s].set;
            indices[s] = d->wanted[s].indices;
        }
        po->storage.bind(po->declared, sets, indices);

        // ---- push: 바뀌었으면 그림자를 통째로 올림(draw 와 같음) ----
        if(po->pushSize && ctx->pushDirty) {
            glNamedBufferSubData(ctx->pushBuffer, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            ctx->pushDirty = false;
        }
        d->wrote = d->wrote || wrote;
        glDispatchCompute(x, y, z);
        YR_CAPTURE(cap.sent();)
    }

    // 간접 디스패치(spec-34 IBa): dispatch 와 같은 기록 + glDispatchComputeIndirect(인자 버퍼를 DISPATCH_INDIRECT 로 묶음).
    void ComputePass::dispatchIndirect(const StorageBuffer& args, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH_INDIRECT); cap.resourceArg("args", args).uintArg("offset", offset);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect without a pipeline — is this a mistake?"); return; }
        auto a = static_cast<BufferObject*>(args.get());
        if(!a || !a->isCurrent()) { YR_DEBUG_ALERT("buffer handle is empty or belongs to a destroyed device"); return; }
        if(!a->indirect) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args is not an indirect storage buffer"); return; }
        const uint64_t argBytes = uint64_t(a->elementStride) * a->elementCount;
        if(offset % 4 || offset > argBytes || argBytes - offset < sizeof(DispatchIndirectArgs)) {
            YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args offset", offset, "does not fit the buffer of", argBytes, "bytes (or not 4-byte aligned)");
            return;
        }
        ComputePipelineObject* po = d->pipeline;

        // ---- 세트: RenderPass::draw 와 같은 규칙(먼저 모두 검사한 뒤 묶음) ----
        bool wrote = false;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            const SetObject& so = *w.set;
            if(std::memcmp(so.layout.count, po->sets[s].count, sizeof(so.layout.count)) != 0 || so.layout.readonlyStorage != po->sets[s].readonlyStorage
                || so.layout.storageTextureFormat != po->sets[s].storageTextureFormat || so.layout.storageTextureAccess != po->sets[s].storageTextureAccess || so.layout.storageArray != po->sets[s].storageArray || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            wrote = wrote || so.writesStorage;
        }
        BindCache& bc = ctx->bound;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!po->declared[s]) continue;
            const RenderPassObject::WantedSet& w = d->wanted[s];
            const SetObject& so = *w.set;
            // UBO: 지점 1 + s × 16 부터 정적, 이어서 동적(draw 와 같음)
            uint32_t point = 1 + s * SHADER_GL_UBO_SET_STRIDE;
            for(const UniformBuffer& u : so.uniformBuffers) {
                auto b = static_cast<const BufferObject*>(u.get());
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != UINT32_MAX) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, point, b->buffer);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = UINT32_MAX;
                }
                ++point;
            }
            for(size_t i = 0; i < so.dynamicUniformBuffers.size(); ++i) {
                auto b = static_cast<const BufferObject*>(so.dynamicUniformBuffers[i].get());
                const uint32_t offset = b->elementStride * w.indices[i];
                if(bc.ubos[point] != b->serial || bc.uboOffsets[point] != offset) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, point, b->buffer, offset, b->bindSize);
                    bc.ubos[point] = b->serial;
                    bc.uboOffsets[point] = offset;
                }
                ++point;
            }
        }
        // 텍스처 유닛: 결합 쌍마다(draw 와 같음)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *d->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>(ts.textures[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : d->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                glBindTextureUnit(u.unit, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }
        // 저장 리소스: 파이프라인이 매긴 지점·유닛으로
        const SetObject* sets[SHADER_SET_COUNT]{};
        const uint32_t* indices[SHADER_SET_COUNT]{};
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            sets[s] = d->wanted[s].set;
            indices[s] = d->wanted[s].indices;
        }
        po->storage.bind(po->declared, sets, indices);

        // ---- push: 바뀌었으면 그림자를 통째로 올림(draw 와 같음) ----
        if(po->pushSize && ctx->pushDirty) {
            glNamedBufferSubData(ctx->pushBuffer, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            ctx->pushDirty = false;
        }
        d->wrote = d->wrote || wrote;
        glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, a->buffer);
        glDispatchComputeIndirect(GLintptr(offset));
        YR_CAPTURE(cap.indirect(args, offset, sizeof(DispatchIndirectArgs)); cap.sent();)
    }

    void ComputePass::memoryBarrier() {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::MEMORY_BARRIER);)
        if(!d->recording) { YR_DEBUG_ALERT("ComputePass::memoryBarrier outside recording"); return; }
        // 뒤 dispatchIndirect 가 같은 노드에서 쓴 인자를 읽음(spec-34 IBe): GL_COMMAND_BARRIER_BIT
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);
        YR_CAPTURE(cap.sent();)
    }

    void ComputeGraph::execute() {
        if(!ctx) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a compute node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
#if YR_GPU_PROFILE
        detail::GpuProfileNodeMark profileMark(GPU_PROFILE_IMMEDIATE, GpuProfileKind::COMPUTE, debugName());
#endif
        ComputeData d;
        d.recording = true;
        YR_CAPTURE(d.captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::COMPUTE, debugName(), false);)
        if(recorder) {
            ComputePass pass(&d);
            recorder->record(pass);
        }
        d.recording = false;
        // 노드 끝: 쓴 것을 뒤 노드의 읽기에(저장 버퍼·이미지, 텍스처 샘플링, 유니폼으로 읽기, 복사·읽기 절의 버퍼·텍스처 복사, 간접 인자 — spec-34 IBa)
        // gpuWritable 메시(spec-58 AN4)를 정점·인덱스 입력으로 읽기도.
        if(d.wrote) glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT
            | GL_BUFFER_UPDATE_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT | GL_PIXEL_BUFFER_BARRIER_BIT | GL_COMMAND_BARRIER_BIT
            | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT);
        YR_CAPTURE(if(detail::gpuCaptureWants(d.captureNode)) captureTouched();
                   detail::gpuCaptureNodeClose(d.captureNode);)
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8b)
    // =====================================================================
    //
    // 즉시형이라 기록 콜백의 복사가 그대로 GL 호출입니다(복사·읽기 절의 TransferRecording). 받는 쪽을 뒤 노드가 읽는 것은 GL 이 맞춥니다
    // (셰이더 쓰기가 아니므로 glMemoryBarrier 가 필요 없음).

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
        const uint32_t slices = t->layered ? yr::max(1u, t->depth >> mip) : t->layers;   // 3D 는 z 조각, 그 밖은 층(spec-04r G10b)
        if(mip >= t->mipLevels || layer >= slices) { YR_DEBUG_ALERT("TransferPass::copy: layer", layer, "mip", mip, "out of range"); return; }
        if(x > mw || c->width > mw - x || y > mh || c->height > mh - y) {
            YR_DEBUG_ALERT("TransferPass::copy: rectangle", x, y, c->width, c->height, "exceeds the mip", mw, mh); return;
        }
        const GLenum srcTarget = t->layered ? GL_TEXTURE_3D : t->arrayType ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
        TransferRecording::copyImageToTarget(t->texture, x, y, c, srcTarget, GLint(mip), GLint(layer));
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t layerCount) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        YR_CAPTURE(cap.sent();)
        if(t->mipLevels == 1) return;
        const uint32_t count = yr::min(layerCount, t->layers - firstLayer);
        if(firstLayer == 0 && count == t->layers) {
            glGenerateTextureMipmap(t->texture);
            return;
        }
        // 층 일부: 그 층들만 보는 2D 배열 텍스처 뷰(모든 밉, 불변 저장소라 됨 — 큐브도 면의 2D 배열 뷰)를 잠깐 만들어 채움.
        // 뷰 이름은 glGenTextures 로(glCreateTextures 로 만든 이름은 glTextureView 가 받지 않음).
        GLuint view = 0;
        glGenTextures(1, &view);
        glTextureView(view, GL_TEXTURE_2D_ARRAY, t->texture, t->internalFormat, 0, t->mipLevels, firstLayer, count);
        glGenerateTextureMipmap(view);
        glDeleteTextures(1, &view);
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
        glCopyNamedBufferSubData(b->buffer, c->buffer, GLintptr(offset), 0, GLsizeiptr(c->size));
        YR_CAPTURE(cap.sent();)
    }

    void TransferGraph::execute() {
        if(!ctx) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a transfer node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
#if YR_GPU_PROFILE
        detail::GpuProfileNodeMark profileMark(GPU_PROFILE_IMMEDIATE, GpuProfileKind::TRANSFER, debugName());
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
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U6, spec-04e G4b-2)
    // =====================================================================
    //
    // 화면 패스는 노드가 만든 FBO(색 RGBA8_UNORM + 구성의 깊이)에 그리고, 끝나면 위아래를 뒤집어 기본 프레임버퍼로 blit 한 뒤 표시합니다
    // (사용자 2026-10-24 — 모든 패스가 UPPER_LEFT 로 같아 뷰포트·gl_FragCoord·감김이 오프스크린과 같고, 깊이 포맷이 자유로움. 대가는 프레임마다
    // 화면 크기 복사 한 번). 기본 프레임버퍼는 메모리 0 행을 화면 아래에 보이므로 뒤집어 옮깁니다. 기본 프레임버퍼에는 깊이가 없습니다(yr_gui_pc.cpp).
    // 크기가 바뀌었거나 구성이 바뀌면 화면 패스를 새로 만듭니다(놓으면 드라이버가 미루므로 유휴를 기다릴 필요가 없음).
    //
    // 메인 창이 아닌 창: 컨텍스트는 메인 창과 리소스를 나누지만(yr_gui_pc.cpp) FBO·VAO 는 나누지 않으므로, 그리기는 메인 컨텍스트에서 하고
    // 표시할 때만 그 창의 컨텍스트로 바꿔 그 컨텍스트의 읽기 FBO(화면 패스 색 텍스처를 붙임)에서 blit 합니다. 메인 컨텍스트의 그리기가 끝난 뒤
    // 읽도록 펜스를 GPU 쪽에서 기다리고, 공유 객체의 바뀐 내용이 보이도록 텍스처를 매 프레임 다시 붙입니다. 읽기 FBO 는 그 창의 컨텍스트에서만
    // 지울 수 있는데 노드가 사라질 때 창이 살아 있는지 알 수 없어 지우지 않습니다(컨텍스트와 함께 사라짐).

    namespace {
        struct PresentData {
            RenderPass screen;               // 화면 패스(색 타깃 0 + 깊이 타깃을 든 RenderPassObject)
            uint32_t width = 0, height = 0;
            uint32_t screenOptionsVersion = 0;
            int interval = -1;               // 이 창 컨텍스트에 마지막으로 넣은 스왑 간격(-1 = 아직)
            GLuint readFbo = 0;              // 메인 창이 아닐 때 그 창 컨텍스트의 읽기 FBO
            /// 구성의 표본 수를 화면 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;
        };

        constexpr TextureFormat SCREEN_FORMAT = TextureFormat::RGBA8_UNORM;
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). GL 은 제출 순서가 곧 동기화라 비어 있습니다 ----
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    void PresentGraph::createSwapchain() {}   // 기본 프레임버퍼가 창과 함께 있고, 화면 패스는 첫 execute 가 만듦

    // 리사이즈는 프레임버퍼 크기(NativeHandle)를 매 프레임 비교해 잡습니다.
    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = static_cast<PresentData*>(data);
        if(!ctx || !h.glfwWindow) {
            if(p) { delete p; data = nullptr; }   // 창이 사라졌으면 화면 패스도 놓음
            status = SurfaceStatus::LOST;
            return;
        }
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        if(h.width <= 0 || h.height <= 0) { status = SurfaceStatus::MINIMIZED; return; }
        const uint32_t width = uint32_t(h.width), height = uint32_t(h.height);
        Window& mainWindow = Window::getMainWindow();
        const bool isMain = detail::WindowInternal::value(w) == detail::WindowInternal::value(mainWindow);

        if(!p) {
            p = new PresentData;
            data = p;
        }

        // ---- 화면 패스: 크기·구성이 바뀌었으면 새로. 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다 ----
        // 타깃 이미지·FBO 생성은 Graphics::createRenderPass 와 같은 꼴입니다.
        if(!p->screen || !static_cast<RenderPassObject*>(p->screen.get())->isCurrent() || p->width != width || p->height != height || p->screenOptionsVersion != passOptionsVersion) {
            p->screen = RenderPass{};
            p->width = width;
            p->height = height;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 창, 색 타깃 0 은 RGBA8_UNORM, 1~3 은 없음. 잘못된 깊이 타깃은 알리고 깊이 없이 그림
            auto sp = makeUnique<RenderPassObject>();
            sp->screen = true;
            RenderPassCreationOptions& o = sp->options;
            o = *passOptions;
            o.width = width;
            o.height = height;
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
            // 표본 수(spec-04q G9a): 오프스크린 패스와 같은 꼴(다중 표본 텍스처 → 결과 텍스처 blit)이고, 결과가 아래 표시 blit 의 원본입니다
            // (다중 표본 blit 은 뒤집기를 못 해 두 번). 잘못된 구성은 위와 같이 알리고 고쳐 그리고, 장치가 그 표본 수를 못 하면 내리지 않고
            // 지우기·표시만 합니다.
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
            const uint32_t samples = o.sampleCount;
            const bool msaa = samples > 1;
            const bool hasDepth = dt.format != TextureFormat::NONE;
            sp->colorCount = 1;
            sp->layout.color[0] = SCREEN_FORMAT;
            sp->layout.depthStencil = dt.format;

            while(glGetError() != GL_NO_ERROR) {}
            glCreateFramebuffers(1, &sp->fbo);
            if(msaa) glCreateFramebuffers(1, &sp->resolveFbo);
            bool ok = true;
            for(uint32_t i = 0; i < 1 + (hasDepth ? 1u : 0u) && ok; ++i) {
                const bool isDepth = i == 1;
                const TextureFormat format = isDepth ? dt.format : SCREEN_FORMAT;
                const bool sampled = isDepth && dt.sampledAfter;
                if(msaa) {
                    auto body = makeUnique<TextureObject>();
                    body->width = width;
                    body->height = height;
                    body->internalFormat = toGLFormat(format).internal;
                    glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE, 1, &body->texture);
                    glTextureStorage2DMultisample(body->texture, GLsizei(samples), body->internalFormat, GLsizei(width), GLsizei(height), GL_TRUE);
                    glNamedFramebufferTexture(sp->fbo, !isDepth ? GL_COLOR_ATTACHMENT0 : hasStencil(format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, body->texture, 0);
                    body->generation = ctx->generation;
                    ctx->live.link(body.get());
                    (isDepth ? sp->msaaDepth : sp->msaaColors[0]) = Texture(body.release());
                    if(isDepth) continue;
                }
                auto t = makeUnique<TextureObject>();
                t->width = width;
                t->height = height;
                t->engineFormat = format;
                t->sampled = sampled;
                if(sampled) {
                    t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    ok = static_cast<bool>(t->defaultSampler);
                }
                glCreateTextures(GL_TEXTURE_2D, 1, &t->texture);
                glTextureStorage2D(t->texture, 1, toGLFormat(format).internal, GLsizei(width), GLsizei(height));
                const GLenum attachment = !isDepth ? GL_COLOR_ATTACHMENT0 : hasStencil(format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
                glNamedFramebufferTexture(msaa ? sp->resolveFbo : sp->fbo, attachment, t->texture, 0);
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                (isDepth ? sp->depth : sp->colors[0]) = Texture(t.release());
            }
            const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
            glNamedFramebufferDrawBuffers(sp->fbo, 1, &drawBuffer);
            glNamedFramebufferReadBuffer(sp->fbo, GL_COLOR_ATTACHMENT0);
            if(msaa) {
                glNamedFramebufferDrawBuffers(sp->resolveFbo, 1, &drawBuffer);
                glNamedFramebufferReadBuffer(sp->resolveFbo, GL_COLOR_ATTACHMENT0);
            }
            const GLenum err = glGetError();
            GLenum fbStatus = glCheckNamedFramebufferStatus(sp->fbo, GL_DRAW_FRAMEBUFFER);
            if(msaa && fbStatus == GL_FRAMEBUFFER_COMPLETE) fbStatus = glCheckNamedFramebufferStatus(sp->resolveFbo, GL_DRAW_FRAMEBUFFER);
            if(!ok || err != GL_NO_ERROR || fbStatus != GL_FRAMEBUFFER_COMPLETE) {   // 다음 프레임에 다시 시도. 만든 것은 소멸자가 놓음
                LOGWITH("Failed to create the screen pass: GL error", err, "framebuffer status", fbStatus);
                p->screen = RenderPass{};
                p->width = 0;
                status = SurfaceStatus::LOST;
                return;
            }
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        auto rp = static_cast<RenderPassObject*>(p->screen.get());
#if YR_GPU_PROFILE
        // 화면 노드: 패스 열기 ~ 스왑 앞(주 창만 — 측정 질의는 주 컨텍스트의 것)
        const GpuProfileHooks* gp = isMain ? detail::gpuProfileHooks() : nullptr;
        const uint32_t profileNode = gp && gp->open ? gp->open(GPU_PROFILE_IMMEDIATE, GpuProfileKind::PRESENT, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(GPU_PROFILE_IMMEDIATE, profileNode, false);
        if(gp) detail::gpuProfileLabelBegin(GPU_PROFILE_IMMEDIATE, debugName(), GpuProfileKind::PRESENT);   // 패스 표시(③b — 주 창만)
        rp->profile.start(profileNode);
#endif
        const RenderPassCreationOptions& o = rp->options;

        // 패스 열기: 오프스크린 패스(PassGraph::execute)와 같습니다
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
        glViewport(0, 0, GLsizei(width), GLsizei(height));
        glScissor(0, 0, GLsizei(width), GLsizei(height));
        GLenum dontCare[2]{};
        GLsizei dontCareCount = 0;
        const GLenum depthAttachment = hasStencil(o.depth.format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
        // 색 지우기는 색 쓰기 마스크를 따르므로 열어 둠(전역 함수가 모든 타깃에 넣음)
        {
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
        }
        if(o.color[0].load == LoadOp::CLEAR) glClearNamedFramebufferfv(rp->fbo, GL_COLOR, 0, o.color[0].clear);
        else if(o.color[0].load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = GL_COLOR_ATTACHMENT0;
        const bool hasDepthTarget = rp->depth || rp->msaaDepth;   // MSAA 깊이는 텍스처 핸들 없이 그리는 FBO 에만 있음
        if(hasDepthTarget && o.depth.load == LoadOp::CLEAR) {
            if(!ctx->state.depthWrite || !ctx->stateKnown) {
                glDepthMask(GL_TRUE);
                ctx->state.depthWrite = true;
            }
            if(hasStencil(o.depth.format)) {
                if(ctx->state.stencil[0].writeMask != 0xffffffffu || !ctx->stateKnown) {
                    glStencilMaskSeparate(GL_FRONT, 0xffffffffu);
                    ctx->state.stencil[0].writeMask = 0xffffffffu;
                }
                glClearNamedFramebufferfi(rp->fbo, GL_DEPTH_STENCIL, 0, o.depth.clearDepth, GLint(o.depth.clearStencil));
            }
            else {
                glClearNamedFramebufferfv(rp->fbo, GL_DEPTH, 0, &o.depth.clearDepth);
            }
        }
        else if(hasDepthTarget && o.depth.load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = depthAttachment;
        if(dontCareCount) glInvalidateNamedFramebufferData(rp->fbo, dontCareCount, dontCare);

        // 기록 콜백. 없으면 지우기만 하고 표시
#if YR_GPU_CAPTURE
        const Texture noImage;   // 표시용 중간 텍스처(colors[0])는 앱에 보이지 않으므로 다른 백엔드처럼 빈 칸으로
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, &noImage, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        rp->beginRecording();
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->endRecording();
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   detail::gpuCaptureNodeClose(captureNode);)

        // 패스 닫기: 깊이의 StoreOp::DISCARD 는 버림. 색 타깃 0 은 아래 blit 이 읽으므로 DISCARD 라도 blit 뒤에 버립니다.
        // MSAA 면 본체 → 결과 resolve(가위·색 쓰기 마스크를 열고) 뒤 본체·깊이를 버림
        if(rp->depth && o.depth.store == StoreOp::DISCARD) glInvalidateNamedFramebufferData(rp->fbo, 1, &depthAttachment);
        if(rp->resolveFbo) {
            glScissor(0, 0, GLsizei(width), GLsizei(height));
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
            glBlitNamedFramebuffer(rp->fbo, rp->resolveFbo, 0, 0, GLint(width), GLint(height), 0, 0, GLint(width), GLint(height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            const GLenum bodies[2] = { GL_COLOR_ATTACHMENT0, depthAttachment };
            glInvalidateNamedFramebufferData(rp->fbo, rp->msaaDepth ? 2 : 1, bodies);
        }

        // ---- 기본 프레임버퍼로: 위아래를 뒤집어 blit(가위를 따르므로 전체로, sRGB 변환 없이 그대로) → 스왑 간격 → 표시 ----
        const bool vsync = detail::windowGfx(w)->vsync;
        const int interval = vsync ? 1 : 0;
        const GLuint colorTexture = static_cast<const TextureObject*>(rp->colors[0].get())->texture;
        GLuint source = rp->resolveFbo ? rp->resolveFbo : rp->fbo;
        GLsync drawn = nullptr;
        if(!isMain) {
            drawn = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush();   // 다른 컨텍스트가 기다릴 펜스는 내보내 두어야 함
            w.setMainThread();
            glWaitSync(drawn, 0, GL_TIMEOUT_IGNORED);
            if(!p->readFbo) glCreateFramebuffers(1, &p->readFbo);
            glNamedFramebufferTexture(p->readFbo, GL_COLOR_ATTACHMENT0, colorTexture, 0);   // 매 프레임 다시 붙여 바뀐 내용이 보이게
            glNamedFramebufferReadBuffer(p->readFbo, GL_COLOR_ATTACHMENT0);
            source = p->readFbo;   // 이 컨텍스트는 가위·sRGB 쓰기를 켠 적이 없음
        }
        else {
            glScissor(0, 0, GLsizei(width), GLsizei(height));
            glDisable(GL_FRAMEBUFFER_SRGB);
            // blit 도 색 쓰기 마스크를 따를 수 있어 열어 둠(이 컨텍스트의 마지막 파이프라인이 막았을 수 있음)
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
        }
        glBlitNamedFramebuffer(source, 0, 0, 0, GLint(width), GLint(height), 0, GLint(height), GLint(width), 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if(isMain) glEnable(GL_FRAMEBUFFER_SRGB);
        if(o.color[0].store == StoreOp::DISCARD) {
            const GLenum color0 = GL_COLOR_ATTACHMENT0;
            if(isMain) glInvalidateNamedFramebufferData(source, 1, &color0);
        }
        if(p->interval != interval) {
            w.glRefreshInterval(interval);   // 현재 컨텍스트(= 이 창) 기준
            p->interval = interval;
        }
#if YR_GPU_PROFILE
        if(gp) detail::gpuProfileLabelEnd(GPU_PROFILE_IMMEDIATE);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(GPU_PROFILE_IMMEDIATE, profileNode, true);
#endif
        w.glPresent();
        if(!isMain) {
            glDeleteSync(drawn);
            mainWindow.setMainThread();
        }
        status = SurfaceStatus::READY;
    }

    TargetLayout PresentGraph::targetLayout() const {
        TargetLayout t;
        t.color[0] = ctx ? SCREEN_FORMAT : TextureFormat::NONE;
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
    // 저수준 접근 (spec-04l G6b, yr_gfx_gl.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 이름을 그대로 돌려줍니다. 즉시형이라 잊기는 기억만 지우고(BindCache·고정 상태·프로그램·VAO, 패스의 파이프라인),
    // 패스 쪽은 엔진이 패스를 열 때 한 번만 묶는 FBO 를 다시 묶습니다.

    void GfxLowLevel::forgetState() {
        YR_GFX_TICK_ONLY();
        if(!ctx) return;
        ctx->bound = BindCache{};
        ctx->stateKnown = false;
        ctx->program = ctx->vao = 0;
        // push 지점은 디바이스를 만들 때 한 번만 묶으므로(init) 여기서 다시 묶음
        glBindBufferBase(GL_UNIFORM_BUFFER, SHADER_GL_PUSH_BINDING, ctx->pushBuffer);
    }

    GLuint GfxLowLevel::getFramebuffer(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return 0; }
        return p->fbo;
    }

    GLuint GfxLowLevel::getColorTexture(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return 0; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorTexture index", i, "out of range; the pass has", p->colorCount, "color targets"); return 0; }
        return static_cast<const TextureObject*>(p->colors[i].get())->texture;
    }

    GLuint GfxLowLevel::getDepthTexture(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return 0; }
        if(!p->depth) { YR_DEBUG_ALERT("GfxLowLevel::getDepthTexture: the pass has no depth target"); return 0; }
        return static_cast<const TextureObject*>(p->depth.get())->texture;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->recording) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        // FBO 는 엔진이 패스를 열 때 한 번만 묶으므로(PassGraph::execute) 여기서 다시 묶음
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->fbo);
    }

    void GfxLowLevel::forgetState(ComputePass& pass) {
        auto d = static_cast<ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->recording) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(ComputePass) outside recording"); return; }
        d->pipeline = nullptr;
    }

    GLuint GfxLowLevel::getBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->buffer;
    }

    GLuint GfxLowLevel::getBuffer(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return 0; }
        return b->buffer;
    }

    GLuint GfxLowLevel::getBuffer(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return 0; }
        return b->buffer;
    }

    uint32_t GfxLowLevel::getIndexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexCapacity ? b->indexOffset : 0;
    }

    uint32_t GfxLowLevel::getVertexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->vertexOffset;
    }

    GLuint GfxLowLevel::getTexture(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return 0; }
        return t->texture;
    }

    GLuint GfxLowLevel::getSampler(const Sampler& sampler) {
        auto s = static_cast<const SamplerObject*>(sampler.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale Sampler handle"); return 0; }
        return s->sampler;
    }

    GLuint GfxLowLevel::getProgram(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return 0; }
        return p->program;
    }

    GLuint GfxLowLevel::getVertexArray(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return 0; }
        return p->vao;
    }

    GLuint GfxLowLevel::getProgram(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return 0; }
        return p->program;
    }

    GLint GfxLowLevel::getUniformPoint(const Pipeline& pipeline, uint32_t set, bool dynamic, uint32_t index) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getUniformPoint set out of range:", set); return -1; }
        if(!p->declared[set]) return -1;
        // 굽기 규칙(yr_shader_format.h): 세트 s 는 1 + s × STRIDE 부터 정적 UBO 칸, 이어서 동적 UBO 칸
        const uint32_t nStatic = p->sets[set].count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)];
        const uint32_t nDynamic = p->sets[set].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
        if(index >= (dynamic ? nDynamic : nStatic)) return -1;
        return GLint(1 + set * SHADER_GL_UBO_SET_STRIDE + (dynamic ? nStatic : 0) + index);
    }

    GLint GfxLowLevel::getTextureUnit(const Pipeline& pipeline, uint32_t set, uint32_t textureIndex) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        for(const UnitBinding& u : p->units) {
            if(!u.input && u.textureSet == set && u.textureIndex == textureIndex) return GLint(u.unit);
        }
        return -1;
    }

    GLint GfxLowLevel::getTextureUnit(const ComputePipeline& pipeline, uint32_t set, uint32_t textureIndex) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return -1; }
        for(const UnitBinding& u : p->units) {
            if(u.textureSet == set && u.textureIndex == textureIndex) return GLint(u.unit);
        }
        return -1;
    }

    GLint GfxLowLevel::getStoragePoint(const Pipeline& pipeline, uint32_t set, bool dynamic) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getStoragePoint set out of range:", set); return -1; }
        const ShaderResourceType type = dynamic ? ShaderResourceType::DYNAMIC_STORAGE : ShaderResourceType::STATIC_STORAGE;
        if(!p->declared[set] || p->sets[set].count[static_cast<uint32_t>(type)] == 0) return -1;
        return GLint(p->storage.point[set][dynamic ? 1 : 0]);
    }

    GLint GfxLowLevel::getStoragePoint(const ComputePipeline& pipeline, uint32_t set, bool dynamic) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return -1; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getStoragePoint set out of range:", set); return -1; }
        const ShaderResourceType type = dynamic ? ShaderResourceType::DYNAMIC_STORAGE : ShaderResourceType::STATIC_STORAGE;
        if(!p->declared[set] || p->sets[set].count[static_cast<uint32_t>(type)] == 0) return -1;
        return GLint(p->storage.point[set][dynamic ? 1 : 0]);
    }

    GLint GfxLowLevel::getImageUnit(const ComputePipeline& pipeline, uint32_t set) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return -1; }
        if(set >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("GfxLowLevel::getImageUnit set out of range:", set); return -1; }
        if(!p->declared[set] || p->sets[set].count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)] == 0) return -1;
        return GLint(p->storage.unit[set]);
    }
}

// =====================================================================
// 렌더 패스 사슬·서브패스 노드 (spec-06f S7a) — 폴백
// =====================================================================
//
// 엮지 않습니다(supports(SUBPASS) 거짓). 첨부는 텍스처이고, 서브패스마다 패스 하나(passes[k])를 사슬의 내부 노드(nodes[k])가 패스 노드
// 실행 그대로 돕니다. 서브패스 패스의 FBO 에는 그 서브패스가 쓰는 첨부만 COLOR_ATTACHMENT<a> 로 붙고(그리기 버퍼 i = 첨부 i, 빈칸 GL_NONE —
// 셰이더 출력 location = 첨부 번호), 불러오기·저장은
//   처음 쓰는(앞 서브패스가 쓰지도 읽지도 않은) 서브패스: 사슬의 load / 그 뒤: LOAD
//   뒤 서브패스가 쓰지도 읽지도 않는 마지막 서브패스: 사슬의 store(sampledAfter 면 STORE) / 그 앞: STORE
// 입니다(쓰지 않는 칸은 LOAD·STORE 라 패스 노드가 건드리지 않음). 입력으로 읽는 첨부는 텍스처 유닛(셰이더의 텍스처 판 — 같은 픽셀
// texelFetch)이고, GL 은 FBO 를 바꾸는 것만으로 앞 서브패스가 그린 것을 읽을 수 있습니다.
// 순서 알림은 엮인 백엔드와 같습니다(어긋나면 로그, 열린 사슬은 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫음).
namespace yr {
    namespace {
        void ChainObject::runSubpass(uint32_t k, PassRecorder* r) {
            auto rp = static_cast<RenderPassObject*>(passes[k].get());
            rp->chainRun = true;
            nodes[k]->run(r);
            rp->chainRun = false;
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

    // ---- 디바이스 잃음(spec-62): 이 백엔드는 아직 다루지 않음(4단계) ----
    void detail::reclaimGraphicsDevice() {}
    detail::DeviceRecreate detail::recreateGraphicsDevice() { return DeviceRecreate::FAILED; }
    bool detail::isLostObject(const GfxObject*) noexcept { return false; }
    void detail::reviveGraphicsObjects() {}
    void detail::reviveResourceSets() {}
    bool detail::moveIntoLost(GfxObject*, GfxObject*) { return false; }
#ifndef NDEBUG
    bool detail::simulateDeviceLost() { return false; }
#endif

    void detail::flushGraphicsFrame() {
        if(!ctx || !ctx->openChain) return;
        LOGWITH("the frame ended while a render pass chain ran only part of its subpasses; closing the chain");
        ctx->openChain->close();
    }

    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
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
        // 사슬 MSAA(spec-04q G9c-b): 결과는 색 평균만, 본체를 남기거나 이어 쓰기(LOAD)·깊이 결과는 아직 없음(Vulkan·D3D 와 같음)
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
        uint32_t inputs = 0;   // 어느 서브패스든 입력으로 읽는 색 첨부
        for(uint32_t k = 0; k < layout.subpassCount; ++k) inputs |= layout.subpasses[k].inputMask;
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            const RenderPassCreationOptions::ColorTarget& c = o.color[a];
            if(c.format == TextureFormat::NONE) continue;
            if(isDepthFormat(c.format) || toGLFormat(c.format).internal == 0) {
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

        // ---- 첨부 이미지: 텍스처 객체(밉 1). sampledAfter·입력이면 기본 샘플러(샘플러 없는 짝이 씀 — createRenderPass 와 같음) ----
        while(glGetError() != GL_NO_ERROR) {}
        for(uint32_t a = 0; a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            const TextureFormat format = isDepth ? dt.format : o.color[a].format;
            if(format == TextureFormat::NONE) continue;
            const bool sampledAfter = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);   // 표본 > 1 이면 결과가 읽힘
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->engineFormat = format;
            t->sampled = sampledAfter;
            if(sampledAfter || ((inputs >> a) & 1u)) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김
            }
            if(samples > 1) {   // 다중 표본 본체(고정 표본 위치 — G9a 의 패스 본체와 같음)
                glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE, 1, &t->texture);
                glTextureStorage2DMultisample(t->texture, GLsizei(samples), toGLFormat(format).internal, GLsizei(o.width), GLsizei(o.height), GL_TRUE);
            }
            else {
                glCreateTextures(GL_TEXTURE_2D, 1, &t->texture);
                glTextureStorage2D(t->texture, 1, toGLFormat(format).internal, GLsizei(o.width), GLsizei(o.height));
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            (isDepth ? c->depth : c->colors[a]) = Texture(t.release());
        }
        // ---- resolve 결과(표본 > 1, layout.resolveMask): 단일 표본 색 텍스처(sampledAfter 면 기본 샘플러) ----
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            if(!((layout.resolveMask >> a) & 1u)) continue;
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->engineFormat = o.color[a].format;
            t->sampled = o.color[a].sampledAfter;
            if(t->sampled) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return {};
            }
            glCreateTextures(GL_TEXTURE_2D, 1, &t->texture);
            glTextureStorage2D(t->texture, 1, toGLFormat(o.color[a].format).internal, GLsizei(o.width), GLsizei(o.height));
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            c->results[a] = Texture(t.release());
        }
        uint32_t lastWrite[MAX_COLOR];   // 색 첨부 a 를 마지막으로 쓰는 서브패스(resolve 자리)
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            lastWrite[a] = UINT32_MAX;
            for(uint32_t k = 0; k < layout.subpassCount; ++k) if((layout.subpasses[k].colorMask >> a) & 1u) lastWrite[a] = k;
        }

        // ---- 서브패스마다 패스: 그 서브패스가 쓰는 첨부만 붙인 FBO, 불러오기·저장은 절 머리의 규칙 ----
        for(uint32_t k = 0; k < layout.subpassCount; ++k) {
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
            glCreateFramebuffers(1, &p->fbo);
            // 표본 > 1: 이 서브패스가 마지막으로 쓰는 resolve 첨부가 있으면 결과를 붙인 resolveFbo(패스 끝 blit 이 STORE 인 칸만 resolve).
            // 그 패스는 resolveFbo 가 있어 본체를 keepSamples 로 남길지 정하므로, 쓰지 않는 칸·뒤가 쓰는 칸은 keepSamples(버리지 않음)
            uint32_t resolveHere = 0;
            if(samples > 1) {
                for(uint32_t a = 0; a < MAX_COLOR; ++a) if(((layout.resolveMask >> a) & 1u) && lastWrite[a] == k) resolveHere |= 1u << a;
            }
            if(resolveHere) {
                glCreateFramebuffers(1, &p->resolveFbo);
                GLenum rb[MAX_COLOR]{};
                for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                    if(!((resolveHere >> a) & 1u)) continue;
                    glNamedFramebufferTexture(p->resolveFbo, GL_COLOR_ATTACHMENT0 + a, static_cast<TextureObject*>(c->results[a].get())->texture, 0);
                    rb[a] = GL_COLOR_ATTACHMENT0 + a;
                }
                glNamedFramebufferDrawBuffers(p->resolveFbo, GLsizei(MAX_COLOR), rb);
            }
            GLenum drawBuffers[MAX_COLOR]{};
            GLsizei drawCount = 0;
            GLenum readBuffer = GL_NONE;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                if(!((sp.colorMask >> a) & 1u)) {   // 쓰지 않는 칸: 패스 노드가 지우지도 버리지도 않게
                    ct.load = LoadOp::LOAD;
                    ct.store = resolveHere ? StoreOp::DISCARD : StoreOp::STORE;   // resolveFbo 가 있으면 STORE 칸만 blit 하므로 DISCARD + 남김
                    ct.keepSamples = resolveHere != 0;
                    continue;
                }
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                if(samples > 1) {
                    if(resolveHere) {
                        ct.store = ((resolveHere >> a) & 1u) ? StoreOp::STORE : StoreOp::DISCARD;
                        ct.keepSamples = ((later >> a) & 1u) != 0;
                        if((resolveHere >> a) & 1u) p->colors[a] = c->results[a];   // 이 패스의 결과 칸(본체는 FBO 에 — 아래 첨부는 본체로)
                    }
                    else { ct.store = ((later >> a) & 1u) ? StoreOp::STORE : StoreOp::DISCARD; }
                }
                else { ct.store = ((later >> a) & 1u) || ct.sampledAfter ? StoreOp::STORE : o.color[a].store; }
                glNamedFramebufferTexture(p->fbo, GL_COLOR_ATTACHMENT0 + a, static_cast<TextureObject*>(c->colors[a].get())->texture, 0);
                drawBuffers[a] = GL_COLOR_ATTACHMENT0 + a;
                drawCount = GLsizei(a + 1);
                if(readBuffer == GL_NONE) readBuffer = GL_COLOR_ATTACHMENT0 + a;
            }
            p->options.depth = dt;
            p->depth = c->depth;
            if(sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY) {   // 깊이 입력(INPUT)은 붙이지 않고 텍스처로 읽음
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
                glNamedFramebufferTexture(p->fbo, hasStencil(dt.format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                    static_cast<TextureObject*>(c->depth.get())->texture, 0);
                p->chainDepth = true;
            }
            else {
                p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = StoreOp::STORE;
            }
            if(drawCount) glNamedFramebufferDrawBuffers(p->fbo, drawCount, drawBuffers);
            else glNamedFramebufferDrawBuffer(p->fbo, GL_NONE);
            glNamedFramebufferReadBuffer(p->fbo, readBuffer);
            GLenum status = glCheckNamedFramebufferStatus(p->fbo, GL_DRAW_FRAMEBUFFER);
            if(status == GL_FRAMEBUFFER_COMPLETE && p->resolveFbo) status = glCheckNamedFramebufferStatus(p->resolveFbo, GL_DRAW_FRAMEBUFFER);
            if(status != GL_FRAMEBUFFER_COMPLETE) {   // 포맷 조합은 위에서 물었으므로 드라이버 사정입니다(만든 것은 p·c 가 놓음)
                LOGWITH("GL framebuffer incomplete (render pass chain subpass", k, "):", status);
                detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(status));
                return {};
            }
            p->colorCount = MAX_COLOR;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->chain = c.get();
            p->chainWrites = sp.colorMask;
            p->generation = ctx->generation;
            ctx->live.link(p.get());
            c->passes[k] = RenderPass(p.release());
            c->nodes[k] = makeUnique<ChainPassGraph>(c->passes[k]);
        }
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 것은 c 와 핸들들이 놓음
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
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
        static_cast<GLObject*>(get())->dispose();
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
        if(!ctx) return;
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
        detail::GpuProfileNodeMark profileMark(GPU_PROFILE_IMMEDIATE, GpuProfileKind::SUBPASS, debugName());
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
        }
        void SamplerObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SAMPLER, sampler);
        }
        void TextureObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::TEXTURE, texture);
        }
        void ShaderModuleObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SHADER, shader);
        }
        void PipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, program);
        }
        void ComputePipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, program);
        }
        void RenderPassObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
            for(const Texture& t : msaaColors) nameTarget(t, n);
            nameTarget(msaaDepth, n);
            nameObj(n, GpuDebugObjectType::FRAMEBUFFER, fbo);
            nameObj(n, GpuDebugObjectType::FRAMEBUFFER, resolveFbo);
        }
        void CopyTargetObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::BUFFER, buffer);
            nameTarget(texture, n);
        }
    }

    void detail::gfxDebugNameChanged(GfxObject* o) noexcept { static_cast<GLObject*>(o)->applyDebugName(o->debugName.cStr()); }
#endif
}
