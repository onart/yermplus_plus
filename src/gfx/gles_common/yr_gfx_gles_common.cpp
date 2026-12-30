#include "yr_gfx_gles_common.h"
#include "yr_gfx_gles_lowlevel.h"   // 저수준 접근(GfxLowLevel)
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../../core/yr_log.h"
#include "../../shaders/yr_shader_blob.h"
#include "../yr_gfx_recipe.h"

#include "../../core/yr_algorithm.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include "../../core/yr_unique_ptr.h"
#include "../../core/yr_string.h"
#include "../../core/yr_array.h"

// EXT_texture_filter_anisotropic(GLES3/gl3.h 에는 없음)
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#   define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#   define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif
// 압축 확장 포맷(GLES3/gl3.h 에는 ETC2·EAC 만 있음): EXT_texture_compression_rgtc·_bptc, KHR_texture_compression_astc_ldr
#ifndef GL_COMPRESSED_RED_RGTC1_EXT
#   define GL_COMPRESSED_RED_RGTC1_EXT 0x8DBB
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM_EXT
#   define GL_COMPRESSED_RGBA_BPTC_UNORM_EXT 0x8E8C
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT
#   define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT 0x8E8D
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_4x4_KHR
#   define GL_COMPRESSED_RGBA_ASTC_4x4_KHR 0x93B0
#endif
#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR
#   define GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR 0x93D0
#endif

namespace yr {
    using gles_common::GLPlatform;
    using gles_common::PlatformCaps;

    namespace {
        // ---- 리소스 객체 공통 -------------------------------------------------------------------
        //
        // GL 4.6 과 같은 계약입니다(spec-04e·04f): 지연 해제가 없고 마지막 참조가 놓이면 그 자리에서 glDelete* 를 부릅니다(GPU 가 쓰는 중이어도
        // 드라이버가 미룸). 모든 GL 호출은 tick 스레드에서 메인 창 컨텍스트가 붙은 채로 합니다. GLES 3.0 에는 DSA 가 없어 객체를 고칠 때 묶어야
        // 하므로, 묶는 자리가 그리기 상태와 겹치지 않게 합니다: 버퍼는 GL_COPY_WRITE_BUFFER 에 묶어 고치고(정점·UBO 바인딩을 건드리지 않음.
        // 인덱스 버퍼만 WebGL 규칙 때문에 기본 VAO 의 인덱스 자리에서 — createMesh),
        // 텍스처는 유닛 0 에 묶어 고친 뒤 그 유닛의 바인딩 기억을 지우며, FBO·VAO·프로그램은 컨텍스트가 기억하는 지금 것으로 되돌려 놓습니다
        // (기록 중에 리소스를 만들어도 그리기 상태가 바뀌지 않음).

        struct GLObject : detail::GfxObject {
            GLObject* livePrev = nullptr;   // LiveList
            GLObject* liveNext = nullptr;
            uint32_t generation = 0;        // 만든 디바이스 세대
            /// 살아 있는 목록에 넣을 때 매기는 번호(디바이스 안에서 겹치지 않음). GL 이름은 지운 뒤 다시 쓰일 수 있어,
            /// 바인딩 기억(BindCache, VAO 의 버퍼)은 이름이 아니라 이 번호로 같은지 봅니다.
            uint64_t serial = 0;
            UniquePtr<detail::GfxRecipe> recipe;   // 잃은 뒤 다시 만들 재료(spec-62, DeviceLostPolicy::RECREATE 일 때만)

            GLObject() = default;
            /// 파생의 옮기기가 내용만 옮기게 합니다(takeBody): 참조 수·목록 고리·세대·이름은 객체의 신원이라 그대로 둡니다.
            GLObject& operator=(GLObject&&) noexcept { return *this; }
            /// GPU 쪽이 빈(잃은) 이것에 같은 종류의 o 의 내용을 옮기고 o 를 비웁니다(detail::moveIntoLost). 못 옮기는 종류이거나 꼴이 다르면 false.
            virtual bool takeBody(GLObject*) { return false; }

            virtual ~GLObject() = default;
            /// GL 객체를 지우고 이름을 0 으로 둡니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다.
            virtual void releaseGpu() = 0;
#if YR_GPU_PROFILE
            /// 디버그 이름(spec-29 GT ③c): 지금 있는 원래 핸들 모두에 n 을 닮(종류마다 덮어씀 — 원래 객체가 없는 종류는 그대로).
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
            /// o 의 것을 모두 가져옵니다(o 는 빔).
            void take(LiveList& o) {
                if(!o.head) return;
                GLObject* tail = o.head;
                while(tail->liveNext) tail = tail->liveNext;
                tail->liveNext = head;
                if(head) head->livePrev = tail;
                head = o.head;
                count += o.count;
                o = LiveList{};
            }
            /// 잃은 목록 from 의 o 를 지금 디바이스(generation)의 것으로 되돌립니다. GPU 쪽은 이미 다시 만든 뒤여야 합니다.
            void revive(GLObject* o, LiveList& from, uint32_t generation) {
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
            /// 타깃마다. 타깃별 블렌드가 아닌 파이프라인은 모든 칸이 칸 0 과 같습니다(전역 함수가 모든 타깃에 넣으므로).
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
        /// 지점·유닛은 파이프라인마다 링크 뒤 촘촘히 매기므로(사용자 2026-10-24 — 세트 폭 규칙이 ES 최소 한도 24·32 에 들지 않음) 같은 세트라도
        /// 파이프라인이 바뀌면 자리가 다를 수 있고, 이 기억이 자리마다 같은지 봅니다. 크기는 장치 한도입니다.
        /// push 지점(SHADER_GL_PUSH_BINDING)은 디바이스를 만들 때 한 번 묶고 여기서 다루지 않습니다.
        struct BindCache {
            Array<uint64_t> ubos;
            Array<uint32_t> uboOffsets;   // 통째로 묶었으면 UINT32_MAX
            Array<uint64_t> textures;
            Array<uint64_t> samplers;
        };
    }

    // ---- 디바이스 (설계 03 U5, spec-04f) ------------------------------------------------------
    //
    // 컨텍스트는 플랫폼이 창과 함께 만들어 둡니다(android EGL 3.0 + 깊이 24·스텐실 8, 웹 WebGL 2 + 깊이·스텐실). 여기서는 메인 창 컨텍스트를
    // tick 스레드에 붙이고 한도·확장을 읽은 뒤 엔진이 쓰는 전역 상태를 정합니다.
    //   - 클립 규약: glClipControl 이 없어 화면 패스는 Z_MINUS1, 오프스크린 패스는 Z_MINUS1_Y_FLIPPED(RenderPass::clipConvention, 사용자 2026-10-24).
    //     GLES 는 NDC y = -1 을 렌더 타깃 메모리 0 행에 둡니다. 오프스크린 패스를 y 를 뒤집어 그리면 메모리 0 행이 위가 되어 D3D·Vulkan·GL 4.6 과
    //     행 순서가 같고(샘플링해도 뒤집히지 않음), 뷰포트·가위 y 와 gl_FragCoord.y 도 메모리 행(위에서부터) 그대로입니다. 화면에서 감김이 거꾸로
    //     보이므로 그 패스에서는 앞면 설정을 반대로 넣습니다. 화면 패스(기본 프레임버퍼)는 왼쪽 아래 원점 그대로라 뷰포트·가위 y 를 뒤집어 넣고,
    //     gl_FragCoord.y 는 아래에서부터입니다(다른 백엔드와 다름 — 화면 패스에서 gl_FragCoord.y 를 읽는 셰이더는 주의).
    //   - 가위는 늘 켭니다(패스를 열 때 타깃 전체로 두고 setScissor 로 좁힘). 지우기도 가위를 따릅니다.
    //   - 큐브 경계 이음은 ES 3.0 에서 늘 켜져 있고, sRGB 타깃의 쓰기 변환도 늘 합니다(끄는 스위치 없음).
    namespace {
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

        struct GLContext {
            uint32_t generation = 0;
            // ---- 한도·기능 ----
            GLint major = 3, minor = 0;
            GLint maxTextureSize = 0, maxCubeSize = 0, maxArrayLayers = 0, max3DSize = 0, maxViewport[2]{};
            GLint maxSamples = 0;   // GL_MAX_SAMPLES(MSAA 렌더버퍼 표본 수 상한 — 포맷마다는 GL_SAMPLES 로 따로 봄)
            GLint uboAlignment = 256, maxUboSize = 0, maxUboBindings = 0, maxUnits = 0;
            GLint maxStageUbos[2]{}, maxStageUnits[2]{};   // 0 정점, 1 조각
            GLint maxVertexAttribs = 0;
            float maxAnisotropy = 1.0f;   // EXT_texture_filter_anisotropic 이 없으면 1
            GfxLimits gfxLimits{};        // Graphics::limits(spec-19). 생성 검사도 이 칸을 봅니다(init 이 위 값들로 채움). 컴퓨트 칸은 0
            bool anisotropy = false;
            bool colorBufferHalfFloat = false;   // RGBA16F 렌더 타깃(ES 3.2 코어, EXT_color_buffer_half_float, EXT_color_buffer_float)
            bool colorBufferFloat = false;       // R32F 렌더 타깃(ES 3.2 코어, EXT_color_buffer_float)
            bool compressionRgtc = false;        // BC4(EXT_texture_compression_rgtc)
            bool compressionBptc = false;        // BC7(EXT_texture_compression_bptc)
            bool compressionEtc2 = false;        // ETC2·EAC(GLES 3.0 코어, WebGL 2 는 WEBGL_compressed_texture_etc)
            bool compressionAstc = false;        // ASTC 4×4(KHR_texture_compression_astc_ldr, WebGL 은 WEBGL_compressed_texture_astc)
            bool fetchColor = false;             // EXT_shader_framebuffer_fetch(사슬 엮기 — 사슬 절)
            bool fetchDepth = false;             // ARM_shader_framebuffer_fetch_depth_stencil(깊이 입력 사슬 엮기)
            bool chainFetch = false;             // 시험용 YR_CHAIN_FETCH=1 일 때만 엮음(기본 끔 — S23 Adreno 740 에서 엮은 판이 14~16% 느림, spec-06f)
            bool chainUnmerged = false;          // 시험용 YR_CHAIN_UNMERGED=1: YR_CHAIN_FETCH 가 있어도 엮지 않음
            PlatformCaps caps;
            uint32_t errors = 0;   // 패스 끝에서 본 glGetError 수(디버그 빌드, 실측용)
#if YR_GPU_PROFILE
            const char* profileSubpassName = nullptr;   // SubpassGraph 가 서브패스를 돌리는 동안 그 노드 이름(안쪽 패스가 노드를 잼 — GT ②b)
#endif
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
            /// 조각 셰이더를 생략한 파이프라인에 붙이는 빈 조각 셰이더(ES 는 정점·조각 둘 다 있어야 링크함).
            GLuint emptyFragment = 0;
            BindCache bound;
            /// 지금 GL 에 들어 있는 고정 상태. stateKnown 이 거짓이면 다음 bindPipeline 이 전부 넣습니다.
            FixedState state;
            bool stateKnown = false;
            GLuint program = 0;    // 지금 쓰는 프로그램·VAO·그리기 FBO·활성 유닛(같으면 다시 부르지 않고, 리소스를 만든 뒤 되돌림)
            GLuint vao = 0;
            GLuint drawFbo = 0;
            GLuint activeUnit = 0;
            // ---- 복사·읽기(spec-04n G8b) ----
            /// 깊이 → RGBA8 비트 포장 그리기(전체 화면 삼각형, texelFetch, 비교 없는 NEAREST 샘플러). 처음 쓸 때 만들고, 실패하면 failed.
            struct DepthPackProgram {
                GLuint program = 0, vao = 0, sampler = 0, fbo = 0;
                GLint origin = -1;     // uniform ivec2: 원본 사각형의 (x, y)
                bool failed = false;
                void destroy() {
                    if(program) glDeleteProgram(program);
                    if(vao) glDeleteVertexArrays(1, &vao);
                    if(sampler) glDeleteSamplers(1, &sampler);
                    if(fbo) glDeleteFramebuffers(1, &fbo);
                    *this = DepthPackProgram{};
                }
            } depthPack;
            GLuint copyReadFbo = 0;   // 텍스처를 붙여 glReadPixels·glCopyTexSubImage2D 의 원본으로 쓰는 FBO(쓸 때만 GL_READ_FRAMEBUFFER 에 묶음)
            /// 읽기: 요청마다 원본을 읽기용 버퍼(PBO)로 옮기고 펜스를 겁니다.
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
                /// 중간 버퍼의 배치 → 엔진 포맷. 색은 읽기 꼴(RGBA8 또는 RGBA32F)에서 이 포맷으로 고르고 바꿈, 깊이(D32_FLOAT)는 포장 그대로.
                TextureFormat source = TextureFormat::NONE;   // NONE 이면 버퍼 원본(그대로)
                uint64_t readBytes = 0;                    // 중간 버퍼에서 읽을 바이트 수
                ReadbackResult meta;                       // data 를 뺀 결과(크기·포맷)
            };
            Array<ReadbackStaging> freeStaging;      // 다시 쓸 읽기용 버퍼(링, 넷까지)
            Array<PendingReadback> readbacks;        // 요청 순서
            /// glFinish 로 유휴를 기다렸음(Graphics::free). WebGL 은 펜스 상태가 작업(task) 사이에만 바뀌어 glFinish 뒤에도 펜스가
            /// 지나지 않은 것으로 보이므로, 이때는 펜스를 묻지 않고 끝난 것으로 봅니다.
            bool idle = false;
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
                    lost.take(live);
                }
                // 복사·읽기: 기다리던 읽기는 결과 없이 DEVICE_LOST 로 콜백합니다(다음 펌프 또는 Graphics::free).
                depthPack.destroy();
                if(copyReadFbo) glDeleteFramebuffers(1, &copyReadFbo);
                copyReadFbo = 0;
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
                if(emptyFragment) glDeleteShader(emptyFragment);
                pushBuffer = emptyFragment = 0;
                stateKnown = false;
                program = vao = drawFbo = activeUnit = 0;
            }
        };
        GLContext* ctx{};
        bool reclaimed = false;        // 컨텍스트를 잃어 회수했음(화면 노드의 상태, spec-62)
        uint32_t lastGeneration = 0;   // init 마다 +1(옛 디바이스의 핸들을 가려냄)

        bool GLObject::isCurrent() const { return ctx && generation == ctx->generation; }

        void GLObject::dispose() {
            if(isCurrent()) ctx->live.unlink(this);
            else lost.unlink(this);   // 디바이스와 함께 GPU 쪽은 이미 놓임
            delete this;
        }

        /// 사슬을 framebuffer fetch 로 엮는가(사슬 절): YR_CHAIN_FETCH=1(기본 끔)이고 EXT fetch·타깃별 블렌드·마스크가 있고, 깊이 입력 서브패스가
        /// 있으면 ARM 깊이 fetch 도.
        /// 사슬 배치와 장치로만 정해지므로 사슬 생성·파이프라인 생성·셰이더 모듈이 같은 답을 봅니다.
        bool chainFetchCapable() { return ctx && ctx->chainFetch && ctx->fetchColor && !ctx->chainUnmerged && ctx->caps.colorMaski; }
        bool chainMerges(const detail::ChainLayout& l) {
            if(!chainFetchCapable()) return false;
            for(uint32_t k = 0; k < l.subpassCount; ++k) {
                if(l.subpasses[k].depth == SubpassDepth::INPUT && !ctx->fetchDepth) return false;
            }
            return true;
        }
    }

#if YR_GPU_CAPTURE
    namespace {
        void captureTouched();   // GpuCapture::captureResource(아래 읽기 절, spec-65 FC2)

        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]);
    }
#endif

    bool Graphics::init(const GraphicsConfig&) {
        if(ctx) return true;
        Window& w = Window::getMainWindow();
        if(!w.isValid()) return false;
        w.setMainThread();
        if(!GLPlatform::contextReady()) {
            LOGWITH("No current GLES context");
            return false;
        }

        // 아래가 전역 ctx 를 보므로 먼저 걸어 두되, 소유는 owner 가 합니다(실패하면 ctx 만 비우고 owner 가 정리).
        auto owner = makeUnique<GLContext>();
        ctx = owner.get();
        ctx->generation = ++lastGeneration;
        reclaimed = false;

        glGetIntegerv(GL_MAJOR_VERSION, &ctx->major);
        glGetIntegerv(GL_MINOR_VERSION, &ctx->minor);
        const bool es32 = ctx->major > 3 || (ctx->major == 3 && ctx->minor >= 2);
        // 확장 이름은 android 는 "GL_" 로 시작하고, 웹(emscripten)은 WebGL 이름 그대로입니다(둘 다 보도록 접두사를 떼고 비교).
        // 웹의 압축 확장은 emscripten 이 컨텍스트를 만들 때 켜 둡니다(enableExtensionsByDefault 기본값). 목록에 있으면 켜진 것입니다.
        GLint extensionCount = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
        bool halfFloatExt = false, floatExt = false, etcExt = false;
        for(GLint i = 0; i < extensionCount; ++i) {
            const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
            if(!e) continue;
            if(std::strncmp(e, "GL_", 3) == 0) e += 3;
            if(std::strcmp(e, "EXT_color_buffer_half_float") == 0) halfFloatExt = true;
            else if(std::strcmp(e, "EXT_color_buffer_float") == 0) floatExt = true;
            else if(std::strcmp(e, "EXT_texture_filter_anisotropic") == 0) ctx->anisotropy = true;
            else if(std::strcmp(e, "EXT_texture_compression_rgtc") == 0) ctx->compressionRgtc = true;
            else if(std::strcmp(e, "EXT_texture_compression_bptc") == 0) ctx->compressionBptc = true;
            else if(std::strcmp(e, "WEBGL_compressed_texture_etc") == 0) etcExt = true;
            else if(std::strcmp(e, "EXT_shader_framebuffer_fetch") == 0) ctx->fetchColor = true;
            else if(std::strcmp(e, "ARM_shader_framebuffer_fetch_depth_stencil") == 0) ctx->fetchDepth = true;
            else if(std::strcmp(e, "KHR_texture_compression_astc_ldr") == 0 || std::strcmp(e, "WEBGL_compressed_texture_astc") == 0) {
                ctx->compressionAstc = true;
            }
        }
        {
            const char* fetch = std::getenv("YR_CHAIN_FETCH");
            ctx->chainFetch = fetch && fetch[0] == '1';
            const char* unmerged = std::getenv("YR_CHAIN_UNMERGED");
            ctx->chainUnmerged = unmerged && unmerged[0] == '1';
            if(ctx->chainUnmerged) LOGWITH("YR_CHAIN_UNMERGED: render pass chains run unmerged (no framebuffer fetch)");
            else if(ctx->chainFetch) LOGWITH("YR_CHAIN_FETCH: render pass chains merge with framebuffer fetch where the device allows");
        }
        ctx->colorBufferFloat = es32 || floatExt;
        ctx->colorBufferHalfFloat = es32 || floatExt || halfFloatExt;

        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &ctx->maxTextureSize);
        glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE, &ctx->maxCubeSize);
        glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &ctx->maxArrayLayers);
        glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &ctx->max3DSize);
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, ctx->maxViewport);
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
        if(ctx->anisotropy) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &ctx->maxAnisotropy);
        if(ctx->uboAlignment <= 0) ctx->uboAlignment = 256;
        if(ctx->maxAnisotropy < 1.0f) ctx->maxAnisotropy = 1.0f;
        if(ctx->maxUboBindings < 1 || ctx->maxUnits < 1) {   // push 지점조차 없음(사양 최소 24·32 라 오지 않음)
            LOGWITH("GLES limits are too small: uniform buffer bindings", ctx->maxUboBindings, "texture units", ctx->maxUnits);
            ctx = nullptr;
            return false;
        }
        ctx->bound.ubos.assign(size_t(ctx->maxUboBindings), 0);
        ctx->bound.uboOffsets.assign(size_t(ctx->maxUboBindings), 0);
        ctx->bound.textures.assign(size_t(ctx->maxUnits), 0);
        ctx->bound.samplers.assign(size_t(ctx->maxUnits), 0);
        GLPlatform::queryCaps(&ctx->caps);
        ctx->compressionEtc2 = ctx->caps.etc2Core || etcExt;
        // ---- 장치 한도 표(spec-19 GfxLimits). 생성 검사가 이 칸을 봅니다. 컴퓨트·저장 버퍼·가속 구조가 없어 그 칸은 0 ----
        {
            GfxLimits& g = ctx->gfxLimits;
            g = GfxLimits{};
            g.maxUniformBufferBinding = uint32_t(yr::max(ctx->maxUboSize, 0));
            g.minUniformBufferOffsetAlignment = uint32_t(ctx->uboAlignment);
            g.maxTexture2D = uint32_t(yr::max(ctx->maxTextureSize, 0));
            g.maxTexture3D = uint32_t(yr::max(ctx->max3DSize, 0));
            g.maxTextureCube = uint32_t(yr::max(ctx->maxCubeSize, 0));
            g.maxTextureArrayLayers = uint32_t(yr::max(ctx->maxArrayLayers, 0));
            g.maxTargetWidth = uint32_t(yr::max(yr::min(ctx->maxTextureSize, ctx->maxViewport[0]), 0));   // 타깃은 텍스처이기도 함
            g.maxTargetHeight = uint32_t(yr::max(yr::min(ctx->maxTextureSize, ctx->maxViewport[1]), 0));
            for(uint32_t samples = 1; samples <= 8; samples *= 2) {   // GL_MAX_SAMPLES 까지(포맷마다는 GL_SAMPLES — supportsFormat)
                if(GLint(samples) <= yr::max(ctx->maxSamples, 1)) {
                    g.colorSampleCounts |= samples;
                    g.depthSampleCounts |= samples;
                }
            }
            g.maxAnisotropy = yr::max(1u, uint32_t(ctx->maxAnisotropy));
            g.maxVertexAttributes = uint32_t(yr::max(ctx->maxVertexAttribs, 0));
            g.maxVertexStride = uint32_t(yr::max(ctx->caps.maxAttribStride, 0));
        }

        glEnable(GL_SCISSOR_TEST);
        glDisable(GL_DITHER);   // 기본 켜짐(GL 1.0 유산). 다른 백엔드엔 디더가 없어 끔 — Adreno(S23)는 8비트 지우기·쓰기를 픽셀마다 ±1 흩뜨림
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);   // 원본 행 사이에 패딩 없음(yr_gfx_resource.h)
        glPixelStorei(GL_PACK_ALIGNMENT, 1);     // 읽기도 행 사이 패딩 없이(복사·읽기 절 — 읽기 꼴은 텍셀 4·16 바이트라 어차피 없음)

        while(glGetError() != GL_NO_ERROR) {}
        glGenBuffers(1, &ctx->pushBuffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, ctx->pushBuffer);
        glBufferData(GL_COPY_WRITE_BUFFER, SHADER_PUSH_CONSTANT_MAX, nullptr, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        glBindBufferBase(GL_UNIFORM_BUFFER, SHADER_GL_PUSH_BINDING, ctx->pushBuffer);
        ctx->pushDirty = true;

        static const char* const EMPTY_FRAGMENT = "#version 300 es\nvoid main() {}\n";
        ctx->emptyFragment = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(ctx->emptyFragment, 1, &EMPTY_FRAGMENT, nullptr);
        glCompileShader(ctx->emptyFragment);
        GLint compiled = GL_FALSE;
        glGetShaderiv(ctx->emptyFragment, GL_COMPILE_STATUS, &compiled);
        const GLenum err = glGetError();
        if(compiled != GL_TRUE || err != GL_NO_ERROR) {
            LOGWITH("GLES device setup failed: empty fragment shader", compiled, "GL error", err);
            ctx->releaseResources();
            ctx = nullptr;
            return false;
        }

        LOGWITH("GLES", reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
            "ubo align", ctx->uboAlignment, "ubo bindings", ctx->maxUboBindings, "texture units", ctx->maxUnits,
            "indexed blend", ctx->caps.enablei != nullptr, "float targets", ctx->colorBufferHalfFloat, ctx->colorBufferFloat,
            "anisotropy", ctx->maxAnisotropy, "compression rgtc bptc etc2 astc", ctx->compressionRgtc, ctx->compressionBptc,
            ctx->compressionEtc2, ctx->compressionAstc);
        owner.release();
        YR_CAPTURE(detail::gpuCaptureReadNow = captureTouched; detail::gpuCaptureMeshSize = captureMeshSize;)
#if YR_GPU_PROFILE
        {   // GPU 측정 모듈에 GL 함수 주소 얻기(주 컨텍스트가 현재 — spec-29 GT ②b)
            GpuProfileHost host;
            host.glGetProcAddress = GLPlatform::procAddress;
            detail::gpuProfileDeviceCreated(host);
        }
#endif
        return true;
    }


    void Graphics::free() {
        if(!ctx) return;
        // 기다리던 읽기는 꼭 한 번 콜백합니다: 유휴를 기다려 끝난 것은 결과와 함께(컨텍스트가 없으면 DEVICE_LOST).
        if(GLPlatform::contextReady()) {
            glFinish();
            ctx->idle = true;
        }
        else for(GLContext::PendingReadback& p : ctx->readbacks) p.lost = true;
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의를 컨텍스트보다 먼저(spec-29 GT ②b)
        ctx->releaseResources();
        LOGWITH("GLES errors seen at pass ends:", ctx->errors);
        delete ctx;
        ctx = nullptr;
    }

    void Graphics::waitDeviceIdle() {
        if(ctx && GLPlatform::contextReady()) glFinish();
    }

    // ---- 디바이스 잃음(spec-62) ----
    // 노드가 쥔 GL 객체는 없습니다(화면 패스는 기본 프레임버퍼, 명령 버퍼 없음). 잃은 컨텍스트의 glDelete* 는 아무 일도 하지 않습니다.

    void detail::reclaimGraphicsDevice() {
        if(!ctx) return;
        gpuProfileDeviceDestroying();
        ctx->releaseResources();
        Array<GLContext::PendingReadback> lost;
        lost.swap(ctx->readbacks);
        delete ctx;
        ctx = nullptr;
        reclaimed = true;
        for(const GLContext::PendingReadback& p : lost) {   // 컨텍스트가 없어진 뒤에(콜백이 만들려는 자원은 DEVICE_LOST 로 실패)
            ReadbackResult res;
            res.result = GfxResult::DEVICE_LOST;
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
        }
    }

    detail::DeviceRecreate detail::recreateGraphicsDevice() {
        if(ctx) return DeviceRecreate::FAILED;
        const DeviceRecreate made = GLPlatform::recreateContext();
        if(made != DeviceRecreate::DONE) return made;
        return Graphics::init(GraphicsConfig{}) ? DeviceRecreate::DONE : DeviceRecreate::FAILED;   // 새 컨텍스트의 한도·확장부터 다시
    }

#ifndef NDEBUG
    // 웹은 진짜로 잃게 하고(보고는 브라우저의 사건이), android 는 그런 호출이 없어 잃은 것으로 보고만 합니다(그 뒤의 길은 같음).
    bool detail::simulateDeviceLost() {
        if(!ctx) return false;
        if(!GLPlatform::loseContext()) reportDeviceLost("simulated", 0);
        return true;
    }
#endif

    // =====================================================================
    // 리소스 (spec-04f G4c-1: G2b~G2g 를 따라감, 묶고 고치기)
    // =====================================================================
    //
    // 만드는 즉시 내용이 들어갑니다(업로드 묶음은 할 일이 없고 isUploaded 는 늘 true). 고정 버퍼는 STATIC_DRAW, 갱신 가능은 DYNAMIC_DRAW 로 만들고
    // glBufferSubData 로 고칩니다(GL 4.6 의 SubData 와 같은 자리). 생성 실패는 직전 오류를 비운 뒤 glGetError 로 봅니다.

    namespace {
        struct GLFormat {
            GLenum internal;   // 저장소 포맷
            GLenum format;     // 올릴 때 성분 배치
            GLenum type;       // 올릴 때 성분 타입
        };

        /// 엔진 포맷 → GLES 포맷. BGRA8 은 저장소가 RGBA8 이고, 올릴 때 CPU 에서 R·B 를 바꿔 넣습니다(ES 는 GL_BGRA 업로드가 없고 WebGL 2 는
        /// 텍스처 스위즐도 없음). 렌더 타깃이면 셰이더가 논리 색을 쓰고 읽으므로 바꿀 것이 없습니다. NONE·열거형 밖이면 internal 이 0.
        GLFormat toGLFormat(TextureFormat format) {
            switch(format) {
                case TextureFormat::NONE: return { 0, 0, 0 };
                case TextureFormat::RGBA8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
                case TextureFormat::RGBA8_SRGB: return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE };
                case TextureFormat::BGRA8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
                case TextureFormat::BGRA8_SRGB: return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE };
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
                // 압축 포맷은 internal 만 씁니다(glCompressedTexSubImage2D). 되는지는 확장으로 정합니다(supportsFormat).
                case TextureFormat::BC4_UNORM: return { GL_COMPRESSED_RED_RGTC1_EXT, 0, 0 };
                case TextureFormat::BC7_UNORM: return { GL_COMPRESSED_RGBA_BPTC_UNORM_EXT, 0, 0 };
                case TextureFormat::BC7_SRGB: return { GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT, 0, 0 };
                case TextureFormat::EAC_R11_UNORM: return { GL_COMPRESSED_R11_EAC, 0, 0 };
                case TextureFormat::ETC2_RGBA8_UNORM: return { GL_COMPRESSED_RGBA8_ETC2_EAC, 0, 0 };
                case TextureFormat::ETC2_RGBA8_SRGB: return { GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, 0, 0 };
                case TextureFormat::ASTC_4X4_UNORM: return { GL_COMPRESSED_RGBA_ASTC_4x4_KHR, 0, 0 };
                case TextureFormat::ASTC_4X4_SRGB: return { GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR, 0, 0 };
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return { 0, 0, 0 };
        }

        /// Mesh·UniformBuffer 공용.
        /// 메시: 정점 버퍼 + (인덱스가 있으면) 인덱스 버퍼 둘. WebGL 2 는 인덱스 버퍼로 한 번 묶인 버퍼를 다른 용도로 묶지 못하게 해서
        ///   GL 4.6 처럼 한 버퍼에 담을 수 없습니다(WebGL 2 사양 5.1). android 도 같은 꼴로 둡니다.
        /// 유니폼 버퍼: 정적이면 칸 하나(16 의 배수로 늘림), 동적이면 칸마다 GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 로 정렬한 칸 전부.
        ///   동적 UBO 는 그리기 때 glBindBufferRange 로 고른 칸을 그대로 묶습니다.
        struct BufferObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint buffer = 0;
            GLuint indexBuffer = 0;
            bool fixed = true;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0, vertexCount = 0;
            uint32_t indexSize = 0, indexCapacity = 0, indexCount = 0;
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            uint32_t bindSize = 0;      // 동적 UBO 칸을 묶을 크기(칸 크기를 16 의 배수로, 칸 간격 이하)
            bool dynamic = false;
            /// 최신 내용(메시는 정점 용량만큼 뒤에 인덱스). detail::keepsForRestore 나 캡처 준비(GpuCapture::prepare)일 때만 있고, 앞의 것이면 디바이스를 잃은 뒤 되살아납니다(spec-62).
            /// 고정 메시에는 없습니다.
            Array<uint8_t> shadow;

            BufferObject& operator=(BufferObject&&) = default;
            bool takeBody(GLObject* o) override {
                auto f = static_cast<BufferObject*>(o);
                if((vertexStride != 0) != (f->vertexStride != 0) || dynamic != f->dynamic || (vertexStride == 0 && fixed != f->fixed)) return false;
                *this = std::move(*f);
                *f = BufferObject{};
                return true;
            }
            ~BufferObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(buffer) glDeleteBuffers(1, &buffer);
                if(indexBuffer) glDeleteBuffers(1, &indexBuffer);
                buffer = indexBuffer = 0;
            }
        };
    }

    void Graphics::beginUploadBatch() {}   // 만드는 즉시 내용이 들어갑니다
    void Graphics::endUploadBatch() {}

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.gpuWritable) {   // 컴퓨트가 쓰는 메시(spec-58 AN4) — 이 백엔드에는 컴퓨트가 없음(yr_gfx_compute_none.cpp 와 같은 원인)
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
            return {};
        }
        const bool indexed = o.indices || (!o.fixed && o.indexCount > 0);
        if(o.vertexStride == 0 || o.vertexCount == 0 || (o.fixed && !o.vertices)
            || (o.indices && o.indexCount == 0)
            || (indexed && o.indexSize != 2 && o.indexSize != 4)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->vertexStride = o.vertexStride;
        b->vertexCapacity = o.vertexCount;
        b->indexSize = indexed ? o.indexSize : 0;
        b->indexCapacity = indexed ? o.indexCount : 0;
        b->vertexCount = o.vertices ? o.vertexCount : 0;
        b->indexCount = o.indices ? o.indexCount : 0;
        const GLenum usage = o.fixed ? GL_STATIC_DRAW : GL_DYNAMIC_DRAW;

        // 갱신 가능 메시는 처음 내용이 없어도 용량만큼 잡아 둡니다. 내용이 없으면 nullptr(GL 이 미정 내용으로 잡음).
        while(glGetError() != GL_NO_ERROR) {}
        glGenBuffers(1, &b->buffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(size_t(o.vertexStride) * o.vertexCount), o.vertices, usage);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        if(indexed) {
            // WebGL 2 는 처음 묶은 자리로 버퍼 종류를 정하므로(COPY 자리도 "인덱스 아님"이 됨 — Chrome 실측) 인덱스 버퍼는 처음부터
            // GL_ELEMENT_ARRAY_BUFFER 에 묶습니다. 그 자리는 VAO 상태라 기본 VAO(0)에서 묶고 지금 VAO 로 되돌립니다.
            glGenBuffers(1, &b->indexBuffer);
            if(ctx->vao != 0) glBindVertexArray(0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->indexBuffer);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(size_t(b->indexSize) * b->indexCapacity), nullptr, usage);
            if(o.indices) glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GLsizeiptr(size_t(b->indexSize) * o.indexCount), o.indices);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            if(ctx->vao != 0) glBindVertexArray(ctx->vao);
        }
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 이름은 b 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        bool keep = detail::keepsForRestore();
        YR_CAPTURE(keep = keep || detail::gpuCapturePrepared();)   // 캡처가 인덱스를 여기서 읽음(WebGL 은 인덱스 버퍼를 복사할 수 없음, spec-65 FC2)
        if(!o.fixed && keep) {
            const size_t vertexBytes = size_t(o.vertexStride) * o.vertexCount;
            b->shadow.assign(vertexBytes + size_t(b->indexSize) * b->indexCapacity, 0);
            if(o.vertices) std::memcpy(b->shadow.data(), o.vertices, vertexBytes);
            if(o.indices) std::memcpy(b->shadow.data() + vertexBytes, o.indices, size_t(b->indexSize) * o.indexCount);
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
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
            return false;
        }
        if(b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        // 내용을 통째로 바꾸므로 같은 크기로 다시 잡아(고아 만들기) 드라이버가 GPU 가 읽는 옛 내용을 기다리지 않게 한 뒤 씁니다
        // (GL 4.6 의 glInvalidateBufferData 자리. ES 3.0 에는 버퍼 무효화가 없음)
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(size_t(b->vertexStride) * b->vertexCapacity), nullptr, GL_DYNAMIC_DRAW);
        if(vertexCount) glBufferSubData(GL_COPY_WRITE_BUFFER, 0, GLsizeiptr(size_t(b->vertexStride) * vertexCount), vertices);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        if(b->indexBuffer) {   // 인덱스 버퍼는 인덱스 자리에만 묶을 수 있음(createMesh 주석)
            if(ctx->vao != 0) glBindVertexArray(0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->indexBuffer);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(size_t(b->indexSize) * b->indexCapacity), nullptr, GL_DYNAMIC_DRAW);
            if(indexCount) glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GLsizeiptr(size_t(b->indexSize) * indexCount), indices);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            if(ctx->vao != 0) glBindVertexArray(ctx->vao);
        }
        b->vertexCount = vertexCount;
        b->indexCount = indexCount;
        if(!b->shadow.empty()) {
            if(vertexCount) std::memcpy(b->shadow.data(), vertices, size_t(b->vertexStride) * vertexCount);
            if(indexCount) std::memcpy(b->shadow.data() + size_t(b->vertexStride) * b->vertexCapacity, indices, size_t(b->indexSize) * indexCount);
        }
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
            return false;
        }
        if(b->fixed || (vertexCount && !vertices) || (indexCount && !indices)
            || (vertexCount && (vertexCount > b->vertexCount || firstVertex > b->vertexCount - vertexCount))
            || (indexCount && (indexCount > b->indexCount || firstIndex > b->indexCount - indexCount))) return false;
        // 바꾸지 않은 부분은 그대로 남아야 하므로 고아로 만들지 않고 그 범위만 씁니다(UniformBuffer::update 와 같음)
        if(vertexCount) {
            glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
            glBufferSubData(GL_COPY_WRITE_BUFFER, GLintptr(b->vertexStride) * firstVertex, GLsizeiptr(size_t(b->vertexStride) * vertexCount), vertices);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        }
        if(indexCount) {   // 인덱스 버퍼는 인덱스 자리에만 묶을 수 있음(createMesh 주석)
            if(ctx->vao != 0) glBindVertexArray(0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->indexBuffer);
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, GLintptr(b->indexSize) * firstIndex, GLsizeiptr(size_t(b->indexSize) * indexCount), indices);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            if(ctx->vao != 0) glBindVertexArray(ctx->vao);
        }
        if(!b->shadow.empty()) {
            const size_t stride = b->vertexStride, indexSize = b->indexSize;
            if(vertexCount) std::memcpy(b->shadow.data() + stride * firstVertex, vertices, stride * vertexCount);
            if(indexCount) std::memcpy(b->shadow.data() + stride * b->vertexCapacity + indexSize * firstIndex, indices, indexSize * indexCount);
        }
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        auto b = static_cast<const BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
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
        glGenBuffers(1, &b->buffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(size), init.data(), o.fixed ? GL_STATIC_DRAW : GL_DYNAMIC_DRAW);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        bool keep = detail::keepsForRestore();
        YR_CAPTURE(keep = keep || detail::gpuCapturePrepared();)   // 캡처가 묶은 칸을 여기서 읽음(spec-65 FC2)
        if(keep) b->shadow = std::move(init);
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
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
            return false;
        }
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        // 바꾸지 않은 부분은 그대로 남아야 하므로 고아로 만들지 않고 그 범위만 씁니다(이전 내용을 읽는 그리기는 드라이버가 지켜 줌)
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        glBufferSubData(GL_COPY_WRITE_BUFFER, GLintptr(b->elementStride) * index + offset, size, data);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        if(!b->shadow.empty()) std::memcpy(b->shadow.data() + size_t(b->elementStride) * index + offset, data, size);
        YR_CAPTURE(cap.uintArg("size", size).sent();)
        return true;
    }

    bool UniformBuffer::updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("first", first).uintArg("count", count);)
        auto b = static_cast<BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
            return false;
        }
        if(b->fixed || first > b->elementCount || count > b->elementCount - first || (count && !data)
            || (srcStride && srcStride < b->elementSize)) return false;
        if(count == 0) return true;
        if(srcStride == 0) srcStride = b->elementSize;
        // update 와 같이 그 범위만 씁니다. 원본 간격이 칸 간격과 같으면 한 번, 다르면 칸마다
        const auto src = static_cast<const uint8_t*>(data);
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        if(srcStride == b->elementStride) {
            glBufferSubData(GL_COPY_WRITE_BUFFER, GLintptr(b->elementStride) * first, GLsizeiptr(b->elementStride) * (count - 1) + b->elementSize, src);
        }
        else {
            for(uint32_t i = 0; i < count; ++i) {
                glBufferSubData(GL_COPY_WRITE_BUFFER, GLintptr(b->elementStride) * (first + i), b->elementSize, src + size_t(srcStride) * i);
            }
        }
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        if(!b->shadow.empty()) {
            for(uint32_t i = 0; i < count; ++i) {
                std::memcpy(b->shadow.data() + size_t(b->elementStride) * (first + i), src + size_t(srcStride) * i, b->elementSize);
            }
        }
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        auto b = static_cast<const BufferObject*>(get());
        if(!b || !b->isCurrent()) {
            if(b) {
                detail::logStaleHandle(b, "Buffer");
                detail::setGfxResult(GfxResult::DEVICE_LOST);
            }
            else YR_DEBUG_ALERT("buffer handle is empty");
            return false;
        }
        return true;
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04f G4c-1, G2d 를 따라감)
    // =====================================================================
    //
    // ES 3.0 은 깊이 포맷·R32F 를 선형 필터로 거르지 못합니다(비교 없는 깊이·R32F 를 LINEAR 샘플러로 읽으면 텍스처가 불완전해 0 이 나옴,
    // ES 3.0 표 3.13·8.10). 그런 텍스처는 NEAREST 샘플러로 읽어야 합니다(Vulkan·D3D·GL 4.6 은 선형도 됨 — 쓰는 쪽 주의).

    namespace {
        struct SamplerObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint sampler = 0;
            SamplerCreationOptions options;   // 같은 옵션이면 이 객체를 다시 씀

            SamplerObject& operator=(SamplerObject&&) = default;
            bool takeBody(GLObject* o) override {
                auto f = static_cast<SamplerObject*>(o);
                *this = std::move(*f);
                *f = SamplerObject{};
                return true;
            }
            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(sampler) glDeleteSamplers(1, &sampler);
                sampler = 0;
            }
        };

        /// 텍스처. 렌더 타깃이면 sampledAfter 일 때만 sampled 가 참이고(세트에 넣을 수 있음), 첨부는 패스의 FBO 가 합니다.
        struct TextureObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint texture = 0;
            GLenum target = GL_TEXTURE_2D;
            uint32_t width = 0, height = 0;
            bool sampled = false;
            TextureFormat engineFormat = TextureFormat::NONE;   // 세트의 샘플 타입 대조(spec-04r G10c)
            /// 패스의 MSAA 본체(spec-04q G9a·G9b): 텍스처가 아니라 다중 표본 렌더버퍼(texture 는 0). keptSamples 면 LOAD·공유 가능.
            GLuint renderbuffer = 0;
            bool keptSamples = false;
            /// TextureCreationOptions::renderTarget(spec-38 GB①): 패스 FBO 에 (layer, mip) 하나를 붙임(큐브는 면 대상, 배열은 층).
            bool renderTarget = false;
            uint32_t mipLevels = 1, layers = 1;   // 층 수(큐브 6)
            bool generateMips = false;   // TextureCreationOptions::generateMips(spec-38 GB②) — TransferPass::generateMips 를 받음(층 범위는 못 고름)
            bool updatable = false;      // TextureCreationOptions::updatable(spec-38 GB③) — Texture::updateRegion 을 받음
            uint32_t depth = 1;          // TEXTURE_3D 의 z 칸 수(그 밖 1) — 갱신 범위 검사
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠
            /// 되살린 렌더 타깃: 아직 아무것도 그리지 않은 하위 자원(층 × 밉 수 + 밉)이 1. 처음 쓰는 패스가 LOAD 면 지움 값으로 시작합니다.
            Array<uint8_t> noContent;

            TextureObject& operator=(TextureObject&&) = default;
            /// 세트가 읽는 꼴이 같아야 합니다.
            bool takeBody(GLObject* o) override {
                auto f = static_cast<TextureObject*>(o);
                if(!sampled || !f->sampled || target != f->target || formatBaseType(engineFormat) != formatBaseType(f->engineFormat)) return false;
                *this = std::move(*f);
                *f = TextureObject{};
                return true;
            }
            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(texture) glDeleteTextures(1, &texture);
                if(renderbuffer) glDeleteRenderbuffers(1, &renderbuffer);
                texture = renderbuffer = 0;
            }
        };

        /// 패스·사슬이 만든 타깃(spec-62): 크기·포맷이 객체에 남아 있어 GL 쪽만 제자리에 다시 만듭니다. 그린 내용은 돌아오지 않습니다
        /// (TextureObject::noContent). FBO 는 패스가 다시 짓습니다.
        class TargetRecipe final : public detail::GfxRecipe {
        public:
            /// samples 0 이면 텍스처, 아니면 다중 표본 렌더버퍼(본체).
            explicit TargetRecipe(uint32_t samples) : GfxRecipe(0), samples(samples) {}
            bool remake(detail::GfxObject* o) const override {
                auto t = static_cast<TextureObject*>(static_cast<GLObject*>(o));
                const GLenum internal = toGLFormat(t->engineFormat).internal;
                while(glGetError() != GL_NO_ERROR) {}
                if(samples) {
                    glGenRenderbuffers(1, &t->renderbuffer);
                    glBindRenderbuffer(GL_RENDERBUFFER, t->renderbuffer);
                    glRenderbufferStorageMultisample(GL_RENDERBUFFER, GLsizei(samples), internal, GLsizei(t->width), GLsizei(t->height));
                    glBindRenderbuffer(GL_RENDERBUFFER, 0);
                }
                else {   // 유닛 0 에 묶어 만들고 그 유닛의 기억을 지움(createTexture 와 같음)
                    if(ctx->activeUnit != 0) {
                        glActiveTexture(GL_TEXTURE0);
                        ctx->activeUnit = 0;
                    }
                    glGenTextures(1, &t->texture);
                    glBindTexture(GL_TEXTURE_2D, t->texture);
                    ctx->bound.textures[0] = 0;
                    glTexStorage2D(GL_TEXTURE_2D, 1, internal, GLsizei(t->width), GLsizei(t->height));
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
                const GLenum err = glGetError();
                if(err != GL_NO_ERROR) {
                    t->releaseGpu();
                    detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
                    return false;
                }
                t->noContent.assign(1, 1);
                ctx->live.revive(t, lost, ctx->generation);
                return true;
            }
        private:
            const uint32_t samples;
        };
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
        glGenSamplers(1, &s->sampler);
        const GLuint g = s->sampler;
        glSamplerParameteri(g, GL_TEXTURE_MAG_FILTER, GLint(MAG_FILTERS[static_cast<size_t>(o.magFilter)]));
        glSamplerParameteri(g, GL_TEXTURE_MIN_FILTER, GLint(MIN_FILTERS[static_cast<size_t>(o.minFilter)][static_cast<size_t>(o.mipFilter)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_S, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressU)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_T, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressV)]));
        glSamplerParameteri(g, GL_TEXTURE_WRAP_R, GLint(ADDRESS_MODES[static_cast<size_t>(o.addressW)]));
        glSamplerParameterf(g, GL_TEXTURE_MIN_LOD, o.minLod);
        glSamplerParameterf(g, GL_TEXTURE_MAX_LOD, o.maxLod);
        // 이방성은 EXT_texture_filter_anisotropic 이 있을 때만 장치 상한으로 줄여 넣습니다(없으면 이방성 없이 — 필터는 주어진 대로)
        if(ctx->anisotropy) glSamplerParameterf(g, GL_TEXTURE_MAX_ANISOTROPY_EXT, float(yr::min(o.maxAnisotropy, ctx->gfxLimits.maxAnisotropy)));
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
        if(o.renderTarget && o.storage) {   // 인자 충돌(spec-38 GB①)은 플랫폼 지원보다 먼저 — 다른 백엔드와 같은 결과
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        if(o.storage) {   // 저장 텍스처는 GLES 3.1 이상(대상은 GLES 3.0·WebGL 2). 저장 3D 도 같음(GfxFeature::STORAGE_TEXTURE_3D 거짓)
            detail::setGfxResult(GfxResult::UNSUPPORTED, volume ? GfxReason::STORAGE_TEXTURE_TYPE : GfxReason::FORMAT_STORAGE);
            return {};
        }
        uint32_t maxMips = 1;
        for(uint32_t d = yr::max({ o.width, o.height, volume ? o.depth : 1u }); d > 1; d >>= 1) ++maxMips;
        if(format.internal == 0 || o.width == 0 || o.height == 0 || (!o.data && !o.renderTarget && !o.updatable)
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
        if(o.renderTarget && depthFormat && o.data) {   // 저장과 함께는 위에서 INVALID
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::TEXTURE_TARGET);
            return {};
        }
        if(o.renderTarget && volume) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::TEXTURE_TARGET);
            return {};
        }
        // 스텐실 읽기(spec-38 GB④): GLES 3.0·WebGL2 는 스텐실 면을 텍스처로 읽을 길이 없음(GfxFeature::STENCIL_SAMPLING 거짓)
        if(o.stencilSampledAfter) {
            const bool valid = o.renderTarget && o.format == TextureFormat::D24_UNORM_S8_UINT;
            detail::setGfxResult(valid ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT, valid ? GfxReason::STENCIL_SAMPLING : GfxReason::NONE);
            return {};
        }
        if(o.renderTarget && !supportsFormat(o.format, depthFormat ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, depthFormat ? GfxReason::FORMAT_DEPTH_TARGET : GfxReason::FORMAT_COLOR_TARGET);
            return {};
        }
        // 밉 생성(spec-38 GB②): 2D·큐브·2D 배열, glGenerateMipmap 이 되는 포맷만(색 렌더 가능 + 거를 수 있음)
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
        if(!supportsFormat(o.format, FormatUsage::SAMPLED)) {   // 압축 포맷은 확장에 달림
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }

        auto t = makeUnique<TextureObject>();
        t->width = o.width;
        t->height = o.height;
        t->sampled = true;
        t->target = cube ? GL_TEXTURE_CUBE_MAP : array ? GL_TEXTURE_2D_ARRAY : volume ? GL_TEXTURE_3D : GL_TEXTURE_2D;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->depth = volume ? o.depth : 1;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : array ? o.arrayLayers : 1;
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
        t->engineFormat = o.format;
        t->defaultSampler = o.defaultSampler ? o.defaultSampler : Graphics::createSampler(intSampler);
        if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김

        // 밉 생성(generateMips)이면 원본은 층마다 밉 0 만이고 올린 뒤 glGenerateMipmap 으로 나머지를 채웁니다.
        const uint32_t dataMips = o.generateMips ? 1 : o.mipLevels;
        // BGRA 원본은 R·B 를 바꾼 사본을 올립니다(toGLFormat 주석)
        const uint8_t* src = static_cast<const uint8_t*>(o.data);
        Array<uint8_t> swapped;
        if(src && (o.format == TextureFormat::BGRA8_UNORM || o.format == TextureFormat::BGRA8_SRGB)) {
            size_t total = 0;
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                total += size_t(yr::max(1u, o.width >> mip)) * yr::max(1u, o.height >> mip) * yr::max(1u, (volume ? o.depth : 1u) >> mip) * blockBytes;
            }
            total *= cube ? 6 : array ? o.arrayLayers : 1;
            swapped.assign(src, total);
            for(size_t i = 0; i + 3 < total; i += 4) std::swap(swapped[i], swapped[i + 2]);
            src = swapped.data();
        }
        // 데이터 없는 갱신 가능 텍스처(spec-38 GB③)는 0 으로 시작합니다(ES 의 TexStorage 내용은 정해지지 않음 — 0 을 올림).
        Array<uint8_t> zeros;
        if(!src && o.updatable) {
            size_t total = 0;
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip);
                total += size_t((w + blockW - 1) / blockW) * ((h + blockH - 1) / blockH) * yr::max(1u, (volume ? o.depth : 1u) >> mip) * blockBytes;
            }
            zeros.assign(total * (cube ? 6 : array ? o.arrayLayers : 1), uint8_t(0));
            src = zeros.data();
        }

        // 원본은 면마다 밉 0, 1, … 순서. 행 0 이 GL 의 t = 0 행이 되어, y 를 뒤집어 그린 오프스크린 타깃과 같은 행 순서입니다(위에서부터).
        // 유닛 0 에 묶어 고치고 그 유닛의 기억을 지웁니다(다음 그리기가 다시 묶음)
        while(glGetError() != GL_NO_ERROR) {}
        glGenTextures(1, &t->texture);
        if(ctx->activeUnit != 0) {
            glActiveTexture(GL_TEXTURE0);
            ctx->activeUnit = 0;
        }
        glBindTexture(t->target, t->texture);
        ctx->bound.textures[0] = 0;
        if(array) glTexStorage3D(t->target, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height), GLsizei(o.arrayLayers));
        else if(volume) glTexStorage3D(t->target, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height), GLsizei(o.depth));
        else glTexStorage2D(t->target, GLsizei(o.mipLevels), format.internal, GLsizei(o.width), GLsizei(o.height));
        const uint32_t layers = cube ? 6 : array ? o.arrayLayers : 1;
        if(volume && src) {   // 밉마다 z 조각을 한 번에(압축 없음)
            for(uint32_t mip = 0; mip < o.mipLevels; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip), d = yr::max(1u, o.depth >> mip);
                glTexSubImage3D(t->target, GLint(mip), 0, 0, 0, GLsizei(w), GLsizei(h), GLsizei(d), format.format, format.type, src);
                src += size_t(w) * h * d * blockBytes;
            }
        }
        for(uint32_t layer = 0; layer < layers && !volume && src; ++layer) {   // 데이터 없는 패스 타깃(spec-38 GB①)은 내용이 정해지지 않음
            const GLenum face = cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer : GL_TEXTURE_2D;
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip);
                const size_t bytes = size_t((w + blockW - 1) / blockW) * ((h + blockH - 1) / blockH) * blockBytes;
                // 압축은 크기는 텍셀 그대로, 데이터는 블록 단위(4 보다 작은 밉도 블록 하나). 배열은 층을 z 로.
                if(array) {
                    if(compressed) glCompressedTexSubImage3D(t->target, GLint(mip), 0, 0, GLint(layer), GLsizei(w), GLsizei(h), 1,
                        format.internal, GLsizei(bytes), src);
                    else glTexSubImage3D(t->target, GLint(mip), 0, 0, GLint(layer), GLsizei(w), GLsizei(h), 1, format.format, format.type, src);
                }
                else if(compressed) glCompressedTexSubImage2D(face, GLint(mip), 0, 0, GLsizei(w), GLsizei(h), format.internal, GLsizei(bytes), src);
                else glTexSubImage2D(face, GLint(mip), 0, 0, GLsizei(w), GLsizei(h), format.format, format.type, src);
                src += bytes;
            }
        }
        if(o.generateMips && src && o.mipLevels > 1) glGenerateMipmap(t->target);
        glBindTexture(t->target, 0);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 이름은 t 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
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

    void Texture::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<GLObject*>(get())->dispose();
    }

    Texture Texture::stencil() const { return {}; }   // stencilSampledAfter 텍스처를 만들 수 없음(spec-38 GB④)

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

    // 부분 갱신(spec-38 GB③): glTex(Compressed)SubImage — GL 명령 흐름 순서가 곧 큐 순서라 앞서 낸 그리기는 이전 내용, 뒤의 것은 새 내용을
    // 봅니다(드라이버가 원본을 복사해 둠). 배열·3D 는 층·z 조각을 z 로, 큐브는 면 대상. 행 사이가 빈틈 없지 않거나 BGRA 면(R·B 바꿈 —
    // createTexture 와 같음) 빈틈 없는 사본을 올립니다. 유닛 0 에 묶어 고치고 그 유닛의 기억을 지웁니다(createTexture 와 같음).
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
        const bool volume = t->target == GL_TEXTURE_3D;
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, volume,
                layer, mip, x, y, width, height, rowBytes, &rowSize, &rows)) {
            return false;
        }
        if(!t->noContent.empty() && !volume) t->noContent[size_t(layer) * t->mipLevels + mip] = 0;
        const uint8_t* src = static_cast<const uint8_t*>(data);
        const bool bgra = t->engineFormat == TextureFormat::BGRA8_UNORM || t->engineFormat == TextureFormat::BGRA8_SRGB;
        Array<uint8_t> packed;
        if((rowBytes && rowBytes != rowSize) || bgra) {
            const size_t pitch = rowBytes ? rowBytes : rowSize;
            packed.resize(size_t(rowSize) * rows);
            for(uint32_t r = 0; r < rows; ++r) std::memcpy(packed.data() + size_t(r) * rowSize, src + pitch * r, rowSize);
            if(bgra) for(size_t i = 0; i + 3 < packed.size(); i += 4) std::swap(packed[i], packed[i + 2]);
            src = packed.data();
        }
        const GLFormat format = toGLFormat(t->engineFormat);
        if(ctx->activeUnit != 0) {
            glActiveTexture(GL_TEXTURE0);
            ctx->activeUnit = 0;
        }
        glBindTexture(t->target, t->texture);
        ctx->bound.textures[0] = 0;
        const bool z = t->target == GL_TEXTURE_2D_ARRAY || volume;
        const GLenum face = t->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer : t->target;
        if(isCompressedFormat(t->engineFormat)) {
            const GLsizei bytes = GLsizei(size_t(rowSize) * rows);
            if(z) glCompressedTexSubImage3D(t->target, GLint(mip), GLint(x), GLint(y), GLint(layer), GLsizei(width), GLsizei(height), 1, format.internal, bytes, src);
            else glCompressedTexSubImage2D(face, GLint(mip), GLint(x), GLint(y), GLsizei(width), GLsizei(height), format.internal, bytes, src);
        }
        else if(z) glTexSubImage3D(t->target, GLint(mip), GLint(x), GLint(y), GLint(layer), GLsizei(width), GLsizei(height), 1, format.format, format.type, src);
        else glTexSubImage2D(face, GLint(mip), GLint(x), GLint(y), GLsizei(width), GLsizei(height), format.format, format.type, src);
        glBindTexture(t->target, 0);
        YR_CAPTURE(cap.sent();)
        return true;
    }

    // ES 3.0 의 glGetInternalformativ 는 표본 수만 물을 수 있어, 지원은 사양의 포맷 표(ES 3.0 표 3.13)와 확장으로 정합니다.
    // 색: 8비트 포맷은 샘플링·렌더 타깃 모두 코어, RGBA16F·R32F 는 샘플링은 코어이고 렌더 타깃은 ES 3.2 또는 EXT_color_buffer_(half_)float.
    // 깊이: D24S8·D32F 모두 깊이 타깃·샘플링 코어(선형 필터는 안 됨 — 위 텍스처 주석).
    // 압축: 샘플링만, 확장마다(init 의 compression*).
    // 표본 수 1 밖은 타깃 둘만이고, MSAA 타깃은 다중 표본 렌더버퍼라(ES 3.0·WebGL 2 에 다중 표본 텍스처 없음) 렌더 가능한 포맷의
    // 렌더버퍼 표본 수 목록(GL_SAMPLES)에 그 수가 있어야 합니다(렌더 불가 포맷을 물으면 GL 오류라 표본 1 판을 먼저 봄).
    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx) return false;
        const GLFormat f = toGLFormat(format);
        if(f.internal == 0) return false;
        if(samples != 1) {
            if(samples != 2 && samples != 4 && samples != 8) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(GLint(samples) > ctx->maxSamples || !supportsFormat(format, usage, 1)) return false;
            if(formatBaseType(format) != ShaderBaseType::FLOAT) return false;   // 정수 MSAA 는 없음(spec-04r G10c)
            // WebGL 2 의 getInternalformatParameter 는 GL_NUM_SAMPLE_COUNTS 를 받지 않아(INVALID_ENUM) GL_SAMPLES 목록만 읽습니다.
            // 목록은 큰 것부터이고 남는 칸은 0 그대로입니다.
            GLint counts[16]{};
            glGetInternalformativ(GL_RENDERBUFFER, f.internal, GL_SAMPLES, GLsizei(std::size(counts)), counts);
            bool found = false;
            for(GLint c : counts) found = found || c == GLint(samples);
            return found;
        }
        switch(usage) {
            case FormatUsage::SAMPLED:
                if(format == TextureFormat::BC4_UNORM) return ctx->compressionRgtc;
                if(format == TextureFormat::BC7_UNORM || format == TextureFormat::BC7_SRGB) return ctx->compressionBptc;
                if(format == TextureFormat::EAC_R11_UNORM || format == TextureFormat::ETC2_RGBA8_UNORM
                    || format == TextureFormat::ETC2_RGBA8_SRGB) return ctx->compressionEtc2;
                if(format == TextureFormat::ASTC_4X4_UNORM || format == TextureFormat::ASTC_4X4_SRGB) return ctx->compressionAstc;
                return true;
            case FormatUsage::COLOR_TARGET:
                if(isDepthFormat(format) || isCompressedFormat(format)) return false;

                if(format == TextureFormat::RGBA16_FLOAT || format == TextureFormat::RG16_FLOAT) return ctx->colorBufferHalfFloat;
                if(format == TextureFormat::R32_FLOAT) return ctx->colorBufferFloat;
                return true;
            case FormatUsage::DEPTH_TARGET:
                return isDepthFormat(format);
            case FormatUsage::STORAGE:
            case FormatUsage::STORAGE_READ_WRITE:
                return false;   // 저장 텍스처는 GLES 3.1 이상
            // 밉 생성(spec-38 GB②)은 glGenerateMipmap — ES 3.0 은 색 렌더 가능 + 거를 수 있는 포맷만(R32F 는 거르기가 확장이라 거짓).
            // 압축·정수·깊이는 늘 거짓
            case FormatUsage::GENERATE_MIPS:
                if(isDepthFormat(format) || isCompressedFormat(format) || formatBaseType(format) != ShaderBaseType::FLOAT) return false;
                if(format == TextureFormat::R32_FLOAT) return false;
                if(format == TextureFormat::RGBA16_FLOAT || format == TextureFormat::RG16_FLOAT) return ctx->colorBufferHalfFloat;
                return true;
        }
        YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
        return false;
    }

    // =====================================================================
    // 셰이더 모듈 (spec-04f G4c-1, G2e 를 따라감)
    // =====================================================================
    //
    // 컨테이너의 ESSL 300 을 단계별 셰이더 객체로 컴파일해 둡니다. ESSL 300 에는 binding 한정자가 없어, UBO 지점·텍스처 유닛은 파이프라인을
    // 링크한 뒤 이름(yr_shader_format.h)으로 매깁니다. 정점·조각 단계만 있습니다(ES 3.0·WebGL 2 에 지오메트리·테셀레이션·컴퓨트 없음).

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
            GLuint fetchShader = 0;                  // ESSL_FETCH 판(입력 첨부가 있고 장치가 엮을 수 있을 때 — 엮인 사슬 서브패스의 파이프라인이 씀)

            ShaderModuleObject& operator=(ShaderModuleObject&&) = default;
            bool takeBody(GLObject* o) override {
                auto f = static_cast<ShaderModuleObject*>(o);
                *this = std::move(*f);
                *f = ShaderModuleObject{};
                return true;
            }
            ~ShaderModuleObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(shader) glDeleteShader(shader);
                if(fetchShader) glDeleteShader(fetchShader);
                shader = fetchShader = 0;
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
        if(stage != ShaderStage::VERTEX && stage != ShaderStage::FRAGMENT) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SHADER_STAGE);
            return {};
        }
        // ray query 셰이더(#pragma yr_ray_query)는 이 백엔드에 없습니다(GfxFeature::RAY_QUERY 의 원인과 같음).
        if(blob.rayQuery()) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }
        size_t codeSize = 0;
        const char* code = static_cast<const char*>(blob.code(ShaderTarget::ESSL, &codeSize));
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::ESSL)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): essl");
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
        // 단계 한도: UBO 블록 수(push 포함)와 샘플러 유니폼 수(결합 쌍의 칸 + 원본부터 결합형인 것).
        const uint32_t st = stage == ShaderStage::VERTEX ? 0 : 1;
        uint32_t ubos = m->pushSize ? 1 : 0, units = 0;
        for(const ShaderSetLayout& l : m->sets) {
            ubos += uint32_t(l.count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)]) + l.count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
            units += l.count[static_cast<uint32_t>(ShaderResourceType::COMBINED_SAMPLER)];
        }
        for(const ShaderCombinedPair& p : m->pairs) units += p.arraySize;
        if(ubos > uint32_t(ctx->maxStageUbos[st]) || units > uint32_t(ctx->maxStageUnits[st])) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }

        m->shader = glCreateShader(stage == ShaderStage::VERTEX ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        const GLint length = GLint(codeSize);
        glShaderSource(m->shader, 1, &code, &length);
        glCompileShader(m->shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(m->shader, GL_COMPILE_STATUS, &ok);
        if(ok != GL_TRUE) {   // 도구가 glslang 으로 검사했으므로 드라이버 차이·버그입니다
            GLint logLength = 0;
            glGetShaderiv(m->shader, GL_INFO_LOG_LENGTH, &logLength);
            String log(size_t(yr::max(logLength, 1)), '\0');
            glGetShaderInfoLog(m->shader, GLsizei(log.size()), nullptr, &log[0]);
            LOGWITH("GLES shader compile failed:", log.cStr());
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(GL_INVALID_OPERATION));
            return {};
        }
        m->stage = stage;
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();
        // 입력 첨부의 fetch 판: 엮을 수 있는 장치에서만 컴파일(깊이 입력이면 ARM 깊이 fetch 도). 없거나 실패하면 엮인 사슬의 파이프라인이 거절
        if(m->inputAttachmentMask && chainFetchCapable() && (!(m->inputAttachmentMask & SHADER_INPUT_DEPTH_BIT) || ctx->fetchDepth)) {
            size_t fetchSize = 0;
            const char* fetchCode = static_cast<const char*>(blob.code(ShaderTarget::ESSL_FETCH, &fetchSize));
            if(fetchCode) {
                m->fetchShader = glCreateShader(GL_FRAGMENT_SHADER);
                const GLint fetchLength = GLint(fetchSize);
                glShaderSource(m->fetchShader, 1, &fetchCode, &fetchLength);
                glCompileShader(m->fetchShader);
                GLint fetchOk = GL_FALSE;
                glGetShaderiv(m->fetchShader, GL_COMPILE_STATUS, &fetchOk);
                if(fetchOk != GL_TRUE) {
                    GLint logLength = 0;
                    glGetShaderiv(m->fetchShader, GL_INFO_LOG_LENGTH, &logLength);
                    String log(size_t(yr::max(logLength, 1)), '\0');
                    glGetShaderInfoLog(m->fetchShader, GLsizei(log.size()), nullptr, &log[0]);
                    LOGWITH("GLES framebuffer fetch shader compile failed (merged chain pipelines will refuse it):", log.cStr());
                    glDeleteShader(m->fetchShader);
                    m->fetchShader = 0;
                }
            }
        }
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
    // 그래픽스 파이프라인 (spec-04f G4c-1, G2f 를 따라감)
    // =====================================================================
    //
    // 파이프라인 = 링크한 프로그램 + VAO + 고정 상태 값입니다(GL 4.6 과 같음). 묶을 때 컨텍스트가 기억하는 지금 값과 다른 고정 상태만 넣습니다.
    // ES 3.0 에는 정점 형식과 버퍼를 나눠 두는 길(glVertexAttribFormat)이 없어, VAO 는 켠 속성·나눔만 들고 속성 포인터는 그리기 때 버퍼가
    // 바뀌면 다시 넣습니다(인스턴스 흐름은 firstInstance 도 — 그리기 함수에 base instance 가 없어 포인터를 firstInstance × 간격만큼 밀어 맞춤).
    // 링크 뒤 이 프로그램이 실제로 쓰는 UBO 블록·결합 샘플러에만 지점·유닛을 차례로 매깁니다(push 는 지점 0 고정, 사용자 2026-10-24).

    namespace {
        /// UBO 지점 하나에 묶을 것.
        struct UboBinding {
            uint8_t point;
            uint8_t set;
            bool dynamic;
            uint16_t index;   // 세트의 그 종류 UBO 목록 안 칸
        };

        /// 텍스처 유닛 하나에 묶을 것. 샘플러가 없는 짝(texelFetch 등)은 텍스처의 기본 샘플러를 묶습니다(샘플링 상태를 보지 않음).
        struct UnitBinding {
            uint8_t unit;
            uint8_t textureSet;
            uint16_t textureIndex;   // 세트의 텍스처 칸
            uint8_t samplerSet;      // SHADER_NO_REGISTER 면 샘플러 없는 짝
            bool input = false;      // 입력 첨부(사슬 폴백의 텍스처 판): textureIndex 는 세트의 입력 첨부 칸
            uint16_t samplerIndex = 0;   // 세트의 샘플러 칸(샘플러 변수가 여럿이면 그 변수의 원소, ESSL 블롭에는 샘플러 배열이 없음)
        };

        struct PipelineObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            GLuint program = 0;
            GLuint vao = 0;
            GLenum topology = GL_TRIANGLES;
            FixedState state;
            bool independentBlend = false;           // 타깃마다 다른 블렌드(확장 함수로 넣음)
            TargetLayout targets;                    // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)
            Array<VertexAttribute> attributes[2];      // 0 정점, 1 인스턴스(그리기 때 포인터를 넣음)
            uint32_t pushSize = 0;                   // 단계 중 큰 쪽
            bool declared[SHADER_SET_COUNT]{};       // 어느 단계든 선언한 세트(빈 레이아웃이 아닌 것)
            ShaderSetLayout sets[SHADER_SET_COUNT]{};   // 단계를 합친 레이아웃(세트와 대조)
            Array<UboBinding> ubos;
            Array<UnitBinding> units;
            // ---- VAO·속성 포인터에 지금 들어 있는 버퍼(serial). 같으면 다시 넣지 않음 ----
            uint64_t boundVertex = 0, boundInstance = 0, boundIndex = 0;
            uint32_t boundFirstInstance = 0;

            PipelineObject& operator=(PipelineObject&&) = default;
            bool takeBody(GLObject* o) override {
                auto f = static_cast<PipelineObject*>(o);
                *this = std::move(*f);
                *f = PipelineObject{};
                return true;
            }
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

        // ---- 셰이더: 정점 필수, 프래그먼트는 생략 가능(깊이만 그리기 — ES 는 조각 셰이더가 있어야 링크하므로 빈 것을 붙임) ----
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
        if(tl.samples != 1 && chain) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE);
            return {};
        }
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1(사슬 서브패스는 빈칸 포함 — 빈칸은 그리기 버퍼 GL_NONE)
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

        // ---- 정점 입력: 흐름 0 = 정점, 흐름 1 = 인스턴스(나눔 1). ES 는 8·16비트 3성분·정규화 32비트 정수도 됨 ----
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
                if(a.location >= uint32_t(ctx->maxVertexAttribs)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                    return {};
                }
                // WebGL: 오프셋·간격이 성분 크기의 배수여야 함
                if(ctx->caps.webglRules && (a.offset % COMPONENT_BYTES[type] || stride % COMPONENT_BYTES[type])) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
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

        // ---- 고정 상태: 열거형 → GL 값 표(칸 수는 열거형의 마지막 값으로 맞춤). SRC1 인자는 표에서 0(아래에서 거름) ----
        constexpr GLenum TOPOLOGIES[] = { GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP };
        constexpr GLenum CULL_FACES[] = { GL_BACK, GL_BACK, GL_FRONT, GL_FRONT_AND_BACK };   // NONE 은 컬링을 끄고 면은 자리만
        constexpr GLenum COMPARE_OPS[] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
        constexpr GLenum STENCIL_OPS[] = { GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP };
        constexpr GLenum BLEND_OPS[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX };
        constexpr GLenum BLEND_FACTORS[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
            GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR,
            GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_SRC_ALPHA_SATURATE, 0, 0, 0, 0 };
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

        auto p = makeUnique<PipelineObject>();
        FixedState& fs = p->state;
        // 감김은 설정 그대로 두고, y 를 뒤집어 그리는 오프스크린 패스에서 bindPipeline 이 반대로 넣습니다(위 디바이스 주석)
        fs.cull = o.cullMode != Culling::NONE;
        fs.cullFace = CULL_FACES[static_cast<size_t>(o.cullMode)];
        fs.frontFace = o.frontFace == FrontFace::CLOCKWISE ? GL_CW : GL_CCW;
        // 깊이 타깃이 없는 배치에서는 GL 이 깊이·스텐실 시험을 하지 않습니다(상태는 그대로 둠). 깊이 시험을 끄면 쓰기도 하지 않음(Vulkan 과 같음)
        fs.depthTest = ds.depthTest;
        fs.depthWrite = ds.depthWrite;
        fs.depthFunc = COMPARE_OPS[static_cast<size_t>(ds.comparison)];
        fs.biasConstant = ds.depthBiasConstant;
        fs.biasSlope = ds.depthBiasSlope;
        fs.biasClamp = ds.depthBiasClamp;
        fs.stencilTest = ds.stencilTest;
        const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
        for(int i = 0; i < 2; ++i) {
            fs.stencil[i].func = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
            fs.stencil[i].reference = GLint(works[i]->reference);
            fs.stencil[i].compareMask = works[i]->compareMask;
            fs.stencil[i].writeMask = works[i]->writeMask;
            fs.stencil[i].fail = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
            fs.stencil[i].depthFail = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
            fs.stencil[i].pass = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
        }
        // ES 는 앞·뒷면 기준값·마스크를 따로 두지만 WebGL 은 그리기 때 같기를 요구합니다(D3D11 과 같은 원인)
        if(ctx->caps.webglRules && fs.stencilTest && (fs.stencil[0].reference != fs.stencil[1].reference
            || fs.stencil[0].compareMask != fs.stencil[1].compareMask || fs.stencil[0].writeMask != fs.stencil[1].writeMask)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_FACES_DIFFER);
            return {};
        }
        // 블렌드: 덮어쓰기면 끔. 타깃마다 다르면 확장 함수가 있어야 하고, SRC1 인자(이중 소스)는 ES 3.0·WebGL 2 코어에 없음
        bool dualSource = false;
        uint32_t firstColor = UINT32_MAX;   // 사슬 서브패스의 빈칸(그리기 버퍼 GL_NONE)은 블렌드 상태를 보지 않으므로 건너뜀
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) continue;
            if(firstColor == UINT32_MAX) firstColor = i;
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
            if(i > firstColor && (b != o.alphaBlend[firstColor] || o.colorWriteMask[i] != o.colorWriteMask[firstColor])) p->independentBlend = true;
            FixedState::Blend& fb = fs.blend[i];
            fb.enable = b != AlphaBlend::overwrite();
            fb.srcColor = BLEND_FACTORS[static_cast<size_t>(b.srcColorFactor)];
            fb.dstColor = BLEND_FACTORS[static_cast<size_t>(b.dstColorFactor)];
            fb.srcAlpha = BLEND_FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            fb.dstAlpha = BLEND_FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            fb.colorOp = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            fb.alphaOp = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            fb.writeMask = o.colorWriteMask[i];
            // WebGL: 색 인자의 원본·대상에 CONSTANT_COLOR 계열과 CONSTANT_ALPHA 계열을 함께 쓰지 못함
            const bool constantColor = fb.srcColor == GL_CONSTANT_COLOR || fb.srcColor == GL_ONE_MINUS_CONSTANT_COLOR
                || fb.dstColor == GL_CONSTANT_COLOR || fb.dstColor == GL_ONE_MINUS_CONSTANT_COLOR;
            const bool constantAlpha = fb.srcColor == GL_CONSTANT_ALPHA || fb.srcColor == GL_ONE_MINUS_CONSTANT_ALPHA
                || fb.dstColor == GL_CONSTANT_ALPHA || fb.dstColor == GL_ONE_MINUS_CONSTANT_ALPHA;
            if(ctx->caps.webglRules && fb.enable && constantColor && constantAlpha) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CONSTANT_ALPHA_COLOR_FACTOR);
                return {};
            }
        }
        if(dualSource) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
        }
        if(p->independentBlend && !ctx->caps.enablei) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::INDEPENDENT_BLEND);
            return {};
        }
        if(!p->independentBlend) {   // 전역 함수가 모든 타깃에 넣는 값과 같게(색 칸이 없으면 기본값 그대로)
            const uint32_t from = firstColor == UINT32_MAX ? 0 : firstColor;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) if(i != from) fs.blend[i] = fs.blend[from];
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
                    || p->sets[s].textureSplits != l.textureSplits || p->sets[s].samplerSplits != l.samplerSplits
                    || p->sets[s].sampleType != l.sampleType) {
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

        // ---- 엮인 사슬 서브패스(사슬 절): FBO 하나에 사슬 첨부가 다 붙어 있으므로, 입력만 하는 칸은 블렌드·쓰기를 끄고(타깃별 상태 —
        // 셰이더의 inout 이 읽은 값을 다시 내보내므로), 깊이를 붙이지 않는 서브패스(입력·없음)는 깊이·스텐실 시험을 끕니다. 조각 셰이더는 fetch 판 ----
        const bool fetchChain = chain && chainMerges(*chain);
        if(fetchChain) {
            const detail::ChainLayout::Subpass& sp = chain->subpasses[tl.subpass];
            const uint32_t inputOnly = sp.inputMask & ~sp.colorMask & ((1u << TargetLayout::MAX_COLOR_TARGETS) - 1u);
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                if(!((inputOnly >> a) & 1u)) continue;
                fs.blend[a].enable = false;
                fs.blend[a].writeMask = 0;
                p->independentBlend = true;
            }
            if(sp.depth != SubpassDepth::READ_WRITE && sp.depth != SubpassDepth::READ_ONLY) {
                fs.depthTest = false;
                fs.depthWrite = false;
                fs.stencilTest = false;
            }
            if(fsm && fsm->inputAttachmentMask && !fsm->fetchShader) {
                LOGWITH("Pipeline for a merged render pass chain subpass needs the framebuffer fetch variant of its fragment shader (ESSL_FETCH), "
                        "which the blob does not have or the driver did not compile");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB);
                return {};
            }
        }

        // ---- 생성: 프로그램 링크(셰이더 객체는 링크 뒤 뗌) ----
        while(glGetError() != GL_NO_ERROR) {}
        const GLuint fragment = fsm ? (fetchChain && fsm->inputAttachmentMask ? fsm->fetchShader : fsm->shader) : ctx->emptyFragment;
        p->program = glCreateProgram();
        glAttachShader(p->program, vsm->shader);
        glAttachShader(p->program, fragment);
        glLinkProgram(p->program);
        glDetachShader(p->program, vsm->shader);
        glDetachShader(p->program, fragment);
        GLint linked = GL_FALSE;
        glGetProgramiv(p->program, GL_LINK_STATUS, &linked);
        if(linked != GL_TRUE) {
            GLint logLength = 0;
            glGetProgramiv(p->program, GL_INFO_LOG_LENGTH, &logLength);
            String log(size_t(yr::max(logLength, 1)), '\0');
            glGetProgramInfoLog(p->program, GLsizei(log.size()), nullptr, &log[0]);
            LOGWITH("GLES program link failed:", log.cStr());
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(GL_INVALID_OPERATION));
            return {};
        }

        // ---- 바인딩: 쓰는 UBO 블록에 지점 1 부터, 쓰는 결합 샘플러에 유닛 0 부터 차례로(이름 규칙은 yr_shader_format.h) ----
        // UBO 는 세트마다 타입당 바인딩 하나(타이트 팩)이고 개수는 블록 배열 크기입니다. 정적 UBO 가 바인딩 0, 동적은 그 다음.
        const GLuint pushIndex = glGetUniformBlockIndex(p->program, "yr_push");
        if(pushIndex != GL_INVALID_INDEX) glUniformBlockBinding(p->program, pushIndex, SHADER_GL_PUSH_BINDING);
        uint32_t nextPoint = SHADER_GL_PUSH_BINDING + 1;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            if(!p->declared[s]) continue;
            const uint32_t statics = p->sets[s].count[static_cast<uint32_t>(ShaderResourceType::STATIC_UBO)];
            const uint32_t dynamics = p->sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
            for(uint32_t kind = 0; kind < 2; ++kind) {
                const uint32_t n = kind == 0 ? statics : dynamics;
                const uint32_t binding = kind == 0 ? 0 : (statics ? 1 : 0);
                for(uint32_t k = 0; k < n; ++k) {
                    String name = "yr_s" + String::number(s) + "_b" + String::number(binding);
                    if(n > 1) name += "[" + String::number(k) + "]";
                    const GLuint index = glGetUniformBlockIndex(p->program, name.cStr());
                    if(index == GL_INVALID_INDEX) continue;   // 두 단계 모두 쓰지 않아 링크가 지움
                    if(nextPoint >= uint32_t(ctx->maxUboBindings)) {
                        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
                        return {};
                    }
                    glUniformBlockBinding(p->program, index, nextPoint);
                    p->ubos.pushBack(UboBinding{ uint8_t(nextPoint), uint8_t(s), kind == 1, uint16_t(k) });
                    ++nextPoint;
                }
            }
        }
        // 결합 샘플러: 이름이 쌍의 내용이라 두 단계의 같은 쌍은 한 유니폼입니다(유닛 하나). 샘플러 유니폼 값은 프로그램을 쓰는 중에만 넣을 수 있음
        if(ctx->program != p->program) glUseProgram(p->program);
        uint32_t nextUnit = 0;
        Array<String> assigned;   // 앞 단계에서 이미 유닛을 매긴 쌍의 이름
        for(const ShaderModuleObject* m : modules) {
            if(!m) continue;
            for(const ShaderCombinedPair& pair : m->pairs) {
                // 입력 첨부(텍스처 판)의 짝: 바인딩이 타이트 팩에서 입력 첨부 자리(앞의 비지 않은 타입 수)
                const ShaderSetLayout& ts = m->sets[pair.textureSet];
                uint32_t inputBinding = 0;
                for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT); ++t) inputBinding += ts.count[t] ? 1u : 0u;
                const bool input = ts.count[static_cast<uint32_t>(ShaderResourceType::INPUT_ATTACHMENT)] && pair.textureBinding == inputBinding;
                String name = "yr_cs_t" + String::number(pair.textureSet) + "_" + String::number(pair.textureBinding);
                name += pair.samplerSet == SHADER_NO_REGISTER ? String("_n")
                    : "_s" + String::number(pair.samplerSet) + "_" + String::number(pair.samplerBinding);
                if(yr::find(assigned.begin(), assigned.end(), name) != assigned.end()) continue;
                assigned.pushBack(name.clone());
                const GLint location = glGetUniformLocation(p->program, name.cStr());
                if(location < 0) continue;   // 링크가 지운 것
                if(nextUnit + pair.arraySize > uint32_t(ctx->maxUnits)) {
                    glUseProgram(ctx->program);
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
                    return {};
                }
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
                Array<GLint> values(pair.arraySize);
                for(uint32_t k = 0; k < pair.arraySize; ++k) {
                    values[k] = GLint(nextUnit + k);
                    p->units.pushBack(UnitBinding{ uint8_t(nextUnit + k), pair.textureSet, uint16_t(first + k), pair.samplerSet, input,
                        uint16_t(samplerFirst) });
                }
                glUniform1iv(location, GLsizei(pair.arraySize), values.data());
                nextUnit += pair.arraySize;
            }
        }
        if(ctx->program != p->program) glUseProgram(ctx->program);

        // ---- VAO: 켠 속성과 인스턴스 나눔(포인터는 그리기 때) ----
        glGenVertexArrays(1, &p->vao);
        glBindVertexArray(p->vao);
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = streamAttrs[stream];
            for(uint32_t i = 0; i < streamCounts[stream]; ++i) {
                glEnableVertexAttribArray(list[i].location);
                if(stream == 1) glVertexAttribDivisor(list[i].location, 1);
                p->attributes[stream].pushBack(list[i]);
            }
        }
        glBindVertexArray(ctx->vao);
        const GLenum err = glGetError();
        if(err != GL_NO_ERROR) {   // 만든 것은 p 의 소멸자가 지움
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        p->topology = TOPOLOGIES[static_cast<size_t>(o.topology)];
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
        static_cast<GLObject*>(get())->dispose();
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04f G4c-1, G2g 를 따라감)
    // =====================================================================
    //
    // GL 계열에는 세트가 없습니다. 세트 = 타입별 리소스 목록이고, 묶는 자리는 파이프라인이 링크 때 매긴 지점·유닛입니다(RenderPass::draw).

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
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            RenderPass passes[MAX_SUB];
            UniquePtr<ChainPassGraph> nodes[MAX_SUB];
            uint32_t next = 0;   // 다음에 돌 서브패스 번호(0 이면 열려 있지 않음)
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 내용을 담는 마지막 서브패스의 캡처 노드(닫을 때 남은 첨부를 여기에 적음)
            uint32_t captureEpoch = 0;     // 그 노드가 속한 캡처(gpuCaptureEpoch)
#endif
            bool merged = false; // framebuffer fetch 로 엮음(chainMerges): 첨부 전부를 붙인 FBO 하나(fbo)를 서브패스 패스들이 같이 씀
            GLuint fbo = 0;

            /// 서브패스 k 를 기록 콜백 r 로 돕니다(r 이 nullptr 이면 지우기·저장만).
            void runSubpass(uint32_t k, PassRecorder* r);
            /// 남은 서브패스를 빈 채로 돌려 닫습니다. 열려 있지 않으면 아무것도 안 함.
            void close();
            ChainObject& operator=(ChainObject&&) = default;
            bool takeBody(GLObject* o) override;   // 사슬 절
            ~ChainObject() override { releaseGpu(); }
            void releaseGpu() override {   // 그 밖에 쥔 것은 각 리소스의 핸들(각자 놓임)
                if(fbo) {
                    if(ctx && ctx->drawFbo == fbo) ctx->drawFbo = 0;
                    glDeleteFramebuffers(1, &fbo);
                }
                fbo = 0;
            }
        };

        /// 불변 세트. 묶은 리소스의 참조를 쥡니다.
        struct SetObject : GLObject {
            ShaderSetLayout layout{};                         // 타입별 개수·읽기 전용 표시(파이프라인과 대조)
            Array<UniformBuffer> uniformBuffers;        // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers; // DYNAMIC_UBO 자리
            Array<Texture> textures;                    // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                    // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<Texture> inputAttachments;            // INPUT_ATTACHMENT 자리(사슬 첨부 — 폴백은 같은 픽셀 텍스처 읽기)

            void releaseGpu() override {}   // 쥔 것은 각 리소스의 핸들(각자 놓임)
        };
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
        // 채울 배열이 아직 없는 타입(결합 샘플러 — 준고급, 저장 버퍼·저장 텍스처 — ES 3.0·WebGL 2 에 없음, 가속 구조 — Vulkan·D3D12 만)
        if(count(ShaderResourceType::COMBINED_SAMPLER)
            || count(ShaderResourceType::STATIC_STORAGE) || count(ShaderResourceType::DYNAMIC_STORAGE)
            || count(ShaderResourceType::STORAGE_TEXTURE) || count(ShaderResourceType::ACCELERATION_STRUCTURE)
            || count(ShaderResourceType::TEXTURE_TABLE)) {   // 자원 표는 Vulkan·D3D12 만(spec-34 IBc)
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

        auto s = makeUnique<SetObject>();
        s->layout = desc;
        // ---- 리소스: 비어 있지 않고 지금 디바이스의 것. 정적 자리는 dynamic = false, 동적 자리는 dynamic = true 버퍼 ----
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const UniformBuffer* const* list = dynamicSlot ? o.dynamicUniformBuffers : o.uniformBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicUniformBufferCount : o.uniformBufferCount;
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent() || b->elementSize == 0) {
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
            if(static_cast<uint8_t>(formatBaseType(t->engineFormat)) != desc.sampleType) {   // 샘플 타입(spec-04r G10c)
                LOGWITH("Shader resource set mismatch: texture slot", i, "has format", static_cast<uint32_t>(t->engineFormat),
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

    // 준고급 기능은 인터페이스가 생길 때 채웁니다(다른 백엔드와 같음).
    bool Graphics::isDeviceReady() { return ctx != nullptr && !detail::deviceLostPending(); }

    const GfxLimits& Graphics::limits() {
        static const GfxLimits NONE{};
        if(!ctx) return NONE;
        return ctx->gfxLimits;
    }

    bool Graphics::supports(GfxFeature feature) {
        // SUBPASS: 사슬을 framebuffer fetch 로 엮을 수 있음(깊이 입력 사슬은 ARM 깊이 fetch 도 있어야 엮임 — RenderPassChain::merged 가 사슬마다)
        // DEPTH_RESOLVE_MODES·COLOR_RESOLVE_SAMPLE_ZERO: 다중 표본 텍스처가 없어 resolve 는 blit 뿐(깊이는 구현이 고른 표본 하나) — 거짓
        return feature == GfxFeature::SUBPASS && chainFetchCapable();
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04f G4c-2, G3 를 따라감)
    // =====================================================================
    //
    // 즉시형이라 기록해 두지 않고 원시 함수가 그대로 GL 호출입니다. 명령 버퍼·제출·노드 사이 동기화는 없습니다(GL 4.6 과 같음).
    //   열기: FBO 를 묶고 뷰포트·가위를 타깃 전체로, DONT_CARE 타깃은 glInvalidateFramebuffer, CLEAR 는 glClearBuffer*(지우기는 깊이·스텐실
    //         쓰기 마스크와 가위를 따르므로 마스크를 열어 둠). LOAD 는 할 일 없음.
    //   닫기: StoreOp::DISCARD 인 타깃은 glInvalidateFramebuffer(타일 GPU 에서 이득). STORE 는 할 일 없음.
    // 같은 패스 안에서 자기 타깃을 읽는 세트는 정의되지 않은 동작(피드백 루프)이라 그리기 때 알리고 건너뜁니다.

    namespace {
        /// 패스. 타깃 이미지를 텍스처 객체로 만들어 Texture 핸들로 쥐고(sampledAfter 면 colorTarget 이 그대로 돌려줌) FBO 에 붙입니다.
        /// 화면 패스(PresentGraph)는 같은 객체에 fbo 0(기본 프레임버퍼)이고 타깃 텍스처가 없습니다.
        struct RenderPassObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            /// 그리는 FBO. 표본 수 > 1(spec-04q G9a·G9b)이면 다중 표본 렌더버퍼(msaaColors·msaaDepth — keepSamples 가 없으면 닫을 때 버림)가 붙고,
            /// colors·depth 는 resolveFbo 에 붙은 단일 표본 결과입니다(패스 끝 glBlitFramebuffer 로 resolve — 색은 평균, 깊이는 구현이 고른 표본
            /// 하나라 DepthResolve::SAMPLE_ZERO 만 받음). 깊이 결과는 store STORE·sampledAfter·copySource 일 때만 있습니다.
            /// MSAA 화면 패스는 fbo 가 0 이 아니고(본체·깊이 렌더버퍼) resolveFbo 가 0(기본 프레임버퍼)입니다.
            /// 타깃 공유(shareFrom)면 빌린 텍스처·렌더버퍼의 참조를 쥐고 이 패스의 FBO 에 붙입니다.
            GLuint fbo = 0;
            GLuint resolveFbo = 0;
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            /// 화면 패스(기본 프레임버퍼, Z_MINUS1). 거짓이면 y 를 뒤집어 그리는 오프스크린 패스(Z_MINUS1_Y_FLIPPED)
            bool screen = false;
            /// 사슬 서브패스의 패스(사슬 절): 칸 = 첨부 번호이고 FBO 에는 그 서브패스가 쓰는 것만 붙음(chainWrites·chainDepth).
            /// 사슬의 내부 노드만 돌립니다(chainRun).
            const ChainObject* chain = nullptr;
            uint32_t chainWrites = 0;
            bool chainDepth = false;
            bool chainRun = false;
            /// 엮인 사슬(사슬 절): FBO 는 사슬 것(지우지 않음)이고, 열 때 이 서브패스의 그리기 버퍼(쓰기·입력 칸)를 넣습니다.
            bool chainSharedFbo = false;
            GLenum chainDrawBuffers[TargetLayout::MAX_COLOR_TARGETS]{};
            GLsizei chainDrawCount = 0;
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_INDICES = 32;   // 세트 하나의 동적 UBO 수 상한(Vulkan 과 같음)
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
#if YR_GPU_PROFILE
            detail::GpuProfileScopes profile;   // GPU 측정 구간(spec-29 GT ②b) — 노드가 기록 전에 start
#endif
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 기록의 목록 자리. 안 잡으면 nullptr — 노드가 기록 전에 넣고 끝에 비움
#endif

            /// 노드가 패스를 연 뒤 record 를 부르기 전에. 기록 상태를 비웁니다.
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
                for(WantedSet& w : wanted) w = WantedSet{};
                for(const SetObject*& c : checked) c = nullptr;
                YR_CAPTURE(captureNode = nullptr;)
            }

            RenderPassObject& operator=(RenderPassObject&&) = default;
            bool takeBody(GLObject* o) override {
                auto f = static_cast<RenderPassObject*>(o);
                *this = std::move(*f);
                *f = RenderPassObject{};
                return true;
            }
            ~RenderPassObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(fbo && !chainSharedFbo) {
                    if(ctx && ctx->drawFbo == fbo) ctx->drawFbo = 0;   // 지운 FBO 는 묶임이 풀림
                    glDeleteFramebuffers(1, &fbo);
                }
                if(resolveFbo) {
                    if(ctx && ctx->drawFbo == resolveFbo) ctx->drawFbo = 0;
                    glDeleteFramebuffers(1, &resolveFbo);
                }
                fbo = resolveFbo = 0;   // 본체 렌더버퍼는 핸들이 놓음
            }
        };

        /// 되살리는 중인 패스·사슬(reviveResourceSets 가 넣음). 생성 함수가 타깃을 새로 만들지 않고 이것의(이미 살아난) 텍스처를 씁니다.
        const RenderPassObject* revivingPass = nullptr;
        const ChainObject* revivingChain = nullptr;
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
            ++colorCount;
        }
        const RenderPassCreationOptions::DepthTarget& dt = o.depth;
        const bool hasDepth = dt.format != TextureFormat::NONE;
        if(hasDepth && (!isDepthFormat(dt.format) || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
            || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(colorCount == 0 && !hasDepth) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 스텐실 읽기(spec-38 GB④): D24S8 이 아니면 INVALID_ARGUMENT, 맞으면 기능이 없어 UNSUPPORTED
        if(dt.stencilSampledAfter) {
            const bool valid = dt.format == TextureFormat::D24_UNORM_S8_UINT;
            detail::setGfxResult(valid ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT, valid ? GfxReason::STENCIL_SAMPLING : GfxReason::NONE);
            return {};
        }
        // ---- 표본 수(spec-04q G9a): 1·2·4·8. 포맷마다 그 표본 수의 타깃이 되는가 ----
        const uint32_t samples = o.sampleCount;
        if(samples != 1 && samples != 2 && samples != 4 && samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const bool msaa = samples > 1;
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
        constexpr uint32_t DEPTH_T = TargetLayout::MAX_COLOR_TARGETS;   // 타깃 칸: 색 번호, 깊이는 이것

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
                || layer >= ti->layers || mip >= ti->mipLevels || exclusive || msaa) {
                LOGWITH("Texture target", t, "does not match: a current renderTarget texture of the slot's format, layer and mip in range, one sample,"
                    " no copySource, keepSamples or shareFrom");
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

        // ---- 타깃 공유(spec-04q G9b): 원본 패스의 그리는 면(표본 1 이면 텍스처, MSAA 면 keepSamples 로 만든 본체 렌더버퍼)을 빌림 ----
        Texture borrowed[TargetLayout::MAX_COLOR_TARGETS + 1];
        const RenderPassObject* const revived = revivingPass;
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            if(revived) {   // 되살리는 패스(spec-62): 그리는 면이 이미 제자리에서 살아났음(빌린 것도 그 안에 있음)
                borrowed[t] = msaa ? (isDepth ? revived->msaaDepth : revived->msaaColors[t]) : (isDepth ? revived->depth : revived->colors[t]);
                continue;
            }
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
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            borrowed[t] = *image;
        }

        // ---- MSAA 의 LOAD·resolve(spec-04q G9b): LOAD 는 본체가 남아 있을 때만(자기 본체 keepSamples, 빌린 본체는 위에서 봄).
        //      resolve 는 blit 뿐: 색 SAMPLE_ZERO 는 못 하고, 깊이 결과는 구현이 고른 표본 하나라 SAMPLE_ZERO 만(엔진이 모드를 내리지 않음) ----
        const bool depthResult = msaa && hasDepth && (dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource);
        if(msaa) {
            bool misuse = hasDepth && dt.load == LoadOp::LOAD && !dt.keepSamples && !borrowed[DEPTH_T];
            for(uint32_t i = 0; i < colorCount; ++i) misuse = misuse || (o.color[i].load == LoadOp::LOAD && !o.color[i].keepSamples && !borrowed[i]);
            if(misuse) {
                LOGWITH("A multisampled target takes LOAD only when its body is kept (keepSamples, or shareFrom of a kept body)");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE_TARGET);
                return {};
            }
            bool mode = depthResult && dt.resolve != DepthResolve::SAMPLE_ZERO;
            for(uint32_t i = 0; i < colorCount; ++i) mode = mode || o.color[i].resolve == ColorResolve::SAMPLE_ZERO;
            if(mode) {
                LOGWITH("GLES/WebGL resolve by blit only: color SAMPLE_ZERO and depth NEAREST/FARTHEST are unsupported (use DepthResolve::SAMPLE_ZERO)");
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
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

        // ---- 타깃: 표본 1 이면 텍스처(밉 1)를 그리는 FBO 에, MSAA 면 다중 표본 렌더버퍼(본체)를 그리는 FBO 에·결과 텍스처를 resolveFbo 에 붙임.
        //      빌린 것은 참조만 늘림. 깊이 텍스처는 샘플링하면 깊이 값을 돌려줌(비교 없는 샘플러 — NEAREST 로). copySource 는 할 일이 없습니다
        //      (G5 의 읽기 때 씀). 묶은 FBO·유닛 0 은 아래에서 되돌리거나 기억을 지웁니다(결과 FBO 를 먼저 짓고 그리는 FBO).
        while(glGetError() != GL_NO_ERROR) {}
        glGenFramebuffers(1, &p->fbo);
        if(msaa) glGenFramebuffers(1, &p->resolveFbo);
        if(ctx->activeUnit != 0) {
            glActiveTexture(GL_TEXTURE0);
            ctx->activeUnit = 0;
        }
        ctx->bound.textures[0] = 0;
        GLenum drawBuffers[TargetLayout::MAX_COLOR_TARGETS]{};
        for(uint32_t i = 0; i < colorCount; ++i) drawBuffers[i] = GL_COLOR_ATTACHMENT0 + i;
        GLenum resolveStatus = GL_FRAMEBUFFER_COMPLETE;
        for(uint32_t role = msaa ? 1u : 0u; ; role = 0) {   // 1 = MSAA 결과(resolveFbo, 먼저), 0 = 그리는 면(fbo)
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, role == 1 ? p->resolveFbo : p->fbo);
            for(uint32_t t = 0; t <= DEPTH_T; ++t) {
                const bool isDepth = t == DEPTH_T;
                if(isDepth ? !hasDepth || (role == 1 && !depthResult) : t >= colorCount) continue;
                const TextureFormat format = isDepth ? dt.format : o.color[t].format;
                const GLenum attachment = !isDepth ? GL_COLOR_ATTACHMENT0 + t : hasStencil(format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
                const bool body = msaa && role == 0;
                Texture& slot = isDepth ? (body ? p->msaaDepth : p->depth) : (body ? p->msaaColors[t] : p->colors[t]);
                if(texTarget[t]) {   // 텍스처 타깃(spec-38 GB①, 표본 1 이라 role 0 만): 사용자 텍스처의 (layer, mip) 하나(큐브는 면 대상, 배열은 층)
                    slot = isDepth ? dt.texture : o.color[t].texture;
                    auto ti = static_cast<const TextureObject*>(slot.get());
                    const GLint mip = GLint(isDepth ? dt.mip : o.color[t].mip);
                    const uint32_t layer = isDepth ? dt.layer : o.color[t].layer;
                    if(ti->target == GL_TEXTURE_2D_ARRAY) glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, attachment, ti->texture, mip, GLint(layer));
                    else glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment,
                        ti->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer : GL_TEXTURE_2D, ti->texture, mip);
                    continue;
                }
                if(role == 0 && borrowed[t]) slot = borrowed[t];
                else if(revived) slot = isDepth ? revived->depth : revived->colors[t];   // MSAA 의 결과
                else {
                    const bool sampled = !body && (isDepth ? dt.sampledAfter : o.color[t].sampledAfter);
                    auto tex = makeUnique<TextureObject>();
                    tex->width = o.width;
                    tex->height = o.height;
                    tex->sampled = sampled;
                    tex->engineFormat = format;
                    tex->keptSamples = body && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                    if(sampled) {   // 정수 타깃은 가장 가까운 점(spec-04r G10c — 거르는 샘플러면 GL 정수 텍스처가 불완전)
                        tex->defaultSampler = Graphics::createSampler(formatBaseType(format) != ShaderBaseType::FLOAT
                            ? SamplerCreationOptions{ Filter::NEAREST, Filter::NEAREST, Filter::NEAREST } : SamplerCreationOptions{});
                        if(!tex->defaultSampler) {   // 결과는 createSampler 가 남김
                            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
                            return {};
                        }
                    }
                    if(body) {
                        glGenRenderbuffers(1, &tex->renderbuffer);
                        glBindRenderbuffer(GL_RENDERBUFFER, tex->renderbuffer);
                        glRenderbufferStorageMultisample(GL_RENDERBUFFER, GLsizei(samples), toGLFormat(format).internal, GLsizei(o.width), GLsizei(o.height));
                        glBindRenderbuffer(GL_RENDERBUFFER, 0);
                    }
                    else {
                        glGenTextures(1, &tex->texture);
                        glBindTexture(GL_TEXTURE_2D, tex->texture);
                        glTexStorage2D(GL_TEXTURE_2D, 1, toGLFormat(format).internal, GLsizei(o.width), GLsizei(o.height));
                        glBindTexture(GL_TEXTURE_2D, 0);
                    }
                    if(detail::keepsForRestore()) tex->recipe = makeUnique<TargetRecipe>(body ? samples : 0);
                    tex->generation = ctx->generation;
                    ctx->live.link(tex.get());
                    slot = Texture(tex.release());
                }
                auto st = static_cast<const TextureObject*>(slot.get());
                if(st->renderbuffer) glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, attachment, GL_RENDERBUFFER, st->renderbuffer);
                else glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, st->texture, 0);
            }
            if(colorCount) glDrawBuffers(GLsizei(colorCount), drawBuffers);
            else {
                const GLenum none = GL_NONE;
                glDrawBuffers(1, &none);
            }
            if(role == 0) break;
            if(colorCount || depthResult) resolveStatus = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);   // 결과 FBO 를 확인하고 그리는 FBO 로
        }
        const GLenum err = glGetError();
        GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
        if(status == GL_FRAMEBUFFER_COMPLETE) status = resolveStatus;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
        if(err != GL_NO_ERROR) {   // 만든 것은 p 와 텍스처 핸들이 놓음
            detail::setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
            return {};
        }
        if(status != GL_FRAMEBUFFER_COMPLETE) {   // 포맷 조합은 위에서 봤으므로 드라이버 사정입니다
            LOGWITH("GLES framebuffer incomplete:", status);
            detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(status));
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

    // GLES 는 시스템이 프리로테이션을 합니다(표면이 늘 논리 방향).
    uint32_t RenderPass::rotationQuarters() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPass handle"); }
        return 0;
    }

    // 화면 패스는 기본 프레임버퍼 그대로, 오프스크린 패스는 y 를 뒤집어 그립니다(위 디바이스 주석).
    ClipConvention RenderPass::clipConvention() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p) { YR_DEBUG_ALERT("empty RenderPass handle"); return NATIVE_CLIP_CONVENTION; }
        return p->screen ? ClipConvention::Z_MINUS1 : ClipConvention::Z_MINUS1_Y_FLIPPED;
    }

    Texture RenderPass::colorTarget(uint32_t i) const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || p->screen || i >= p->colorCount || !(p->options.color[i].sampledAfter || p->options.color[i].texture)) return {};   // 텍스처 타깃(spec-38 GB①)은 늘
        return p->colors[i];
    }

    Texture RenderPass::depthTarget() const {
        auto p = static_cast<const RenderPassObject*>(get());
        if(!p || p->screen || !(p->options.depth.sampledAfter || p->options.depth.texture)) return {};
        return p->depth;
    }

    Texture RenderPass::stencilTarget() const { return {}; }   // stencilSampledAfter 패스를 만들 수 없음(spec-38 GB④)

    // ---- 원시 함수 ----
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 지금 파이프라인이 매긴 지점·유닛으로 묶습니다. 자리마다 이미 같은 것이 묶여 있으면
    // 생략합니다(BindCache). 뷰포트·가위의 y 는 오프스크린 패스면 메모리 행 그대로, 화면 패스면 아래에서부터로 뒤집어 넣습니다.
    // ES 의 뷰포트는 정수라 가장 가까운 정수로 반올림합니다.

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        const float top = p->screen ? float(p->options.height) - y - height : y;
        glViewport(GLint(std::lround(x)), GLint(std::lround(top)), GLsizei(std::lround(width)), GLsizei(std::lround(height)));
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
        const int64_t h = yr::max<int64_t>(0, bottom - top);
        const int64_t glY = p->screen ? int64_t(p->options.height) - top - h : top;
        glScissor(GLint(left), GLint(glY), GLsizei(yr::max<int64_t>(0, right - left)), GLsizei(h));
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->recording) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
        auto po = static_cast<PipelineObject*>(pipeline.get());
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
        if(p->pipeline == po) {   // 같은 파이프라인은 생략
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;
        }
        if(ctx->program != po->program) {
            glUseProgram(po->program);
            ctx->program = po->program;
        }
        if(ctx->vao != po->vao) {
            glBindVertexArray(po->vao);
            ctx->vao = po->vao;
        }
        // 고정 상태: 지금 값과 다른 것만(stateKnown 이 거짓이면 전부). 오프스크린 패스는 y 를 뒤집어 그리므로 앞면을 반대로
        const bool all = !ctx->stateKnown;
        FixedState& cur = ctx->state;
        FixedState want = po->state;
        if(!p->screen) want.frontFace = want.frontFace == GL_CW ? GL_CCW : GL_CW;
        if(all || cur.cull != want.cull) { if(want.cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); }
        if(all || cur.cullFace != want.cullFace) glCullFace(want.cullFace);
        if(all || cur.frontFace != want.frontFace) glFrontFace(want.frontFace);
        if(all || cur.depthTest != want.depthTest) { if(want.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
        if(all || cur.depthWrite != want.depthWrite) glDepthMask(want.depthWrite ? GL_TRUE : GL_FALSE);
        if(all || cur.depthFunc != want.depthFunc) glDepthFunc(want.depthFunc);
        {
            // glPolygonOffset(기울기, 상수). clamp 는 무시합니다(ES 3.2 코어에 없음, yr_gfx_resource.h)
            const bool cb = cur.biasConstant != 0.0f || cur.biasSlope != 0.0f, wb = want.biasConstant != 0.0f || want.biasSlope != 0.0f;
            if(all || cb != wb) { if(wb) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL); }
            if(wb && (all || cur.biasConstant != want.biasConstant || cur.biasSlope != want.biasSlope)) glPolygonOffset(want.biasSlope, want.biasConstant);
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
        // 블렌드: 타깃별이면 확장 함수로 칸마다, 아니면 전역 함수 한 번(모든 칸이 같은 값이 됨)
        bool enableDiffers = all, funcDiffers = all, opDiffers = all, maskDiffers = all;
        for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const FixedState::Blend& c = cur.blend[i];
            const FixedState::Blend& w = want.blend[i];
            enableDiffers |= c.enable != w.enable;
            maskDiffers |= c.writeMask != w.writeMask;
            funcDiffers |= c.srcColor != w.srcColor || c.dstColor != w.dstColor || c.srcAlpha != w.srcAlpha || c.dstAlpha != w.dstAlpha;
            opDiffers |= c.colorOp != w.colorOp || c.alphaOp != w.alphaOp;
        }
        if(po->independentBlend) {
            const PlatformCaps& caps = ctx->caps;
            for(GLuint i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                const FixedState::Blend& c = cur.blend[i];
                const FixedState::Blend& w = want.blend[i];
                if(all || c.enable != w.enable) { if(w.enable) caps.enablei(GL_BLEND, i); else caps.disablei(GL_BLEND, i); }
                if(all || c.srcColor != w.srcColor || c.dstColor != w.dstColor || c.srcAlpha != w.srcAlpha || c.dstAlpha != w.dstAlpha) {
                    caps.blendFuncSeparatei(i, w.srcColor, w.dstColor, w.srcAlpha, w.dstAlpha);
                }
                if(all || c.colorOp != w.colorOp || c.alphaOp != w.alphaOp) caps.blendEquationSeparatei(i, w.colorOp, w.alphaOp);
                if(all || c.writeMask != w.writeMask) {
                    caps.colorMaski(i, (w.writeMask & COLOR_WRITE_R) != 0, (w.writeMask & COLOR_WRITE_G) != 0, (w.writeMask & COLOR_WRITE_B) != 0, (w.writeMask & COLOR_WRITE_A) != 0);
                }
            }
        }
        else {
            const FixedState::Blend& w = want.blend[0];
            if(enableDiffers) { if(w.enable) glEnable(GL_BLEND); else glDisable(GL_BLEND); }
            if(funcDiffers) glBlendFuncSeparate(w.srcColor, w.dstColor, w.srcAlpha, w.dstAlpha);
            if(opDiffers) glBlendEquationSeparate(w.colorOp, w.alphaOp);
            if(maskDiffers) {
                glColorMask((w.writeMask & COLOR_WRITE_R) != 0, (w.writeMask & COLOR_WRITE_G) != 0, (w.writeMask & COLOR_WRITE_B) != 0, (w.writeMask & COLOR_WRITE_A) != 0);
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
        /// 묶은 세트의 내용(spec-65 FC2): 유니폼 칸의 바이트는 지금, 고른 텍스처는 노드 끝에 뜨게 적어 둠.
        void captureSet(detail::GpuCaptureCommand& cap, const SetObject* s, const uint32_t* dynamicIndices) {
            if(!cap.wantsContents()) return;
            for(const Texture& t : s->textures) cap.touch(t);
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
                if(b->shadow.size() < at + b->elementSize) c.missing = "no CPU copy: created before GpuCapture::prepare";
                detail::gpuCaptureContentAdd(cap.at(), c, c.missing ? nullptr : b->shadow.data() + at);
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
        // 동적 UBO 마다 칸 번호 하나(세트를 만들 때의 순서). 칸 범위를 넘으면 알리고 이 바인딩을 버림(직전 것 유지)
        const uint32_t n = static_cast<uint32_t>(s->dynamicUniformBuffers.size());
        if(dynamicIndexCount != n || (n && !dynamicIndices)) {
            YR_DEBUG_ALERT("RenderPass::bindSet needs", n, "dynamic indices, got", dynamicIndexCount);
            return;
        }
        if(n > RenderPassObject::MAX_DYNAMIC_INDICES) { YR_DEBUG_ALERT("too many dynamic UBOs in a set:", n); return; }
        RenderPassObject::WantedSet w;
        w.set = s;
        w.indexCount = n;
        for(uint32_t i = 0; i < n; ++i) {
            auto b = static_cast<const BufferObject*>(s->dynamicUniformBuffers[i].get());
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
            if((mesh && !m) || (instances && !inst)) { YR_DEBUG_ALERT("buffer handle is empty"); }
            if(m && !m->isCurrent()) { detail::logStaleHandle(m, "Buffer"); }
            if(inst && !inst->isCurrent()) { detail::logStaleHandle(inst, "Buffer"); }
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
                || so.layout.sampleType != po->sets[s].sampleType) {
                YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout");
                return;
            }
            // 이 패스의 타깃을 읽는 세트(피드백 루프 — 정의되지 않은 동작)는 알리고 건너뜀(세트가 바뀔 때만 봄)
            if(p->checked[s] != w.set) {
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 FBO 에 붙은 것은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &so.textures, &so.inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && (!p->chain || p->chainDepth) && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) {
                            own = p->colors[i] && (!p->chain || ((p->chainWrites >> i) & 1u)) && t.get() == p->colors[i].get();
                        }
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                p->checked[s] = w.set;
            }
        }
        BindCache& bc = ctx->bound;
        // UBO: 파이프라인이 매긴 지점마다 그 세트의 정적 UBO 통째, 또는 동적 UBO 의 고른 칸(glBindBufferRange)
        for(const UboBinding& u : po->ubos) {
            const RenderPassObject::WantedSet& w = p->wanted[u.set];
            const SetObject& so = *w.set;
            auto b = static_cast<const BufferObject*>((u.dynamic ? so.dynamicUniformBuffers : so.uniformBuffers)[u.index].get());
            const uint32_t offset = u.dynamic ? b->elementStride * w.indices[u.index] : UINT32_MAX;
            if(bc.ubos[u.point] != b->serial || bc.uboOffsets[u.point] != offset) {
                if(u.dynamic) glBindBufferRange(GL_UNIFORM_BUFFER, u.point, b->buffer, offset, b->bindSize);
                else glBindBufferBase(GL_UNIFORM_BUFFER, u.point, b->buffer);
                bc.ubos[u.point] = b->serial;
                bc.uboOffsets[u.point] = offset;
            }
        }
        // 텍스처 유닛: 파이프라인이 매긴 결합 쌍마다 그 세트의 텍스처와 짝 샘플러(없으면 텍스처의 기본 샘플러)
        for(const UnitBinding& u : po->units) {
            const SetObject& ts = *p->wanted[u.textureSet].set;
            auto t = static_cast<const TextureObject*>((u.input ? ts.inputAttachments : ts.textures)[u.textureIndex].get());
            const Sampler& sampler = u.samplerSet == SHADER_NO_REGISTER ? t->defaultSampler : p->wanted[u.samplerSet].set->samplers[u.samplerIndex];
            auto sm = static_cast<const SamplerObject*>(sampler.get());
            if(bc.textures[u.unit] != t->serial) {
                if(ctx->activeUnit != u.unit) {
                    glActiveTexture(GL_TEXTURE0 + u.unit);
                    ctx->activeUnit = u.unit;
                }
                glBindTexture(t->target, t->texture);
                bc.textures[u.unit] = t->serial;
            }
            if(bc.samplers[u.unit] != sm->serial) {
                glBindSampler(u.unit, sm->sampler);
                bc.samplers[u.unit] = sm->serial;
            }
        }

        // ---- push: 바뀌었으면 그림자를 통째로 올림(지점은 디바이스를 만들 때 묶음) ----
        if(po->pushSize && ctx->pushDirty) {
            glBindBuffer(GL_COPY_WRITE_BUFFER, ctx->pushBuffer);
            glBufferSubData(GL_COPY_WRITE_BUFFER, 0, SHADER_PUSH_CONSTANT_MAX, ctx->pushShadow);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
            ctx->pushDirty = false;
        }

        // ---- 버퍼: 이 파이프라인의 VAO 에 같은 버퍼가 들어 있으면 생략. 속성 포인터는 GL_ARRAY_BUFFER 에 묶은 버퍼를 VAO 에 적음 ----
        constexpr GLenum VERTEX_TYPES[] = { GL_FLOAT, GL_BYTE, GL_SHORT, GL_INT, GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT };
        if(m && po->vertexStride && m->serial != po->boundVertex) {
            glBindBuffer(GL_ARRAY_BUFFER, m->buffer);
            for(const VertexAttribute& a : po->attributes[0]) {
                const GLenum type = VERTEX_TYPES[static_cast<size_t>(a.type)];
                const void* offset = reinterpret_cast<const void*>(uintptr_t(a.offset));
                if(a.type == VertexType::F32 || a.normalized) glVertexAttribPointer(a.location, GLint(a.components), type, a.normalized ? GL_TRUE : GL_FALSE, GLsizei(m->vertexStride), offset);
                else glVertexAttribIPointer(a.location, GLint(a.components), type, GLsizei(m->vertexStride), offset);
            }
            po->boundVertex = m->serial;
        }
        if(inst && (inst->serial != po->boundInstance || firstInstance != po->boundFirstInstance)) {
            // base instance 가 없으므로 포인터를 firstInstance 칸만큼 밀어 둡니다(gl_InstanceID 는 0 부터 — yr_gfx_pass.h firstInstance 주석)
            glBindBuffer(GL_ARRAY_BUFFER, inst->buffer);
            const uintptr_t base = uintptr_t(firstInstance) * inst->vertexStride;
            for(const VertexAttribute& a : po->attributes[1]) {
                const GLenum type = VERTEX_TYPES[static_cast<size_t>(a.type)];
                const void* offset = reinterpret_cast<const void*>(base + a.offset);
                if(a.type == VertexType::F32 || a.normalized) glVertexAttribPointer(a.location, GLint(a.components), type, a.normalized ? GL_TRUE : GL_FALSE, GLsizei(inst->vertexStride), offset);
                else glVertexAttribIPointer(a.location, GLint(a.components), type, GLsizei(inst->vertexStride), offset);
            }
            po->boundInstance = inst->serial;
            po->boundFirstInstance = firstInstance;
        }
        if(indexed && m->serial != po->boundIndex) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->indexBuffer);   // VAO 상태
            po->boundIndex = m->serial;
        }
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) {
            const GLenum type = m->indexSize == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
            const uintptr_t offset = uintptr_t(first) * m->indexSize;
            glDrawElementsInstanced(po->topology, GLsizei(count), type, reinterpret_cast<const void*>(offset), GLsizei(instanceCount));
        }
        else {
            glDrawArraysInstanced(po->topology, GLint(first), GLsizei(count), GLsizei(instanceCount));
        }
    }

#if YR_GPU_PROFILE
    // GPU 측정 구간(spec-29 GT ②b): 현재 컨텍스트에 시각 질의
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
            if(!s || !s->isCurrent()) {
                detail::logStaleHandle(s, "ShaderResourceSet");
                YR_DEBUG_ALERT("DrawItem has an empty or stale set");
                return;
            }
            need += static_cast<uint32_t>(s->dynamicUniformBuffers.size());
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
            const uint32_t n = static_cast<uint32_t>(static_cast<const SetObject*>(item.sets[s]->get())->dynamicUniformBuffers.size());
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
    // ES 3.0·WebGL 2 에는 텍스처 → 버퍼 직접 복사·텍스처 읽기·깊이 glReadPixels 가 없어, 원본을 FBO(copyReadFbo)에 붙여 glReadPixels 로 PBO 에
    // 받습니다. glReadPixels 가 코어에서 받는 꼴은 RGBA/UNSIGNED_BYTE(정규화 고정 소수)와 RGBA/FLOAT(부동 소수 타깃)뿐이라, 색은 그
    // "읽기 꼴"로 받고 읽기 단계에서 엔진 포맷의 꽉 찬 바이트로 고릅니다(R8·RG8 은 성분만, BGRA8 은 R·B 바꿈, RGBA16F 는 float → half,
    // R32F 는 R 만 — 모두 손실 없음).
    // 받는 쪽(CopyTarget)
    //   BUFFER : 버퍼 객체에 읽기 꼴 그대로(색) 또는 포장한 깊이를 담습니다. 읽기만 하는 자리라 꼴은 밖에서 보이지 않습니다.
    //   TEXTURE: 색은 같은 저장소 포맷 텍스처로 glCopyTexSubImage2D, 깊이는 RGBA8 텍스처로 DepthPackProgram 그리기.
    //   AUTO   : 색은 BUFFER(읽기 한 번), 깊이는 TEXTURE(그리기 결과를 그대로 받음 — 버퍼면 그리기 뒤 읽기가 더 듦).
    // 깊이(사용자 2026-11-07): 깊이 텍스처를 비교 없는 NEAREST 샘플러로 texelFetch 해 floatBitsToUint 를 바이트 넷(작은 끝)으로 RGBA8 에
    //   씁니다. k/255 라 손실이 없어 바이트가 곧 float32 입니다. 받는 쪽 포맷은 RGBA8_UNORM 으로 알리고(CopyTarget::format), 읽기 결과는
    //   D32_FLOAT 입니다. D24 는 하드웨어가 바꾼 float 그대로입니다(24비트 양자화 안).
    // 행 순서: 오프스크린 패스는 y 를 뒤집어 그려 메모리 0 행이 위이고, glReadPixels·gl_FragCoord 도 메모리 행이라 그대로 맞습니다.
    // 저장 텍스처·저장 버퍼는 이 백엔드에 없어(컴퓨트 없음) 원본이 될 수 없습니다(UNSUPPORTED, COPY_SOURCE).
    // 읽기: 요청 때 원본 → 읽기용 버퍼 복사와 펜스를 바로 냅니다. 펜스가 지나면 펌프가 GLPlatform::readBuffer 로 가져와 고르고 콜백합니다.

    namespace {
        struct CopyTargetObject : GLObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            enum class Source : uint32_t { COLOR, DEPTH };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;         // 알리는 포맷(깊이는 RGBA8_UNORM)
            TextureFormat sourceFormat = TextureFormat::NONE;   // 원본 타깃의 포맷
            uint32_t width = 0, height = 0;
            uint64_t size = 0;      // BUFFER 의 바이트 수(w × h × 읽기 꼴 텍셀 바이트)
            GLuint buffer = 0;      // BUFFER
            GLuint packed = 0;      // BUFFER + 깊이: 포장 그리기를 받는 RGBA8 텍스처(그다음 버퍼로 읽음)
            Texture texture;        // TEXTURE

            ~CopyTargetObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(buffer) glDeleteBuffers(1, &buffer);
                if(packed) glDeleteTextures(1, &packed);
                buffer = packed = 0;
            }

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 만든 텍스처 객체를 *made 로 돌려줍니다(핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            /// 유닛 0 에 묶어 만들고 그 기억을 지웁니다(리소스 절과 같음). 실패하면 GL 오류(0 이면 성공).
            GLenum allocate(TextureObject** made) {
                const bool depth = source == Source::DEPTH;
                const bool readFloat = sourceFormat == TextureFormat::RGBA16_FLOAT || sourceFormat == TextureFormat::RG16_FLOAT
                    || sourceFormat == TextureFormat::R32_FLOAT || formatBaseType(sourceFormat) != ShaderBaseType::FLOAT;   // 정수도 16 바이트(RGBA_INTEGER)
                while(glGetError() != GL_NO_ERROR) {}
                if(ctx->activeUnit != 0) {
                    glActiveTexture(GL_TEXTURE0);
                    ctx->activeUnit = 0;
                }
                ctx->bound.textures[0] = 0;
                if(kind == CopyTargetKind::BUFFER) {
                    size = uint64_t(width) * height * (readFloat ? 16 : 4);
                    glGenBuffers(1, &buffer);
                    glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
                    glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(size), nullptr, GL_STREAM_COPY);
                    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
                    if(depth) {
                        glGenTextures(1, &packed);
                        glBindTexture(GL_TEXTURE_2D, packed);
                        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GLsizei(width), GLsizei(height));
                        glBindTexture(GL_TEXTURE_2D, 0);
                    }
                    return glGetError();
                }
                auto t = makeUnique<TextureObject>();
                t->width = width;
                t->height = height;
                t->sampled = true;
                t->engineFormat = depth ? TextureFormat::RGBA8_UNORM : sourceFormat;
                t->defaultSampler = Graphics::createSampler(formatBaseType(t->engineFormat) != ShaderBaseType::FLOAT
                    ? SamplerCreationOptions{ Filter::NEAREST, Filter::NEAREST, Filter::NEAREST } : SamplerCreationOptions{});
                if(!t->defaultSampler) return GL_OUT_OF_MEMORY;
                glGenTextures(1, &t->texture);
                glBindTexture(GL_TEXTURE_2D, t->texture);
                glTexStorage2D(GL_TEXTURE_2D, 1, depth ? GL_RGBA8 : toGLFormat(sourceFormat).internal, GLsizei(width), GLsizei(height));
                glBindTexture(GL_TEXTURE_2D, 0);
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
        /// 묶음을 바꾼 것(읽기 FBO, PBO, 복사 버퍼 자리, 유닛 0)은 되돌리거나 기억을 지웁니다.
        struct TransferRecording {
            /// 텍스처 tex(밉 0)를 copyReadFbo 의 색 0 에 붙여 GL_READ_FRAMEBUFFER 에 묶습니다(없으면 만듦).
            static void bindRead(GLuint tex) {
                if(!ctx->copyReadFbo) glGenFramebuffers(1, &ctx->copyReadFbo);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx->copyReadFbo);
                glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            }
            static void unbindRead() {
                glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            }

            /// 색 텍스처 tex 의 (x, y) 부터 w × h 를 버퍼 dst 의 0 부터 읽기 꼴(readFloat 면 RGBA/FLOAT, 아니면 RGBA/UNSIGNED_BYTE)로 받습니다.
            /// 정수 원본(base 가 UINT·INT, spec-04r G10c)은 RGBA_INTEGER/UNSIGNED_INT·INT(16 바이트)입니다.
            static void readPixels(GLuint tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h, bool readFloat, GLuint dst,
                                   ShaderBaseType base = ShaderBaseType::FLOAT) {
                bindRead(tex);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, dst);
                if(base != ShaderBaseType::FLOAT) {
                    glReadPixels(GLint(x), GLint(y), GLsizei(w), GLsizei(h), GL_RGBA_INTEGER, base == ShaderBaseType::UINT ? GL_UNSIGNED_INT : GL_INT, nullptr);
                }
                else glReadPixels(GLint(x), GLint(y), GLsizei(w), GLsizei(h), GL_RGBA, readFloat ? GL_FLOAT : GL_UNSIGNED_BYTE, nullptr);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
                unbindRead();
            }

            /// 깊이 텍스처 depthTex 의 (x, y) 부터 w × h 를 RGBA8 텍스처 dst 로 포장해 그립니다. 프로그램을 만들 수 없으면 알리고 false.
            /// 그리기 상태를 바꾸므로 끝나면 고정 상태를 모른다고 두어(stateKnown) 다음 파이프라인이 다 넣게 합니다.
            static bool packDepth(GLuint depthTex, uint32_t x, uint32_t y, uint32_t w, uint32_t h, GLuint dst) {
                GLContext::DepthPackProgram& d = ctx->depthPack;
                if(!d.program && !d.failed) {
                    static const char* const VS =
                        "#version 300 es\n"
                        "void main() {\n"
                        "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                        "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                        "}\n";
                    static const char* const FS =
                        "#version 300 es\n"
                        "precision highp float;\n"
                        "precision highp int;\n"
                        "uniform highp sampler2D depthTex;\n"
                        "uniform ivec2 origin;\n"
                        "out highp vec4 color;\n"
                        "void main() {\n"
                        "    uint bits = floatBitsToUint(texelFetch(depthTex, ivec2(gl_FragCoord.xy) + origin, 0).r);\n"
                        "    color = vec4(uvec4(bits, bits >> 8u, bits >> 16u, bits >> 24u) & 0xFFu) / 255.0;\n"
                        "}\n";
                    while(glGetError() != GL_NO_ERROR) {}
                    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
                    glShaderSource(vs, 1, &VS, nullptr);
                    glShaderSource(fs, 1, &FS, nullptr);
                    glCompileShader(vs);
                    glCompileShader(fs);
                    d.program = glCreateProgram();
                    glAttachShader(d.program, vs);
                    glAttachShader(d.program, fs);
                    glLinkProgram(d.program);
                    glDeleteShader(vs);
                    glDeleteShader(fs);
                    GLint linked = GL_FALSE;
                    glGetProgramiv(d.program, GL_LINK_STATUS, &linked);
                    if(linked == GL_TRUE) {
                        d.origin = glGetUniformLocation(d.program, "origin");
                        glUseProgram(d.program);
                        glUniform1i(glGetUniformLocation(d.program, "depthTex"), 0);
                        ctx->program = d.program;
                        glGenVertexArrays(1, &d.vao);
                        glGenSamplers(1, &d.sampler);
                        glSamplerParameteri(d.sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                        glSamplerParameteri(d.sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                        glSamplerParameteri(d.sampler, GL_TEXTURE_COMPARE_MODE, GL_NONE);
                        glGenFramebuffers(1, &d.fbo);
                    }
                    const GLenum err = glGetError();
                    if(linked != GL_TRUE || err != GL_NO_ERROR) {
                        char log[512] = {};
                        glGetProgramInfoLog(d.program, sizeof(log), nullptr, log);
                        LOGWITH("Depth pack program setup failed: link", linked, "GL error", err, log);
                        d.destroy();
                        d.failed = true;
                    }
                }
                if(d.failed) { YR_DEBUG_ALERT("copyDepth: the depth pack program is not available"); return false; }
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, d.fbo);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst, 0);
                glViewport(0, 0, GLsizei(w), GLsizei(h));
                glScissor(0, 0, GLsizei(w), GLsizei(h));
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_BLEND);
                glDisable(GL_CULL_FACE);
                glDisable(GL_POLYGON_OFFSET_FILL);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glUseProgram(d.program);
                glUniform2i(d.origin, GLint(x), GLint(y));
                glBindVertexArray(d.vao);
                if(ctx->activeUnit != 0) {
                    glActiveTexture(GL_TEXTURE0);
                    ctx->activeUnit = 0;
                }
                glBindTexture(GL_TEXTURE_2D, depthTex);
                glBindSampler(0, d.sampler);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindTexture(GL_TEXTURE_2D, 0);
                glBindSampler(0, 0);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
                ctx->bound.textures[0] = 0;
                ctx->bound.samplers[0] = 0;
                ctx->program = d.program;
                ctx->vao = d.vao;
                ctx->stateKnown = false;
                return true;
            }

            /// 패스 색 타깃 i → 받는 쪽.
            static bool copyColor(RenderPassObject* rp, uint32_t i, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !rp->isCurrent()) { YR_DEBUG_ALERT("copyColor: empty or stale RenderPass handle"); return false; }
                if(i >= rp->colorCount || !rp->colors[i]) { YR_DEBUG_ALERT("copyColor: the pass has no off-screen color target", i); return false; }
                if(!rp->options.color[i].copySource) { YR_DEBUG_ALERT("copyColor: color target", i, "was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyColor: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::COLOR || c->sourceFormat != rp->options.color[i].format) {
                    YR_DEBUG_ALERT("copyColor: the CopyTarget was not made for a color target of this format"); return false;
                }
                const uint32_t tw = rp->options.width, th = rp->options.height;
                if(x > tw || c->width > tw - x || y > th || c->height > th - y) {
                    YR_DEBUG_ALERT("copyColor: rectangle", x, y, c->width, c->height, "exceeds the target", tw, th); return false;
                }
                const GLuint src = static_cast<TextureObject*>(rp->colors[i].get())->texture;
                if(c->kind == CopyTargetKind::BUFFER) {
                    const bool readFloat = c->sourceFormat == TextureFormat::RGBA16_FLOAT || c->sourceFormat == TextureFormat::RG16_FLOAT
            || c->sourceFormat == TextureFormat::R32_FLOAT || formatBaseType(c->sourceFormat) != ShaderBaseType::FLOAT;
                    readPixels(src, x, y, c->width, c->height, readFloat, c->buffer, formatBaseType(c->sourceFormat));
                    return true;
                }
                bindRead(src);
                if(ctx->activeUnit != 0) {
                    glActiveTexture(GL_TEXTURE0);
                    ctx->activeUnit = 0;
                }
                glBindTexture(GL_TEXTURE_2D, static_cast<TextureObject*>(c->texture.get())->texture);
                glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLint(x), GLint(y), GLsizei(c->width), GLsizei(c->height));
                glBindTexture(GL_TEXTURE_2D, 0);
                ctx->bound.textures[0] = 0;
                unbindRead();
                return true;
            }

            /// 패스 깊이 타깃 → 받는 쪽(포장 그리기, BUFFER 면 이어서 버퍼로 읽음).
            static bool copyDepth(RenderPassObject* rp, CopyTargetObject* c, uint32_t x, uint32_t y) {
                if(!rp || !rp->isCurrent()) { YR_DEBUG_ALERT("copyDepth: empty or stale RenderPass handle"); return false; }
                if(!rp->depth) { YR_DEBUG_ALERT("copyDepth: the pass has no depth target"); return false; }
                if(!rp->options.depth.copySource) { YR_DEBUG_ALERT("copyDepth: the depth target was not created with copySource"); return false; }
                if(!c) { YR_DEBUG_ALERT("copyDepth: empty or stale CopyTarget handle"); return false; }
                if(c->source != CopyTargetObject::Source::DEPTH || c->sourceFormat != rp->options.depth.format) {
                    YR_DEBUG_ALERT("copyDepth: the CopyTarget was not made for a depth target of this format"); return false;
                }
                const uint32_t tw = rp->options.width, th = rp->options.height;
                if(x > tw || c->width > tw - x || y > th || c->height > th - y) {
                    YR_DEBUG_ALERT("copyDepth: rectangle", x, y, c->width, c->height, "exceeds the target", tw, th); return false;
                }
                const GLuint src = static_cast<TextureObject*>(rp->depth.get())->texture;
                if(c->kind == CopyTargetKind::TEXTURE) return packDepth(src, x, y, c->width, c->height, static_cast<TextureObject*>(c->texture.get())->texture);
                if(!packDepth(src, x, y, c->width, c->height, c->packed)) return false;
                readPixels(c->packed, 0, 0, c->width, c->height, false, c->buffer);
                return true;
            }
        };

        // ---- 읽기 요청 하나(Graphics::readback 이 씀) ----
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
                glGenBuffers(1, &staging.buffer);
                glBindBuffer(GL_COPY_WRITE_BUFFER, staging.buffer);
                glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(staging.capacity), nullptr, GL_STREAM_READ);
                glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
                const GLenum err = glGetError();
                if(err != GL_NO_ERROR) {
                    glDeleteBuffers(1, &staging.buffer);
                    staging = GLContext::ReadbackStaging{};
                }
                return err;
            }

            /// 옮기기 뒤에 펜스를 걸고 기다리는 읽기로 쌓아 표를 돌려줍니다. 옮기기에서 GL 오류가 났으면 되돌리고 실패 콜백을 예약합니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, TextureFormat source, uint64_t readBytes) {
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
                p.source = source;
                p.readBytes = readBytes;
                p.meta = meta;
                ctx->readbacks.pushBack(p);
                detail::setGfxResult(GfxResult::OK);
                return { p.ticket };
            }
        };
    }

#if YR_GPU_CAPTURE
    // ---- 프레임 캡처의 내용(spec-65 FC2) ----
    // 노드 끝에서 읽기용 버퍼로 옮기고 펜스를 겁니다(읽기 요청과 같은 길). 사슬은 서브패스 사이를 끊지 않게 끝에서 한 번에 합니다.

    namespace {
        /// ReadbackRequest 가 GL 오류를 지우므로, 그 앞의 오류를 노드 끝의 확인처럼 셉니다(디버그 빌드).
        void countErrors() {
#ifndef NDEBUG
            for(GLenum e = glGetError(); e != GL_NO_ERROR; e = glGetError()) {
                ++ctx->errors;
                LOGWITH("GLES error before capturing contents:", e);
            }
#endif
        }

        void failContent(uint32_t id) {
            ReadbackResult r;
            r.result = GfxResult::BACKEND_ERROR;
            detail::gpuCaptureArrived(r, reinterpret_cast<void*>(uintptr_t(id)));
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
                else if(!t->texture) c.missing = "a multisampled image";
                else if(depth && (t->target != GL_TEXTURE_2D || mip)) c.missing = "only the base level of a 2D depth texture can be read here";
            }
            bool attached = false;
            if(!c.missing && !depth) {
                if(!ctx->copyReadFbo) glGenFramebuffers(1, &ctx->copyReadFbo);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx->copyReadFbo);
                if(t->target == GL_TEXTURE_2D || t->target == GL_TEXTURE_CUBE_MAP) {
                    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                        t->target == GL_TEXTURE_2D ? GL_TEXTURE_2D : GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer), t->texture, GLint(mip));
                }
                else glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t->texture, GLint(mip), GLint(layer));
                attached = true;
                if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) c.missing = "this device cannot read the format";
            }
            if(!c.missing) c.size = uint64_t(c.width) * c.height * (depth ? 4 : formatBytes(t->engineFormat));
            const uint32_t id = detail::gpuCaptureContentAdd(at, c);
            if(id) {
                const ShaderBaseType base = depth ? ShaderBaseType::FLOAT : formatBaseType(t->engineFormat);
                const bool wide = !depth && (base != ShaderBaseType::FLOAT || t->engineFormat == TextureFormat::RGBA16_FLOAT
                    || t->engineFormat == TextureFormat::RG16_FLOAT || t->engineFormat == TextureFormat::R32_FLOAT);
                const uint64_t readBytes = uint64_t(c.width) * c.height * (wide ? 16 : 4);
                ReadbackRequest q;
                GLuint packed = 0;
                bool ok = q.open(readBytes) == GL_NO_ERROR;
                if(ok && depth) {   // 깊이는 바로 못 읽어 RGBA8 로 포장해 그린 것을 읽음
                    if(ctx->activeUnit != 0) {
                        glActiveTexture(GL_TEXTURE0);
                        ctx->activeUnit = 0;
                    }
                    glGenTextures(1, &packed);
                    glBindTexture(GL_TEXTURE_2D, packed);
                    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GLsizei(c.width), GLsizei(c.height));
                    glBindTexture(GL_TEXTURE_2D, 0);
                    ctx->bound.textures[0] = 0;
                    ok = TransferRecording::packDepth(t->texture, 0, 0, c.width, c.height, packed);
                    if(ok) TransferRecording::readPixels(packed, 0, 0, c.width, c.height, false, q.staging.buffer);
                    else ctx->freeStaging.pushBack(q.staging);
                }
                else if(ok) {
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, q.staging.buffer);
                    glReadPixels(0, 0, GLsizei(c.width), GLsizei(c.height), base == ShaderBaseType::FLOAT ? GL_RGBA : GL_RGBA_INTEGER,
                        base == ShaderBaseType::UINT ? GL_UNSIGNED_INT : base == ShaderBaseType::INT ? GL_INT : wide ? GL_FLOAT : GL_UNSIGNED_BYTE, nullptr);
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
                }
                if(ok) {
                    ReadbackResult meta;
                    meta.width = c.width;
                    meta.height = c.height;
                    meta.size = size_t(c.size);
                    q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, depth ? TextureFormat::D32_FLOAT : t->engineFormat, readBytes);
                }
                else failContent(id);
                if(packed) glDeleteTextures(1, &packed);
            }
            if(attached) TransferRecording::unbindRead();
        }

        /// 노드가 쓴 고른 자원(gpuCaptureTouched)을 뜨고 비웁니다. captureResource 의 gpuCaptureReadNow 이기도 합니다.
        void captureTouched() {
            Array<detail::GpuCaptureTouch> list;
            list.swap(detail::gpuCaptureTouched());
            if(!ctx || list.empty()) return;
            countErrors();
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
                        const uint32_t n = t->target == GL_TEXTURE_3D ? yr::max(t->depth >> m, 1u) : t->layers;
                        for(uint32_t l = 0; l < n; ++l) captureImage(q.at, c, t, m, l);
                    }
                }
                else if(q.mesh) {
                    auto b = static_cast<const BufferObject*>(q.mesh.get());
                    detail::gpuCaptureDescribe(q.mesh, &d);
                    if(!b->isCurrent()) c.missing = "the device was lost";
                    c.kind = GpuCaptureContentKind::VERTICES;
                    c.size = uint64_t(b->vertexStride) * b->vertexCapacity;
                    if(const uint32_t id = detail::gpuCaptureContentAdd(q.at, c)) {
                        ReadbackRequest r;
                        if(r.open(c.size) == GL_NO_ERROR) {
                            glBindBuffer(GL_COPY_READ_BUFFER, b->buffer);
                            glBindBuffer(GL_COPY_WRITE_BUFFER, r.staging.buffer);
                            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, GLsizeiptr(c.size));
                            glBindBuffer(GL_COPY_READ_BUFFER, 0);
                            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
                            ReadbackResult meta;
                            meta.size = size_t(c.size);
                            r.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, TextureFormat::NONE, c.size);
                        }
                        else failContent(id);
                    }
                    if(!b->indexSize) continue;
                    c.kind = GpuCaptureContentKind::INDICES;
                    c.format = b->indexSize == 2 ? "R16_UINT" : "R32_UINT";
                    c.offset = 0;
                    const size_t vertexBytes = size_t(c.size);
                    c.size = uint64_t(b->indexSize) * b->indexCapacity;
                    const bool kept = b->shadow.size() == vertexBytes + size_t(c.size);
                    if(!kept && !c.missing) c.missing = "an index buffer without a CPU copy cannot be read here";
                    detail::gpuCaptureContentAdd(q.at, c, kept ? b->shadow.data() + vertexBytes : nullptr);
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
            countErrors();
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
                    c.missing = rp->screen ? (isDepth ? "the depth of the screen" : "the screen image") : "a multisampled depth without a result";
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
            countErrors();
            const RenderPassChainCreationOptions& o = chain->options;
            for(uint32_t i = 0; i <= TargetLayout::MAX_COLOR_TARGETS; ++i) {
                const bool isDepth = i == TargetLayout::MAX_COLOR_TARGETS;
                if((isDepth ? chain->layout.depth : chain->layout.color[i]) == TextureFormat::NONE) continue;
                const Texture& h = isDepth ? chain->depth : chain->colors[i];
                GpuCaptureResource d;
                detail::gpuCaptureDescribe(h, &d);
                GpuCaptureContent c;
                c.kind = isDepth ? GpuCaptureContentKind::DEPTH : GpuCaptureContentKind::COLOR;
                c.slot = isDepth ? 0 : i;
                c.resource = &d;
                if(isDepth ? o.depth.store != StoreOp::STORE && !o.depth.sampledAfter : o.color[i].store != StoreOp::STORE && !o.color[i].sampledAfter) {
                    c.missing = "discarded at the end of the chain";
                }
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
        c->kind = kind == CopyTargetKind::TEXTURE ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER;   // AUTO: 읽기 한 번이라 버퍼
        c->format = c->sourceFormat = format;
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
        if(width == 0) width = rp->options.width;
        if(height == 0) height = rp->options.height;
        if(width > rp->options.width || height > rp->options.height) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::DEPTH;
        c->kind = kind == CopyTargetKind::BUFFER ? CopyTargetKind::BUFFER : CopyTargetKind::TEXTURE;   // AUTO: 포장 그리기 결과를 그대로 받음
        c->format = TextureFormat::RGBA8_UNORM;   // 바뀐 포맷을 알림(사용자 2026-11-07)
        c->sourceFormat = rp->options.depth.format;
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

    // 저장 텍스처·저장 버퍼가 없는 백엔드입니다(머리 주석).
    CopyTarget Graphics::createCopyTarget(const Texture& texture, CopyTargetKind, uint32_t, uint32_t, uint32_t) {
        detail::setGfxResult(texture ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT, texture ? GfxReason::COPY_SOURCE : GfxReason::NONE);
        return {};
    }

    CopyTarget Graphics::createCopyTarget(const StorageBuffer& buffer, uint64_t) {
        detail::setGfxResult(buffer ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT, buffer ? GfxReason::COPY_SOURCE : GfxReason::NONE);
        return {};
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
        if(!get()) { YR_DEBUG_ALERT("empty CopyTarget handle"); return 0; }
        return 0;   // 버퍼 원본이 없음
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
        if(!ctx || !GLPlatform::contextReady()) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!c) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        const bool depth = c->source == CopyTargetObject::Source::DEPTH;
        const bool readFloat = c->sourceFormat == TextureFormat::RGBA16_FLOAT || c->sourceFormat == TextureFormat::RG16_FLOAT
            || c->sourceFormat == TextureFormat::R32_FLOAT || formatBaseType(c->sourceFormat) != ShaderBaseType::FLOAT;   // 정수도 16 바이트
        ReadbackResult meta;
        meta.format = depth ? TextureFormat::D32_FLOAT : c->sourceFormat;
        meta.width = c->width;
        meta.height = c->height;
        meta.rowBytes = c->width * formatBytes(meta.format);
        meta.size = size_t(meta.rowBytes) * c->height;

        const uint64_t need = uint64_t(c->width) * c->height * (readFloat ? 16 : 4);
        ReadbackRequest q;
        const GLenum err = q.open(need);
        if(err != GL_NO_ERROR) {
            const GfxResult r = err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR;
            detail::setGfxResult(r, int64_t(err));
            return detail::failReadback(callback, user, r);
        }
        if(c->kind == CopyTargetKind::BUFFER) {
            glBindBuffer(GL_COPY_READ_BUFFER, c->buffer);
            glBindBuffer(GL_COPY_WRITE_BUFFER, q.staging.buffer);
            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, GLsizeiptr(need));
            glBindBuffer(GL_COPY_READ_BUFFER, 0);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        }
        else {
            TransferRecording::readPixels(static_cast<TextureObject*>(c->texture.get())->texture, 0, 0, c->width, c->height, readFloat, q.staging.buffer,
                depth ? ShaderBaseType::FLOAT : formatBaseType(c->sourceFormat));
        }
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, meta.format, need);
    }

    // 저장 텍스처·저장 버퍼가 없는 백엔드입니다(머리 주석). 다음 펌프에서 실패로 콜백합니다.
    ReadbackTicket Graphics::readback(const Texture& texture, uint32_t, uint32_t, uint32_t, uint32_t, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        if(!callback) return {};
        const GfxResult r = texture ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT;
        detail::setGfxResult(r, texture ? GfxReason::COPY_SOURCE : GfxReason::NONE);
        return detail::failReadback(callback, user, r);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t, uint64_t, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        if(!callback) return {};
        const GfxResult r = buffer ? GfxResult::UNSUPPORTED : GfxResult::INVALID_ARGUMENT;
        detail::setGfxResult(r, buffer ? GfxReason::COPY_SOURCE : GfxReason::NONE);
        return detail::failReadback(callback, user, r);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        const bool usable = GLPlatform::contextReady();
        // 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        Array<GLContext::PendingReadback> done;
        Array<GLContext::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            bool finished = v[i].lost || (usable && ctx->idle);
            if(!finished && usable) {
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
        Array<uint8_t> raw, out;
        for(GLContext::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            raw.resize(size_t(p.readBytes));
            bool ok = !p.lost;
            if(ok) {
                glBindBuffer(GL_COPY_READ_BUFFER, p.staging.buffer);
                ok = GLPlatform::readBuffer(GLsizeiptr(p.readBytes), raw.data());
                glBindBuffer(GL_COPY_READ_BUFFER, 0);
            }
            if(!ok) {
                res = ReadbackResult{};
                res.result = p.lost ? GfxResult::DEVICE_LOST : GfxResult::BACKEND_ERROR;
            }
            else {
                // 읽기 꼴(RGBA8 4 바이트·RGBA32F 16 바이트) → 엔진 포맷의 꽉 찬 바이트
                const size_t n = size_t(res.width) * res.height;
                const uint8_t* src = raw.data();
                switch(p.source) {
                    case TextureFormat::NONE:   // 버퍼 원본
                    case TextureFormat::RGBA8_UNORM:
                    case TextureFormat::RGBA8_SRGB:
                    case TextureFormat::RGBA32_UINT:   // RGBA_INTEGER 그대로
                    case TextureFormat::D32_FLOAT:   // 포장 바이트가 곧 float32(작은 끝)
                        break;
                    case TextureFormat::BGRA8_UNORM:
                    case TextureFormat::BGRA8_SRGB:
                        out.resize(n * 4);
                        for(size_t i = 0; i < n; ++i) {
                            out[i * 4] = src[i * 4 + 2];
                            out[i * 4 + 1] = src[i * 4 + 1];
                            out[i * 4 + 2] = src[i * 4];
                            out[i * 4 + 3] = src[i * 4 + 3];
                        }
                        src = out.data();
                        break;
                    case TextureFormat::R8_UNORM:
                    case TextureFormat::RG8_UNORM: {
                        const size_t k = p.source == TextureFormat::R8_UNORM ? 1 : 2;
                        out.resize(n * k);
                        for(size_t i = 0; i < n; ++i) std::memcpy(&out[i * k], &src[i * 4], k);
                        src = out.data();
                        break;
                    }
                    case TextureFormat::R32_FLOAT:
                    case TextureFormat::R32_UINT:   // 정수(spec-04r G10c): RGBA_INTEGER 의 R 그대로
                    case TextureFormat::R32_SINT:
                        out.resize(n * 4);
                        for(size_t i = 0; i < n; ++i) std::memcpy(&out[i * 4], &src[i * 16], 4);
                        src = out.data();
                        break;
                    case TextureFormat::RG32_UINT:
                        out.resize(n * 8);
                        for(size_t i = 0; i < n; ++i) std::memcpy(&out[i * 8], &src[i * 16], 8);
                        src = out.data();
                        break;
                    case TextureFormat::RGBA16_FLOAT:
                    case TextureFormat::RG16_FLOAT: {
                        // half 에서 온 float 라 정확히 표현됨. 반올림은 짝수 쪽(일반적인 float → half). RG16 은 RGBA float 중 앞 둘만
                        const size_t k = p.source == TextureFormat::RG16_FLOAT ? 2 : 4;
                        out.resize(n * k * 2);
                        for(size_t i = 0; i < n * k; ++i) {
                            uint32_t f;
                            std::memcpy(&f, &src[(i / k) * 16 + (i % k) * 4], 4);
                            const uint32_t sign = (f >> 16) & 0x8000u, exp8 = (f >> 23) & 0xFFu;
                            uint32_t mant = f & 0x7FFFFFu;
                            const int32_t e = int32_t(exp8) - 127 + 15;
                            uint32_t h;
                            if(exp8 == 0xFFu) h = sign | 0x7C00u | (mant ? 0x200u | (mant >> 13) : 0);
                            else if(e >= 31) h = sign | 0x7C00u;
                            else if(e <= 0) {
                                if(e < -10) h = sign;
                                else {
                                    mant |= 0x800000u;
                                    const uint32_t shift = uint32_t(14 - e), half = 1u << (shift - 1);
                                    uint32_t hm = mant >> shift;
                                    const uint32_t rem = mant & ((1u << shift) - 1);
                                    if(rem > half || (rem == half && (hm & 1))) ++hm;
                                    h = sign | hm;
                                }
                            }
                            else {
                                h = sign | (uint32_t(e) << 10) | (mant >> 13);
                                const uint32_t rem = mant & 0x1FFFu;
                                if(rem > 0x1000u || (rem == 0x1000u && (h & 1))) ++h;
                            }
                            const uint16_t h16 = uint16_t(h);
                            std::memcpy(&out[i * 2], &h16, 2);
                        }
                        src = out.data();
                        break;
                    }
                    case TextureFormat::D24_UNORM_S8_UINT:
                    case TextureFormat::BC4_UNORM:
                    case TextureFormat::BC7_UNORM:
                    case TextureFormat::BC7_SRGB:
                    case TextureFormat::EAC_R11_UNORM:
                    case TextureFormat::ETC2_RGBA8_UNORM:
                    case TextureFormat::ETC2_RGBA8_SRGB:
                    case TextureFormat::ASTC_4X4_UNORM:
                    case TextureFormat::ASTC_4X4_SRGB:
                        YR_DEBUG_ALERT("readback: unexpected source format", static_cast<uint32_t>(p.source));
                        break;
                }
                res.data = src;
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(ctx && usable && p.fence) glDeleteSync(p.fence);
            if(ctx && p.staging.buffer) {
                if(usable && ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack(p.staging);   // 링: 넷까지
                else if(usable) glDeleteBuffers(1, &p.staging.buffer);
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
        const RenderPassCreationOptions& o = rp->options;

        // 1. FBO 를 묶고 뷰포트·가위는 타깃 전체(지우기도 가위를 따름)
        if(ctx->drawFbo != rp->fbo) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
            ctx->drawFbo = rp->fbo;
        }
        if(rp->chainSharedFbo) glDrawBuffers(rp->chainDrawCount, rp->chainDrawBuffers);   // 엮인 사슬: 서브패스마다 그리기 버퍼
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
        // 되살린 뒤(spec-62) 아직 그리지 않은 타깃을 이어 그리면(LOAD) 내용이 없으므로 지움 값으로 시작. 사슬의 첨부는 되살릴 때 지웠음
        uint32_t restart = 0;   // 비트 = 타깃 칸(깊이는 MAX_COLOR_TARGETS)
        for(uint32_t t = 0; t <= TargetLayout::MAX_COLOR_TARGETS; ++t) {
            const bool isDepth = t == TargetLayout::MAX_COLOR_TARGETS;
            const Texture& body = isDepth ? (rp->msaaDepth ? rp->msaaDepth : rp->depth) : (rp->msaaColors[t] ? rp->msaaColors[t] : rp->colors[t]);
            auto ti = static_cast<TextureObject*>(const_cast<Texture&>(body).get());
            if(!ti || ti->noContent.empty()) continue;
            const size_t at = size_t(isDepth ? o.depth.layer : o.color[t].layer) * ti->mipLevels + (isDepth ? o.depth.mip : o.color[t].mip);
            if(ti->noContent[at] && (isDepth ? o.depth.load : o.color[t].load) == LoadOp::LOAD) restart |= 1u << t;
            ti->noContent[at] = 0;
        }
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(o.color[i].load == LoadOp::CLEAR || ((restart >> i) & 1u)) {   // 정수 타깃은 정수 그대로(spec-04r G10c, R32_SINT 는 비트 그대로)
                const ShaderBaseType bt = formatBaseType(o.color[i].format);
                if(bt == ShaderBaseType::UINT) glClearBufferuiv(GL_COLOR, GLint(i), o.color[i].clearUint);
                else if(bt == ShaderBaseType::INT) {
                    GLint v[4];
                    std::memcpy(v, o.color[i].clearUint, sizeof(v));
                    glClearBufferiv(GL_COLOR, GLint(i), v);
                }
                else glClearBufferfv(GL_COLOR, GLint(i), o.color[i].clear);
            }
            else if(o.color[i].load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = GL_COLOR_ATTACHMENT0 + i;
        }
        const bool hasDepthTarget = rp->depth || rp->msaaDepth;   // MSAA 깊이는 텍스처 핸들 없이 그리는 FBO 에만 있음
        if(hasDepthTarget && (o.depth.load == LoadOp::CLEAR || ((restart >> TargetLayout::MAX_COLOR_TARGETS) & 1u))) {
            if(!ctx->state.depthWrite || !ctx->stateKnown) {
                glDepthMask(GL_TRUE);
                ctx->state.depthWrite = true;
            }
            if(hasStencil(o.depth.format)) {
                if(ctx->state.stencil[0].writeMask != 0xffffffffu || !ctx->stateKnown) {   // 스텐실 지우기는 앞면 쓰기 마스크를 따름
                    glStencilMaskSeparate(GL_FRONT, 0xffffffffu);
                    ctx->state.stencil[0].writeMask = 0xffffffffu;
                }
                glClearBufferfi(GL_DEPTH_STENCIL, 0, o.depth.clearDepth, GLint(o.depth.clearStencil));
            }
            else {
                glClearBufferfv(GL_DEPTH, 0, &o.depth.clearDepth);
            }
        }
        else if(hasDepthTarget && o.depth.load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = depthAttachment;
        if(dontCareCount) glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, dontCareCount, dontCare);

#if YR_GPU_PROFILE
        // GPU 측정(spec-29 GT ②b): 여기부터 함수 끝까지가 노드. 앞 자국은 FBO 를 묶고 지운 뒤에 — 타일 GPU 의 GL(S23 Adreno 740)은 패스 사이에
        // 낸 시각 질의를 다음 패스를 내보낼 때 찍어, FBO 묶기 앞에 내면 이 패스 안 자국보다 늦어짐(뒤 자국 < 앞 자국, 2026-11-22 실측).
        // 사슬 서브패스로 돌면 SubpassGraph 의 노드(그 이름, 닫기가 빈 채로 돌리는 서브패스는 재지 않음).
        const char* profileName = rp->chainRun ? ctx->profileSubpassName : debugName();
        detail::GpuProfileNodeMark profileMark(rp->chainRun && !profileName ? nullptr : GPU_PROFILE_IMMEDIATE,
                                               rp->chainRun ? GpuProfileKind::SUBPASS : GpuProfileKind::PASS, profileName);
        rp->profile.start(profileMark.id());
#endif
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

        // 4. MSAA(표본 수 > 1)면 STORE 인 색 타깃을 본체 → 결과로 blit(resolve, 평균). blit 은 가위를 따르므로 전체로, 색 쓰기 마스크도 열어 둠
        //    (GL 판과 같은 조심). 칸마다 읽기 버퍼와 결과 FBO 의 그리기 버퍼(그 칸만, 나머지 GL_NONE)를 바꿉니다. 같은 크기·포맷이라 NEAREST
        if(rp->resolveFbo) {
            glScissor(0, 0, GLsizei(o.width), GLsizei(o.height));
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rp->fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->resolveFbo);
            GLenum drawBuffers[TargetLayout::MAX_COLOR_TARGETS]{};
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                if(o.color[i].store != StoreOp::STORE) continue;
                for(uint32_t k = 0; k < rp->colorCount; ++k) drawBuffers[k] = k == i ? GL_COLOR_ATTACHMENT0 + i : GL_NONE;
                glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
                glDrawBuffers(GLsizei(i + 1), drawBuffers);
                glBlitFramebuffer(0, 0, GLint(o.width), GLint(o.height), 0, 0, GLint(o.width), GLint(o.height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
            // 깊이 결과(spec-04q G9b, DepthResolve::SAMPLE_ZERO — blit 은 구현이 고른 표본 하나). 깊이 쓰기 마스크도 열어 둠(색과 같은 조심)
            if(rp->depth) {
                if(!ctx->state.depthWrite || !ctx->stateKnown) {
                    glDepthMask(GL_TRUE);
                    ctx->state.depthWrite = true;
                }
                glBlitFramebuffer(0, 0, GLint(o.width), GLint(o.height), 0, 0, GLint(o.width), GLint(o.height), GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            }
            for(uint32_t k = 0; k < rp->colorCount; ++k) drawBuffers[k] = GL_COLOR_ATTACHMENT0 + k;
            if(rp->colorCount) glDrawBuffers(GLsizei(rp->colorCount), drawBuffers);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            // 결과의 DISCARD 칸은 버림(결과 FBO 가 지금 그리기 묶음). 다시 그리는 FBO 로
            GLenum resultDiscard[TargetLayout::MAX_COLOR_TARGETS]{};
            GLsizei resultDiscardCount = 0;
            for(uint32_t i = 0; i < rp->colorCount; ++i) {
                if(o.color[i].store == StoreOp::DISCARD) resultDiscard[resultDiscardCount++] = GL_COLOR_ATTACHMENT0 + i;
            }
            if(resultDiscardCount) glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, resultDiscardCount, resultDiscard);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
        }

        // 5. 버림: StoreOp::DISCARD 인 것(MSAA 면 그리는 FBO 의 keepSamples 없는 본체)
        GLenum discard[TargetLayout::MAX_COLOR_TARGETS + 1]{};
        GLsizei discardCount = 0;
        for(uint32_t i = 0; i < rp->colorCount; ++i) {
            if(rp->resolveFbo ? !o.color[i].keepSamples : o.color[i].store == StoreOp::DISCARD) discard[discardCount++] = GL_COLOR_ATTACHMENT0 + i;
        }
        if(hasDepthTarget && (rp->resolveFbo ? !o.depth.keepSamples : o.depth.store == StoreOp::DISCARD)) discard[discardCount++] = depthAttachment;
        if(discardCount) glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, discardCount, discard);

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
#if YR_GPU_PROFILE
        // 노드 끝은 오류 확인 앞(spec-29 GT ②c): WebGL 의 glGetError 는 GPU 프로세스까지 동기로 다녀오며 그때까지를 내보내, 뒤 자국이 그 뒤에
        // 오면 경과 시간 질의가 다음 내보내기까지의 CPU 시간을 품음(빈 패스가 0.4 ~ 15 ms, Edge 2026-11-22)
        profileMark.end();
#endif
#ifndef NDEBUG
        for(GLenum e = glGetError(); e != GL_NO_ERROR; e = glGetError()) {
            ++ctx->errors;
            LOGWITH("GLES error after an offscreen pass:", e);
        }
#endif
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8b)
    // =====================================================================
    //
    // 즉시형이라 기록 콜백의 복사가 그대로 GL 호출입니다(복사·읽기 절의 TransferRecording). 컴퓨트가 없어도 돕니다.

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

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer);)
        if(!d->recording) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent() || !t->texture) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        YR_CAPTURE(cap.sent();)
        if(t->mipLevels == 1) return;
        // ES 3.0 에는 텍스처 뷰가 없어 층 범위를 못 고르고 텍스처 통째를 채웁니다(yr_gfx_pass.h). 유닛 0 에 묶어 채우고 그 유닛의 기억을 지움
        if(ctx->activeUnit != 0) {
            glActiveTexture(GL_TEXTURE0);
            ctx->activeUnit = 0;
        }
        glBindTexture(t->target, t->texture);
        glGenerateMipmap(t->target);
        glBindTexture(t->target, 0);
        ctx->bound.textures[0] = 0;
        for(size_t i = 0; i < t->noContent.size(); ++i) if(i % t->mipLevels != 0) t->noContent[i] = 0;
    }

    // 저장 텍스처·저장 버퍼가 없는 백엔드라(복사·읽기 절) 받는 쪽을 만들 수 없어 닿지 않습니다.
    void TransferPass::copy(const Texture&, const CopyTarget&, uint32_t, uint32_t, uint32_t, uint32_t) {
        YR_DEBUG_ALERT("TransferPass::copy: this backend has no storage textures");
    }

    void TransferPass::copy(const StorageBuffer&, const CopyTarget&, uint64_t) {
        YR_DEBUG_ALERT("TransferPass::copy: this backend has no storage buffers");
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
#if YR_GPU_PROFILE
        profileMark.end();   // 노드 끝은 오류 확인 앞(PassGraph::execute 의 까닭)
#endif
#ifndef NDEBUG
        for(GLenum e = glGetError(); e != GL_NO_ERROR; e = glGetError()) {
            ++ctx->errors;
            LOGWITH("GLES error after a transfer node:", e);
        }
#endif
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U5/U12/U15, spec-04f G4c-2)
    // =====================================================================
    //
    // 화면 패스는 기본 프레임버퍼(EGL 표면·캔버스)에 바로 그립니다(사용자 2026-10-24 — 복사 없음). 색 타깃 0 은 RGBA8_UNORM 배치이고,
    // 깊이는 플랫폼이 표면과 함께 만든 D24S8 입니다: 구성 깊이가 D24_UNORM_S8_UINT 이고 sampledAfter 가 아니면 그것을 쓰고, 아니면 알리고 깊이 없이
    // 그립니다(targetLayout 도 NONE). 색 타깃 0 의 StoreOp::DISCARD 는 표시할 내용이라 무시하고, 깊이의 DISCARD 는 표시 전에 버립니다.
    // 표면 프리로테이션은 시스템이 하고(rotationQuarters 0), 크기는 표면 크기를 매 프레임 비교해 잡습니다.
    // 메인 창이 아닌 창은 그리지 않습니다(android 는 창이 하나, WebGL 은 캔버스 사이에 리소스를 나눌 수 없음).

    namespace {
        struct PresentData {
            RenderPass screen;               // 화면 패스(fbo 0 인 RenderPassObject)
            uint32_t width = 0, height = 0;
            uint32_t screenOptionsVersion = 0;
            uint32_t surfaceGeneration = 0;  // 스왑 간격을 마지막으로 넣은 표면 세대(GLPlatform::present)
            int interval = -1;               // 마지막으로 넣은 스왑 간격(-1 = 아직)
            bool warned = false;             // 메인 창이 아니라는 알림을 냈음
            /// 구성의 표본 수를 화면 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;
        };

        constexpr TextureFormat SCREEN_FORMAT = TextureFormat::RGBA8_UNORM;
        constexpr TextureFormat SCREEN_DEPTH_FORMAT = TextureFormat::D24_UNORM_S8_UINT;
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 제출 순서가 곧 동기화라 비어 있습니다 ----
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    void PresentGraph::createSwapchain() {}   // 기본 프레임버퍼가 표면과 함께 있고, 화면 패스는 첫 execute 가 만듦

    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        auto p = static_cast<PresentData*>(data);
        if(!p) {
            p = new PresentData;
            data = p;
        }
        if(!ctx) { status = reclaimed ? SurfaceStatus::DEVICE_LOST : SurfaceStatus::LOST; return; }
        if(!GLPlatform::surfaceUsable(w, h)) { status = SurfaceStatus::LOST; return; }   // android TERM_WINDOW ~ INIT_WINDOW, 웹 컨텍스트 소실
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        if(detail::WindowInternal::value(w) != detail::WindowInternal::value(Window::getMainWindow())) {
            if(!p->warned) LOGWITH("GLES/WebGL draws only to the main window; this window stays blank");
            p->warned = true;
            status = SurfaceStatus::LOST;
            return;
        }
        if(h.width <= 0 || h.height <= 0) { status = SurfaceStatus::MINIMIZED; return; }
        const uint32_t width = uint32_t(h.width), height = uint32_t(h.height);

        // ---- 화면 패스: 크기·구성이 바뀌었으면 새로. 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다(GPU 객체 없음) ----
        if(!p->screen || !static_cast<RenderPassObject*>(p->screen.get())->isCurrent() || p->width != width || p->height != height
            || p->screenOptionsVersion != passOptionsVersion) {
            p->screen = RenderPass{};
            p->width = width;
            p->height = height;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 표면, 색 타깃 0 은 기본 프레임버퍼, 1~3 은 없음. 깊이는 D24S8(샘플링하지 않음)만 기본 프레임버퍼의 것을 씀
            auto sp = makeUnique<RenderPassObject>();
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
            if(dt.format != TextureFormat::NONE && (dt.format != SCREEN_DEPTH_FORMAT || dt.sampledAfter || dt.copySource
                || static_cast<uint32_t>(dt.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(dt.store) > static_cast<uint32_t>(StoreOp::DISCARD))) {
                YR_DEBUG_ALERT("the GLES/WebGL screen pass supports only a non-sampled D24_UNORM_S8_UINT depth target; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            // 표본 수(spec-04q G9a): EGL·캔버스의 다중 표본 표면이 아니라(표면을 다시 만들지 않게) 다중 표본 렌더버퍼 FBO 에 그리고
            // 표시 전에 기본 프레임버퍼로 blit(resolve)합니다. 다중 표본 blit 은 두 쪽 포맷이 같아야 해서 색 렌더버퍼는 기본 프레임버퍼의
            // 알파 유무를 따릅니다(android EGL 설정·WebGL alpha 끔 → RGB8). 깊이는 FBO 의 D24S8 렌더버퍼이고 기본 프레임버퍼의 깊이는 쓰지 않습니다.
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
            if(o.sampleCount > 1 && dt.format != TextureFormat::NONE && (dt.load == LoadOp::LOAD || dt.store == StoreOp::STORE)) {
                YR_DEBUG_ALERT("the depth target of a multisampled screen pass must be DISCARD without LOAD; drawing without depth");
                dt.format = TextureFormat::NONE;
            }
            sp->layout.samples = o.sampleCount;
            p->screenUnsupported = o.sampleCount > 1 && (!Graphics::supportsFormat(SCREEN_FORMAT, FormatUsage::COLOR_TARGET, o.sampleCount)
                || (dt.format != TextureFormat::NONE && !Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, o.sampleCount)));
            if(p->screenUnsupported) {
                LOGWITH("The device does not support", o.sampleCount, "samples for the screen pass; clearing and presenting without the recorder");
                o.sampleCount = 1;
            }
            if(o.sampleCount > 1) {
                while(glGetError() != GL_NO_ERROR) {}
                if(ctx->drawFbo != 0) {
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                    ctx->drawFbo = 0;
                }
                GLint alphaBits = 0;
                glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_BACK, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &alphaBits);
                glGenFramebuffers(1, &sp->fbo);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sp->fbo);
                const bool screenDepth = dt.format != TextureFormat::NONE;
                for(uint32_t i = 0; i < (screenDepth ? 2u : 1u); ++i) {
                    const bool isDepth = i == 1;
                    auto body = makeUnique<TextureObject>();
                    body->width = width;
                    body->height = height;
                    glGenRenderbuffers(1, &body->renderbuffer);
                    glBindRenderbuffer(GL_RENDERBUFFER, body->renderbuffer);
                    glRenderbufferStorageMultisample(GL_RENDERBUFFER, GLsizei(o.sampleCount), isDepth ? GL_DEPTH24_STENCIL8 : alphaBits > 0 ? GL_RGBA8 : GL_RGB8,
                        GLsizei(width), GLsizei(height));
                    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, isDepth ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, body->renderbuffer);
                    body->generation = ctx->generation;
                    ctx->live.link(body.get());
                    (isDepth ? sp->msaaDepth : sp->msaaColors[0]) = Texture(body.release());
                }
                glBindRenderbuffer(GL_RENDERBUFFER, 0);
                const GLenum err = glGetError();
                const GLenum fbStatus = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                if(err != GL_NO_ERROR || fbStatus != GL_FRAMEBUFFER_COMPLETE) {   // 다음 프레임에 다시 시도. 만든 것은 소멸자가 놓음
                    LOGWITH("Failed to create the multisampled screen pass: GL error", err, "framebuffer status", fbStatus);
                    p->width = 0;
                    status = SurfaceStatus::LOST;
                    return;
                }
            }
            sp->screen = true;
            sp->colorCount = 1;
            sp->layout.color[0] = SCREEN_FORMAT;
            sp->layout.depthStencil = dt.format;
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        auto rp = static_cast<RenderPassObject*>(p->screen.get());
        const RenderPassCreationOptions& o = rp->options;
        const bool hasDepth = o.depth.format != TextureFormat::NONE;
        const bool msaa = rp->fbo != 0;   // MSAA 화면 패스: 다중 표본 FBO(첨부 이름은 GL_COLOR_ATTACHMENT0·GL_DEPTH_STENCIL_ATTACHMENT)

        // 패스 열기: 오프스크린 패스(PassGraph::execute)와 같습니다. 기본 프레임버퍼의 첨부 이름은 GL_COLOR·GL_DEPTH·GL_STENCIL
        if(ctx->drawFbo != rp->fbo) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rp->fbo);
            ctx->drawFbo = rp->fbo;
        }
        glViewport(0, 0, GLsizei(width), GLsizei(height));
        glScissor(0, 0, GLsizei(width), GLsizei(height));
        GLenum dontCare[3]{};
        GLsizei dontCareCount = 0;
        // 색 지우기는 색 쓰기 마스크를 따르므로 열어 둠(전역 함수가 모든 타깃에 넣음)
        {
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
        }
        if(o.color[0].load == LoadOp::CLEAR) glClearBufferfv(GL_COLOR, 0, o.color[0].clear);
        else if(o.color[0].load == LoadOp::DONT_CARE) dontCare[dontCareCount++] = msaa ? GL_COLOR_ATTACHMENT0 : GL_COLOR;
        if(hasDepth && o.depth.load == LoadOp::CLEAR) {
            if(!ctx->state.depthWrite || !ctx->stateKnown) {
                glDepthMask(GL_TRUE);
                ctx->state.depthWrite = true;
            }
            if(ctx->state.stencil[0].writeMask != 0xffffffffu || !ctx->stateKnown) {   // 스텐실 지우기는 앞면 쓰기 마스크를 따름
                glStencilMaskSeparate(GL_FRONT, 0xffffffffu);
                ctx->state.stencil[0].writeMask = 0xffffffffu;
            }
            glClearBufferfi(GL_DEPTH_STENCIL, 0, o.depth.clearDepth, GLint(o.depth.clearStencil));
        }
        else if(hasDepth && o.depth.load == LoadOp::DONT_CARE) {
            if(msaa) dontCare[dontCareCount++] = GL_DEPTH_STENCIL_ATTACHMENT;
            else {
                dontCare[dontCareCount++] = GL_DEPTH;
                dontCare[dontCareCount++] = GL_STENCIL;
            }
        }
        if(dontCareCount) glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, dontCareCount, dontCare);

#if YR_GPU_PROFILE
        // 화면 노드: 패스를 열고 지운 뒤 ~ 표시 앞(GLES/WebGL 은 주 창만 그림). 앞 자국 자리는 PassGraph::execute 의 까닭과 같음
        const GpuProfileHooks* gp = detail::gpuProfileHooks();
        const uint32_t profileNode = gp && gp->open ? gp->open(GPU_PROFILE_IMMEDIATE, GpuProfileKind::PRESENT, debugName()) : GPU_PROFILE_NONE;
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(GPU_PROFILE_IMMEDIATE, profileNode, false);
        if(gp) detail::gpuProfileLabelBegin(GPU_PROFILE_IMMEDIATE, debugName(), GpuProfileKind::PRESENT);   // 패스 표시(③c)
        rp->profile.start(profileNode);
#endif
        // 기록 콜백. 없으면 지우기만 하고 표시
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
        rp->beginRecording();
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->endRecording();
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   detail::gpuCaptureNodeClose(captureNode);)

        // 패스 닫기: 깊이의 StoreOp::DISCARD 는 표시 전에 버림(색은 표시할 내용). MSAA 면 본체 → 기본 프레임버퍼로 resolve(가위·색 쓰기
        // 마스크를 열고) 뒤 본체·깊이를 모두 버리고 기본 프레임버퍼로 돌아갑니다(GLPlatform::present 가 그쪽을 표시)
        if(msaa) {
            glScissor(0, 0, GLsizei(width), GLsizei(height));
            bool open = ctx->stateKnown;
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) open = open && ctx->state.blend[i].writeMask == COLOR_WRITE_ALL;
            if(!open) {
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rp->fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            ctx->drawFbo = 0;
            glBlitFramebuffer(0, 0, GLint(width), GLint(height), 0, 0, GLint(width), GLint(height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            const GLenum bodies[2] = { GL_COLOR_ATTACHMENT0, GL_DEPTH_STENCIL_ATTACHMENT };
            glInvalidateFramebuffer(GL_READ_FRAMEBUFFER, hasDepth ? 2 : 1, bodies);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            const GLenum screenDepthStencil[2] = { GL_DEPTH, GL_STENCIL };   // 기본 프레임버퍼의 깊이는 쓰지 않았음
            glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 2, screenDepthStencil);
        }
        else if(hasDepth && o.depth.store == StoreOp::DISCARD) {
            const GLenum depthStencil[2] = { GL_DEPTH, GL_STENCIL };
            glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 2, depthStencil);
        }
#if YR_GPU_PROFILE
        if(gp) detail::gpuProfileLabelEnd(GPU_PROFILE_IMMEDIATE);
        if(profileNode != GPU_PROFILE_NONE) gp->stamp(GPU_PROFILE_IMMEDIATE, profileNode, true);   // 오류 확인 앞(PassGraph::execute 의 까닭)
#endif
#ifndef NDEBUG
        for(GLenum e = glGetError(); e != GL_NO_ERROR; e = glGetError()) {
            ++ctx->errors;
            LOGWITH("GLES error after the screen pass:", e);
        }
#endif
        status = GLPlatform::present(w, h, &p->surfaceGeneration, &p->interval);
        if(status == SurfaceStatus::DEVICE_LOST) detail::reportDeviceLost("eglSwapBuffers", 0);   // EGL_CONTEXT_LOST 만(표면 실패는 아님)
    }

    TargetLayout PresentGraph::targetLayout() const {
        TargetLayout t;
        t.color[0] = ctx ? SCREEN_FORMAT : TextureFormat::NONE;
        const RenderPassCreationOptions::DepthTarget& dt = passOptions->depth;
        t.depthStencil = dt.format == SCREEN_DEPTH_FORMAT && !dt.sampledAfter && !dt.copySource ? SCREEN_DEPTH_FORMAT : TextureFormat::NONE;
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
    // 저수준 접근 (spec-04l G6b, yr_gfx_gles_lowlevel.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 이름을 그대로 돌려줍니다. 즉시형이라 잊기는 기억만 지웁니다. 프로그램·VAO·그리기 FBO·활성 유닛은 엔진이 리소스를
    // 만든 뒤 되돌릴 때도 쓰는 값이라(지운 값으로 두면 엉뚱한 것을 되돌림) GL 에서 지금 값을 읽어 맞춥니다.

    void GfxLowLevel::forgetState() {
        YR_GFX_TICK_ONLY();
        if(!ctx) return;
        yr::fill(ctx->bound.ubos.begin(), ctx->bound.ubos.end(), 0);
        yr::fill(ctx->bound.uboOffsets.begin(), ctx->bound.uboOffsets.end(), 0);
        yr::fill(ctx->bound.textures.begin(), ctx->bound.textures.end(), 0);
        yr::fill(ctx->bound.samplers.begin(), ctx->bound.samplers.end(), 0);
        ctx->stateKnown = false;
        GLint v = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &v);
        ctx->program = GLuint(v);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &v);
        ctx->vao = GLuint(v);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &v);
        ctx->drawFbo = GLuint(v);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &v);
        ctx->activeUnit = GLuint(v) - GL_TEXTURE0;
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
        if(!p->colors[i]) { YR_DEBUG_ALERT("GfxLowLevel::getColorTexture: the screen pass draws to the default framebuffer"); return 0; }
        return static_cast<const TextureObject*>(p->colors[i].get())->texture;
    }

    GLuint GfxLowLevel::getDepthTexture(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return 0; }
        if(!p->depth) { YR_DEBUG_ALERT("GfxLowLevel::getDepthTexture: the pass has no depth texture"); return 0; }
        return static_cast<const TextureObject*>(p->depth.get())->texture;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->recording) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        // FBO 는 엔진이 패스를 열 때 한 번만 묶으므로 여기서 다시 묶음
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->fbo);
        ctx->drawFbo = p->fbo;
    }

    GLuint GfxLowLevel::getBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->buffer;
    }

    GLuint GfxLowLevel::getIndexBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexBuffer;
    }

    GLuint GfxLowLevel::getBuffer(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return 0; }
        return b->buffer;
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

    GLint GfxLowLevel::getUniformPoint(const Pipeline& pipeline, uint32_t set, bool dynamic, uint32_t index) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        for(const UboBinding& u : p->ubos) {
            if(u.set == set && u.dynamic == dynamic && u.index == index) return GLint(u.point);
        }
        return -1;
    }

    GLint GfxLowLevel::getTextureUnit(const Pipeline& pipeline, uint32_t set, uint32_t textureIndex) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return -1; }
        for(const UnitBinding& u : p->units) {
            if(!u.input && u.textureSet == set && u.textureIndex == textureIndex) return GLint(u.unit);
        }
        return -1;
    }
}

// =====================================================================
// 렌더 패스 사슬·서브패스 노드 (spec-06f S7a, 엮기는 S7 뒤 GLES fetch)
// =====================================================================
//
// 엮인 판(chainMerges — 시험용 YR_CHAIN_FETCH=1 일 때만(기본 끔: S23 Adreno 740 에서 폴백보다 14~16% 느렸음, spec-06f), EXT_shader_framebuffer_fetch·
// 타깃별 블렌드/마스크, 깊이 입력이 있으면 ARM_shader_framebuffer_fetch_depth_stencil 도, YR_CHAIN_UNMERGED 가 아님): 사슬 첨부를 전부 COLOR_ATTACHMENT<a>·깊이로 붙인 FBO 하나(ChainObject::fbo)를 서브패스 패스들이 같이 쓰고,
// 서브패스를 열 때 그리기 버퍼를 그 서브패스가 쓰거나 읽는 칸으로 바꿉니다(나머지 GL_NONE). 입력은 셰이더의 fetch 판(ESSL_FETCH —
// 색은 inout location a, 깊이는 gl_LastFragDepthARM)이 같은 픽셀을 읽고, 입력만 하는 칸은 파이프라인이 블렌드·쓰기를 끕니다(타깃별 상태).
// 깊이를 붙이지 않는 서브패스(입력·없음)의 파이프라인은 깊이·스텐실 시험을 끕니다. 불러오기·저장은 아래 폴백과 같은 규칙(입력도 쓰임으로
// 셈)이라 첫 쓰임에 지우고 마지막 쓰임 뒤 버림(glInvalidateFramebuffer) — FBO 를 바꾸지 않으므로 타일 GPU 가 서브패스 사이에 내보내지 않습니다.
// 폴백(그 밖): 엮지 않습니다. 첨부는 텍스처이고, 서브패스마다 패스 하나(passes[k])를
// 사슬의 내부 노드(nodes[k])가 패스 노드 실행 그대로 돕니다. 서브패스 패스의 FBO 에는 그 서브패스가 쓰는 첨부만 COLOR_ATTACHMENT<a> 로
// 붙고(glDrawBuffers 의 i 번째 = COLOR_ATTACHMENTi 또는 GL_NONE 이라 칸 = 첨부 번호 = 셰이더 출력 location), 불러오기·저장은
//   처음 쓰는(앞 서브패스가 쓰지도 읽지도 않은) 서브패스: 사슬의 load / 그 뒤: LOAD
//   뒤 서브패스가 쓰지도 읽지도 않는 마지막 서브패스: 사슬의 store(sampledAfter 면 STORE) / 그 앞: STORE
// 입니다(쓰지 않는 칸은 LOAD·STORE 라 패스 노드가 건드리지 않음). 입력으로 읽는 첨부는 텍스처 유닛(셰이더의 텍스처 판 — 같은 픽셀
// texelFetch, 입력만 하는 첨부의 기본 샘플러는 NEAREST 라 거르지 않는 포맷도 완전함)이고, FBO 를 바꾸는 것만으로 앞 서브패스가 그린 것을 읽습니다.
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
        bool ChainObject::takeBody(GLObject* o) {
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
        if(layout.samples > 1) {   // 사슬 MSAA(spec-04q G9c) — GfxFeature::CHAIN_MULTISAMPLE 거짓
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CHAIN_MULTISAMPLE);
            return {};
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

        // ---- 첨부 이미지: 텍스처 객체(밉 1). 묶은 유닛 0 은 기억을 지웁니다(createRenderPass 와 같음) ----
        while(glGetError() != GL_NO_ERROR) {}
        if(ctx->activeUnit != 0) {
            glActiveTexture(GL_TEXTURE0);
            ctx->activeUnit = 0;
        }
        ctx->bound.textures[0] = 0;
        const ChainObject* const revived = revivingChain;   // 되살리는 사슬(spec-62): 첨부 텍스처는 이미 제자리에서 살아났음
        for(uint32_t a = 0; a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            const TextureFormat format = isDepth ? dt.format : o.color[a].format;
            if(format == TextureFormat::NONE) continue;
            if(revived) {
                (isDepth ? c->depth : c->colors[a]) = isDepth ? revived->depth : revived->colors[a];
                continue;
            }
            const bool sampledAfter = isDepth ? dt.sampledAfter : o.color[a].sampledAfter;
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->sampled = sampledAfter;
            t->engineFormat = format;
            if(sampledAfter || ((inputs >> a) & 1u)) {
                SamplerCreationOptions so;
                // 입력으로 읽는 첨부(sampledAfter 여도): 기본 샘플러는 입력 첨부 짝(샘플러 없음)이 쓰므로 NEAREST — LINEAR 면 거를 수 없는 포맷(D32_FLOAT
                // 깊이 등)이 불완전 텍스처라 texelFetch 가 0 을 읽음(S23 Adreno gles3 에서 sampledAfter 깊이 입력 사슬의 조명이 통째로 빠지던 것, 2026-11-21)
                if(!sampledAfter || ((inputs >> a) & 1u)) {   // 입력만·입력: texelFetch 라 거르지 않음(거를 수 없는 포맷도 완전한 텍스처)
                    so.magFilter = Filter::NEAREST;
                    so.minFilter = Filter::NEAREST;
                    so.mipFilter = Filter::NEAREST;
                }
                t->defaultSampler = Graphics::createSampler(so);
                if(!t->defaultSampler) {   // 결과는 createSampler 가 남김
                    glBindTexture(GL_TEXTURE_2D, 0);
                    return {};
                }
            }
            glGenTextures(1, &t->texture);
            glBindTexture(GL_TEXTURE_2D, t->texture);
            glTexStorage2D(GL_TEXTURE_2D, 1, toGLFormat(format).internal, GLsizei(o.width), GLsizei(o.height));
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(0);
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            (isDepth ? c->depth : c->colors[a]) = Texture(t.release());
        }
        glBindTexture(GL_TEXTURE_2D, 0);

        // ---- 되살린 첨부는 내용이 없음: 이어 그리는(LOAD) 사슬도, 입력으로 먼저 읽는 서브패스도 지움 값에서 시작하게 지금 모두 지움.
        //      첨부마다 잠시 붙인 FBO 로. 지우기는 가위·쓰기 마스크를 따르므로 엶(PassGraph::execute 와 같음) ----
        if(revived) {
            GLuint fbo = 0;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            glScissor(0, 0, GLsizei(o.width), GLsizei(o.height));
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            for(uint32_t i = 0; i < MAX_COLOR; ++i) ctx->state.blend[i].writeMask = COLOR_WRITE_ALL;
            glDepthMask(GL_TRUE);
            ctx->state.depthWrite = true;
            glStencilMaskSeparate(GL_FRONT, 0xffffffffu);
            ctx->state.stencil[0].writeMask = 0xffffffffu;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                if(!c->colors[a]) continue;
                auto t = static_cast<TextureObject*>(c->colors[a].get());
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->texture, 0);
                const ShaderBaseType bt = formatBaseType(t->engineFormat);
                if(bt == ShaderBaseType::UINT) glClearBufferuiv(GL_COLOR, 0, o.color[a].clearUint);
                else if(bt == ShaderBaseType::INT) {
                    GLint v[4];
                    std::memcpy(v, o.color[a].clearUint, sizeof(v));
                    glClearBufferiv(GL_COLOR, 0, v);
                }
                else glClearBufferfv(GL_COLOR, 0, o.color[a].clear);
                t->noContent.clear();
            }
            if(hasDepth) {
                auto t = static_cast<TextureObject*>(c->depth.get());
                const bool stencil = hasStencil(dt.format);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t->texture, 0);
                if(stencil) glClearBufferfi(GL_DEPTH_STENCIL, 0, dt.clearDepth, GLint(dt.clearStencil));
                else glClearBufferfv(GL_DEPTH, 0, &dt.clearDepth);
                t->noContent.clear();
            }
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
            glDeleteFramebuffers(1, &fbo);
        }

        // ---- 엮음(절 머리 "엮인 판"): 사슬 첨부를 전부 붙인 FBO 하나 ----
        c->merged = chainMerges(layout);
        if(c->merged) {
            glGenFramebuffers(1, &c->fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, c->fbo);
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                if(!c->colors[a]) continue;
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + a, GL_TEXTURE_2D, static_cast<TextureObject*>(c->colors[a].get())->texture, 0);
            }
            if(hasDepth) {
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, hasStencil(dt.format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                    static_cast<TextureObject*>(c->depth.get())->texture, 0);
            }
            GLenum all[MAX_COLOR]{};
            GLsizei allCount = 0;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                all[a] = c->colors[a] ? GL_COLOR_ATTACHMENT0 + a : GL_NONE;
                if(c->colors[a]) allCount = GLsizei(a + 1);
            }
            if(allCount) glDrawBuffers(allCount, all);
            const GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
            if(status != GL_FRAMEBUFFER_COMPLETE) {
                LOGWITH("GLES framebuffer incomplete (merged render pass chain):", status);
                detail::setGfxResult(GfxResult::BACKEND_ERROR, int64_t(status));
                return {};
            }
        }

        // ---- 서브패스마다 패스: 그 서브패스가 쓰는 첨부만 붙인 FBO(엮였으면 사슬 FBO), 불러오기·저장은 절 머리의 규칙 ----
        for(uint32_t k = 0; c->merged && k < layout.subpassCount; ++k) {
            const detail::ChainLayout::Subpass& sp = layout.subpasses[k];
            uint32_t earlier = 0, later = 0;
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
            p->fbo = c->fbo;
            p->chainSharedFbo = true;
            const uint32_t uses = sp.colorMask | sp.inputMask;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                p->chainDrawBuffers[a] = GL_NONE;
                if(!((uses >> a) & 1u)) {   // 쓰지도 읽지도 않는 칸: 그리기 버퍼 GL_NONE, 지우지도 버리지도 않게
                    ct.load = LoadOp::LOAD;
                    ct.store = StoreOp::STORE;
                    continue;
                }
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                ct.store = ((later >> a) & 1u) || ct.sampledAfter ? StoreOp::STORE : o.color[a].store;
                p->chainDrawBuffers[a] = GL_COLOR_ATTACHMENT0 + a;   // 입력만 하는 칸도(inout 이 읽음 — 쓰기는 파이프라인이 막음)
                p->chainDrawCount = GLsizei(a + 1);
            }
            if(p->chainDrawCount == 0) {
                p->chainDrawBuffers[0] = GL_NONE;
                p->chainDrawCount = 1;
            }
            p->options.depth = dt;
            p->depth = c->depth;
            if(sp.depth != SubpassDepth::NONE) {
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
            }
            else {
                p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = StoreOp::STORE;
            }
            p->chainDepth = sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY;
            p->colorCount = MAX_COLOR;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->chain = c.get();
            p->chainWrites = sp.colorMask;
            p->generation = ctx->generation;
            ctx->live.link(p.get());
            c->passes[k] = RenderPass(p.release());
            c->nodes[k] = makeUnique<ChainPassGraph>(c->passes[k]);
        }
        for(uint32_t k = 0; !c->merged && k < layout.subpassCount; ++k) {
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
            glGenFramebuffers(1, &p->fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, p->fbo);
            GLenum drawBuffers[MAX_COLOR]{};
            GLsizei drawCount = 0;
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                if(!((sp.colorMask >> a) & 1u)) {   // 쓰지 않는 칸: 패스 노드가 지우지도 버리지도 않게
                    ct.load = LoadOp::LOAD;
                    ct.store = StoreOp::STORE;
                    continue;
                }
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                ct.store = ((later >> a) & 1u) || ct.sampledAfter ? StoreOp::STORE : o.color[a].store;
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + a, GL_TEXTURE_2D,
                    static_cast<TextureObject*>(c->colors[a].get())->texture, 0);
                drawBuffers[a] = GL_COLOR_ATTACHMENT0 + a;
                drawCount = GLsizei(a + 1);
            }
            p->options.depth = dt;
            p->depth = c->depth;
            if(sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY) {   // 깊이 입력(INPUT)은 붙이지 않고 텍스처로 읽음
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, hasStencil(dt.format) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                    static_cast<TextureObject*>(c->depth.get())->texture, 0);
                p->chainDepth = true;
            }
            else {
                p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = StoreOp::STORE;
            }
            if(drawCount) glDrawBuffers(drawCount, drawBuffers);
            else {
                const GLenum none = GL_NONE;
                glDrawBuffers(1, &none);
            }
            const GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->drawFbo);
            if(status != GL_FRAMEBUFFER_COMPLETE) {   // 포맷 조합은 위에서 봤으므로 드라이버 사정입니다(만든 것은 p·c 가 놓음)
                LOGWITH("GLES framebuffer incomplete (render pass chain subpass", k, "):", status);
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
        return c->colors[i];
    }

    Texture RenderPassChain::depthTarget() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c || !c->options.depth.sampledAfter) return {};
        return c->depth;
    }

    bool RenderPassChain::merged() const {
        auto c = static_cast<const ChainObject*>(get());
        if(!c) { YR_DEBUG_ALERT("empty RenderPassChain handle"); return false; }
        return c->merged;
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
        ctx->profileSubpassName = debugName();   // GPU 측정: 안쪽 패스(PassGraph::execute)가 FBO 를 묶은 뒤 이 이름으로 잼(GT ②b)
#endif
        YR_CAPTURE(ctx->captureSubpassNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::SUBPASS, debugName(), false);)
#if YR_GPU_CAPTURE
        if(subpass == 0) c->captureNode = nullptr;
        if(detail::gpuCaptureWants(ctx->captureSubpassNode)) {
            c->captureNode = ctx->captureSubpassNode;
            c->captureEpoch = detail::gpuCaptureEpoch();
        }
#endif
        c->runSubpass(subpass, recorder);
        YR_CAPTURE(if(c->next == 0) captureChainContents(c);)
        YR_CAPTURE(detail::gpuCaptureNodeClose(ctx->captureSubpassNode); ctx->captureSubpassNode = nullptr;)
#if YR_GPU_PROFILE
        ctx->profileSubpassName = nullptr;
#endif
    }

    // ---- 되살리기 (spec-62 3·4단계) ----
    // Vulkan 과 같은 꼴입니다(그쪽 머리말). 다른 자원 없이 만들 수 있는 것은 reviveGraphicsObjects 가, 다른 자원을 든 것은 그 자원이 모두
    // 살아난 뒤 reviveResourceSets 가 제자리에 다시 만듭니다. GPU 가 쓴 내용은 돌아오지 않습니다(TextureObject::noContent).

    bool detail::isLostObject(const GfxObject* o) noexcept { return o && !static_cast<const GLObject*>(o)->isCurrent(); }

    bool detail::moveIntoLost(GfxObject* lostObject, GfxObject* freshObject) {
        auto l = static_cast<GLObject*>(lostObject), f = static_cast<GLObject*>(freshObject);
        if(!l || !f || !ctx || l->isCurrent() || !f->isCurrent() || f->refs != 1 || !l->takeBody(f)) return false;
        ctx->live.revive(l, lost, ctx->generation);
        return true;
    }

    void detail::reviveGraphicsObjects() {
        if(!ctx || !lost.head) return;
        Array<GLObject*> todo;   // 되살리면 목록에서 빠지므로 먼저 모음
        // 1. CPU 사본이 있는 버퍼.
        for(GLObject* o = lost.head; o; o = o->liveNext) {
            auto b = dynamic_cast<BufferObject*>(o);
            if(b && !b->shadow.empty()) todo.pushBack(o);
        }
        for(GLObject* o : todo) {
            auto b = static_cast<BufferObject*>(o);
            const GLenum usage = b->fixed ? GL_STATIC_DRAW : GL_DYNAMIC_DRAW;
            const size_t indexBytes = size_t(b->indexSize) * b->indexCapacity, bytes = b->shadow.size() - indexBytes;
            while(glGetError() != GL_NO_ERROR) {}
            glGenBuffers(1, &b->buffer);
            glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
            glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(bytes), b->shadow.data(), usage);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
            if(indexBytes) {   // 인덱스 버퍼는 인덱스 자리에만 묶을 수 있음(createMesh 주석)
                glGenBuffers(1, &b->indexBuffer);
                if(ctx->vao != 0) glBindVertexArray(0);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->indexBuffer);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indexBytes), b->shadow.data() + bytes, usage);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
                if(ctx->vao != 0) glBindVertexArray(ctx->vao);
            }
            const GLenum err = glGetError();
            if(err != GL_NO_ERROR) {
                b->releaseGpu();
                setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
                continue;
            }
            ctx->live.revive(o, lost, ctx->generation);
        }
        // 2. 샘플러. 옵션이 같은 잃은 것이 여럿일 수 있어, 있는 것을 돌려받지 않게 합치기 표를 잠시 비웁니다.
        todo.clear();
        for(GLObject* o = lost.head; o; o = o->liveNext) if(dynamic_cast<SamplerObject*>(o)) todo.pushBack(o);
        Array<GLObject*> table;
        table.swap(ctx->samplers);
        for(GLObject* o : todo) {
            const Sampler fresh = Graphics::createSampler(static_cast<SamplerObject*>(o)->options);
            if(fresh && moveIntoLost(o, fresh.get())) table.pushBack(o);
        }   // fresh 는 놓이며 표에서 스스로 빠짐
        table.swap(ctx->samplers);
        // 3. 재료가 있는 것.
        for(int order = 0; order < GfxRecipe::ORDERS; ++order) {
            todo.clear();
            for(GLObject* o = lost.head; o; o = o->liveNext) if(o->recipe && o->recipe->order == order) todo.pushBack(o);
            for(GLObject* o : todo) {
                if(!o->recipe->remake(o)) continue;
                auto t = dynamic_cast<TextureObject*>(o);
                if(t && t->renderTarget) t->noContent.assign(size_t(t->layers) * t->mipLevels, 1);
            }
        }
    }

    void detail::reviveResourceSets() {
        if(!ctx || !lost.head) return;
        Array<GLObject*> todo;
        // 1. 렌더 패스(텍스처 타깃은 주인이 다시 채울 수 있음)·사슬. 화면 패스는 화면 노드가 스스로, 사슬의 서브패스는 사슬과 함께.
        for(GLObject* o = lost.head; o; o = o->liveNext) {
            if(auto p = dynamic_cast<RenderPassObject*>(o)) {
                bool ok = !p->screen && !p->chain && !isLostObject(p->depth.get()) && !isLostObject(p->msaaDepth.get());
                for(uint32_t i = 0; i < p->colorCount; ++i) ok = ok && !isLostObject(p->colors[i].get()) && !isLostObject(p->msaaColors[i].get());
                if(ok) todo.pushBack(o);
            }
            else if(auto c = dynamic_cast<ChainObject*>(o)) {
                bool ok = !isLostObject(c->depth.get());
                for(const Texture& h : c->colors) ok = ok && !isLostObject(h.get());
                if(ok) todo.pushBack(o);
            }
        }
        for(GLObject* o : todo) {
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
        for(GLObject* o = lost.head; o; o = o->liveNext) if(dynamic_cast<CopyTargetObject*>(o)) todo.pushBack(o);
        for(GLObject* o : todo) {
            auto c = static_cast<CopyTargetObject*>(o);
            TextureObject* made = nullptr;
            const GLenum err = c->allocate(&made);
            if(err != GL_NO_ERROR) {
                c->releaseGpu();
                setGfxResult(err == GL_OUT_OF_MEMORY ? GfxResult::OUT_OF_DEVICE_MEMORY : GfxResult::BACKEND_ERROR, int64_t(err));
                continue;
            }
            const bool ok = !made || moveIntoLost(c->texture.get(), made);
            if(made) made->dispose();   // 옮겼으면 빈 껍데기
            if(ok) ctx->live.revive(c, lost, ctx->generation);
        }
        // 3. 세트.
        todo.clear();
        for(GLObject* o = lost.head; o; o = o->liveNext) {
            auto s = dynamic_cast<SetObject*>(o);
            if(!s) continue;
            bool ok = true;
            for(const Array<UniformBuffer>* list : { &s->uniformBuffers, &s->dynamicUniformBuffers }) {
                for(const UniformBuffer& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Array<Texture>* list : { &s->textures, &s->inputAttachments }) {
                for(const Texture& h : *list) ok = ok && !isLostObject(h.get());
            }
            for(const Sampler& h : s->samplers) ok = ok && !isLostObject(h.get());
            if(ok) todo.pushBack(o);
        }
        for(GLObject* o : todo) ctx->live.revive(o, lost, ctx->generation);
    }


#if YR_GPU_PROFILE
    // 디버그 이름(spec-29 GT ③c): 종류마다 지금 있는 원래 핸들. 패스가 만든 타깃 텍스처는 제 이름이 없으면 패스 이름으로.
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
            nameObj(n, GpuDebugObjectType::BUFFER, indexBuffer);
        }
        void SamplerObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SAMPLER, sampler);
        }
        void TextureObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::TEXTURE, texture);
            nameObj(n, GpuDebugObjectType::RENDERBUFFER, renderbuffer);
        }
        void ShaderModuleObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SHADER, shader);
            nameObj(n, GpuDebugObjectType::SHADER, fetchShader);
        }
        void PipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, program);
        }
        void ChainObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
            nameObj(n, GpuDebugObjectType::FRAMEBUFFER, fbo);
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
            nameObj(n, GpuDebugObjectType::TEXTURE, packed);
            nameTarget(texture, n);
        }
    }

    void detail::gfxDebugNameChanged(GfxObject* o) noexcept { static_cast<GLObject*>(o)->applyDebugName(o->debugName.cStr()); }
#endif
}
