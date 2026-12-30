#include "../../core/yr_app.h"
#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"
#include "../../core/yr_gpu_capture.h"
#include "../../core/yr_gpu_profile.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include "../../shaders/yr_shader_blob.h"
#include <webgpu/webgpu.h>
#include "yr_gfx_webgpu.h"   // 저수준 접근(GfxLowLevel)
#include "../yr_gfx_node_data.h"
#include "../yr_gfx_recipe.h"
// 셰이더 resolve 빌트인(spec-04q G9b, src/shaders/gfx)
#include "gfx/msaa_resolve_vert_yrsh.h"
#include "gfx/mipgen_frag_yrsh.h"
#include "gfx/msaa_resolve_color_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_nearest_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_sample0_frag_yrsh.h"
#include "gfx/msaa_resolve_depth_farthest_frag_yrsh.h"
#include <emscripten.h>
#include <emscripten/html5.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include "../../core/yr_unique_ptr.h"
#include "../../core/yr_string.h"
#include "../../core/yr_algorithm.h"
#include "../../core/yr_array.h"

namespace yr {
    const char* backendName() noexcept { return "webgpu"; }
    uint32_t backendShaderTargets() noexcept { return (1u << uint32_t(ShaderTarget::WGSL)); }

    namespace {
        String str(WGPUStringView s) {
            if(!s.data) return {};
            return String(s.data, s.length == WGPU_STRLEN ? std::strlen(s.data) : s.length);
        }

        uint64_t alignUp(uint64_t v, uint64_t a) { return a ? (v + a - 1) / a * a : v; }

        // ---- 리소스 객체 공통 -------------------------------------------------------------------
        //
        // 지연 해제 목록이 없습니다(사용자, 2026-10-25). 마지막 참조가 놓이면 그 자리에서 놓습니다 — 이미 제출한 일이 쓰는 객체는
        // destroy 해도 구현이 그 일이 끝난 뒤 메모리를 회수합니다(사양 Buffer/Texture Destruction). 다만 **아직 제출하지 않은**
        // 인코더가 쓰는 버퍼·텍스처를 destroy 하면 그 Submit 이 검증 오류로 실패하므로(submit 의 "destroyed 가 아님" 조건),
        // 기록 중(노드가 인코더를 연 동안)에는 Release 만 하고 회수는 브라우저 GC 에 맡깁니다. 인코더는 쓴 객체의 참조를 쥡니다.

        struct WebGPUObject : detail::GfxObject {
            WebGPUObject* livePrev = nullptr;   // LiveList
            WebGPUObject* liveNext = nullptr;
            uint32_t generation = 0;            // 만든 디바이스 세대
            UniquePtr<detail::GfxRecipe> recipe;   // 잃은 뒤 다시 만들 재료(spec-62, DeviceLostPolicy::RECREATE 일 때만)

            WebGPUObject() = default;
            virtual ~WebGPUObject() = default;
            /// 파생의 옮기기가 내용만 옮기게 합니다(takeBody): 참조 수·목록 고리·세대·이름은 객체의 신원이라 그대로 둡니다.
            WebGPUObject& operator=(WebGPUObject&&) noexcept { return *this; }
            /// GPU 쪽이 빈(잃은) 이것에 같은 종류의 o 의 내용을 옮기고 o 를 비웁니다(detail::moveIntoLost). 못 옮기는 종류이거나 꼴이 다르면 false.
            virtual bool takeBody(WebGPUObject*) { return false; }
            /// GPU 객체를 놓고 비웁니다. 소멸자가 부르고, 디바이스를 놓을 때 핸들이 살아 있는 객체에도 부릅니다(핸들은 빈 껍데기가 됨).
            virtual void releaseGpu() = 0;
#if YR_GPU_PROFILE
            /// 디버그 이름(spec-29 GT ③c): 지금 있는 원래 핸들 모두에 n 을 닮(종류마다 덮어씀 — 원래 객체가 없는 종류는 그대로).
            virtual void applyDebugName(const char*) {}
#endif
            /// 지금 디바이스의 것인가(아래 ctx 뒤에 정의).
            bool isCurrent() const;
            /// 마지막 참조가 놓였을 때(핸들의 disposeValue). 살아 있는 목록에서 빼고 지웁니다.
            void dispose();
        };

        /// 핸들이 살아 있는 리소스(침입형 양방향 목록). 디바이스를 놓을 때 남은 것의 GPU 쪽을 강제로 놓는 데 씁니다.
        struct LiveList {
            WebGPUObject* head = nullptr;
            uint32_t count = 0;

            void link(WebGPUObject* o) {
                o->livePrev = nullptr;
                o->liveNext = head;
                if(head) head->livePrev = o;
                head = o;
                ++count;
            }
            void unlink(WebGPUObject* o) {
                if(o->livePrev) o->livePrev->liveNext = o->liveNext;
                else head = o->liveNext;
                if(o->liveNext) o->liveNext->livePrev = o->livePrev;
                o->livePrev = o->liveNext = nullptr;
                --count;
            }
            /// o 의 것을 모두 가져옵니다(o 는 빔).
            void take(LiveList& o) {
                if(!o.head) return;
                WebGPUObject* tail = o.head;
                while(tail->liveNext) tail = tail->liveNext;
                tail->liveNext = head;
                if(head) head->livePrev = tail;
                head = o.head;
                count += o.count;
                o = LiveList{};
            }
            /// 잃은 목록 from 의 o 를 지금 디바이스(generation)의 것으로 되돌립니다. GPU 쪽은 이미 다시 만든 뒤여야 합니다.
            void revive(WebGPUObject* o, LiveList& from, uint32_t generation) {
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
        LiveList lostObjects;

        // ---- 바인드 그룹 레이아웃의 텍스처·샘플러 종류 ------------------------------------------
        //
        // WebGPU 는 바인드 그룹 레이아웃에 텍스처의 샘플 종류(float·depth …)와 보기 차원, 샘플러 종류(filtering·comparison)를
        // 정적으로 적어야 하고, 깊이 포맷은 filtering 샘플러와 함께 쓸 수 없습니다(사양 "Depth textures cannot be used with
        // filtering samplers"). Vulkan 에는 이런 구분이 없습니다. 파이프라인 쪽은 셰이더의 WGSL 선언(texture_2d<f32>,
        // texture_depth_2d, sampler_comparison …)에서, 세트 쪽은 실제로 묶은 텍스처·샘플러에서 정하고, 둘이 같아야 함께 씁니다.
        // 깊이는 비교 샘플러(sampler2DShadow → texture_depth_2d + sampler_comparison)로만 읽습니다(사용자, 2026-10-25).
        // WGSL 블롭에는 디스크립터 배열이 없어(G1) 세트 하나에 텍스처·샘플러가 많아야 하나씩이라 세트마다 종류 하나입니다.
        enum class TextureKind : uint8_t {
            NONE,
            FLOAT_2D,
            FLOAT_CUBE,
            DEPTH_2D,
            DEPTH_CUBE,
            /// 정수 텍스처 등 엔진 포맷으로는 채울 수 없는 것.
            OTHER,
            /// 2D 배열(texture_2d_array<f32>). 값은 뒤에 붙여 위 번호(로그)를 지킵니다.
            FLOAT_2D_ARRAY,
            /// 3D(texture_3d<f32>, spec-09b RT3a).
            FLOAT_3D,
            /// 정수 2D(texture_2d<u32>·texture_2d<i32>, spec-04r G10c — textureLoad 만). 2D 밖 정수 텍스처는 OTHER 라 어느 셰이더와도 맞지 않습니다.
            UINT_2D,
            SINT_2D,
            /// 정수 2D 배열(texture_2d_array<u32>) — 스텐실 보기(spec-38 GB④, 큐브의 것도 면 6 층)만 이 종류입니다(정수 포맷 텍스처의 배열은
            /// 아직 OTHER).
            UINT_2D_ARRAY,
        };
        enum class SamplerKind : uint8_t {
            NONE,
            FILTERING,
            COMPARISON,
        };

        /// 세트 하나의 텍스처·샘플러 종류(바인드 그룹 레이아웃 열쇠의 일부). 원소마다입니다: 텍스처·샘플러 변수가 여럿이면(yr_shader_format.h
        /// "바인딩 모델" — 2D·3D·깊이를 한 세트에) 원소마다 종류가 다를 수 있습니다. 배열 하나의 원소끼리는 같은 종류입니다(WGSL 이 풀어도 같은 타입).
        struct SetKinds {
            DeepCopyArray<TextureKind> textures;   // SAMPLED_TEXTURE 원소마다
            DeepCopyArray<SamplerKind> samplers;   // SAMPLER 원소마다
            bool storage3D = false;              // 저장 텍스처가 3D(texture_storage_3d). 세트 안 저장 텍스처는 변수 하나(도구)
            bool inputMultisample = false;       // 입력 첨부가 다중 표본(#pragma yr_input_multisample — texture_multisampled_2d, spec-04q G9c)
            bool operator==(const SetKinds& o) const {
                return textures == o.textures && samplers == o.samplers && storage3D == o.storage3D && inputMultisample == o.inputMultisample;
            }
            bool operator!=(const SetKinds& o) const { return !(*this == o); }
        };

        /// 세트 하나의 바인드 그룹 레이아웃. 바인딩 번호는 타이트 팩 순서(ShaderResourceType 순서)대로 원소마다 하나씩 0, 1, 2, …
        /// 입니다. WebGPU 코어에 디스크립터 배열이 없어 도구가 WGSL 에서 텍스처·샘플러 배열을 원소마다 따로 바인딩으로 풀고 같은 번호를
        /// 매깁니다(yr_shaderc 의 splitArraysForWgsl). 배열이 없으면 타입마다 하나라 타이트 팩 번호와 같습니다. 가시성은 정점|조각|컴퓨트라 같은 열쇠의 세트는 어느 파이프라인에나 맞습니다(사용자 2026-10-25).
        /// 다만 쓰는 저장 버퍼·저장 텍스처는 정점 단계에 보일 수 없어(사양) 그런 세트는 조각|컴퓨트입니다(그래픽스의 저장 쓰기는 어차피 거름).
        struct SetLayoutEntry {
            uint16_t count[SHADER_RESOURCE_TYPE_COUNT]{};   // 열쇠: 타입별 개수(배열 크기, 원소마다 바인딩 하나)
            uint32_t readonlyStorage = 0;                   // 열쇠: 저장 버퍼의 읽기 전용 비트(ShaderSetLayout 과 같음)
            uint8_t storageTextureFormat = 0;               // 열쇠: ShaderImageFormat
            uint8_t storageTextureAccess = 0;               // 열쇠: ShaderStorageAccess
            uint8_t storageArray = 0;                       // 열쇠: 저장 텍스처가 image2DArray(texture_storage_2d_array, spec-04r G10)
            uint8_t sampleType = 0;                         // 열쇠: 샘플 텍스처의 샘플 타입(ShaderBaseType, spec-04r G10c)
            uint32_t depthLoadTextures = 0;                 // 열쇠: texelFetch 만 하는 깊이 자리(unfilterable-float, spec-09c RT4b)
            SetKinds kinds;                                 // 열쇠: 원소마다 텍스처·샘플러 종류, 저장 텍스처 차원
            WGPUBindGroupLayout layout{};
        };

        /// 저장 텍스처 포맷 한정자 → WebGPU 포맷. 없으면 Undefined.
        WGPUTextureFormat toWGPUImageFormat(uint8_t format) {
            constexpr WGPUTextureFormat FORMATS[] = { WGPUTextureFormat_Undefined, WGPUTextureFormat_RGBA8Unorm, WGPUTextureFormat_R8Unorm,
                WGPUTextureFormat_RG8Unorm, WGPUTextureFormat_RGBA16Float, WGPUTextureFormat_R32Float, WGPUTextureFormat_R32Uint,
                WGPUTextureFormat_R32Sint, WGPUTextureFormat_RG32Uint };
            static_assert(std::size(FORMATS) == static_cast<size_t>(ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
            return format < std::size(FORMATS) ? FORMATS[format] : WGPUTextureFormat_Undefined;
        }

        /// 세트 레이아웃·파이프라인 레이아웃 표. 같은 열쇠는 하나만 만들고 디바이스 수명 동안 둡니다(종류가 적어 참조를 세지 않음).
        /// Vulkan 의 같은 이름 표와 같은 자리입니다.
        struct LayoutCache {
            struct PipelineLayoutEntry {
                const SetLayoutEntry* sets[SHADER_SET_COUNT]{};   // 앞에서부터 setCount 개. 선언하지 않은 자리는 빈 레이아웃
                uint32_t setCount = 0;                             // push 가 있으면 SHADER_SET_COUNT(그룹 3 이 push)
                uint32_t pushSize = 0;
                WGPUPipelineLayout layout{};
            };
            Array<UniquePtr<SetLayoutEntry>> sets;
            Array<UniquePtr<PipelineLayoutEntry>> pipelines;

            /// 열쇠 하나의 세트 레이아웃(없으면 만듦). WebGPU 의 생성은 실패해도 오류 객체를 돌려주므로 늘 성공으로 봅니다.
            /// l 에서는 타입별 개수와 저장 리소스 정보만 열쇠로 씁니다(레지스터 칸은 백엔드마다라 보지 않음).
            const SetLayoutEntry* acquireSet(WGPUDevice device, const ShaderSetLayout& l, const SetKinds& kinds) {
                const uint16_t* count = l.count;
                for(const auto& e : sets) {
                    if(e->kinds == kinds && std::memcmp(e->count, count, sizeof(e->count)) == 0
                        && e->readonlyStorage == l.readonlyStorage && e->storageTextureFormat == l.storageTextureFormat
                        && e->storageTextureAccess == l.storageTextureAccess && e->storageArray == l.storageArray && e->sampleType == l.sampleType
                        && e->depthLoadTextures == l.depthLoadTextures) return e.get();
                }
                auto e = makeUnique<SetLayoutEntry>();
                std::memcpy(e->count, count, sizeof(e->count));
                e->readonlyStorage = l.readonlyStorage;
                e->storageTextureFormat = l.storageTextureFormat;
                e->storageTextureAccess = l.storageTextureAccess;
                e->storageArray = l.storageArray;
                e->sampleType = l.sampleType;
                e->depthLoadTextures = l.depthLoadTextures;
                e->kinds = kinds;
                const bool storage3D = kinds.storage3D;
                const bool writes = (count[static_cast<uint32_t>(ShaderResourceType::STATIC_STORAGE)] && !(l.readonlyStorage & 1u))
                    || (count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] && !(l.readonlyStorage & 2u))
                    || (count[static_cast<uint32_t>(ShaderResourceType::STORAGE_TEXTURE)]
                        && l.storageTextureAccess != static_cast<uint8_t>(ShaderStorageAccess::READ_ONLY));
                constexpr WGPUStorageTextureAccess ACCESS[] = { WGPUStorageTextureAccess_ReadWrite, WGPUStorageTextureAccess_ReadOnly,
                    WGPUStorageTextureAccess_WriteOnly };
                static_assert(std::size(ACCESS) == static_cast<size_t>(ShaderStorageAccess::WRITE_ONLY) + 1, "ShaderStorageAccess");
                Array<WGPUBindGroupLayoutEntry> entries;
                uint32_t n = 0;
                for(uint32_t t = 0; t < SHADER_RESOURCE_TYPE_COUNT; ++t) for(uint32_t k = 0; k < count[t]; ++k) {
                    entries.pushBack(WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT);
                    WGPUBindGroupLayoutEntry& b = entries.back();
                    b.binding = n++;
                    b.visibility = (writes ? WGPUShaderStage_None : WGPUShaderStage_Vertex) | WGPUShaderStage_Fragment | WGPUShaderStage_Compute;
                    const ShaderResourceType type = static_cast<ShaderResourceType>(t);
                    if(type == ShaderResourceType::STATIC_UBO || type == ShaderResourceType::DYNAMIC_UBO) {
                        b.buffer.type = WGPUBufferBindingType_Uniform;
                        b.buffer.hasDynamicOffset = type == ShaderResourceType::DYNAMIC_UBO;
                    }
                    else if(type == ShaderResourceType::STATIC_STORAGE || type == ShaderResourceType::DYNAMIC_STORAGE) {
                        const bool readOnly = (l.readonlyStorage & (type == ShaderResourceType::DYNAMIC_STORAGE ? 2u : 1u)) != 0;
                        b.buffer.type = readOnly ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
                        b.buffer.hasDynamicOffset = type == ShaderResourceType::DYNAMIC_STORAGE;
                    }
                    else if(type == ShaderResourceType::STORAGE_TEXTURE) {
                        b.storageTexture.access = l.storageTextureAccess < std::size(ACCESS) ? ACCESS[l.storageTextureAccess] : WGPUStorageTextureAccess_ReadWrite;
                        b.storageTexture.format = toWGPUImageFormat(l.storageTextureFormat);
                        b.storageTexture.viewDimension = storage3D ? WGPUTextureViewDimension_3D
                            : l.storageArray ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D;
                    }
                    else if(type == ShaderResourceType::SAMPLED_TEXTURE) {
                        const TextureKind texture = k < kinds.textures.size() ? kinds.textures[k] : TextureKind::NONE;
                        const bool depth = texture == TextureKind::DEPTH_2D || texture == TextureKind::DEPTH_CUBE;
                        const bool cube = texture == TextureKind::FLOAT_CUBE || texture == TextureKind::DEPTH_CUBE;
                        // 깊이 읽기 자리(ShaderSetLayout::depthLoadTextures, spec-09c RT4b): texture_2d<f32> 를 textureLoad 만 하므로
                        // unfilterable-float — 깊이 포맷 텍스처도 묶임(거르는 샘플러와 짝짓지 않음).
                        const bool depthLoad = k < 32 && ((l.depthLoadTextures >> k) & 1u) != 0 && texture == TextureKind::FLOAT_2D;
                        b.texture.sampleType = depth ? WGPUTextureSampleType_Depth
                            : depthLoad ? WGPUTextureSampleType_UnfilterableFloat
                            : texture == TextureKind::OTHER || texture == TextureKind::UINT_2D || texture == TextureKind::UINT_2D_ARRAY ? WGPUTextureSampleType_Uint
                            : texture == TextureKind::SINT_2D ? WGPUTextureSampleType_Sint : WGPUTextureSampleType_Float;
                        b.texture.viewDimension = cube ? WGPUTextureViewDimension_Cube
                            : texture == TextureKind::FLOAT_2D_ARRAY || texture == TextureKind::UINT_2D_ARRAY ? WGPUTextureViewDimension_2DArray
                            : texture == TextureKind::FLOAT_3D ? WGPUTextureViewDimension_3D : WGPUTextureViewDimension_2D;
                    }
                    else if(type == ShaderResourceType::SAMPLER) {
                        const SamplerKind sampler = k < kinds.samplers.size() ? kinds.samplers[k] : SamplerKind::NONE;
                        b.sampler.type = sampler == SamplerKind::COMPARISON ? WGPUSamplerBindingType_Comparison : WGPUSamplerBindingType_Filtering;
                    }
                    else if(type == ShaderResourceType::INPUT_ATTACHMENT) {   // 사슬 폴백의 텍스처 판(textureLoad 만 — 거르지 않는 포맷도 됨)
                        b.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
                        b.texture.viewDimension = WGPUTextureViewDimension_2D;
                        b.texture.multisampled = kinds.inputMultisample;   // 사슬 MSAA(spec-04q G9c)
                    }
                }
                WGPUBindGroupLayoutDescriptor d = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
                d.entryCount = n;
                d.entries = entries.data();
                e->layout = wgpuDeviceCreateBindGroupLayout(device, &d);
                sets.pushBack(std::move(e));
                return sets.back().get();
            }

            /// 세트 레이아웃들(앞에서부터 setCount 개)과 push 크기의 파이프라인 레이아웃(없으면 만듦). push 가 있으면 그룹 3 은 pushLayout.
            const PipelineLayoutEntry* acquirePipeline(WGPUDevice device, const SetLayoutEntry* const* setLayouts, uint32_t setCount, uint32_t pushSize,
                                                       WGPUBindGroupLayout pushLayout) {
                for(const auto& e : pipelines) {
                    if(e->setCount == setCount && e->pushSize == pushSize && yr::equal(setLayouts, setLayouts + setCount, e->sets)) return e.get();
                }
                auto e = makeUnique<PipelineLayoutEntry>();
                for(uint32_t k = 0; k < setCount; ++k) e->sets[k] = setLayouts[k];
                e->setCount = setCount;
                e->pushSize = pushSize;
                WGPUBindGroupLayout groups[SHADER_SET_COUNT]{};
                for(uint32_t s = 0; s < setCount; ++s) {
                    groups[s] = (pushSize && s == SHADER_WGSL_PUSH_GROUP) ? pushLayout : setLayouts[s]->layout;
                }
                WGPUPipelineLayoutDescriptor d = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
                d.bindGroupLayoutCount = setCount;
                d.bindGroupLayouts = groups;
                e->layout = wgpuDeviceCreatePipelineLayout(device, &d);
                pipelines.pushBack(std::move(e));
                return pipelines.back().get();
            }

            void release() {
                for(auto& e : pipelines) if(e->layout) wgpuPipelineLayoutRelease(e->layout);
                for(auto& e : sets) if(e->layout) wgpuBindGroupLayoutRelease(e->layout);
                pipelines.clear();
                sets.clear();
            }
        };

        // push 링(사용자 제안 §3-3 채택, 2026-10-25). push 는 WGSL 에서 그룹 3 바인딩 0 의 uniform 이라(G1), 바뀔 때마다 256 바이트 칸을
        // CPU 사본(staging)에 이어 쓰고 동적 오프셋으로 가리킵니다. 제출 직전에 쓴 범위를 WriteBuffer 로 한 번에 올립니다 —
        // WriteBuffer 는 큐 타임라인에서 바로 실행되므로 제출보다 앞에 섭니다. 한 제출 안에서 링이 차면 다음 버퍼로 넘어가고(없으면 만듦),
        // 제출하고 나면 처음부터 다시 씁니다(이미 제출한 일은 큐 순서상 다음 쓰기보다 먼저 실행됨).
        constexpr uint32_t PUSH_RING_SIZE = 65536;   // push 링 버퍼 하나의 크기(256 바이트 칸 256 개)
        constexpr uint32_t PUSH_SLOT = 256;          // minUniformBufferOffsetAlignment 의 최대값(사양 기본 한도)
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
    // 디바이스가 생기기 전의 present 노드는 LOST 로 답하고, 리소스 생성은 DEVICE_LOST 로 실패합니다.
    // 요청이 실패하면 DEVICE_LOST 로 답합니다. 디바이스를 잃으면(device.lost) 다음 tick 에 모두 놓고, 다시 만들 때는
    // 어댑터부터 새로 요청합니다(잃은 어댑터는 새 디바이스를 주지 않음). 요청이 비동기라 recreateGraphicsDevice 는 PENDING 으로 답하고,
    // 응답이 tick 을 깨우면 다음 부름이 넘겨받습니다(그때까지 isDeviceReady 는 거짓 — spec-62).
    //
    // 어댑터는 성능 우선으로 요청합니다. 실제 고르는 것은 브라우저라 다른 백엔드의 어댑터 제외·전환은 없습니다.
    // 기능은 어댑터에 있으면 float32-filterable(R32F 를 filtering 샘플러로 읽기)과 dual-source-blending(SRC1 인자)을 켭니다.
    // 한도는 기본값 그대로 받습니다(엔진 상한 — 세트 4, 색 타깃 4, push 128 — 이 기본 한도 안에 듦).
    //
    // 검증 오류는 비동기입니다(생성 함수는 실패해도 null 이 아니라 오류 객체를 돌려줌). 그래서 엔진이 아는 실패(한도·포맷·조합)는
    // 생성 함수가 먼저 검사해 빈 핸들 + 원인으로 돌려주고, 그 밖의 것은 잡히지 않은 오류 콜백이 로그 + YR_DEBUG_ALERT 로 알립니다
    // (사용자 (가), 2026-10-25).
    namespace {
        struct ChainObject;   // 렌더 패스 사슬(아래 사슬 절)

#if YR_GPU_PROFILE
        /// GPU 측정(spec-29 GT ②c): 노드 하나 = 패스 하나. 만들 때 자리를 잡고 앞 자국(모듈이 timestampWrites 를 채움) → 패스 기술자에
        /// writes() → 패스를 닫은 뒤·인코더를 마치기 전에 done()(모듈이 결과 옮기기를 인코더에 기록). measure 가 거짓이면 재지 않음.
        class GpuProfilePassMark {
        public:
            GpuProfilePassMark(WGPUCommandEncoder cmd, bool measure, GpuProfileKind kind, const char* name) {
                pass.encoder = cmd;
                pass.timestampWrites = &tw;
                const GpuProfileHooks* gp = measure ? detail::gpuProfileHooks() : nullptr;
                hooks = gp && gp->open && gp->stamp ? gp : nullptr;
                node = hooks ? hooks->open(&pass, kind, name) : GPU_PROFILE_NONE;
                if(node != GPU_PROFILE_NONE) hooks->stamp(&pass, node, false);
                labeled = gp && gp->labelBegin;   // 패스 표시(③c): 인코더의 디버그 묶음이 패스를 감쌈
                if(labeled) detail::gpuProfileLabelBegin(&pass, name, kind);
            }
            GpuProfilePassMark(const GpuProfilePassMark&) = delete;
            GpuProfilePassMark& operator=(const GpuProfilePassMark&) = delete;
            const WGPUPassTimestampWrites* writes() const noexcept { return tw.querySet ? &tw : nullptr; }
            uint32_t id() const noexcept { return node; }
            void done() {
                if(labeled) detail::gpuProfileLabelEnd(&pass);
                labeled = false;
                if(node != GPU_PROFILE_NONE) hooks->stamp(&pass, node, true);
                node = GPU_PROFILE_NONE;
            }
        private:
            WGPUPassTimestampWrites tw = WGPU_PASS_TIMESTAMP_WRITES_INIT;
            GpuProfileWebGpuPass pass;
            const GpuProfileHooks* hooks = nullptr;
            uint32_t node = GPU_PROFILE_NONE;
            bool labeled = false;
        };
#endif

        struct WebGPUContext {
            WGPUInstance instance{};
            WGPUAdapter adapter{};
            WGPUDevice device{};       // 준비 전에는 nullptr
            WGPUQueue queue{};
            uint32_t generation = 0;   // 디바이스를 받을 때마다 +1. 옛 디바이스로 설정한 표면을 가려냄
            bool failed = false;       // 어댑터·디바이스 요청 실패
            bool lost = false;         // 디바이스 소실(회수하면 거짓으로)
            bool restoring = false;    // 다시 만들기를 요청했고 recreateGraphicsDevice 가 아직 넘겨받지 않음(spec-62)
#if YR_GPU_PROFILE
            const char* profileSubpassName = nullptr;   // SubpassGraph 가 서브패스를 돌리는 동안 그 노드 이름(안쪽 패스가 노드를 잼 — GT ②c)
#endif
            WGPULimits limits = WGPU_LIMITS_INIT;
            GfxLimits gfxLimits{};     // Graphics::limits(spec-19). 생성·기록 검사도 이 칸을 봅니다(디바이스를 받을 때 limits 로 채움)
            bool float32Filterable = false;
            bool compressionBC = false;     // texture-compression-bc(BC4·BC7)
            bool compressionETC2 = false;   // texture-compression-etc2(ETC2·EAC)
            bool compressionASTC = false;   // texture-compression-astc
            bool dualSource = false;
            bool indirectFirstInstance = false;   // indirect-first-instance(spec-34 IBb)
            bool multiDrawIndirect = false;       // multi-draw-indirect(개수 버퍼 포함, 간격은 구조체 크기 고정). YR_INDIRECT_FALLBACK=1 이면 끔
            // ---- 리소스 (디바이스와 함께 만들고 함께 놓음) ----
            LiveList live;
            Array<WebGPUObject*> samplers;   // 같은 옵션이면 다시 씀(놓일 때 빼냄)
            LayoutCache layouts;
            const SetLayoutEntry* emptySet = nullptr;   // 선언하지 않은 그룹 자리의 빈 레이아웃
            WGPUBindGroup emptyGroup{};                 // 그 자리에 묶는 빈 바인드 그룹(그리기는 레이아웃의 모든 그룹이 묶여 있어야 함)
            WGPUBindGroupLayout pushLayout{};           // 그룹 3: 바인딩 0 uniform, 동적 오프셋
            WGPUShaderModule emptyFragment{};           // 조각 셰이더를 생략한 파이프라인이 색 타깃을 가질 때(쓰기 마스크 0)
            /// push 링 버퍼 하나. staging 은 이번 제출에 쓸 내용의 CPU 사본입니다.
            struct PushBuffer {
                WGPUBuffer buffer{};
                WGPUBindGroup group{};
                Array<uint8_t> staging;
            };
            Array<PushBuffer> pushBuffers;
            uint32_t pushBuffer = 0;            // 지금 이어 쓰는 링 버퍼
            uint32_t pushTail = 0;              // 그 버퍼에서 이어 쓸 자리
            uint32_t pushOffset = 0;            // 지금 내용이 든 칸의 바이트 위치(pushBuffer 안)
            uint8_t pushShadow[SHADER_PUSH_CONSTANT_MAX]{};
            bool pushDirty = true;              // 바뀌었거나 제출 뒤라 다음 그리기에 새 칸이 필요함
            // ---- 제출 ----
            uint64_t submitSerial = 0;          // 제출할 때마다 +1. 열린 인코더는 submitSerial + 1 로 제출됨
            bool recording = false;             // 노드가 인코더를 연 동안(이때 놓이는 버퍼·텍스처는 destroy 하지 않음)
            // ---- 복사·읽기(spec-04n G8b) ----
            /// 깊이 → R32F 변환 그리기(전체 화면 삼각형, textureLoad, 샘플러 없음). depth24plus 와 깊이 부분 사각형에 씁니다.
            /// 처음 쓸 때 만듭니다(오류 객체를 돌려주므로 늘 성공으로 봄).
            struct DepthConvertPipeline {
                WGPUBindGroupLayout groupLayout{};
                WGPUPipelineLayout layout{};
                WGPURenderPipeline pipeline{};
                void destroy() {
                    if(pipeline) wgpuRenderPipelineRelease(pipeline);
                    if(layout) wgpuPipelineLayoutRelease(layout);
                    if(groupLayout) wgpuBindGroupLayoutRelease(groupLayout);
                    *this = DepthConvertPipeline{};
                }
            } depthConvert;
            /// MSAA 셰이더 resolve(spec-04q G9b — 깊이 모드 전부, 색 SAMPLE_ZERO): 본체 하나를 texture_multisampled_2d 로 읽는 그룹 레이아웃,
            /// 종류마다 셰이더 모듈(구운 WGSL — 표본 수는 textureNumSamples), (결과 포맷, 종류)마다 파이프라인. 처음 쓸 때 만듭니다.
            struct ResolveKit {
                static constexpr uint32_t KINDS = 4;   // 색 표본 0, 깊이 가장 가까움·표본 0·가장 멂
                struct Entry {
                    WGPUTextureFormat format;
                    uint32_t kind;
                    WGPURenderPipeline pipeline;
                };
                WGPUBindGroupLayout groupLayout{};
                WGPUPipelineLayout layout{};
                WGPUShaderModule vs{};
                WGPUShaderModule fs[KINDS]{};
                Array<Entry> entries;
                void destroy() {
                    for(Entry& e : entries) wgpuRenderPipelineRelease(e.pipeline);
                    for(WGPUShaderModule m : fs) if(m) wgpuShaderModuleRelease(m);
                    if(vs) wgpuShaderModuleRelease(vs);
                    if(layout) wgpuPipelineLayoutRelease(layout);
                    if(groupLayout) wgpuBindGroupLayoutRelease(groupLayout);
                    *this = ResolveKit{};
                }
            } resolve;
            /// 밉 생성 그리기 길(spec-38 GB②): 원본 하나(texture_2d_array<f32> — 밉 하나·층 하나 보기, textureLoad 라 거르지 않는 float)를 읽는
            /// 그룹 레이아웃, 정점(msaa_resolve.vert)·조각(mipgen.frag) 모듈, 결과 포맷마다 파이프라인. 처음 쓸 때(createTexture) 만듭니다.
            struct MipKit {
                struct Entry {
                    WGPUTextureFormat format;
                    WGPURenderPipeline pipeline;
                };
                WGPUBindGroupLayout groupLayout{};
                WGPUPipelineLayout layout{};
                WGPUShaderModule vs{};
                WGPUShaderModule fs{};
                Array<Entry> entries;
                void destroy() {
                    for(Entry& e : entries) wgpuRenderPipelineRelease(e.pipeline);
                    if(fs) wgpuShaderModuleRelease(fs);
                    if(vs) wgpuShaderModuleRelease(vs);
                    if(layout) wgpuPipelineLayoutRelease(layout);
                    if(groupLayout) wgpuBindGroupLayoutRelease(groupLayout);
                    *this = MipKit{};
                }
            } mipKit;
            /// 읽기: 요청마다 원본을 MapRead 버퍼로 옮기는 제출 하나와 mapAsync. 맵이 끝나면(콜백이 mapped 를 세움) 펌프가 콜백.
            struct PendingReadback {
                uint64_t ticket = 0;
                ReadbackCallback callback = nullptr;
                void* user = nullptr;
                WGPUBuffer staging{};                      // MapRead | CopyDst. 끝나면 놓음
                uint64_t stagingSize = 0;                  // 버퍼 용량(풀에 돌려줄 때). 풀에서 고른 버퍼는 요청보다 클 수 있음
                uint64_t mapSize = 0;                      // mapAsync 로 맵한 바이트 — getMappedRange 는 이 범위만(넘으면 실패)
                bool mapped = false;                       // mapAsync 가 성공으로 끝남
                bool lost = false;                         // 맵 실패·디바이스를 놓음 → DEVICE_LOST 로 콜백
                uint32_t rowPitch = 0;                     // 중간 버퍼의 행 간격(256 정렬). 0 이면 꽉 찬 바이트(버퍼 원본)
                ReadbackResult meta;                       // data 를 뺀 결과(크기·포맷)
            };
            Array<PendingReadback> readbacks;        // 요청 순서
            struct ReadbackStaging {
                WGPUBuffer buffer{};
                uint64_t capacity = 0;
            };
            Array<ReadbackStaging> freeStaging;      // 다시 쓸 MapRead 버퍼(링, 넷까지 — 맵을 푼 것)
            /// 서브패스 일부만 돈 렌더 패스 사슬(yr_gfx_pass.h 사슬 절). 다른 노드·프레임 끝이 남은 서브패스를 빈 채로 돌려 닫습니다.
            ChainObject* openChain = nullptr;
#if YR_GPU_CAPTURE
            void* captureSubpassNode = nullptr;   // SubpassGraph 가 서브패스를 돌리는 동안 그 노드의 캡처 자리(spec-65 FC)
#endif
            RenderPassChain openChainRef;   // 열려 있는 동안 사슬을 살려 둠

            /// 기록을 마친 명령 버퍼를 제출합니다. 이번 제출에 쓴 push 칸을 먼저 올리고, 링을 처음으로 되돌립니다.
            void submit(WGPUCommandBuffer cmd) {
                for(uint32_t i = 0; i <= pushBuffer && i < pushBuffers.size(); ++i) {
                    const uint32_t used = i < pushBuffer ? PUSH_RING_SIZE : pushTail;
                    if(used) wgpuQueueWriteBuffer(queue, pushBuffers[i].buffer, 0, pushBuffers[i].staging.data(), used);
                }
                wgpuQueueSubmit(queue, 1, &cmd);
                ++submitSerial;
                pushBuffer = 0;
                pushTail = 0;
                pushDirty = true;
            }

            /// 핸들이 아직 살아 있는 리소스의 GPU 쪽을 놓습니다(종료 순서상 Updator::finalize 가 뒤라 Updatee 가 쥔 것 등).
            /// 핸들은 빈 껍데기가 되어 lostObjects 로 가고(isCurrent 가 거짓), 되살아나거나 놓일 때 CPU 쪽만 지웁니다.
            /// 디바이스 것(레이아웃·push 링 등)도 놓습니다.
            void releaseResources() {
                openChain = nullptr;
                openChainRef = RenderPassChain{};   // 마지막 참조면 여기서 놓임(아직 살아 있는 목록에 있음)
                if(live.count) {
                    LOGWITH("Releasing GPU memory of", live.count, "graphics resources whose handles are still alive");
                    for(WebGPUObject* o = live.head; o; o = o->liveNext) o->releaseGpu();
                    lostObjects.take(live);
                }
                samplers.clear();
                for(PushBuffer& b : pushBuffers) {
                    if(b.group) wgpuBindGroupRelease(b.group);
                    if(b.buffer) { wgpuBufferDestroy(b.buffer); wgpuBufferRelease(b.buffer); }
                }
                pushBuffers.clear();
                pushBuffer = pushTail = 0;
                pushDirty = true;
                if(emptyGroup) { wgpuBindGroupRelease(emptyGroup); emptyGroup = nullptr; }
                if(pushLayout) { wgpuBindGroupLayoutRelease(pushLayout); pushLayout = nullptr; }
                if(emptyFragment) { wgpuShaderModuleRelease(emptyFragment); emptyFragment = nullptr; }
                layouts.release();
                emptySet = nullptr;
                // 복사·읽기: 기다리던 읽기는 결과 없이 DEVICE_LOST 로 콜백합니다(Graphics::free 가 먼저 부름)
                depthConvert.destroy();
                resolve.destroy();
                mipKit.destroy();
                for(ReadbackStaging& s : freeStaging) {
                    wgpuBufferDestroy(s.buffer);
                    wgpuBufferRelease(s.buffer);
                }
                freeStaging.clear();
                for(PendingReadback& p : readbacks) {
                    if(p.staging) { wgpuBufferRelease(p.staging); p.staging = nullptr; }
                    p.lost = true;
                }
            }

            /// 디바이스와 거기 딸린 것을 모두 놓습니다(Graphics::free, 디바이스를 잃은 뒤의 회수). 인스턴스는 남습니다. 놓는 동안 구현이 잃음
            /// 콜백을 바로 부르므로 requestSerial 을 먼저 올려 두어야 합니다.
            void releaseDevice() {
                if(!device) return;
                detail::GfxNodeData::releaseAll();      // 노드가 쥔 표면 설정과 화면 패스 핸들(spec-62)
                detail::gpuProfileDeviceDestroying();   // 측정 모듈의 질의 모음·버퍼를 장치보다 먼저(spec-29 GT ②c)
                releaseResources();
                wgpuQueueRelease(queue);
                queue = nullptr;
                wgpuDeviceRelease(device);
                device = nullptr;
                wgpuAdapterRelease(adapter);
                adapter = nullptr;
                lost = restoring = false;
            }

            ~WebGPUContext() {
                releaseDevice();
                if(adapter) wgpuAdapterRelease(adapter);
                if(instance) wgpuInstanceRelease(instance);
            }
        };
        WebGPUContext* ctx{};

        bool WebGPUObject::isCurrent() const { return ctx && ctx->device && generation == ctx->generation; }

        void WebGPUObject::dispose() {
            if(isCurrent()) ctx->live.unlink(this);
            else lostObjects.unlink(this);   // 디바이스와 함께 GPU 쪽은 이미 놓임
            delete this;
        }

        /// init·다시 만들기마다 +1, free·회수 때도 +1. 콜백이 userdata 로 받은 값과 다르면 이미 버린 요청의 응답입니다.
        uintptr_t requestSerial = 0;

        bool isCurrent(void* serial) { return ctx && reinterpret_cast<uintptr_t>(serial) == requestSerial; }

        void onDeviceLost(WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) return;
            // 엔진이 스스로 놓을 때의 것은 위에서 걸러짐. 여기 온 Destroyed 는 흉내(simulateDeviceLost)나 저수준 접근으로 없앤 것
            if(reason == WGPUDeviceLostReason_CallbackCancelled || reason == WGPUDeviceLostReason_FailedCreation) return;
            LOGWITH("WebGPU device lost:", static_cast<int>(reason), str(message));
            ctx->lost = true;
            detail::reportDeviceLost("GPUDevice.lost", static_cast<int64_t>(reason));
        }

        // 엔진이 먼저 거르지 못한 검증 오류입니다(위 "디바이스" 주석). 여기 오면 백엔드가 막아야 할 조합을 놓친 것입니다.
        void onUncapturedError(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*) {
            YR_GFX_VALIDATION_ERROR("WebGPU error:", static_cast<int>(type), str(message));
            LOGWITH("WebGPU error:", static_cast<int>(type), str(message));   // 릴리스에서도 남김
        }

        void onDevice(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) {
                if(device) wgpuDeviceRelease(device);
                return;
            }
            if(status != WGPURequestDeviceStatus_Success || !device) {
                LOGWITH("Failed to get WebGPU device:", static_cast<int>(status), str(message));
                ctx->failed = true;
                if(ctx->restoring) {
                    detail::wakeNextTick(WakeReason::ENGINE);
                    detail::signalWindowEvents();
                }
                return;
            }
            if(ctx->restoring) {   // 넘겨받는 것은 다음 tick 의 recreateGraphicsDevice
                detail::wakeNextTick(WakeReason::ENGINE);
                detail::signalWindowEvents();
            }
            ctx->device = device;
            ctx->queue = wgpuDeviceGetQueue(device);
            ++ctx->generation;
            ctx->limits = WGPU_LIMITS_INIT;
            wgpuDeviceGetLimits(device, &ctx->limits);
            // ---- 장치 한도 표(spec-19 GfxLimits). 생성·기록 검사가 이 칸을 봅니다 ----
            {
                const WGPULimits& l = ctx->limits;
                GfxLimits& g = ctx->gfxLimits;
                g = GfxLimits{};
                g.maxStorageBufferBinding = yr::min<uint64_t>(l.maxStorageBufferBindingSize, l.maxBufferSize);
                g.maxStorageBufferTotal = l.maxBufferSize;
                g.maxUniformBufferBinding = static_cast<uint32_t>(yr::min<uint64_t>(yr::min<uint64_t>(l.maxUniformBufferBindingSize, l.maxBufferSize), UINT32_MAX));
                g.minStorageBufferOffsetAlignment = l.minStorageBufferOffsetAlignment;
                g.minUniformBufferOffsetAlignment = l.minUniformBufferOffsetAlignment;
                g.maxTexture2D = l.maxTextureDimension2D;
                g.maxTexture3D = l.maxTextureDimension3D;
                g.maxTextureCube = l.maxTextureDimension2D;   // 큐브는 2D 한도를 씀
                g.maxTextureArrayLayers = l.maxTextureArrayLayers;
                g.maxTargetWidth = l.maxTextureDimension2D;
                g.maxTargetHeight = l.maxTextureDimension2D;
                g.colorSampleCounts = 1u | 4u;   // WebGPU 는 1·4 만
                g.depthSampleCounts = 1u | 4u;
                g.maxDispatchGroups[0] = g.maxDispatchGroups[1] = g.maxDispatchGroups[2] = l.maxComputeWorkgroupsPerDimension;
                g.maxWorkgroupSize[0] = l.maxComputeWorkgroupSizeX;
                g.maxWorkgroupSize[1] = l.maxComputeWorkgroupSizeY;
                g.maxWorkgroupSize[2] = l.maxComputeWorkgroupSizeZ;
                g.maxWorkgroupInvocations = l.maxComputeInvocationsPerWorkgroup;
                g.maxWorkgroupSharedBytes = l.maxComputeWorkgroupStorageSize;
                g.maxAnisotropy = 16;   // 사양의 maxAnisotropy 상한(clamp)
                g.maxVertexAttributes = l.maxVertexAttributes;
                g.maxVertexStride = l.maxVertexBufferArrayStride;
                g.maxDrawIndirectCount = UINT32_MAX;   // multi-draw-indirect 의 maxDrawCount(uint32)·하나씩(spec-34 IBb)
            }
            ctx->float32Filterable = wgpuDeviceHasFeature(device, WGPUFeatureName_Float32Filterable);
            ctx->compressionBC = wgpuDeviceHasFeature(device, WGPUFeatureName_TextureCompressionBC);
            ctx->compressionETC2 = wgpuDeviceHasFeature(device, WGPUFeatureName_TextureCompressionETC2);
            ctx->compressionASTC = wgpuDeviceHasFeature(device, WGPUFeatureName_TextureCompressionASTC);
            ctx->dualSource = wgpuDeviceHasFeature(device, WGPUFeatureName_DualSourceBlending);
            ctx->indirectFirstInstance = wgpuDeviceHasFeature(device, WGPUFeatureName_IndirectFirstInstance);
            {   // 시험용 YR_INDIRECT_FALLBACK=1(spec-34 IBb): 다중·개수를 끔
                const char* e = std::getenv("YR_INDIRECT_FALLBACK");
                const bool fallback = e && e[0] == '1';
                ctx->multiDrawIndirect = wgpuDeviceHasFeature(device, WGPUFeatureName_MultiDrawIndirect) && !fallback;
                if(fallback) LOGWITH("YR_INDIRECT_FALLBACK: multi-draw and count-buffer indirect draws use the fallback");
            }

            // 디바이스 것: 빈 그룹, push 그룹 레이아웃, 빈 조각 셰이더
            const ShaderSetLayout none{};
            ctx->emptySet = ctx->layouts.acquireSet(device, none, SetKinds{});
            WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            gd.layout = ctx->emptySet->layout;
            ctx->emptyGroup = wgpuDeviceCreateBindGroup(device, &gd);

            WGPUBindGroupLayoutEntry pe = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            pe.binding = 0;
            pe.visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment | WGPUShaderStage_Compute;
            pe.buffer.type = WGPUBufferBindingType_Uniform;
            pe.buffer.hasDynamicOffset = true;
            WGPUBindGroupLayoutDescriptor pd = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            pd.entryCount = 1;
            pd.entries = &pe;
            ctx->pushLayout = wgpuDeviceCreateBindGroupLayout(device, &pd);

            static const char EMPTY_FRAGMENT[] = "@fragment fn main() {}";
            WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
            src.code = WGPUStringView{ EMPTY_FRAGMENT, WGPU_STRLEN };
            WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
            sd.nextInChain = &src.chain;
            ctx->emptyFragment = wgpuDeviceCreateShaderModule(device, &sd);

            LOGWITH("WebGPU device ready. float32-filterable", ctx->float32Filterable, "dual-source-blending", ctx->dualSource,
                "compression bc etc2 astc", ctx->compressionBC, ctx->compressionETC2, ctx->compressionASTC,
                "min UBO offset alignment", ctx->limits.minUniformBufferOffsetAlignment);
#if YR_GPU_PROFILE
            {   // GPU 측정 모듈에 장치·큐(spec-29 GT ②c)
                GpuProfileHost host;
                host.webgpuDevice = device;
                host.webgpuQueue = ctx->queue;
                detail::gpuProfileDeviceCreated(host);
            }
#endif
        }

        void onAdapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* serial, void*) {
            if(!isCurrent(serial)) {
                if(adapter) wgpuAdapterRelease(adapter);
                return;
            }
            if(status != WGPURequestAdapterStatus_Success || !adapter) {
                LOGWITH("Failed to get WebGPU adapter:", static_cast<int>(status), str(message));
                ctx->failed = true;
                if(ctx->restoring) {
                    detail::wakeNextTick(WakeReason::ENGINE);
                    detail::signalWindowEvents();
                }
                return;
            }
            ctx->adapter = adapter;

            WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
            if(wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
                LOGWITH("WebGPU adapter:", str(info.vendor), str(info.architecture), str(info.description));
                wgpuAdapterInfoFreeMembers(info);
            }

            // 압축 기능은 어댑터에 있으면 모두 켭니다(켜지 않으면 그 포맷으로 텍스처를 만들 수 없음 — Vulkan 의 textureCompression* 기능과 같음).
            WGPUFeatureName features[8];
            size_t featureCount = 0;
#if YR_GPU_PROFILE
            // GPU 측정 모듈이 올라 있으면 시각 질의(spec-29 GT ②c — 패스 앞뒤 timestampWrites)
            if(detail::gpuProfileHooks() && wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery)) features[featureCount++] = WGPUFeatureName_TimestampQuery;
#endif
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_Float32Filterable)) features[featureCount++] = WGPUFeatureName_Float32Filterable;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending)) features[featureCount++] = WGPUFeatureName_DualSourceBlending;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionBC)) features[featureCount++] = WGPUFeatureName_TextureCompressionBC;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionETC2)) features[featureCount++] = WGPUFeatureName_TextureCompressionETC2;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionASTC)) features[featureCount++] = WGPUFeatureName_TextureCompressionASTC;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_IndirectFirstInstance)) features[featureCount++] = WGPUFeatureName_IndirectFirstInstance;
            if(wgpuAdapterHasFeature(adapter, WGPUFeatureName_MultiDrawIndirect)) features[featureCount++] = WGPUFeatureName_MultiDrawIndirect;

            // 한도도 어댑터 값 그대로 요청합니다(기본 한도는 작음 — 예: 단계당 샘플링 텍스처 16 이라 세트 1 프로브 판 14 + 머티리얼 4 가
            // 넘침, spec-09b RT3a). 실제 값은 장치가 생긴 뒤 wgpuDeviceGetLimits 로 읽습니다.
            static WGPULimits adapterLimits = WGPU_LIMITS_INIT;
            adapterLimits = WGPU_LIMITS_INIT;
            const bool haveLimits = wgpuAdapterGetLimits(adapter, &adapterLimits) == WGPUStatus_Success;

            WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
            desc.requiredFeatureCount = featureCount;
            desc.requiredFeatures = features;
            if(haveLimits) desc.requiredLimits = &adapterLimits;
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

#if YR_GPU_CAPTURE
    namespace {   // 아래 읽기 절(spec-65 FC3)
        void captureTouched();
        void captureMeshSize(const Mesh& mesh, uint32_t (&out)[4]);
    }
#endif

    bool Graphics::init(const GraphicsConfig&) {
        if(ctx) return true;
        YR_CAPTURE(detail::gpuCaptureReadNow = captureTouched; detail::gpuCaptureMeshSize = captureMeshSize;)
        if(!EM_ASM_INT({ return navigator.gpu ? 1 : 0; })) {
            LOGWITH("WebGPU is not available in this browser");
            return false;
        }
        auto owner = makeUnique<WebGPUContext>();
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

    // 병렬 기록이 없는 백엔드라 낼 것이 남지 않습니다.

    void Graphics::free() {
        if(!ctx) return;
        // 기다리던 읽기는 꼭 한 번 콜백합니다. GPU 를 기다릴 수단이 없어 이미 맵이 끝난 것만 결과와 함께, 나머지는 DEVICE_LOST 로.
        for(WebGPUContext::PendingReadback& p : ctx->readbacks) if(!p.mapped) p.lost = true;
        detail::pollReadbacks();
        detail::flushReadbackFailures();
        ++requestSerial;   // 아직 오지 않은 응답은 버리게 함
        delete ctx;
        ctx = nullptr;
    }

    // WebGPU 는 CPU 가 GPU 를 막고 기다리는 수단이 없습니다(onSubmittedWorkDone 은 비동기).
    // 대신 제출한 일이 쓰는 객체를 놓아도 구현이 GPU 작업이 끝날 때까지 살려 두므로, 해제 전에 기다릴 필요가 없습니다.
    void Graphics::waitDeviceIdle() {}

    // =====================================================================
    // 리소스 (spec-04h G4e-1: G2b~G2g 를 따라감)
    // =====================================================================
    //
    // 처음 데이터는 WriteBuffer·WriteTexture 로 올립니다(구현이 스테이징을 맡음). 큐 타임라인에서 바로 실행되어 다음 제출보다 먼저
    // 들어가므로 업로드 묶음은 할 일이 없고 isUploaded 는 늘 true 입니다.
    //
    // 갱신 가능한 버퍼는 링 사본입니다(사용자, 2026-10-25). WriteBuffer 가 큐 타임라인에서 바로 실행되므로, 아직 제출하지 않은
    // 인코더가 쓰는 사본에 쓰면 그 인코더의 앞선 그리기도 새 값을 봅니다(헤더 계약 "이후에 기록하는 그리기부터"와 어긋남).
    // 그래서 사본마다 그 사본을 쓴 제출 번호(graphicsUse)를 들고, 열린 인코더가 쓰는 사본(graphicsUse > submitSerial)이면 다른 사본에
    // 씁니다. 이미 제출한 일은 큐 순서상 이후 쓰기보다 먼저 실행되므로 GPU 완료를 기다릴 일이 없습니다(Vulkan 링에서 기다림만 빠진 꼴).
    // 사본은 1 개로 시작해 상한(MAX_RING_COPIES)까지 늘고, 열린 인코더 하나 안에서 그보다 많이 바꾸면 실패합니다(Vulkan 과 같음).

    namespace {
        /// 엔진 포맷 → WebGPU 포맷. 열거형 밖이면 Undefined.
        /// D24_UNORM_S8_UINT 는 depth24plus-stencil8 이라 깊이가 정확히 24비트가 아닐 수 있습니다(구현이 고름).
        WGPUTextureFormat toWGPUFormat(TextureFormat format) {
            switch(format) {
                case TextureFormat::NONE: return WGPUTextureFormat_Undefined;
                case TextureFormat::RGBA8_UNORM: return WGPUTextureFormat_RGBA8Unorm;
                case TextureFormat::RGBA8_SRGB: return WGPUTextureFormat_RGBA8UnormSrgb;
                case TextureFormat::BGRA8_UNORM: return WGPUTextureFormat_BGRA8Unorm;
                case TextureFormat::BGRA8_SRGB: return WGPUTextureFormat_BGRA8UnormSrgb;
                case TextureFormat::R8_UNORM: return WGPUTextureFormat_R8Unorm;
                case TextureFormat::RG8_UNORM: return WGPUTextureFormat_RG8Unorm;
                case TextureFormat::RGBA16_FLOAT: return WGPUTextureFormat_RGBA16Float;
                case TextureFormat::RG16_FLOAT: return WGPUTextureFormat_RG16Float;
                case TextureFormat::R32_FLOAT: return WGPUTextureFormat_R32Float;
                case TextureFormat::R32_UINT: return WGPUTextureFormat_R32Uint;
                case TextureFormat::R32_SINT: return WGPUTextureFormat_R32Sint;
                case TextureFormat::RG32_UINT: return WGPUTextureFormat_RG32Uint;
                case TextureFormat::RGBA32_UINT: return WGPUTextureFormat_RGBA32Uint;
                case TextureFormat::D24_UNORM_S8_UINT: return WGPUTextureFormat_Depth24PlusStencil8;
                case TextureFormat::D32_FLOAT: return WGPUTextureFormat_Depth32Float;
                // 압축 포맷은 기능(texture-compression-bc·etc2·astc)이 있어야 쓸 수 있습니다(supportsFormat).
                case TextureFormat::BC4_UNORM: return WGPUTextureFormat_BC4RUnorm;
                case TextureFormat::BC7_UNORM: return WGPUTextureFormat_BC7RGBAUnorm;
                case TextureFormat::BC7_SRGB: return WGPUTextureFormat_BC7RGBAUnormSrgb;
                case TextureFormat::EAC_R11_UNORM: return WGPUTextureFormat_EACR11Unorm;
                case TextureFormat::ETC2_RGBA8_UNORM: return WGPUTextureFormat_ETC2RGBA8Unorm;
                case TextureFormat::ETC2_RGBA8_SRGB: return WGPUTextureFormat_ETC2RGBA8UnormSrgb;
                case TextureFormat::ASTC_4X4_UNORM: return WGPUTextureFormat_ASTC4x4Unorm;
                case TextureFormat::ASTC_4X4_SRGB: return WGPUTextureFormat_ASTC4x4UnormSrgb;
            }
            YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
            return WGPUTextureFormat_Undefined;
        }

        struct BufferCopy {
            WGPUBuffer buffer{};
            uint64_t graphicsUse = 0;   // 이 사본을 쓴 제출 번호(그리기를 기록할 때 submitSerial + 1 을 찍음)
            uint32_t vertexCount = 0;   // 메시: 이 사본의 그리기 개수
            uint32_t indexCount = 0;
        };

        /// Mesh·UniformBuffer 공용. 고정이면 copies[0] 하나, 갱신 가능이면 링 사본이고 current 가 지금 사본입니다.
        /// 메시: 정점(+ 4 바이트 정렬한 인덱스) 한 버퍼. 유니폼 버퍼: 칸마다 elementStride(동적이면 minUniformBufferOffsetAlignment,
        /// 정적이면 16 — WGSL uniform 구조체 크기는 16 의 배수라 바인딩 크기 bindSize 를 16 으로 맞춤).
        struct BufferObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            bool fixed = true;
            WGPUBufferUsage usage = WGPUBufferUsage_None;
            uint64_t size = 0;              // 사본 하나의 바이트 수(4 의 배수 — WriteBuffer 제약)
            BufferCopy copies[Graphics::MAX_RING_COPIES]{};
            uint32_t copyCount = 0;
            uint32_t current = 0;
            // 메시
            uint32_t vertexStride = 0, vertexCapacity = 0;
            uint32_t indexSize = 0, indexCapacity = 0;
            uint64_t indexOffset = 0;       // 인덱스 영역 시작(4 바이트 정렬)
            // 유니폼 버퍼
            uint32_t elementSize = 0, elementStride = 0, elementCount = 0;
            uint32_t bindSize = 0;          // 바인드 그룹에 적는 크기(UBO 는 elementSize 를 16 으로 올림, 저장 버퍼는 elementSize)
            bool dynamic = false;
            /// 갱신 가능 버퍼(메시 포함)의 최신 내용(size 바이트). 사본을 바꿀 때 통째로 옮깁니다. 고정 유니폼 버퍼도 detail::keepsForRestore 면
            /// 있습니다. 있으면 디바이스를 잃은 뒤 되살아납니다(spec-62).
            Array<uint8_t> shadow;
            bool zeroed = false;            // 고정인데 처음 내용 없이 0 으로 만듦(GPU 가 채움) — 잃은 뒤 다시 0 으로 되살림(spec-62)
            // 저장 버퍼(G5e): 동적이면 칸 간격이 minStorageBufferOffsetAlignment
            bool storage = false;
            bool writable = false;
            bool indirect = false;          // 간접 인자로 읽을 수 있음(Indirect 용도, spec-34 IBa)

            /// 사본 하나를 만듭니다. 실패하면 false(WebGPU 는 보통 오류 객체를 돌려주므로 null 일 때만).
            bool createCopy(BufferCopy* c) {
                WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
                d.usage = usage;
                d.size = size;
                c->buffer = wgpuDeviceCreateBuffer(ctx->device, &d);
                return c->buffer != nullptr;
            }

            /// [offset, offset + bytes) 에 씁니다. offset 은 4 의 배수여야 하고, bytes 가 4 의 배수가 아니면 0 으로 채워 늘립니다(size 안).
            void writeCopy(const BufferCopy& c, uint64_t offset, const void* data, size_t bytes) {
                if(bytes == 0) return;
                if(bytes % 4 == 0) {
                    wgpuQueueWriteBuffer(ctx->queue, c.buffer, offset, data, bytes);
                    return;
                }
                Array<uint8_t> padded(alignUp(bytes, 4), 0);
                std::memcpy(padded.data(), data, bytes);
                wgpuQueueWriteBuffer(ctx->queue, c.buffer, offset, padded.data(), padded.size());
            }

            /// 열린 인코더가 쓰지 않는 사본을 고릅니다(지금 사본이 그렇다면 그대로). 모두 쓰이는 중이면 상한까지 늘리고, 그래도 없으면
            /// false(열린 인코더 하나 안에서 MAX_RING_COPIES 번 넘게 바꿈 — 기다려 풀 수 없음). 고른 사본이 지금과 다르면 *switched = true.
            bool acquireWritableCopy(uint32_t* out, bool* switched) {
                if(copies[current].graphicsUse <= ctx->submitSerial) {
                    *out = current;
                    *switched = false;
                    return true;
                }
                for(uint32_t i = 0; i < copyCount; ++i) {
                    if(i != current && copies[i].graphicsUse <= ctx->submitSerial) {
                        *out = i;
                        *switched = true;
                        return true;
                    }
                }
                if(copyCount < Graphics::MAX_RING_COPIES && createCopy(&copies[copyCount])) {
                    *out = copyCount++;
#if YR_GPU_PROFILE
                    if(!debugName.empty()) applyDebugName(debugName.cStr());   // 늘어난 링 사본에도 이름(③c)
#endif
                    *switched = true;
                    return true;
                }
                YR_DEBUG_ALERT("every ring copy is used by the recording not yet submitted");
                return false;
            }

            BufferObject& operator=(BufferObject&&) = default;
            /// 이미 만든 세트·쓰는 쪽이 기대하는 꼴(메시인가, 동적 자리, 갱신 가능, 쓰기, 간접 인자)이 같아야 합니다.
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<BufferObject*>(o);
                if((vertexStride != 0) != (f->vertexStride != 0) || dynamic != f->dynamic || (vertexStride == 0 && fixed != f->fixed)
                    || (writable && !f->writable) || (indirect && !f->indirect)) return false;
                *this = std::move(*f);
                *f = BufferObject{};
                return true;
            }
            ~BufferObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(BufferCopy& c : copies) {
                    if(!c.buffer) continue;
                    if(!ctx->recording) wgpuBufferDestroy(c.buffer);
                    wgpuBufferRelease(c.buffer);
                    c.buffer = nullptr;
                }
            }
        };

        /// 빈 핸들이면 알리고, 잃은 디바이스의 핸들이면 한 번 남기고(결과 DEVICE_LOST) nullptr.
        BufferObject* liveBuffer(detail::GfxObject* o) {
            auto b = static_cast<BufferObject*>(o);
            if(!b || !b->isCurrent()) {
                if(b) {
                    detail::logStaleHandle(b, "Buffer");
                    detail::setGfxResult(GfxResult::DEVICE_LOST);
                }
                else YR_DEBUG_ALERT("buffer handle is empty");
                return nullptr;
            }
            return b;
        }
    }

    void Graphics::beginUploadBatch() {}   // WriteBuffer·WriteTexture 는 다음 제출보다 먼저 들어갑니다
    void Graphics::endUploadBatch() {}

    // ---- 메시 ----------------------------------------------------------------------------------

    Mesh Graphics::createMesh(const MeshCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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
        const uint64_t vertexBytes = uint64_t(o.vertexStride) * o.vertexCount;
        b->indexOffset = alignUp(vertexBytes, 4);
        b->size = alignUp(indexed ? b->indexOffset + uint64_t(b->indexSize) * b->indexCapacity : vertexBytes, 4);
        if(b->size > ctx->limits.maxBufferSize) {
            detail::setGfxResult(GfxResult::OUT_OF_DEVICE_MEMORY);
            return {};
        }
        b->usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst | (indexed ? WGPUBufferUsage_Index : WGPUBufferUsage_None);
        YR_CAPTURE(if(detail::gpuCapturePrepared()) b->usage |= WGPUBufferUsage_CopySrc;)   // 캡처가 읽음(spec-65 FC3)
        if(o.gpuWritable) {
            // 컴퓨트가 쓰는 메시(spec-58 AN4): 같은 버퍼가 쓰는 저장 칸 하나(Graphics::meshStorage). WebGPU 는 패스 사이 동기화를 스스로 함.
            if(b->size > ctx->gfxLimits.maxStorageBufferBinding) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STORAGE_BUFFER_SIZE);
                return {};
            }
            b->usage |= WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc;
            b->storage = true;
            b->writable = true;
            b->elementSize = b->elementStride = b->bindSize = uint32_t(b->size);
            b->elementCount = 1;
        }
        BufferCopy& c = b->copies[0];
        if(!b->createCopy(&c)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        b->copyCount = 1;
        if(o.vertices) b->writeCopy(c, 0, o.vertices, static_cast<size_t>(vertexBytes));
        if(o.indices) b->writeCopy(c, b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
        if(!o.fixed) {   // updateRange 가 사본을 바꿀 때 옮길 내용
            b->shadow.assign(static_cast<size_t>(b->size), 0);
            if(o.vertices) std::memcpy(b->shadow.data(), o.vertices, static_cast<size_t>(vertexBytes));
            if(o.indices) std::memcpy(b->shadow.data() + b->indexOffset, o.indices, size_t(b->indexSize) * o.indexCount);
        }
        b->zeroed = o.gpuWritable && !o.vertices && !o.indices;
        c.vertexCount = o.vertices || o.gpuWritable ? o.vertexCount : 0;   // gpuWritable 은 WebGPU 버퍼가 0 으로 시작
        c.indexCount = o.indices || (o.gpuWritable && indexed) ? o.indexCount : 0;   // gpuWritable 은 컴퓨트가 쓰니 가득으로 셈

        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        Mesh created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void Mesh::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<WebGPUObject*>(get())->dispose();
    }

    bool Mesh::update(const void* vertices, uint32_t vertexCount, const void* indices, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("vertexCount", vertexCount).uintArg("indexCount", indexCount);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || vertexCount > b->vertexCapacity || indexCount > b->indexCapacity
            || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        if(vertexCount) std::memcpy(b->shadow.data(), vertices, size_t(b->vertexStride) * vertexCount);
        if(indexCount) std::memcpy(b->shadow.data() + b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        BufferCopy& c = b->copies[ci];
        b->writeCopy(c, 0, vertices, size_t(b->vertexStride) * vertexCount);
        b->writeCopy(c, b->indexOffset, indices, size_t(b->indexSize) * indexCount);
        c.vertexCount = vertexCount;
        c.indexCount = indexCount;
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount, const void* indices, uint32_t firstIndex, uint32_t indexCount) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE_RANGE); cap.resourceArg("resource", *this).uintArg("firstVertex", firstVertex).uintArg("vertexCount", vertexCount).uintArg("firstIndex", firstIndex).uintArg("indexCount", indexCount);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || (vertexCount && !vertices) || (indexCount && !indices)) return false;
        const uint32_t drawVertices = b->copies[b->current].vertexCount, drawIndices = b->copies[b->current].indexCount;
        if((vertexCount && (vertexCount > drawVertices || firstVertex > drawVertices - vertexCount))
            || (indexCount && (indexCount > drawIndices || firstIndex > drawIndices - indexCount))) return false;
        if(!vertexCount && !indexCount) return true;
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        const size_t vertexAt = size_t(b->vertexStride) * firstVertex, vertexBytes = size_t(b->vertexStride) * vertexCount;
        const size_t indexAt = size_t(b->indexOffset) + size_t(b->indexSize) * firstIndex, indexBytes = size_t(b->indexSize) * indexCount;
        if(vertexCount) std::memcpy(b->shadow.data() + vertexAt, vertices, vertexBytes);
        if(indexCount) std::memcpy(b->shadow.data() + indexAt, indices, indexBytes);
        BufferCopy& c = b->copies[ci];
        if(switched) {   // 다른 사본은 낡았을 수 있어 통째로, 그리기 개수도 지금 사본의 것
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());
            c.vertexCount = drawVertices;
            c.indexCount = drawIndices;
        }
        else {   // UniformBuffer::update 와 같이 바뀐 범위를 감싸는 4 바이트 경계로 그림자에서 올림
            if(vertexCount) {
                const size_t begin = vertexAt / 4 * 4, end = yr::min<size_t>(alignUp(vertexAt + vertexBytes, 4), b->shadow.size());
                b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
            }
            if(indexCount) {
                const size_t begin = indexAt / 4 * 4, end = yr::min<size_t>(alignUp(indexAt + indexBytes, 4), b->shadow.size());
                b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
            }
        }
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool Mesh::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;   // 만드는 즉시 다음 제출보다 먼저 들어감
    }

    // ---- 유니폼 버퍼 --------------------------------------------------------------------------

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.size == 0 || o.count == 0 || (!o.dynamic && o.count != 1) || (o.fixed && !o.initialData)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        const uint64_t bindSize = alignUp(o.size, 16);
        const uint64_t stride = o.dynamic ? alignUp(o.size, ctx->gfxLimits.minUniformBufferOffsetAlignment) : bindSize;
        if(bindSize > ctx->gfxLimits.maxUniformBufferBinding || stride * o.count > ctx->limits.maxBufferSize) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UNIFORM_BUFFER_SIZE);
            return {};
        }

        auto b = makeUnique<BufferObject>();
        b->fixed = o.fixed;
        b->dynamic = o.dynamic;
        b->elementSize = o.size;
        b->elementStride = static_cast<uint32_t>(stride);
        b->elementCount = o.count;
        b->bindSize = static_cast<uint32_t>(bindSize);
        b->size = stride * o.count;
        b->usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        YR_CAPTURE(if(detail::gpuCapturePrepared()) b->usage |= WGPUBufferUsage_CopySrc;)
        BufferCopy& c = b->copies[0];
        if(!b->createCopy(&c)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        b->copyCount = 1;

        // initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride. 갱신 가능이면 그림자가 처음 내용입니다.
        Array<uint8_t> bytes(static_cast<size_t>(b->size), 0);
        if(o.initialData) {
            for(uint32_t i = 0; i < o.count; ++i) {
                std::memcpy(bytes.data() + size_t(stride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
            }
        }
        if(o.initialData) b->writeCopy(c, 0, bytes.data(), bytes.size());   // WebGPU 버퍼는 0 으로 시작하므로 없으면 쓸 것이 없음
        if(!o.fixed || detail::keepsForRestore()) b->shadow = std::move(bytes);

        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        UniformBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void UniformBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<WebGPUObject*>(get())->dispose();
    }

    bool UniformBuffer::update(const void* data, uint32_t index, uint32_t offset, uint32_t size) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::UPDATE); cap.resourceArg("resource", *this).uintArg("index", index).uintArg("offset", offset).uintArg("size", size);)
        BufferObject* b = liveBuffer(get());
        if(!b) return false;
        if(b->fixed || !data || index >= b->elementCount || offset > b->elementSize) return false;
        if(size == 0) size = b->elementSize - offset;
        if(size > b->elementSize - offset) return false;
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        const BufferCopy& c = b->copies[ci];
        if(switched) {
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());   // 다른 사본은 낡았을 수 있어 통째로
        }
        else {   // WriteBuffer 는 오프셋·크기가 4 의 배수라 바뀐 범위를 감싸는 4 바이트 경계로 그림자에서 올림
            const size_t begin = at / 4 * 4, end = yr::min<size_t>(alignUp(at + size, 4), b->shadow.size());
            b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
        }
        b->current = ci;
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
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        const BufferCopy& c = b->copies[ci];
        if(switched) {
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());   // 다른 사본은 낡았을 수 있어 통째로
        }
        else {   // update 와 같이 바뀐 칸들을 감싸는 4 바이트 경계로(칸 사이 틈은 그림자 그대로)
            const size_t begin = at / 4 * 4, end = yr::min<size_t>(alignUp(at + size_t(b->elementStride) * (count - 1) + b->elementSize, 4), b->shadow.size());
            b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
        }
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool UniformBuffer::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;
    }

    // ---- 저장 버퍼 (spec-04j G5e) -----------------------------------------------------------------
    // UniformBuffer 와 같은 꼴입니다(갱신 가능이면 링 사본). WGSL 에서는 var<storage, read>·var<storage, read_write> 이고, 동적 자리는
    // 바인드 그룹의 동적 오프셋으로 칸을 고릅니다. 정점·인덱스 입력과 CPU 읽기(CopySrc) 용도는 나중에 더하기만 하도록 미리 켭니다.

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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
        const uint64_t stride = o.dynamic ? alignUp(o.size, ctx->gfxLimits.minStorageBufferOffsetAlignment) : o.size;
        if(o.size > ctx->gfxLimits.maxStorageBufferBinding || stride * o.count > ctx->gfxLimits.maxStorageBufferTotal) {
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
        b->elementStride = static_cast<uint32_t>(stride);
        b->elementCount = o.count;
        b->bindSize = o.size;
        b->size = stride * o.count;
        b->usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc | WGPUBufferUsage_Vertex | WGPUBufferUsage_Index
            | (o.indirect ? WGPUBufferUsage_Indirect : WGPUBufferUsage_None);
        BufferCopy& c = b->copies[0];
        if(!b->createCopy(&c)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        b->copyCount = 1;

        // initialData 는 칸 사이 틈 없이 size × count 바이트, 버퍼는 칸마다 stride. 없으면 0(WebGPU 버퍼는 0 으로 시작).
        Array<uint8_t> bytes(static_cast<size_t>(b->size), 0);
        if(o.initialData) {
            for(uint32_t i = 0; i < o.count; ++i) {
                std::memcpy(bytes.data() + size_t(stride) * i, static_cast<const uint8_t*>(o.initialData) + size_t(o.size) * i, o.size);
            }
            b->writeCopy(c, 0, bytes.data(), bytes.size());
        }
        b->zeroed = !o.initialData && o.fixed;
        if(!o.fixed) b->shadow = std::move(bytes);

        b->generation = ctx->generation;
        ctx->live.link(b.get());
        detail::setGfxResult(GfxResult::OK);
        StorageBuffer created(b.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void StorageBuffer::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<WebGPUObject*>(get())->dispose();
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
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * index + offset;
        std::memcpy(b->shadow.data() + at, data, size);
        const BufferCopy& c = b->copies[ci];
        if(switched) {
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());   // 다른 사본은 낡았을 수 있어 통째로
        }
        else {   // UniformBuffer::update 와 같이 바뀐 범위를 감싸는 4 바이트 경계로
            const size_t begin = at / 4 * 4, end = yr::min<size_t>(alignUp(at + size, 4), b->shadow.size());
            b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
        }
        b->current = ci;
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
        uint32_t ci = 0;
        bool switched = false;
        if(!b->acquireWritableCopy(&ci, &switched)) return false;
        const size_t at = size_t(b->elementStride) * first;
        const auto src = static_cast<const uint8_t*>(data);
        for(uint32_t i = 0; i < count; ++i) std::memcpy(b->shadow.data() + at + size_t(b->elementStride) * i, src + size_t(srcStride) * i, b->elementSize);
        const BufferCopy& c = b->copies[ci];
        if(switched) {
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());   // 다른 사본은 낡았을 수 있어 통째로
        }
        else {   // UniformBuffer::updateRange 와 같음
            const size_t begin = at / 4 * 4, end = yr::min<size_t>(alignUp(at + size_t(b->elementStride) * (count - 1) + b->elementSize, 4), b->shadow.size());
            b->writeCopy(c, begin, b->shadow.data() + begin, end - begin);
        }
        b->current = ci;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    bool StorageBuffer::isUploaded() const {
        if(!liveBuffer(get())) return false;
        return true;
    }

    // =====================================================================
    // 텍스처·샘플러 (spec-04h G4e-1, G2d 를 따라감)
    // =====================================================================

    namespace {
        struct SamplerObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            WGPUSampler sampler{};
            SamplerCreationOptions options;   // 같은 옵션이면 이 객체를 다시 씀

            SamplerObject& operator=(SamplerObject&&) = default;
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<SamplerObject*>(o);
                *this = std::move(*f);
                *f = SamplerObject{};
                return true;
            }
            ~SamplerObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(sampler) { wgpuSamplerRelease(sampler); sampler = nullptr; }
            }
        };

        /// 텍스처. view 는 셰이더가 읽는 보기(렌더 타깃이면 sampledAfter 일 때만, 깊이·스텐실이면 깊이만)이고,
        /// 첨부용 보기는 패스가 듭니다.
        struct TextureObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            WGPUTexture texture{};
            WGPUTextureView view{};
            uint32_t width = 0, height = 0;
            TextureKind kind = TextureKind::FLOAT_2D;   // 세트의 레이아웃 열쇠
            bool storage = false;                       // 저장 텍스처(G5e): 같은 보기를 저장 자리에도 묶음(밉 1)
            bool volume = false;                        // TEXTURE_3D(저장 자리면 3D 보기, 복사·읽기 원본 아님)
            bool arrayType = false;                     // TEXTURE_2D_ARRAY(저장 자리의 image2DArray 대조, spec-04r G10)
            uint32_t mipLevels = 1;
            uint32_t layers = 1, depth = 1;             // 층 수(배열)·z 칸 수(3D) — 복사 원본의 범위(spec-04r G10b)
            Array<WGPUTextureView> mipViews;      // 저장 텍스처의 밉이 2 이상: 밉마다 보기(밉 하나·층 통째 — 저장 자리)
            TextureFormat engineFormat = TextureFormat::NONE;   // 저장 텍스처 자리의 포맷 한정자와 대조
            bool keptSamples = false;  // 패스의 MSAA 본체를 keepSamples 로 만듦(LOAD·공유 가능, 셰이더로 읽을 수 있음 — spec-04q G9b)
            bool msRead = false;       // 패스의 MSAA 본체에 TextureBinding 용도가 있음(셰이더 resolve 가 읽음)
            /// TextureCreationOptions::renderTarget(spec-38 GB①): RenderAttachment 용도가 있어 패스가 (layer, mip) 하나의 보기를 첨부로 만듦.
            /// 하위 자원의 쓰임 전이는 WebGPU 가 패스 경계마다 맞춥니다(Vulkan 의 레이아웃 전이 자리를 구현이 함).
            bool renderTarget = false;
            /// TextureCreationOptions::generateMips(spec-38 GB②): RenderAttachment 용도로 만들고, 층 우선으로 (층, 밉 m = 1 ~) 마다 밉 m 의
            /// 첨부 보기와 밉 m-1 을 읽는 그룹을 둡니다(MipChain). 밉이 1 이면 비어 있음.
            bool generateMips = false;
            bool updatable = false;   // TextureCreationOptions::updatable(spec-38 GB③) — Texture::updateRegion 을 받음(데이터 없으면 0 으로 시작 — WebGPU 텍스처는 0 으로 시작)
            Array<WGPUTextureView> mipGenViews;
            Array<WGPUBindGroup> mipGenGroups;
            WGPURenderPipeline mipPipeline{};   // ctx->mipKit 의 것(놓지 않음)
            bool stencilSampledAfter = false;   // TextureCreationOptions::stencilSampledAfter(spec-38 GB④) — Texture::stencil() 을 받음
            /// 스텐실 보기(spec-38 GB④): texture 는 비어 있고(owner 의 것), view 는 owner 텍스처의 StencilOnly 보기(모든 층·밉 — 종류는
            /// UINT_2D·UINT_2D_ARRAY — 큐브도 면 6 층의 2D 배열). owner 의 참조를 쥐어 원래 텍스처가 함께 삽니다.
            bool stencilOnly = false;
            Texture owner;
            /// 이 텍스처의 스텐실 보기(Texture::stencil 이 처음에 만들고 다시 돌려줌). 참조를 쥐지 않습니다(보기가 이것을 쥐므로 고리) —
            /// 보기의 마지막 참조가 놓일 때 Texture::disposeValue 가 비웁니다.
            TextureObject* stencilView = nullptr;
            Sampler defaultSampler;   // 세트에서 샘플러를 생략하면 씀. 텍스처가 참조를 쥠
            bool target = false;      // 패스·사슬이 만든 타깃(본체 포함). 재료(TargetRecipe)가 되살림
            /// 되살린 렌더 타깃(spec-62): 아직 아무것도 그리지 않은 하위 자원(층 × 밉 수 + 밉)이 1. 처음 쓰는 패스가 LOAD 면 지움 값으로
            /// 시작합니다. 되살린 적이 없으면 비어 있음.
            Array<uint8_t> noContent;

            TextureObject& operator=(TextureObject&&) = default;
            /// 패스 타깃은 재료(TargetRecipe)가 되살리고, 데이터 텍스처는 세트가 읽는 꼴이 같아야 합니다(큐브는 배열이 아닌 층 6).
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<TextureObject*>(o);
                if(target || f->target || stencilOnly != f->stencilOnly || arrayType != f->arrayType || volume != f->volume || storage != f->storage
                    || (!arrayType && layers != f->layers) || formatBaseType(engineFormat) != formatBaseType(f->engineFormat)) return false;
                TextureObject* const keptView = stencilView;   // 스텐실 보기는 이것을 가리킨 채 따로 되살아남
                *this = std::move(*f);
                stencilView = keptView;
                *f = TextureObject{};
                return true;
            }
            ~TextureObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(WGPUBindGroup g : mipGenGroups) wgpuBindGroupRelease(g);
                mipGenGroups.clear();
                for(WGPUTextureView v : mipGenViews) wgpuTextureViewRelease(v);
                mipGenViews.clear();
                mipPipeline = nullptr;
                for(WGPUTextureView v : mipViews) wgpuTextureViewRelease(v);
                mipViews.clear();
                if(view) { wgpuTextureViewRelease(view); view = nullptr; }
                if(texture) {
                    if(!ctx->recording) wgpuTextureDestroy(texture);
                    wgpuTextureRelease(texture);
                    texture = nullptr;
                }
            }
        };

        /// 패스·사슬이 만든 타깃의 재료(spec-62 4단계). 텍스처마다 하나씩이라 여러 패스가 함께 쓰는(shareFrom) 것도 앱이 따로 쥔 것도 한 번에
        /// 됩니다. 첨부 보기는 패스가 다시 만듭니다. 그린 내용은 돌아오지 않습니다(TextureObject::noContent).
        class TargetRecipe final : public detail::GfxRecipe {
        public:
            /// view 는 셰이더가 읽는 보기의 기술자. 읽지 않으면 nullptr.
            TargetRecipe(const WGPUTextureDescriptor& desc, const WGPUTextureViewDescriptor* view) : GfxRecipe(0), desc(desc), hasView(view != nullptr) {
                if(view) viewDesc = *view;
            }
            bool remake(detail::GfxObject* o) const override {
                auto t = static_cast<TextureObject*>(o);
                t->texture = wgpuDeviceCreateTexture(ctx->device, &desc);
                if(!t->texture) {
                    detail::setGfxResult(GfxResult::BACKEND_ERROR);
                    return false;
                }
                if(hasView) t->view = wgpuTextureCreateView(t->texture, &viewDesc);
                ctx->live.revive(t, lostObjects, ctx->generation);
                return true;
            }
        private:
            WGPUTextureDescriptor desc;
            WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            bool hasView;
        };

        /// 밉 사슬 채우기 한 건(spec-38 GB② — 생성 때 올린 뒤·TransferPass::generateMips): 층 [firstLayer, +layerCount) 마다 밉 m-1 을 읽어
        /// 밉 m 에 그리는 작은 렌더 패스(전체 화면 삼각형 + 2×2 박스, WebGPU 에는 고정 기능 밉 생성이 없음). 하위 자원의 쓰임 전이는
        /// WebGPU 가 패스 경계마다 맞춥니다(Vulkan 의 장벽 자리를 구현이 함).
        struct MipChain {
            const TextureObject* t = nullptr;
            uint32_t firstLayer = 0, layerCount = 1;

            void record(WGPUCommandEncoder cmd) const {
                for(uint32_t layer = firstLayer; layer < firstLayer + layerCount; ++layer) {
                    for(uint32_t m = 1; m < t->mipLevels; ++m) {
                        const uint32_t i = layer * (t->mipLevels - 1) + (m - 1);
                        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                        ca.view = t->mipGenViews[i];
                        ca.loadOp = WGPULoadOp_Clear;   // 모든 픽셀을 덮으므로 이전 내용은 필요 없음
                        ca.storeOp = WGPUStoreOp_Store;
                        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                        rp.colorAttachmentCount = 1;
                        rp.colorAttachments = &ca;
                        WGPURenderPassEncoder e = wgpuCommandEncoderBeginRenderPass(cmd, &rp);
                        wgpuRenderPassEncoderSetPipeline(e, t->mipPipeline);
                        wgpuRenderPassEncoderSetBindGroup(e, 0, t->mipGenGroups[i], 0, nullptr);
                        wgpuRenderPassEncoderDraw(e, 3, 1, 0, 0);
                        wgpuRenderPassEncoderEnd(e);
                        wgpuRenderPassEncoderRelease(e);
                    }
                }
            }
        };
    }

    // ---- 샘플러 --------------------------------------------------------------------------------

    Sampler Graphics::createSampler(const SamplerCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        if(o.maxAnisotropy == 0 || !(o.minLod <= o.maxLod)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 같은 옵션이면 있는 것을 돌려줍니다(엔진의 합치기). 만드는 쪽이 카운터를 올려서 넘깁니다.
        for(WebGPUObject* v : ctx->samplers) {
            auto s = static_cast<SamplerObject*>(v);
            if(s->options == o) {
                ++s->refs;
                detail::setGfxResult(GfxResult::OK);
                Sampler created(s);
                YR_CAPTURE(cap.resourceArg("resource", created).sent();)
                return created;
            }
        }

        // 열거형 → WebGPU 값 표. 칸 수는 열거형의 마지막 값으로 맞춥니다.
        constexpr WGPUFilterMode FILTERS[] = { WGPUFilterMode_Nearest, WGPUFilterMode_Linear };
        constexpr WGPUMipmapFilterMode MIP_FILTERS[] = { WGPUMipmapFilterMode_Nearest, WGPUMipmapFilterMode_Linear };
        constexpr WGPUAddressMode ADDRESS_MODES[] = { WGPUAddressMode_Repeat, WGPUAddressMode_MirrorRepeat, WGPUAddressMode_ClampToEdge };
        constexpr WGPUCompareFunction COMPARE_OPS[] = {
            WGPUCompareFunction_Never, WGPUCompareFunction_Less, WGPUCompareFunction_Equal, WGPUCompareFunction_LessEqual,
            WGPUCompareFunction_Greater, WGPUCompareFunction_NotEqual, WGPUCompareFunction_GreaterEqual, WGPUCompareFunction_Always };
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

        // 이방성(maxAnisotropy > 1)은 WebGPU 에서 거르기가 모두 linear 여야 하므로 셋을 linear 로 바꿉니다(D3D11 의 이방성 필터와
        // 같은 결과). 상한 16 으로 줄입니다(구현도 줄임). lodMinClamp 는 음수가 될 수 없어 0 으로 자릅니다.
        const bool anisotropic = o.maxAnisotropy > 1;
        WGPUSamplerDescriptor d = WGPU_SAMPLER_DESCRIPTOR_INIT;
        d.addressModeU = ADDRESS_MODES[static_cast<size_t>(o.addressU)];
        d.addressModeV = ADDRESS_MODES[static_cast<size_t>(o.addressV)];
        d.addressModeW = ADDRESS_MODES[static_cast<size_t>(o.addressW)];
        d.magFilter = anisotropic ? WGPUFilterMode_Linear : FILTERS[static_cast<size_t>(o.magFilter)];
        d.minFilter = anisotropic ? WGPUFilterMode_Linear : FILTERS[static_cast<size_t>(o.minFilter)];
        d.mipmapFilter = anisotropic ? WGPUMipmapFilterMode_Linear : MIP_FILTERS[static_cast<size_t>(o.mipFilter)];
        d.lodMinClamp = yr::max(0.0f, o.minLod);
        d.lodMaxClamp = yr::max(d.lodMinClamp, o.maxLod);
        d.compare = o.compare ? COMPARE_OPS[static_cast<size_t>(o.compareOp)] : WGPUCompareFunction_Undefined;
        d.maxAnisotropy = static_cast<uint16_t>(yr::min<uint32_t>(o.maxAnisotropy, ctx->gfxLimits.maxAnisotropy));

        auto s = makeUnique<SamplerObject>();
        s->options = o;
        s->sampler = wgpuDeviceCreateSampler(ctx->device, &d);
        if(!s->sampler) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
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
        auto s = static_cast<WebGPUObject*>(get());
        if(s->isCurrent()) {   // 합치기 표에서 빼야 같은 옵션으로 다시 만들 때 놓이는 중인 것을 돌려주지 않음
            auto& v = ctx->samplers;
            v.erase(yr::find(v.begin(), v.end(), s));
        }
        s->dispose();
    }

    // ---- 텍스처 --------------------------------------------------------------------------------

    Texture Graphics::createTexture(const TextureCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        const WGPUTextureFormat format = toWGPUFormat(o.format);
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
        if(format == WGPUTextureFormat_Undefined || o.width == 0 || o.height == 0 || (!o.data && !o.storage && !o.renderTarget && !o.updatable)
            || o.mipLevels == 0 || o.mipLevels > maxMips || (cube && o.width != o.height)
            || (array ? o.arrayLayers == 0 : o.arrayLayers != 1) || (volume ? o.depth == 0 : o.depth != 1)
            || o.width % blockW != 0 || o.height % blockH != 0) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 깊이 텍스처는 패스 타깃(renderTarget, spec-38 GB①)으로만 생깁니다. 데이터에서 올리는 길은 두지 않습니다.
        // 셰이더는 깊이를 비교 샘플러로만 읽습니다(texture_depth_2d·texture_depth_cube — 깊이 배열은 셰이더 종류가 없어 읽지 못함).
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
        // 스텐실 읽기(spec-38 GB④): renderTarget 인 D24S8 만(StencilOnly 보기)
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
        if(!supportsFormat(o.format, FormatUsage::SAMPLED)) {   // R32F 는 float32-filterable 이 있어야 filtering 샘플러로 읽힘, 압축은 기능에 달림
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
        t->kind = cube ? TextureKind::FLOAT_CUBE : array ? TextureKind::FLOAT_2D_ARRAY : volume ? TextureKind::FLOAT_3D : TextureKind::FLOAT_2D;
        if(formatBaseType(o.format) != ShaderBaseType::FLOAT) {   // 정수(spec-04r G10c): 2D 만 셰이더 종류가 있음
            t->kind = cube || array || volume ? TextureKind::OTHER
                : formatBaseType(o.format) == ShaderBaseType::UINT ? TextureKind::UINT_2D : TextureKind::SINT_2D;
        }
        if(depthFormat) t->kind = cube ? TextureKind::DEPTH_CUBE : array ? TextureKind::OTHER : TextureKind::DEPTH_2D;
        t->renderTarget = o.renderTarget;
        t->generateMips = o.generateMips;
        t->updatable = o.updatable;
        t->stencilSampledAfter = o.stencilSampledAfter;
        t->storage = o.storage;
        t->volume = volume;
        t->arrayType = array;
        t->mipLevels = o.mipLevels;
        t->layers = cube ? 6 : array ? o.arrayLayers : 1;
        t->depth = volume ? o.depth : 1;
        t->engineFormat = o.format;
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

        // 큐브는 층 6 장의 2D 텍스처 + 큐브 보기. 원본 데이터 순서(면마다 밉 0, 1, …)대로 WriteTexture(행 정렬 제약 없음 — 사양)
        // 압축 포맷은 행 = 블록 한 행이고(bytesPerRow·rowsPerImage 도 블록 단위), 복사 크기는 블록의 배수여야 해서 4 보다 작은 밉은
        // 블록 하나로 늘려 씁니다(밉의 물리 크기 — 사양 copy 의 physical size).
        const uint32_t layers = cube ? 6 : array ? o.arrayLayers : 1;
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        // 저장 텍스처는 복사·읽기의 원본이 되므로 CopySrc 도(spec-04n)
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst
            | (o.storage ? WGPUTextureUsage_StorageBinding | WGPUTextureUsage_CopySrc : WGPUTextureUsage_None)
            | (o.renderTarget || o.generateMips ? WGPUTextureUsage_RenderAttachment : WGPUTextureUsage_None);
        YR_CAPTURE(if(detail::gpuCapturePrepared()) td.usage |= WGPUTextureUsage_CopySrc;)   // 캡처가 읽음(spec-65 FC3)
        td.dimension = volume ? WGPUTextureDimension_3D : WGPUTextureDimension_2D;
        td.size = WGPUExtent3D{ o.width, o.height, volume ? o.depth : layers };
        td.format = format;
        td.mipLevelCount = o.mipLevels;
        td.sampleCount = 1;
        t->texture = wgpuDeviceCreateTexture(ctx->device, &td);
        if(!t->texture) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        const uint8_t* src = static_cast<const uint8_t*>(o.data);   // 데이터 없는 저장 텍스처는 0 으로 시작(WebGPU 텍스처는 0 으로 시작)
        for(uint32_t mip = 0; volume && src && mip < o.mipLevels; ++mip) {   // 3D: 밉마다 z 조각을 한 번에(압축 없음)
            const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip), d = yr::max(1u, o.depth >> mip);
            WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            dst.texture = t->texture;
            dst.mipLevel = mip;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = w * blockBytes;
            layout.rowsPerImage = h;
            const WGPUExtent3D extent{ w, h, d };
            const size_t bytes = size_t(w) * h * d * blockBytes;
            wgpuQueueWriteTexture(ctx->queue, &dst, src, bytes, &layout, &extent);
            src += bytes;
        }
        // 밉 생성(generateMips)이면 원본은 층마다 밉 0 만이고, 나머지 밉은 올린 뒤 그리기로 채웁니다(MipChain, 아래).
        const uint32_t dataMips = o.generateMips ? 1 : o.mipLevels;
        for(uint32_t layer = 0; layer < layers && src && !volume; ++layer) {
            for(uint32_t mip = 0; mip < dataMips; ++mip) {
                const uint32_t w = yr::max(1u, o.width >> mip), h = yr::max(1u, o.height >> mip);
                const uint32_t blocksX = (w + blockW - 1) / blockW, blocksY = (h + blockH - 1) / blockH;
                WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                dst.texture = t->texture;
                dst.mipLevel = mip;
                dst.origin = WGPUOrigin3D{ 0, 0, layer };
                WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
                layout.bytesPerRow = blocksX * blockBytes;
                layout.rowsPerImage = blocksY;
                const WGPUExtent3D extent{ blocksX * blockW, blocksY * blockH, 1 };
                const size_t bytes = size_t(blocksX) * blocksY * blockBytes;
                wgpuQueueWriteTexture(ctx->queue, &dst, src, bytes, &layout, &extent);
                src += bytes;
            }
        }
        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        vd.dimension = cube ? WGPUTextureViewDimension_Cube : array ? WGPUTextureViewDimension_2DArray
            : volume ? WGPUTextureViewDimension_3D : WGPUTextureViewDimension_2D;
        if(depthFormat) vd.aspect = WGPUTextureAspect_DepthOnly;   // 셰이더 보기는 깊이만(깊이·스텐실 포맷 — 패스의 sampledAfter 깊이와 같음)
        t->view = wgpuTextureCreateView(t->texture, &vd);
        for(uint32_t m = 0; o.storage && o.mipLevels > 1 && m < o.mipLevels; ++m) {   // 저장 자리는 밉 하나의 보기(spec-04r G10)
            vd.baseMipLevel = m;
            vd.mipLevelCount = 1;
            t->mipViews.pushBack(wgpuTextureCreateView(t->texture, &vd));
        }

        // 밉 생성(spec-38 GB②): 포맷의 파이프라인(처음이면 키트도), (층, 밉 m = 1 ~) 마다 밉 m 첨부 보기와 밉 m-1 을 읽는 그룹
        if(o.generateMips && o.mipLevels > 1) {
            WebGPUContext::MipKit& kit = ctx->mipKit;
            for(const WebGPUContext::MipKit::Entry& e : kit.entries) if(e.format == format) t->mipPipeline = e.pipeline;
            if(!t->mipPipeline) {
                if(!kit.groupLayout) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = 0;
                    e.visibility = WGPUShaderStage_Fragment;
                    e.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;   // textureLoad 만(R32F 처럼 거를 수 없는 포맷도)
                    e.texture.viewDimension = WGPUTextureViewDimension_2DArray;
                    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
                    ld.entryCount = 1;
                    ld.entries = &e;
                    kit.groupLayout = wgpuDeviceCreateBindGroupLayout(ctx->device, &ld);
                    WGPUPipelineLayoutDescriptor pl = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
                    pl.bindGroupLayoutCount = 1;
                    pl.bindGroupLayouts = &kit.groupLayout;
                    kit.layout = wgpuDeviceCreatePipelineLayout(ctx->device, &pl);
                }
                const unsigned char* const blobData[2] = { msaa_resolve_vert_yrsh, mipgen_frag_yrsh };
                const size_t blobSize[2] = { msaa_resolve_vert_yrsh_size, mipgen_frag_yrsh_size };
                for(uint32_t k = 0; k < 2; ++k) {
                    WGPUShaderModule& m = k == 0 ? kit.vs : kit.fs;
                    if(m) continue;
                    ShaderBlob blob;
                    size_t size = 0;
                    const void* code = ShaderBlob::open(blobData[k], blobSize[k], &blob) == ShaderBlob::Result::OK ? blob.code(ShaderTarget::WGSL, &size) : nullptr;
                    if(!code) {
                        detail::setGfxResult(GfxResult::NO_SHADER_BLOB);
                        return {};
                    }
                    WGPUShaderSourceWGSL wsrc = WGPU_SHADER_SOURCE_WGSL_INIT;
                    wsrc.code = WGPUStringView{ static_cast<const char*>(code), size };
                    WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
                    sd.nextInChain = &wsrc.chain;
                    m = wgpuDeviceCreateShaderModule(ctx->device, &sd);
                }
                WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
                target.format = format;
                WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
                fs.module = kit.fs;
                fs.entryPoint = WGPUStringView{ "main", WGPU_STRLEN };
                fs.targetCount = 1;
                fs.targets = &target;
                WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
                pd.layout = kit.layout;
                pd.vertex.module = kit.vs;
                pd.vertex.entryPoint = WGPUStringView{ "main", WGPU_STRLEN };
                pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
                pd.multisample.count = 1;
                pd.fragment = &fs;
                t->mipPipeline = wgpuDeviceCreateRenderPipeline(ctx->device, &pd);
                if(!t->mipPipeline) {
                    detail::setGfxResult(GfxResult::BACKEND_ERROR);
                    return {};
                }
                kit.entries.pushBack({ format, t->mipPipeline });
            }
            for(uint32_t layer = 0; layer < layers; ++layer) {
                for(uint32_t m = 1; m < o.mipLevels; ++m) {
                    WGPUTextureViewDescriptor av = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;   // 밉 m 첨부
                    av.dimension = WGPUTextureViewDimension_2D;
                    av.baseMipLevel = m;
                    av.mipLevelCount = 1;
                    av.baseArrayLayer = layer;
                    av.arrayLayerCount = 1;
                    t->mipGenViews.pushBack(wgpuTextureCreateView(t->texture, &av));
                    WGPUTextureViewDescriptor sv = av;   // 밉 m-1 원본(층 하나의 2D 배열 — mipgen.frag)
                    sv.dimension = WGPUTextureViewDimension_2DArray;
                    sv.baseMipLevel = m - 1;
                    const WGPUTextureView sourceView = wgpuTextureCreateView(t->texture, &sv);
                    WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
                    be.binding = 0;
                    be.textureView = sourceView;
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = kit.groupLayout;
                    gd.entryCount = 1;
                    gd.entries = &be;
                    t->mipGenGroups.pushBack(wgpuDeviceCreateBindGroup(ctx->device, &gd));
                    wgpuTextureViewRelease(sourceView);   // 그룹이 참조를 쥠
                }
            }
            // 올린 밉 0 에서 채움(WriteTexture 뒤 같은 큐 순서). 노드를 기록하는 중일 수 있어 ctx->submit(push 링을 비움)이 아니라 큐에 바로
            if(o.data) {
                WGPUCommandEncoder cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
                const MipChain chain{ t.get(), 0, layers };
                chain.record(cmd);
                WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
                wgpuQueueSubmit(ctx->queue, 1, &buffer);
                wgpuCommandBufferRelease(buffer);
                wgpuCommandEncoderRelease(cmd);
            }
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

    namespace {
        /// owner(depth24plus-stencil8, 표본 1, TextureBinding — 패스의 깊이 타깃이나 stencilSampledAfter 텍스처)의 스텐실 보기(spec-38 GB④).
        /// 모든 층·밉의 StencilOnly 보기이고 종류는 owner 가 2D 면 UINT_2D, 2D 배열·큐브면 UINT_2D_ARRAY(큐브는 면 6 층 — 정수 텍스처는
        /// WGSL 에서 큐브로 읽을 길이 없음). 기본 샘플러는 가장 가까운 점(정수). 참조 하나를 든
        /// 객체를 돌려주고(부르는 쪽이 Texture 로 감쌈), 실패하면 nullptr(결과는 남김).
        TextureObject* createStencilView(const Texture& owner) {
            auto ot = static_cast<const TextureObject*>(owner.get());
            auto t = makeUnique<TextureObject>();
            t->width = ot->width;
            t->height = ot->height;
            t->mipLevels = ot->mipLevels;
            t->layers = ot->layers;
            t->arrayType = ot->arrayType || ot->layers > 1;   // 큐브도 2D 배열
            t->engineFormat = ot->engineFormat;
            t->kind = t->arrayType ? TextureKind::UINT_2D_ARRAY : TextureKind::UINT_2D;
            t->stencilOnly = true;
            t->owner = owner;
            SamplerCreationOptions so{};
            so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
            t->defaultSampler = Graphics::createSampler(so);
            if(!t->defaultSampler) return nullptr;   // 결과는 createSampler 가 남김
            WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            vd.format = WGPUTextureFormat_Stencil8;
            vd.dimension = t->arrayType ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D;
            vd.baseMipLevel = 0;
            vd.mipLevelCount = ot->mipLevels;
            vd.baseArrayLayer = 0;
            vd.arrayLayerCount = ot->layers;
            vd.aspect = WGPUTextureAspect_StencilOnly;
            t->view = wgpuTextureCreateView(ot->texture, &vd);
            if(!t->view) {
                detail::setGfxResult(GfxResult::BACKEND_ERROR);
                return nullptr;
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            detail::setGfxResult(GfxResult::OK);
            return t.release();
        }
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

    // 부분 갱신(spec-38 GB③): wgpuQueueWriteTexture — 큐 순서라 앞서 낸 노드는 이전 내용, 뒤에 내는 노드(기록 중인 노드도 — 노드는 끝에서
    // 제출)는 새 내용을 봅니다. 구현이 원본을 복사해 두므로 바로 돌아옵니다. 압축 포맷의 복사 크기는 블록의 배수(밉 끝의 조각 블록은 물리 크기로
    // 늘림 — createTexture 와 같음). 3D 는 z 조각을 원점 z 로, 배열·큐브는 층을 원점 z 로.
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
        if(!ctx || !ctx->device || ctx->lost) return false;
        uint32_t rowSize = 0, rows = 0;
        if(!t->updatable || !data
            || !detail::checkTextureRegion(t->engineFormat, t->width, t->height, t->depth, t->layers, t->mipLevels, t->volume,
                layer, mip, x, y, width, height, rowBytes, &rowSize, &rows)) {
            return false;
        }
        const uint32_t blockW = formatBlockWidth(t->engineFormat), blockH = formatBlockHeight(t->engineFormat);
        const uint32_t pitch = rowBytes ? rowBytes : rowSize;
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = t->texture;
        dst.mipLevel = mip;
        dst.origin = WGPUOrigin3D{ x, y, layer };
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = pitch;
        layout.rowsPerImage = rows;
        const WGPUExtent3D extent{ (width + blockW - 1) / blockW * blockW, (height + blockH - 1) / blockH * blockH, 1 };
        wgpuQueueWriteTexture(ctx->queue, &dst, data, size_t(pitch) * (rows - 1) + rowSize, &layout, &extent);
        if(!t->noContent.empty() && !t->volume) t->noContent[size_t(layer) * t->mipLevels + mip] = 0;
        YR_CAPTURE(cap.sent();)
        return true;
    }

    // 비압축 엔진 포맷은 모두 WebGPU 코어의 렌더 가능·샘플 가능 포맷입니다(사양 texture format capabilities). 다만 R32F 는 기능
    // float32-filterable 이 없으면 unfilterable-float 라 filtering 샘플러로 못 읽으므로 SAMPLED 가 거짓이고, 깊이는 비교 샘플러로만 읽습니다.
    // 압축 포맷은 기능이 있으면 샘플링만 됩니다.
    bool Graphics::supportsFormat(TextureFormat format, FormatUsage usage, uint32_t samples) {
        if(!ctx || !ctx->device) return false;
        if(format == TextureFormat::NONE || toWGPUFormat(format) == WGPUTextureFormat_Undefined) return false;
        // 표본 수: WebGPU 는 1·4 만(사양). 4 는 타깃 둘만이고, 사양의 포맷 능력 표에서 다중 표본·resolve 가 되는 것만입니다 —
        // 엔진 색 포맷 중 R32_FLOAT 는 다중 표본이 안 되고(코어), 나머지 색·깊이 포맷은 됩니다.
        if(samples != 1) {
            if(samples != 4) return false;
            if(usage != FormatUsage::COLOR_TARGET && usage != FormatUsage::DEPTH_TARGET) return false;
            if(format == TextureFormat::R32_FLOAT) return false;
            if(formatBaseType(format) != ShaderBaseType::FLOAT) return false;   // 정수 MSAA 는 없음(엔진 규칙, spec-04r G10c)
        }
        switch(usage) {
            case FormatUsage::SAMPLED:
                if(format == TextureFormat::BC4_UNORM || format == TextureFormat::BC7_UNORM || format == TextureFormat::BC7_SRGB) {
                    return ctx->compressionBC;
                }
                if(format == TextureFormat::EAC_R11_UNORM || format == TextureFormat::ETC2_RGBA8_UNORM
                    || format == TextureFormat::ETC2_RGBA8_SRGB) return ctx->compressionETC2;
                if(format == TextureFormat::ASTC_4X4_UNORM || format == TextureFormat::ASTC_4X4_SRGB) return ctx->compressionASTC;
                return format != TextureFormat::R32_FLOAT || ctx->float32Filterable;
            case FormatUsage::COLOR_TARGET: return !isDepthFormat(format) && !isCompressedFormat(format);
            case FormatUsage::DEPTH_TARGET: return isDepthFormat(format);
            // 코어의 저장 포맷 중 엔진 포맷은 RGBA8_UNORM·RGBA16_FLOAT·R32_FLOAT(쓰기만·읽기만)이고, 읽고 쓰기는 R32_FLOAT 뿐입니다(사양
            // texture format capabilities). 저장 텍스처도 늘 샘플링할 수 있게 만드므로 SAMPLED 도 봅니다(Vulkan 과 같음).
            // 정수(spec-04r G10c): r32uint·r32sint·rg32uint 는 코어 저장 포맷이고 읽고 쓰기는 r32uint·r32sint 까지입니다.
            case FormatUsage::STORAGE:
                return (format == TextureFormat::RGBA8_UNORM || format == TextureFormat::RGBA16_FLOAT || format == TextureFormat::R32_FLOAT
                    || format == TextureFormat::R32_UINT || format == TextureFormat::R32_SINT || format == TextureFormat::RG32_UINT)
                    && supportsFormat(format, FormatUsage::SAMPLED);
            case FormatUsage::STORAGE_READ_WRITE:
                return (format == TextureFormat::R32_FLOAT || format == TextureFormat::R32_UINT || format == TextureFormat::R32_SINT)
                    && supportsFormat(format, FormatUsage::SAMPLED);
            // 밉 생성(spec-38 GB②)은 그리기 길(MipChain — textureLoad 로 읽어 그림): 비압축 색 float 는 모두 렌더 가능(코어). 압축·정수·깊이는 거짓
            case FormatUsage::GENERATE_MIPS:
                return !isDepthFormat(format) && !isCompressedFormat(format) && formatBaseType(format) == ShaderBaseType::FLOAT;
        }
        YR_DEBUG_ALERT("unknown FormatUsage", static_cast<uint32_t>(usage));
        return false;
    }

    // =====================================================================
    // 셰이더 모듈 (spec-04h G4e-1, G2e 를 따라감)
    // =====================================================================

    namespace {
        /// 셰이더 한 단계. 컨테이너의 WGSL 로 만든 모듈과, 쓸 것(레이아웃, WGSL 에서 읽은 세트별 텍스처·샘플러 종류, push 크기,
        /// 정점 입력)을 복사해 듭니다.
        struct ShaderModuleObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            WGPUShaderModule module{};
            ShaderStage stage = ShaderStage::VERTEX;
            uint32_t pushSize = 0;
            ShaderSetLayout sets[SHADER_SET_COUNT]{};
            SetKinds kinds[SHADER_SET_COUNT];   // WGSL 선언에서 읽은 세트마다 원소별 종류
            bool blendSource1 = false;   // 조각 셰이더가 @blend_src(1) 을 내는가(SRC1 블렌드 인자에 필요)
            uint32_t inputAttachmentMask = 0;   // YR_INPUT_ATTACHMENTS 의 마스크(조각 셰이더, 없으면 0)
            bool inputMultisample = false;        // #pragma yr_input_multisample 판(spec-04q G9c — 표본 > 1 사슬 전용)
            Array<ShaderVertexInput> vertexInputs;

            ShaderModuleObject& operator=(ShaderModuleObject&&) = default;
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<ShaderModuleObject*>(o);
                *this = std::move(*f);
                *f = ShaderModuleObject{};
                return true;
            }
            ~ShaderModuleObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(module) { wgpuShaderModuleRelease(module); module = nullptr; }
            }
        };
    }

    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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
        // 지오메트리·테셀레이션은 WebGPU 에 없습니다(도구도 WGSL 블롭을 만들지 않음).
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
        const char* code = static_cast<const char*>(blob.code(ShaderTarget::WGSL, &codeSize));
        if(!code) {
            // 벗긴 컨테이너(spec-26 — Release·내보내기 판)면 그 원인, 아니면 원래 이 대상으로 굽지 못한 셰이더
            if(blob.stripped(ShaderTarget::WGSL)) {
                LOGWITH("Shader blob stripped from this container (Release/export build): wgsl");
                detail::setGfxResult(GfxResult::NO_SHADER_BLOB, GfxReason::BLOB_STRIPPED);
            }
            else { detail::setGfxResult(GfxResult::NO_SHADER_BLOB); }
            return {};
        }

        auto m = makeUnique<ShaderModuleObject>();
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            m->sets[s] = *blob.setLayout(s);
            m->kinds[s].textures.assign(m->sets[s].count[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)], TextureKind::NONE);
            m->kinds[s].samplers.assign(m->sets[s].count[static_cast<uint32_t>(ShaderResourceType::SAMPLER)], SamplerKind::NONE);
        }

        // WGSL 선언에서 세트마다 텍스처·샘플러 종류를 읽습니다. Tint 가 한 줄에 "@group(1u) @binding(1u) var albedo : texture_2d<f32>;"
        // 꼴로 씁니다. push(그룹 3 의 var<uniform>)와 UBO 는 텍스처·샘플러가 아니라 건너뜁니다.
        const String text(code, codeSize);
        for(size_t at = text.find("@group("); at != String::NPOS; at = text.find("@group(", at + 1)) {
            const size_t lineEnd = text.findFirstOf(";\n", at);
            const String line = text.substr(at, lineEnd == String::NPOS ? String::NPOS : lineEnd - at);
            const unsigned long group = std::strtoul(line.cStr() + 7, nullptr, 10);
            const size_t colon = line.find(" : ");
            if(group >= SHADER_SET_COUNT || colon == String::NPOS) continue;
            const String type = line.substr(colon + 3);
            if(type.rfind("texture_storage", 0) == 0) {   // 저장 텍스처는 레이아웃의 포맷·접근으로(G5e), 차원만 여기서
                if(type.rfind("texture_storage_3d", 0) == 0) m->kinds[group].storage3D = true;
                continue;
            }
            // 원소 번호: WGSL 바인딩은 세트 안 원소마다 하나(타입 순서) — 그 타입 앞 원소 수를 빼면 타입 안 원소입니다.
            const size_t bindingAt = line.find("@binding(");
            const uint32_t wgslBinding = bindingAt == String::NPOS ? 0u : uint32_t(std::strtoul(line.cStr() + bindingAt + 9, nullptr, 10));
            const uint16_t* counts = m->sets[group].count;
            uint32_t texturesBefore = 0, samplersBefore = 0;
            for(uint32_t t = 0; t < static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE); ++t) texturesBefore += counts[t];
            samplersBefore = texturesBefore + counts[static_cast<uint32_t>(ShaderResourceType::SAMPLED_TEXTURE)];
            Array<TextureKind>& tk = m->kinds[group].textures;
            Array<SamplerKind>& sk = m->kinds[group].samplers;
            const uint32_t te = wgslBinding - texturesBefore, se = wgslBinding - samplersBefore;
            TextureKind* tslot = wgslBinding >= texturesBefore && te < tk.size() ? &tk[te] : nullptr;
            SamplerKind* sslot = wgslBinding >= samplersBefore && se < sk.size() ? &sk[se] : nullptr;
            TextureKind tkind = TextureKind::NONE;
            SamplerKind skind = SamplerKind::NONE;
            if(line.find("yr_input_attachments") != String::NPOS) continue;   // 입력 첨부는 그 타입의 레이아웃 칸으로(사슬 폴백)
            if(type.rfind("texture_depth_cube", 0) == 0) tkind = TextureKind::DEPTH_CUBE;
            else if(type.rfind("texture_depth_2d", 0) == 0) tkind = TextureKind::DEPTH_2D;
            else if(type.rfind("texture_cube<f32>", 0) == 0) tkind = TextureKind::FLOAT_CUBE;
            else if(type.rfind("texture_2d<f32>", 0) == 0) tkind = TextureKind::FLOAT_2D;
            else if(type.rfind("texture_2d_array<f32>", 0) == 0) tkind = TextureKind::FLOAT_2D_ARRAY;
            else if(type.rfind("texture_3d<f32>", 0) == 0) tkind = TextureKind::FLOAT_3D;
            else if(type.rfind("texture_2d<u32>", 0) == 0) tkind = TextureKind::UINT_2D;
            else if(type.rfind("texture_2d_array<u32>", 0) == 0) tkind = TextureKind::UINT_2D_ARRAY;
            else if(type.rfind("texture_2d<i32>", 0) == 0) tkind = TextureKind::SINT_2D;
            else if(type.rfind("texture", 0) == 0) tkind = TextureKind::OTHER;
            else if(type.rfind("sampler_comparison", 0) == 0) skind = SamplerKind::COMPARISON;
            else if(type.rfind("sampler", 0) == 0) skind = SamplerKind::FILTERING;
            if(tkind != TextureKind::NONE && tslot) *tslot = tkind;
            if(skind != SamplerKind::NONE && sslot) *sslot = skind;
        }
        m->blendSource1 = text.find("@blend_src(1") != String::NPOS;

        WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
        src.code = WGPUStringView{ code, codeSize };
        WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        sd.nextInChain = &src.chain;
        m->module = wgpuDeviceCreateShaderModule(ctx->device, &sd);
        if(!m->module) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        m->stage = stage;
        m->pushSize = blob.pushConstantSize();
        m->inputAttachmentMask = blob.inputAttachmentMask();
        m->inputMultisample = blob.inputMultisample();
        if(m->inputMultisample && blob.inputAttachmentSet() < SHADER_SET_COUNT) m->kinds[blob.inputAttachmentSet()].inputMultisample = true;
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

    // 파이프라인은 모듈을 쥐지 않습니다. WebGPU 파이프라인은 만든 뒤 모듈을 놓아도 됩니다.
    void ShaderModule::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<WebGPUObject*>(get())->dispose();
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
    // 그래픽스 파이프라인 (spec-04h G4e-1, G2f 를 따라감)
    // =====================================================================
    //
    // WGPURenderPipeline 은 Vulkan 파이프라인처럼 고정 상태를 다 굽지만, 렌더 패스 대신 타깃 포맷(TargetLayout)을 직접 받습니다.
    // 스텐실 기준값·블렌드 상수는 WebGPU 에서 패스 인코더의 동적 상태라 들고 있다가 bindPipeline 에서 넣습니다.

    namespace {
        struct PipelineObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            WGPURenderPipeline pipeline{};
            const LayoutCache::PipelineLayoutEntry* layout = nullptr;
            uint32_t stencilRef = 0;
            WGPUColor blendConstant{};
            bool cullAll = false;                    // Culling::ALL: WebGPU 에 없어 이 파이프라인의 그리기를 건너뜀
            TargetLayout targets;                    // 패스와 맞는지 볼 때 씀
            uint32_t vertexStride = 0, instanceStride = 0;   // 흐름이 없으면 0(그리기 때 메시와 대조)
            uint32_t instanceSlot = 0;               // 인스턴스 흐름의 정점 버퍼 자리(정점 흐름이 있으면 1, 없으면 0)

            PipelineObject& operator=(PipelineObject&&) = default;
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<PipelineObject*>(o);
                *this = std::move(*f);
                *f = PipelineObject{};
                return true;
            }
            ~PipelineObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(pipeline) { wgpuRenderPipelineRelease(pipeline); pipeline = nullptr; }
            }
        };
    }

    Pipeline Graphics::createPipeline(const PipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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

        // ---- 타깃 배치: 색은 앞에서부터 빈칸 없이, 깊이는 깊이 포맷. 서브패스·MSAA 는 아직 ----
        // 표본당 색 타깃 바이트 합(maxColorAttachmentBytesPerSample, 기본 32)은 엔진 포맷 4 개로는 넘지 않습니다(가장 큰 것이 8).
        // 사슬 서브패스는 칸 = 첨부 번호라 빈칸을 허용합니다(빈칸은 format Undefined 의 빈 타깃).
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
        // 표본 수: 1·2·4·8 만 받고, WebGPU 는 1·4 만 됨(2·8 은 MULTISAMPLE). 사슬 서브패스는 1 만(G9c)
        if(tl.samples != 1 && tl.samples != 2 && tl.samples != 4 && tl.samples != 8) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(tl.samples != 1 && !(ctx->gfxLimits.colorSampleCounts & tl.samples)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE);
            return {};
        }
        uint32_t colorCount = 0;   // 마지막 색 칸 + 1
        uint32_t realColors = 0;
        bool gap = false;
        for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            const TextureFormat f = tl.color[i];
            if(f == TextureFormat::NONE) {
                gap = true;
                continue;
            }
            if((gap && !chain) || isDepthFormat(f) || toWGPUFormat(f) == WGPUTextureFormat_Undefined) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET)) {   // 압축 포맷
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
                return {};
            }
            if(!supportsFormat(f, FormatUsage::COLOR_TARGET, tl.samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
                return {};
            }
            colorCount = i + 1;
            ++realColors;
        }
        if(tl.depthStencil != TextureFormat::NONE && !isDepthFormat(tl.depthStencil)) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }

        // ---- 정점 입력: 흐름 0 = 정점, 흐름 1 = 인스턴스(정점 흐름이 없으면 버퍼 자리 0) ----
        // [VertexType][성분 수 - 1][정규화]. 8·16비트 3성분과 정규화 32비트 정수는 없음(Undefined).
        constexpr WGPUVertexFormat U = static_cast<WGPUVertexFormat>(0);
        constexpr WGPUVertexFormat VERTEX_FORMATS[7][4][2] = {
            { { WGPUVertexFormat_Float32, WGPUVertexFormat_Float32 }, { WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32x2 },
              { WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3 }, { WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4 } },   // F32
            { { WGPUVertexFormat_Sint8, WGPUVertexFormat_Snorm8 }, { WGPUVertexFormat_Sint8x2, WGPUVertexFormat_Snorm8x2 },
              { U, U }, { WGPUVertexFormat_Sint8x4, WGPUVertexFormat_Snorm8x4 } },   // I8
            { { WGPUVertexFormat_Sint16, WGPUVertexFormat_Snorm16 }, { WGPUVertexFormat_Sint16x2, WGPUVertexFormat_Snorm16x2 },
              { U, U }, { WGPUVertexFormat_Sint16x4, WGPUVertexFormat_Snorm16x4 } },   // I16
            { { WGPUVertexFormat_Sint32, U }, { WGPUVertexFormat_Sint32x2, U },
              { WGPUVertexFormat_Sint32x3, U }, { WGPUVertexFormat_Sint32x4, U } },   // I32
            { { WGPUVertexFormat_Uint8, WGPUVertexFormat_Unorm8 }, { WGPUVertexFormat_Uint8x2, WGPUVertexFormat_Unorm8x2 },
              { U, U }, { WGPUVertexFormat_Uint8x4, WGPUVertexFormat_Unorm8x4 } },   // U8
            { { WGPUVertexFormat_Uint16, WGPUVertexFormat_Unorm16 }, { WGPUVertexFormat_Uint16x2, WGPUVertexFormat_Unorm16x2 },
              { U, U }, { WGPUVertexFormat_Uint16x4, WGPUVertexFormat_Unorm16x4 } },   // U16
            { { WGPUVertexFormat_Uint32, U }, { WGPUVertexFormat_Uint32x2, U },
              { WGPUVertexFormat_Uint32x3, U }, { WGPUVertexFormat_Uint32x4, U } },   // U32
        };
        constexpr uint32_t COMPONENT_BYTES[7] = { 4, 1, 2, 4, 1, 2, 4 };
        static_assert(std::size(VERTEX_FORMATS) == static_cast<size_t>(VertexType::U32) + 1, "VertexType");

        constexpr uint32_t MAX_ATTRS = 32;   // 기본 한도 maxVertexAttributes 16 을 넘는 location 도 대조 표에는 담음
        const VertexAttribute* byLocation[MAX_ATTRS]{};
        WGPUVertexAttribute attributes[MAX_ATTRS];
        WGPUVertexBufferLayout buffers[2];
        uint32_t attributeCount = 0, bufferCount = 0;
        for(uint32_t stream = 0; stream < 2; ++stream) {
            const VertexAttribute* list = stream == 0 ? o.vertexAttributes : o.instanceAttributes;
            const uint32_t count = stream == 0 ? o.vertexAttributeCount : o.instanceAttributeCount;
            const uint32_t stride = stream == 0 ? o.vertexStride : o.instanceStride;
            if(count == 0) continue;
            if(!list || stride == 0) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            // 간격은 4 의 배수여야 합니다(사양 arrayStride).
            if(stride > ctx->gfxLimits.maxVertexStride || stride % 4 || attributeCount + count > ctx->gfxLimits.maxVertexAttributes) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                return {};
            }
            WGPUVertexBufferLayout& vb = buffers[bufferCount++] = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
            vb.stepMode = stream == 0 ? WGPUVertexStepMode_Vertex : WGPUVertexStepMode_Instance;
            vb.arrayStride = stride;
            vb.attributeCount = count;
            vb.attributes = attributes + attributeCount;
            for(uint32_t i = 0; i < count; ++i) {
                const VertexAttribute& a = list[i];
                const uint32_t type = static_cast<uint32_t>(a.type);
                if(type >= std::size(VERTEX_FORMATS) || a.components < 1 || a.components > 4 || a.location >= MAX_ATTRS
                    || byLocation[a.location] || a.offset + a.components * COMPONENT_BYTES[type] > stride) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(a.location >= ctx->limits.maxVertexAttributes) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_INPUT_LIMIT);
                    return {};
                }
                // 형식이 없거나, 오프셋이 min(4, 형식 크기)의 배수가 아님(사양 vertex attribute offset)
                const WGPUVertexFormat vf = VERTEX_FORMATS[type][a.components - 1][a.normalized ? 1 : 0];
                if(vf == U || a.offset % yr::min(4u, a.components * COMPONENT_BYTES[type])) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::VERTEX_FORMAT);
                    return {};
                }
                byLocation[a.location] = &a;
                WGPUVertexAttribute& va = attributes[attributeCount++] = WGPU_VERTEX_ATTRIBUTE_INIT;
                va.format = vf;
                va.offset = a.offset;
                va.shaderLocation = a.location;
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

        // ---- 고정 상태: 열거형 → WebGPU 값 표(칸 수는 열거형의 마지막 값으로 맞춤) ----
        constexpr WGPUPrimitiveTopology TOPOLOGIES[] = { WGPUPrimitiveTopology_PointList, WGPUPrimitiveTopology_LineList,
            WGPUPrimitiveTopology_LineStrip, WGPUPrimitiveTopology_TriangleList, WGPUPrimitiveTopology_TriangleStrip };
        constexpr WGPUCullMode CULL_MODES[] = { WGPUCullMode_None, WGPUCullMode_Back, WGPUCullMode_Front, WGPUCullMode_None };   // ALL 은 그리기를 건너뜀
        constexpr WGPUCompareFunction COMPARE_OPS[] = { WGPUCompareFunction_Never, WGPUCompareFunction_Less, WGPUCompareFunction_Equal,
            WGPUCompareFunction_LessEqual, WGPUCompareFunction_Greater, WGPUCompareFunction_NotEqual, WGPUCompareFunction_GreaterEqual,
            WGPUCompareFunction_Always };
        constexpr WGPUStencilOperation STENCIL_OPS[] = { WGPUStencilOperation_Keep, WGPUStencilOperation_Zero, WGPUStencilOperation_Replace,
            WGPUStencilOperation_IncrementClamp, WGPUStencilOperation_DecrementClamp, WGPUStencilOperation_Invert,
            WGPUStencilOperation_IncrementWrap, WGPUStencilOperation_DecrementWrap };
        constexpr WGPUBlendOperation BLEND_OPS[] = { WGPUBlendOperation_Add, WGPUBlendOperation_Subtract, WGPUBlendOperation_ReverseSubtract,
            WGPUBlendOperation_Min, WGPUBlendOperation_Max };
        // 인자. WebGPU 의 constant 는 색 전체라 CONSTANT_ALPHA 계열은 색 자리에 없어 아래에서 UNSUPPORTED 로 거르고, 알파 자리에서는
        // constant 의 알파 성분이 곧 상수 알파라 Constant 로 씁니다. 알파 자리의 Src·Dst 도 알파 성분을 읽으므로 같은 표를 씁니다.
        constexpr WGPUBlendFactor FACTORS[] = { WGPUBlendFactor_Zero, WGPUBlendFactor_One, WGPUBlendFactor_Src,
            WGPUBlendFactor_OneMinusSrc, WGPUBlendFactor_Dst, WGPUBlendFactor_OneMinusDst, WGPUBlendFactor_SrcAlpha,
            WGPUBlendFactor_OneMinusSrcAlpha, WGPUBlendFactor_DstAlpha, WGPUBlendFactor_OneMinusDstAlpha, WGPUBlendFactor_Constant,
            WGPUBlendFactor_OneMinusConstant, WGPUBlendFactor_Constant, WGPUBlendFactor_OneMinusConstant,
            WGPUBlendFactor_SrcAlphaSaturated, WGPUBlendFactor_Src1, WGPUBlendFactor_OneMinusSrc1, WGPUBlendFactor_Src1Alpha,
            WGPUBlendFactor_OneMinusSrc1Alpha };
        static_assert(std::size(TOPOLOGIES) == static_cast<size_t>(Topology::TRIANGLE_STRIP) + 1, "Topology");
        static_assert(std::size(CULL_MODES) == static_cast<size_t>(Culling::ALL) + 1, "Culling");
        static_assert(std::size(COMPARE_OPS) == static_cast<size_t>(CompareOp::ALWAYS) + 1, "CompareOp");
        static_assert(std::size(STENCIL_OPS) == static_cast<size_t>(StencilOp::MINUS1_WRAP) + 1, "StencilOp");
        static_assert(std::size(BLEND_OPS) == static_cast<size_t>(BlendOperator::MAXIMUM) + 1, "BlendOperator");
        static_assert(std::size(FACTORS) == static_cast<size_t>(BlendFactor::ONE_MINUS_SRC1_ALPHA) + 1, "BlendFactor");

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
                && static_cast<size_t>(b.srcColorFactor) < std::size(FACTORS) && static_cast<size_t>(b.dstColorFactor) < std::size(FACTORS)
                && static_cast<size_t>(b.srcAlphaFactor) < std::size(FACTORS) && static_cast<size_t>(b.dstAlphaFactor) < std::size(FACTORS);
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
        // 점 그리기는 준고급(GfxFeature::POINT_LIST)이고 아직 어느 백엔드에도 없습니다(yr_gfx_resource.h).
        if(o.topology == Topology::POINT_LIST) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::POINT_LIST);
            return {};
        }
        // WebGPU 는 스텐실 기준값·마스크가 앞·뒷면 하나씩입니다(기준값은 패스의 동적 상태, 마스크는 깊이 스텐실 상태).
        if(ds.stencilTest && (ds.stencilFront.reference != ds.stencilBack.reference || ds.stencilFront.writeMask != ds.stencilBack.writeMask
            || ds.stencilFront.compareMask != ds.stencilBack.compareMask)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::STENCIL_FACES_DIFFER);
            return {};
        }

        // 블렌드: 덮어쓰기면 끔(blend = null). 색 타깃마다 다른 블렌드는 코어에 있음. SRC1 인자(이중 소스)는 기능 dual-source-blending 이
        // 있고 색 타깃이 하나일 때만. MIN·MAX 연산은 인자가 둘 다 one 이어야 하므로(사양) 인자를 one 으로 둡니다(Vulkan 은 인자를 무시).
        WGPUBlendState blends[TargetLayout::MAX_COLOR_TARGETS];
        WGPUColorTargetState colorTargets[TargetLayout::MAX_COLOR_TARGETS];
        bool dualSource = false;
        for(uint32_t i = 0; i < colorCount; ++i) {
            if(tl.color[i] == TextureFormat::NONE) {   // 사슬 서브패스의 빈칸: 빈 타깃(format Undefined)
                colorTargets[i] = WGPU_COLOR_TARGET_STATE_INIT;
                colorTargets[i].format = WGPUTextureFormat_Undefined;
                continue;
            }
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
            for(BlendFactor f : { b.srcColorFactor, b.dstColorFactor }) {
                if(f == BlendFactor::CONSTANT_ALPHA || f == BlendFactor::ONE_MINUS_CONSTANT_ALPHA) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::CONSTANT_ALPHA_COLOR_FACTOR);
                    return {};
                }
            }
            WGPUBlendState& bs = blends[i];
            bs.color.operation = BLEND_OPS[static_cast<size_t>(b.colorOp)];
            bs.alpha.operation = BLEND_OPS[static_cast<size_t>(b.alphaOp)];
            const bool colorMinMax = b.colorOp == BlendOperator::MINIMUM || b.colorOp == BlendOperator::MAXIMUM;
            const bool alphaMinMax = b.alphaOp == BlendOperator::MINIMUM || b.alphaOp == BlendOperator::MAXIMUM;
            bs.color.srcFactor = colorMinMax ? WGPUBlendFactor_One : FACTORS[static_cast<size_t>(b.srcColorFactor)];
            bs.color.dstFactor = colorMinMax ? WGPUBlendFactor_One : FACTORS[static_cast<size_t>(b.dstColorFactor)];
            bs.alpha.srcFactor = alphaMinMax ? WGPUBlendFactor_One : FACTORS[static_cast<size_t>(b.srcAlphaFactor)];
            bs.alpha.dstFactor = alphaMinMax ? WGPUBlendFactor_One : FACTORS[static_cast<size_t>(b.dstAlphaFactor)];
            WGPUColorTargetState& ct = colorTargets[i] = WGPU_COLOR_TARGET_STATE_INIT;
            ct.format = toWGPUFormat(tl.color[i]);
            ct.blend = b != AlphaBlend::overwrite() ? &bs : nullptr;
            // COLOR_WRITE_* 와 비트가 같음. 조각 셰이더가 없으면 빈 셰이더를 붙이므로 쓰지 않음(검증이 출력 없는 타깃의 쓰기를 막음)
            ct.writeMask = fsm ? WGPUColorWriteMask(o.colorWriteMask[i]) : WGPUColorWriteMask_None;
        }
        if(dualSource && (!ctx->dualSource || realColors > 1 || tl.color[0] == TextureFormat::NONE)) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DUAL_SOURCE_BLEND);
            return {};
        }
        // SRC1 인자를 쓰는데 조각 셰이더가 두 번째 출력(location 0, index 1)을 내지 않으면 WebGPU 는 검증 오류입니다(Vulkan 은 값이 정해지지 않을 뿐)
        if(dualSource && (!fsm || !fsm->blendSource1)) {
            LOGWITH("WebGPU: SRC1 blend factors need a fragment shader writing the second output (layout(location = 0, index = 1))");
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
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

        // ---- 레이아웃: 단계마다 같은 세트를 같게 선언했는가(개수·텍스처·샘플러 종류·저장 정보), push 크기는 단계 중 큰 쪽 ----
        bool declared[SHADER_SET_COUNT]{};
        ShaderSetLayout sets[SHADER_SET_COUNT]{};
        SetKinds kinds[SHADER_SET_COUNT];
        uint32_t pushSize = 0;
        for(const ShaderModuleObject* m : { vsm, fsm }) {
            if(!m) continue;
            for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
                const ShaderSetLayout& l = m->sets[s];
                bool any = false;
                for(uint16_t c : l.count) any |= c != 0;
                if(!any) continue;
                if(!declared[s]) {
                    sets[s] = l;
                    kinds[s] = m->kinds[s];
                    declared[s] = true;
                }
                else if(std::memcmp(sets[s].count, l.count, sizeof(l.count)) != 0 || kinds[s] != m->kinds[s]
                    || sets[s].readonlyStorage != l.readonlyStorage || sets[s].storageTextureFormat != l.storageTextureFormat
                    || sets[s].storageTextureAccess != l.storageTextureAccess || sets[s].storageArray != l.storageArray || sets[s].sampleType != l.sampleType
                    || sets[s].textureSplits != l.textureSplits || sets[s].samplerSplits != l.samplerSplits || sets[s].depthLoadTextures != l.depthLoadTextures) {
                    LOGWITH("Pipeline layout mismatch: a descriptor set is declared differently between the vertex and fragment shaders");
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::STAGE_SET_LAYOUT);
                    return {};
                }
            }
            pushSize = yr::max(pushSize, m->pushSize);
        }
        // push 는 그룹 3 의 uniform 이라(G1) push 를 쓰는 파이프라인은 세트 3 을 쓸 수 없습니다(한 단계가 push, 다른 단계가 세트 3 인 경우).
        // 동적 오프셋 버퍼 수는 동적 UBO + push, 동적 저장 버퍼이고 기본 한도(8·4) 안이지만 장치 값과 대조합니다.
        uint32_t dynamicCount = pushSize ? 1 : 0, dynamicStorageCount = 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            dynamicCount += declared[s] ? sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)] : 0;
            dynamicStorageCount += declared[s] ? sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)] : 0;
        }
        if(pushSize > SHADER_PUSH_CONSTANT_MAX || (pushSize && declared[SHADER_WGSL_PUSH_GROUP])
            || dynamicCount > ctx->limits.maxDynamicUniformBuffersPerPipelineLayout
            || dynamicStorageCount > ctx->limits.maxDynamicStorageBuffersPerPipelineLayout) {
            if(pushSize && declared[SHADER_WGSL_PUSH_GROUP]) LOGWITH("WebGPU: a pipeline using push constants cannot use set", SHADER_WGSL_PUSH_GROUP);
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        uint32_t setCount = pushSize ? SHADER_SET_COUNT : 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) if(declared[s]) setCount = yr::max(setCount, s + 1);
        const SetLayoutEntry* setLayouts[SHADER_SET_COUNT]{};
        for(uint32_t s = 0; s < setCount; ++s) {
            setLayouts[s] = declared[s] ? ctx->layouts.acquireSet(ctx->device, sets[s], kinds[s]) : ctx->emptySet;
        }
        const LayoutCache::PipelineLayoutEntry* layout = ctx->layouts.acquirePipeline(ctx->device, setLayouts, setCount, pushSize, ctx->pushLayout);

        // ---- 생성 ----
        // 감김은 그대로 넣습니다(yr_gfx_resource.h 머리 주석). 깊이 시험을 끄면 Vulkan 처럼 쓰기도 없게 depthWriteEnabled 를 함께 끕니다.
        // 깊이 타깃이 없는 배치는 깊이·스텐실 상태가 없습니다(D3D11 처럼 시험을 하지 않음). 스텐실이 없는 포맷은 스텐실 상태를 기본값으로.
        WGPUDepthStencilState dss = WGPU_DEPTH_STENCIL_STATE_INIT;
        if(tl.depthStencil != TextureFormat::NONE) {
            dss.format = toWGPUFormat(tl.depthStencil);
            dss.depthWriteEnabled = (ds.depthTest && ds.depthWrite) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
            dss.depthCompare = ds.depthTest ? COMPARE_OPS[static_cast<size_t>(ds.comparison)] : WGPUCompareFunction_Always;
            dss.depthBias = static_cast<int32_t>(std::lround(ds.depthBiasConstant));
            dss.depthBiasSlopeScale = ds.depthBiasSlope;
            dss.depthBiasClamp = ds.depthBiasClamp;
            if(ds.stencilTest && hasStencil(tl.depthStencil)) {
                WGPUStencilFaceState* sides[2] = { &dss.stencilFront, &dss.stencilBack };
                const DepthStencilTesting::StencilWorks* works[2] = { &ds.stencilFront, &ds.stencilBack };
                for(int i = 0; i < 2; ++i) {
                    sides[i]->compare = COMPARE_OPS[static_cast<size_t>(works[i]->compare)];
                    sides[i]->failOp = STENCIL_OPS[static_cast<size_t>(works[i]->onFail)];
                    sides[i]->depthFailOp = STENCIL_OPS[static_cast<size_t>(works[i]->onDepthFail)];
                    sides[i]->passOp = STENCIL_OPS[static_cast<size_t>(works[i]->onPass)];
                }
                dss.stencilReadMask = ds.stencilFront.compareMask;
                dss.stencilWriteMask = ds.stencilFront.writeMask;
            }
        }
        WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
        fs.module = fsm ? fsm->module : ctx->emptyFragment;
        fs.targetCount = colorCount;
        fs.targets = colorTargets;

        WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pd.layout = layout->layout;
        pd.vertex.module = vsm->module;
        pd.vertex.bufferCount = bufferCount;
        pd.vertex.buffers = buffers;
        pd.primitive.topology = TOPOLOGIES[static_cast<size_t>(o.topology)];
        pd.primitive.frontFace = o.frontFace == FrontFace::COUNTER_CLOCKWISE ? WGPUFrontFace_CCW : WGPUFrontFace_CW;
        pd.primitive.cullMode = CULL_MODES[static_cast<size_t>(o.cullMode)];
        pd.depthStencil = tl.depthStencil != TextureFormat::NONE ? &dss : nullptr;
        pd.multisample.count = tl.samples;
        pd.multisample.alphaToCoverageEnabled = o.alphaToCoverage && tl.samples > 1;   // 표본 1 에서는 무시(spec-04q Q5)
        pd.fragment = (fsm || colorCount) ? &fs : nullptr;

        auto p = makeUnique<PipelineObject>();
        p->pipeline = wgpuDeviceCreateRenderPipeline(ctx->device, &pd);
        if(!p->pipeline) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        p->layout = layout;
        p->stencilRef = ds.stencilFront.reference;
        p->blendConstant = WGPUColor{ o.blendConstant[0], o.blendConstant[1], o.blendConstant[2], o.blendConstant[3] };
        p->cullAll = o.cullMode == Culling::ALL;
        p->targets = tl;
        p->vertexStride = o.vertexAttributeCount ? o.vertexStride : 0;
        p->instanceStride = o.instanceAttributeCount ? o.instanceStride : 0;
        p->instanceSlot = o.vertexAttributeCount ? 1 : 0;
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
        static_cast<WebGPUObject*>(get())->dispose();
    }

    // =====================================================================
    // 컴퓨트 파이프라인 (spec-04j G5e)
    // =====================================================================
    //
    // WGPUComputePipeline 하나. 파이프라인 레이아웃은 그래픽스와 같은 표에서 얻습니다(가시성에 컴퓨트가 들어 있어 같은 세트를 함께 씀).

    namespace {
        struct ComputePipelineObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            WGPUComputePipeline pipeline{};
            const LayoutCache::PipelineLayoutEntry* layout = nullptr;

            ComputePipelineObject& operator=(ComputePipelineObject&&) = default;
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<ComputePipelineObject*>(o);
                *this = std::move(*f);
                *f = ComputePipelineObject{};
                return true;
            }
            ~ComputePipelineObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(pipeline) { wgpuComputePipelineRelease(pipeline); pipeline = nullptr; }
            }
        };
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
        const auto csm = o.computeShader ? static_cast<const ShaderModuleObject*>(o.computeShader->get()) : nullptr;
        if(!csm || !csm->isCurrent() || csm->stage != ShaderStage::COMPUTE) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // 레이아웃: createPipeline 의 단계 하나 몫(push 는 그룹 3, 동적 오프셋 버퍼 수는 장치 한도와 대조)
        bool declared[SHADER_SET_COUNT]{};
        uint32_t dynamicCount = csm->pushSize ? 1 : 0, dynamicStorageCount = 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) {
            for(uint16_t c : csm->sets[s].count) declared[s] |= c != 0;
            dynamicCount += csm->sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_UBO)];
            dynamicStorageCount += csm->sets[s].count[static_cast<uint32_t>(ShaderResourceType::DYNAMIC_STORAGE)];
        }
        if(csm->pushSize > SHADER_PUSH_CONSTANT_MAX || (csm->pushSize && declared[SHADER_WGSL_PUSH_GROUP])
            || dynamicCount > ctx->limits.maxDynamicUniformBuffersPerPipelineLayout
            || dynamicStorageCount > ctx->limits.maxDynamicStorageBuffersPerPipelineLayout) {
            if(csm->pushSize && declared[SHADER_WGSL_PUSH_GROUP]) LOGWITH("WebGPU: a pipeline using push constants cannot use set", SHADER_WGSL_PUSH_GROUP);
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_LIMIT);
            return {};
        }
        uint32_t setCount = csm->pushSize ? SHADER_SET_COUNT : 0;
        for(uint32_t s = 0; s < SHADER_SET_COUNT; ++s) if(declared[s]) setCount = yr::max(setCount, s + 1);
        const SetLayoutEntry* setLayouts[SHADER_SET_COUNT]{};
        for(uint32_t s = 0; s < setCount; ++s) {
            setLayouts[s] = declared[s] ? ctx->layouts.acquireSet(ctx->device, csm->sets[s], csm->kinds[s]) : ctx->emptySet;
        }
        const LayoutCache::PipelineLayoutEntry* layout = ctx->layouts.acquirePipeline(ctx->device, setLayouts, setCount, csm->pushSize, ctx->pushLayout);

        WGPUComputePipelineDescriptor pd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pd.layout = layout->layout;
        pd.compute.module = csm->module;
        auto p = makeUnique<ComputePipelineObject>();
        p->pipeline = wgpuDeviceCreateComputePipeline(ctx->device, &pd);
        if(!p->pipeline) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return {};
        }
        p->layout = layout;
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
        static_cast<WebGPUObject*>(get())->dispose();
    }

    // =====================================================================
    // 셰이더 리소스 세트 (spec-04h G4e-1, G2g 를 따라감)
    // =====================================================================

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
        /// 그 서브패스가 쓰는 첨부만 첨부 보기로 든 RenderPassObject(passes[k], 칸 = 첨부 번호, 빈칸 null)와 그것을 도는 내부 노드(nodes[k])를
        /// 둡니다. 입력으로 읽는 첨부는 텍스처 보기로 같은 픽셀을 읽습니다(셰이더의 텍스처 판).
        struct ChainObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            static constexpr uint32_t MAX_SUB = RenderPassChainCreationOptions::MAX_SUBPASSES;
            RenderPassChainCreationOptions options;
            detail::ChainLayout layout;
            uint32_t layoutId = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];   // 첨부(표본 > 1 이면 다중 표본 본체 — 입력은 texture_multisampled_2d)
            Texture results[TargetLayout::MAX_COLOR_TARGETS];  // 표본 > 1: resolve 결과(layout.resolveMask — 마지막으로 쓰는 서브패스의 resolveTarget)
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
            ChainObject& operator=(ChainObject&&) = default;
            bool takeBody(WebGPUObject* o) override;   // 사슬 절
        };

        /// 불변 세트 = 바인드 그룹. 묶은 리소스의 참조를 쥡니다.
        ///
        /// 갱신 가능한 UBO 는 링 사본마다 WGPUBuffer 가 달라, 사본 조합마다 바인드 그룹 변형을 그때그때 만들어 둡니다(사용자, 2026-10-25,
        /// Vulkan 의 VkDescriptorSet 변형과 같음). WGSL 이라 세트에 UBO 가 많아야 둘(정적·동적)이므로 조합은 9 개 이하입니다.
        struct SetObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            struct Variant {
                uint32_t key;                                   // 갱신 가능 버퍼마다 지금 사본 번호 2비트
                WGPUBindGroup group;
            };
            const SetLayoutEntry* layout = nullptr;
            ShaderSetLayout desc{};                       // layout 의 열쇠(kinds 와 함께) — 되살릴 때 새 디바이스의 표에서 다시 얻음(spec-62)
            SetKinds kinds;
            Array<UniformBuffer> uniformBuffers;          // STATIC_UBO 자리
            Array<UniformBuffer> dynamicUniformBuffers;   // DYNAMIC_UBO 자리
            Array<Texture> textures;                      // SAMPLED_TEXTURE 자리
            Array<Sampler> samplers;                      // SAMPLER 자리(생략했으면 텍스처마다 기본 샘플러)
            Array<StorageBuffer> storageBuffers;          // STATIC_STORAGE 자리
            Array<StorageBuffer> dynamicStorageBuffers;   // DYNAMIC_STORAGE 자리
            Array<Texture> storageTextures;               // STORAGE_TEXTURE 자리
            Array<uint32_t> storageMips;                  // 위와 나란한 밉(storageTextureMips, spec-04r G10)
            Array<Texture> inputAttachments;              // INPUT_ATTACHMENT 자리(사슬 첨부 — 폴백은 같은 픽셀 textureLoad)
            Array<const BufferObject*> updatable;         // 갱신 가능 버퍼(변형 열쇠의 순서)
            Array<Variant> variants;

            /// 지금 사본 조합의 바인드 그룹. 없으면 만들어 씁니다.
            WGPUBindGroup current() {
                uint32_t key = 0;
                for(size_t k = 0; k < updatable.size(); ++k) key |= updatable[k]->current << (2 * k);
                for(const Variant& v : variants) {
                    if(v.key == key) return v.group;
                }
                // 바인딩은 타이트 팩 순서(정적 UBO, 동적 UBO, 입력 첨부, 정적 저장 버퍼, 동적 저장 버퍼, 텍스처, 샘플러, 저장 텍스처)대로 원소마다 하나
                Array<WGPUBindGroupEntry> entries(uniformBuffers.size() + dynamicUniformBuffers.size() + inputAttachments.size()
                    + storageBuffers.size() + dynamicStorageBuffers.size() + textures.size() + samplers.size() + storageTextures.size());
                uint32_t n = 0;
                for(const Array<UniformBuffer>* list : { &uniformBuffers, &dynamicUniformBuffers }) {
                    for(const UniformBuffer& u : *list) {
                        auto b = static_cast<const BufferObject*>(u.get());
                        WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                        e.binding = n++;
                        e.buffer = b->copies[b->fixed ? 0 : b->current].buffer;
                        e.offset = 0;
                        e.size = b->bindSize;
                    }
                }
                for(const Texture& t : inputAttachments) {
                    WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = n++;
                    e.textureView = static_cast<const TextureObject*>(t.get())->view;
                }
                for(const Array<StorageBuffer>* list : { &storageBuffers, &dynamicStorageBuffers }) {
                    for(const StorageBuffer& u : *list) {
                        auto b = static_cast<const BufferObject*>(u.get());
                        WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                        e.binding = n++;
                        e.buffer = b->copies[b->fixed ? 0 : b->current].buffer;
                        e.offset = 0;
                        e.size = b->bindSize;
                    }
                }
                for(const Texture& t : textures) {
                    WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = n++;
                    e.textureView = static_cast<const TextureObject*>(t.get())->view;
                }
                for(const Sampler& s : samplers) {
                    WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = n++;
                    e.sampler = static_cast<const SamplerObject*>(s.get())->sampler;
                }
                for(size_t k = 0; k < storageTextures.size(); ++k) {   // 밉 하나(spec-04r G10)
                    WGPUBindGroupEntry& e = entries[n] = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = n++;
                    auto to = static_cast<const TextureObject*>(storageTextures[k].get());
                    e.textureView = to->mipViews.empty() ? to->view : to->mipViews[storageMips[k]];
                }
                WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                d.layout = layout->layout;
                d.entryCount = n;
                d.entries = entries.data();
                variants.pushBack({ key, wgpuDeviceCreateBindGroup(ctx->device, &d) });
#if YR_GPU_PROFILE
                if(!debugName.empty()) applyDebugName(debugName.cStr());   // 새 변형에도 이름(③c)
#endif
                return variants.back().group;
            }

            ~SetObject() override { releaseGpu(); }
            void releaseGpu() override {   // 쥔 리소스는 각자의 핸들이 놓음
                for(Variant& v : variants) if(v.group) wgpuBindGroupRelease(v.group);
                variants.clear();
            }
        };
    }

    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }

        // ---- 레이아웃: 기술자 직접 또는 셰이더의 세트 번호 ----
        ShaderSetLayout desc{};
        const ShaderModuleObject* shader = nullptr;
        if(o.layout) {
            desc = *o.layout;
        }
        else {
            shader = o.shader ? static_cast<const ShaderModuleObject*>(o.shader->get()) : nullptr;
            if(!shader || !shader->isCurrent() || o.set >= SHADER_SET_COUNT) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            desc = shader->sets[o.set];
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
        // ---- 리소스: 비어 있지 않고 지금 디바이스의 것. 정적 자리는 dynamic = false, 동적 자리는 dynamic = true 버퍼 ----
        for(uint32_t pass = 0; pass < 2; ++pass) {
            const bool dynamicSlot = pass == 1;
            const UniformBuffer* const* list = dynamicSlot ? o.dynamicUniformBuffers : o.uniformBuffers;
            const uint32_t n = dynamicSlot ? o.dynamicUniformBufferCount : o.uniformBufferCount;
            for(uint32_t i = 0; i < n; ++i) {
                const auto b = list[i] ? static_cast<const BufferObject*>(list[i]->get()) : nullptr;
                if(!b || !b->isCurrent() || b->vertexStride || b->storage) {
                    detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                    return {};
                }
                if(b->dynamic != dynamicSlot) {
                    LOGWITH("Shader resource set mismatch:", dynamicSlot ? "dynamic" : "static", "UBO slot", i, "got a buffer created with dynamic =", b->dynamic);
                    detail::setGfxResult(GfxResult::MISMATCH, GfxReason::UBO_DYNAMIC_FLAG);
                    return {};
                }
                (dynamicSlot ? s->dynamicUniformBuffers : s->uniformBuffers).pushBack(*list[i]);
                if(!b->fixed) s->updatable.pushBack(b);
            }
        }
        SetKinds kinds;   // 원소마다 묶은 텍스처·샘플러의 종류(레이아웃 열쇠)
        for(uint32_t i = 0; i < o.textureCount; ++i) {
            const auto t = o.textures[i] ? static_cast<const TextureObject*>(o.textures[i]->get()) : nullptr;
            if(!t || !t->isCurrent() || !t->view) {   // 보기가 없으면 sampledAfter 가 아닌 렌더 타깃(그런 핸들은 꺼낼 길이 없음)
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
            // 깊이 읽기 자리(spec-09c RT4b)의 깊이 텍스처는 셰이더 선언(texture_2d<f32>)과 같은 열쇠로 둡니다(레이아웃이 unfilterable-float).
            const bool depthLoad = i < 32 && ((desc.depthLoadTextures >> i) & 1u) != 0 && t->kind == TextureKind::DEPTH_2D;
            kinds.textures.pushBack(depthLoad ? TextureKind::FLOAT_2D : t->kind);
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
        for(size_t i = 0; i < s->samplers.size(); ++i) {
            kinds.samplers.pushBack(static_cast<const SamplerObject*>(s->samplers[i].get())->options.compare ? SamplerKind::COMPARISON : SamplerKind::FILTERING);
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
                if(!b->fixed) s->updatable.pushBack(b);
            }
        }
        // 저장 텍스처: storage 로 만든 것이고 포맷이 셰이더의 포맷 한정자와 같아야 함(ShaderImageFormat 순서의 엔진 포맷)
        constexpr TextureFormat IMAGE_FORMATS[] = { TextureFormat::NONE, TextureFormat::RGBA8_UNORM, TextureFormat::R8_UNORM,
            TextureFormat::RG8_UNORM, TextureFormat::RGBA16_FLOAT, TextureFormat::R32_FLOAT, TextureFormat::R32_UINT, TextureFormat::R32_SINT,
            TextureFormat::RG32_UINT };
        static_assert(std::size(IMAGE_FORMATS) == static_cast<size_t>(ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
        const TextureFormat imageFormat = desc.storageTextureFormat < std::size(IMAGE_FORMATS) ? IMAGE_FORMATS[desc.storageTextureFormat] : TextureFormat::NONE;
        const bool readWrite = desc.storageTextureAccess == static_cast<uint8_t>(ShaderStorageAccess::READ_WRITE);
        bool& storage3D = kinds.storage3D;
        for(uint32_t i = 0; i < o.storageTextureCount; ++i) {
            const auto t = o.storageTextures[i] ? static_cast<const TextureObject*>(o.storageTextures[i]->get()) : nullptr;
            if(!t || !t->isCurrent()) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(i > 0 && t->volume != storage3D) {   // 그룹 하나의 저장 텍스처는 차원이 하나(레이아웃 열쇠)
                LOGWITH("Shader resource set mismatch: storage textures of one set mix 2D and 3D");
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            storage3D = t->volume;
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
            if((readWrite && !supportsFormat(t->engineFormat, FormatUsage::STORAGE_READ_WRITE)) || !supportsFormat(t->engineFormat, FormatUsage::STORAGE)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_STORAGE);
                return {};
            }
            s->storageTextures.pushBack(*o.storageTextures[i]);
            s->storageMips.pushBack(mip);
        }
        for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
            if((inputMask >> a) & 1u) s->inputAttachments.pushBack(chain->colors[a]);
        }
        if(inputMask & detail::CHAIN_INPUT_DEPTH_BIT) {   // 깊이 입력: 배열의 마지막 칸(텍스처로 읽음)
            s->inputAttachments.pushBack(chain->depth);
        }

        // ---- 종류: 셰이더에서 만들면 그 셰이더의 WGSL 선언과 대조합니다(기술자로 만들면 그리기 때 파이프라인과 대조).
        //      깊이를 일반 샘플러(texture_2d<f32>)로 읽으려 하면 WebGPU 에서는 못 하므로 원인과 함께 UNSUPPORTED(셰이더가
        //      #pragma yr_depth_load 로 적은 자리는 위에서 받음 — spec-09c RT4b) ----
        if(!o.storageTextureCount && shader) storage3D = shader->kinds[o.set].storage3D;   // 저장 텍스처 없는 세트는 차원을 보지 않음
        kinds.inputMultisample = chain && chain->layout.samples > 1;   // 사슬 MSAA 의 입력은 다중 표본 텍스처(셰이더 판과 대조 — spec-04q G9c)
        if(shader && kinds != shader->kinds[o.set]) {
            const SetKinds& want = shader->kinds[o.set];
            bool depthAsFloat = false;
            size_t at = 0;   // 처음 다른 원소(로그)
            for(size_t i = 0; i < kinds.textures.size() && i < want.textures.size(); ++i) {
                const TextureKind a = kinds.textures[i], b = want.textures[i];
                if(a != b && at == 0) at = i;
                depthAsFloat = depthAsFloat || ((a == TextureKind::DEPTH_2D || a == TextureKind::DEPTH_CUBE)
                    && (b == TextureKind::FLOAT_2D || b == TextureKind::FLOAT_CUBE));
            }
            const int haveT = at < kinds.textures.size() ? static_cast<int>(kinds.textures[at]) : -1;
            const int wantT = at < want.textures.size() ? static_cast<int>(want.textures[at]) : -1;
            LOGWITH("Shader resource set mismatch: texture/sampler kinds or storage dimension differ from the shader's; first texture", at,
                "kind", haveT, "vs", wantT, "storage 3D", kinds.storage3D, "vs", want.storage3D,
                "(texture 1 2d, 2 cube, 3 depth 2d, 4 depth cube, 6 2d array, 7 3d; samplers: filtering or comparison per element). WebGPU reads depth only with a comparison sampler");
            if(depthAsFloat) detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::DEPTH_TEXTURE);
            else detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(s->updatable.size() > 16) {   // 열쇠 32비트(사본 번호 2비트씩). WGSL 이면 많아야 2
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::UPDATABLE_BUFFER_COUNT);
            return {};
        }
        s->layout = ctx->layouts.acquireSet(ctx->device, desc, kinds);
        s->desc = desc;
        s->kinds = kinds;
        s->current();   // 처음 조합의 바인드 그룹을 만들어 둠

        s->generation = ctx->generation;
        ctx->live.link(s.get());
        detail::setGfxResult(GfxResult::OK);
        ShaderResourceSet created(s.release());
        YR_CAPTURE(cap.resourceArg("resource", created).sent();)
        return created;
    }

    void ShaderResourceSet::disposeValue() {
        YR_CAPTURE(detail::GpuCaptureCommand(detail::gpuCaptureOutside(), GpuCaptureOp::RELEASE).resourceArg("resource", *this).sent();)
        static_cast<WebGPUObject*>(get())->dispose();
    }

    // 준고급 기능은 인터페이스가 생길 때 채웁니다. 컴퓨트·저장 리소스는 WebGPU 코어에 있습니다. 병렬 기록은 없습니다(웹은 단일 스레드).
    bool Graphics::isDeviceReady() { return ctx && ctx->device && !ctx->lost && !ctx->restoring; }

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
            // 다중 표본 텍스처(texture_multisampled_2d)를 읽는 셰이더 resolve(깊이는 늘, 색은 표본 0)
            case GfxFeature::DEPTH_RESOLVE_MODES: return true;
            case GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO: return true;
            case GfxFeature::STORAGE_TEXTURE_3D: return true;
            case GfxFeature::CHAIN_MULTISAMPLE: return true;   // spec-04q G9c-b: texture_multisampled_2d 를 표본마다(sample_index) 읽는 셰이더 + resolveTarget(표본 4 만)
            case GfxFeature::MULTI_DRAW_INDIRECT: return ctx->multiDrawIndirect;
            case GfxFeature::DRAW_INDIRECT_COUNT: return ctx->multiDrawIndirect;   // 개수 버퍼는 multi-draw-indirect 에 듦
            case GfxFeature::INDIRECT_FIRST_INSTANCE: return ctx->indirectFirstInstance;
            case GfxFeature::TEXTURE_TABLE: return false;   // 자원 표는 Vulkan·D3D12 만(spec-34 IBc 축 7)
            case GfxFeature::STENCIL_SAMPLING: return true;   // StencilOnly 보기(spec-38 GB④)
        }
        YR_DEBUG_ALERT("unknown GfxFeature", static_cast<uint32_t>(feature));
        return false;
    }

    // =====================================================================
    // 패스·패스 노드 (spec-04h G4e-2, G3 를 따라감)
    // =====================================================================
    //
    // Vulkan 처럼 기록형입니다. 노드가 명령 인코더를 열고(vkBeginCommandBuffer 자리) 렌더 패스 인코더를 시작해(vkCmdBeginRenderPass —
    // 렌더 패스·프레임버퍼 객체 없이 첨부 보기와 loadOp·storeOp 를 그 자리에서 줌) 기록 콜백을 부르고, 패스를 끝내고 Finish 로 명령
    // 버퍼를 만들어 큐에 제출합니다. 배리어·레이아웃 전이는 없습니다(구현이 사용을 추적). 대신 한 패스 안에서 같은 텍스처를 첨부와
    // 샘플링으로 함께 쓰면 사용 범위 오류라, 자기 타깃을 읽는 세트는 엔진이 먼저 알리고 건너뜁니다.
    //   LoadOp: CLEAR → clear, LOAD → load, DONT_CARE → clear(WebGPU 에 없음. 타일 GPU 에서 가장 쌈 — 사용자, 2026-10-25).
    //   StoreOp: STORE → store, DISCARD → discard.
    // 노드 사이 동기화도 없습니다. 큐가 하나라 제출 순서가 곧 실행 순서이고, GfxGraph 의 선행 연결이 순서만 정합니다.

    namespace {
        /// 패스. 오프스크린이면 타깃 이미지를 텍스처 객체로 만들어 Texture 핸들로 쥐고(sampledAfter 면 colorTarget 이 그대로 돌려줌),
        /// 첨부용 보기는 패스가 듭니다. 화면 패스(PresentGraph)는 색 타깃이 표면 텍스처라 colors 가 비고, colorViews[0] 은 노드가
        /// 프레임마다 표면 텍스처의 보기를 빌려 넣습니다(놓지 않음).
        struct RenderPassObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            RenderPassCreationOptions options;
            TargetLayout layout;                       // 이 패스에서 쓸 수 있는 파이프라인의 배치
            uint32_t colorCount = 0;
            Texture colors[TargetLayout::MAX_COLOR_TARGETS];
            Texture depth;
            Texture stencil;                           // stencilSampledAfter(spec-38 GB④): depth 의 스텐실 보기(텍스처 타깃이면 그 텍스처의 stencil())
            WGPUTextureView colorViews[TargetLayout::MAX_COLOR_TARGETS]{};
            WGPUTextureView depthView{};               // 첨부용(깊이·스텐실 전부)
            /// 표본 수 > 1(spec-04q G9a·G9b, WebGPU 는 4): 타깃마다 MSAA 본체(msaaColors·msaaDepth, 첨부 보기는 msaaViews·depthView)와 단일 표본
            /// 결과(colors·depth). 그리기는 본체에, colorViews 는 결과(화면 패스는 표면 텍스처)라 평균 색 첨부의 resolveTarget 입니다(Vulkan resolve
            /// 첨부 자리). 색 SAMPLE_ZERO·깊이 결과(store STORE·sampledAfter·copySource 일 때만)는 패스 뒤 셰이더 resolve 가 받습니다(결과마다 작은
            /// 렌더 패스, 본체를 resolveGroups 로 읽음). 본체는 keepSamples 나 셰이더 resolve 면 저장하고 아니면 버립니다. 화면 패스의 깊이는
            /// depth 가 MSAA 텍스처 그대로(G9a)입니다. 타깃 공유(shareFrom)면 빌린 텍스처의 참조를 쥐고 보기는 이 패스 것입니다.
            static constexpr uint32_t DEPTH_TARGET = TargetLayout::MAX_COLOR_TARGETS;
            Texture msaaColors[TargetLayout::MAX_COLOR_TARGETS];
            Texture msaaDepth;
            WGPUTextureView msaaViews[TargetLayout::MAX_COLOR_TARGETS]{};
            WGPUTextureView resultDepthView{};          // 깊이 결과의 첨부 보기(셰이더 resolve)
            WGPUBindGroup resolveGroups[TargetLayout::MAX_COLOR_TARGETS + 1]{};      // 셰이더 resolve 대상이면 본체를 읽는 그룹(아니면 null)
            WGPURenderPipeline resolvePipelines[TargetLayout::MAX_COLOR_TARGETS + 1]{};   // 컨텍스트의 ResolveKit 것(놓지 않음)
            bool screen = false;                       // 화면 패스(PresentGraph) — 공유할 수 없음
            bool borrowedColor = false;                // 화면 패스: colorViews[0] 은 빌린 것
            WGPUTexture screenTexture{};               // 화면 패스: record 동안 이번 프레임 표면 텍스처(저수준 접근이 읽음)
            /// 사슬 서브패스의 패스(사슬 절): 칸 = 첨부 번호이고 첨부 보기는 그 서브패스가 쓰는 것만 있음(빈칸 null — 빈 첨부).
            /// 사슬의 내부 노드만 돌립니다(chainRun).
            const ChainObject* chain = nullptr;
            bool chainRun = false;
            // ---- 기록 상태(노드가 record 를 부르는 동안만) ----
            static constexpr uint32_t MAX_DYNAMIC_INDICES = 2;   // 세트 하나의 동적 버퍼 수(WGSL 이라 동적 UBO 하나 + 동적 저장 버퍼 하나)
            /// bindSet 이 정한 것. 그리기 직전에 지금 파이프라인이 선언한 자리만 묶습니다(파이프라인보다 먼저 정해도 됨).
            struct WantedSet {
                SetObject* set = nullptr;
                uint32_t indexCount = 0;
                uint32_t indices[MAX_DYNAMIC_INDICES]{};
            };
            /// 그 자리에 지금 묶인 바인드 그룹과 동적 오프셋. WebGPU 의 바인드 그룹은 파이프라인을 바꿔도 풀리지 않는 패스 상태라
            /// 같은 그룹·같은 오프셋이면 다시 묶지 않습니다(호환은 그리기 때 검사됨).
            struct BoundSet {
                WGPUBindGroup group{};
                uint32_t offsetCount = 0;
                uint32_t offsets[MAX_DYNAMIC_INDICES]{};
            };
            WGPURenderPassEncoder encoder{};           // 기록 중일 때만
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;               // 프레임 캡처(spec-65 FC): 이 기록의 목록 자리. 안 잡으면 nullptr — 노드가 기록 전에 넣고 끝에 비움
#endif
#if YR_GPU_PROFILE
            detail::GpuProfileScopes profile;          // GPU 측정 구간(spec-29 GT ②c — 모듈이 패스 안이라 못 잰다고 한 번 알림)
#endif
            const PipelineObject* pipeline = nullptr;
            WantedSet wanted[SHADER_SET_COUNT];
            BoundSet bound[SHADER_SET_COUNT];
            WGPUBuffer boundVertex{};                  // 같은 버퍼(사본)면 다시 묶지 않음
            WGPUBuffer boundInstance{};
            WGPUBuffer boundIndex{};
            uint32_t boundInstanceSlot = 0;

            /// 렌더 패스를 시작합니다. 첨부·loadOp·storeOp·지울 값을 이 자리에서 주고, 기록 상태를 비웁니다. 뷰포트·가위는 WebGPU 가
            /// 패스를 시작할 때 타깃 전체로 둡니다.
            /// restart 의 비트(타깃 칸)는 이어 그리기(LOAD)여도 지움 값으로 시작합니다(되살린 뒤 내용이 없는 타깃, spec-62).
            void open(WGPUCommandEncoder cmd, const WGPUPassTimestampWrites* timestampWrites = nullptr, uint32_t restart = 0) {
                WGPURenderPassColorAttachment ca[TargetLayout::MAX_COLOR_TARGETS];
                for(uint32_t i = 0; i < colorCount; ++i) {
                    const RenderPassCreationOptions::ColorTarget& c = options.color[i];
                    ca[i] = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    ca[i].view = colorViews[i];
                    ca[i].loadOp = c.load == LoadOp::LOAD && !((restart >> i) & 1u) ? WGPULoadOp_Load : WGPULoadOp_Clear;
                    ca[i].storeOp = c.store == StoreOp::STORE ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
                    ca[i].clearValue = WGPUColor{ c.clear[0], c.clear[1], c.clear[2], c.clear[3] };
                    if(formatBaseType(c.format) == ShaderBaseType::UINT) {   // 정수 타깃(spec-04r G10c): double 은 32비트 정수를 그대로 담음
                        ca[i].clearValue = WGPUColor{ double(c.clearUint[0]), double(c.clearUint[1]), double(c.clearUint[2]), double(c.clearUint[3]) };
                    }
                    else if(formatBaseType(c.format) == ShaderBaseType::INT) {
                        ca[i].clearValue = WGPUColor{ double(int32_t(c.clearUint[0])), double(int32_t(c.clearUint[1])), double(int32_t(c.clearUint[2])),
                            double(int32_t(c.clearUint[3])) };
                    }
                    if(msaaViews[i]) {   // MSAA: 본체에 그리고 평균·STORE 면 결과로 resolve. 본체는 남기거나 셰이더 resolve 가 읽으면 저장
                        ca[i].view = msaaViews[i];
                        ca[i].resolveTarget = c.store == StoreOp::STORE && !resolveGroups[i] ? colorViews[i] : nullptr;
                        ca[i].storeOp = c.keepSamples || resolveGroups[i] ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
                    }
                }
                const RenderPassCreationOptions::DepthTarget& dt = options.depth;
                WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                da.view = depthView;
                da.depthLoadOp = dt.load == LoadOp::LOAD && !((restart >> DEPTH_TARGET) & 1u) ? WGPULoadOp_Load : WGPULoadOp_Clear;
                da.depthStoreOp = dt.store == StoreOp::STORE ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
                if(msaaDepth) da.depthStoreOp = dt.keepSamples || resolveGroups[DEPTH_TARGET] ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
                da.depthClearValue = dt.clearDepth;
                if(hasStencil(dt.format)) {   // 스텐실이 없는 포맷에 스텐실 연산을 주면 검증 오류
                    da.stencilLoadOp = da.depthLoadOp;
                    // 스텐실 읽기(spec-38 GB④, 표본 1 만)면 스텐실은 늘 저장(깊이 store 가 DISCARD 여도)
                    da.stencilStoreOp = dt.stencilSampledAfter ? WGPUStoreOp_Store : da.depthStoreOp;
                    da.stencilClearValue = dt.clearStencil;
                }
                WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                rd.colorAttachmentCount = colorCount;
                rd.colorAttachments = ca;
                rd.depthStencilAttachment = depthView ? &da : nullptr;
                rd.timestampWrites = timestampWrites;   // GPU 측정(spec-29 GT ②c): 노드의 앞뒤 자국
                encoder = wgpuCommandEncoderBeginRenderPass(cmd, &rd);
                pipeline = nullptr;
                for(WantedSet& w : wanted) w = WantedSet{};
                for(BoundSet& b : bound) b = BoundSet{};
                boundVertex = boundInstance = boundIndex = nullptr;
                boundInstanceSlot = 0;
            }

            /// 렌더 패스를 끝냅니다. 밖에서 원시 함수를 부르면 알리도록 하고, 세트 포인터를 남기지 않습니다.
            void close() {
                wgpuRenderPassEncoderEnd(encoder);
                wgpuRenderPassEncoderRelease(encoder);
                encoder = nullptr;
                pipeline = nullptr;
                YR_CAPTURE(captureNode = nullptr;)
                for(WantedSet& w : wanted) w = WantedSet{};
            }

            RenderPassObject& operator=(RenderPassObject&&) = default;
            bool takeBody(WebGPUObject* o) override {
                auto f = static_cast<RenderPassObject*>(o);
                *this = std::move(*f);
                *f = RenderPassObject{};
                return true;
            }
            ~RenderPassObject() override { releaseGpu(); }
            void releaseGpu() override {
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                    if(i == 0 && borrowedColor) colorViews[0] = nullptr;
                    else if(colorViews[i]) { wgpuTextureViewRelease(colorViews[i]); colorViews[i] = nullptr; }
                }
                if(depthView) { wgpuTextureViewRelease(depthView); depthView = nullptr; }
                if(resultDepthView) { wgpuTextureViewRelease(resultDepthView); resultDepthView = nullptr; }
                for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
                    if(msaaViews[i]) { wgpuTextureViewRelease(msaaViews[i]); msaaViews[i] = nullptr; }
                }
                for(WGPUBindGroup& g : resolveGroups) {
                    if(g) { wgpuBindGroupRelease(g); g = nullptr; }
                }
            }
        };

        /// 되살리는 중인 패스·사슬(spec-62, reviveResourceSets). 있으면 createRenderPass·createRenderPassChain 이 타깃을 새로 만들지 않고 그것의
        /// 텍스처(이미 제자리에서 살아났음)를 씁니다. tick 스레드 전용.
        const RenderPassObject* revivingPass = nullptr;
        const ChainObject* revivingChain = nullptr;
    }

    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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
            if(gap || isDepthFormat(c.format) || toWGPUFormat(c.format) == WGPUTextureFormat_Undefined
                || static_cast<uint32_t>(c.load) > static_cast<uint32_t>(LoadOp::DONT_CARE)
                || static_cast<uint32_t>(c.store) > static_cast<uint32_t>(StoreOp::DISCARD)) {
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
                return {};
            }
            if(!supportsFormat(c.format, FormatUsage::COLOR_TARGET)) {   // 압축 포맷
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
        if(colorCount == 0 && !hasDepth) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        if(dt.stencilSampledAfter && dt.format != TextureFormat::D24_UNORM_S8_UINT) {   // 스텐실 읽기(spec-38 GB④)는 D24S8 만
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return {};
        }
        // ---- 표본 수(spec-04q G9a): 1·2·4·8 을 받고 WebGPU 는 1·4 만. 포맷마다 그 표본 수의 타깃이 되는가 ----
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
            if(!(ctx->gfxLimits.colorSampleCounts & samples)) {
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::MULTISAMPLE);
                return {};
            }
            for(uint32_t i = 0; i < colorCount + (hasDepth ? 1 : 0); ++i) {
                const bool isDepth = i == colorCount;
                if(!supportsFormat(isDepth ? dt.format : o.color[i].format, isDepth ? FormatUsage::DEPTH_TARGET : FormatUsage::COLOR_TARGET, samples)) {
                    detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_MULTISAMPLE);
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
            if(ok && !msaa) {
                const bool sampled = isDepth ? dt.sampledAfter : o.color[t].sampledAfter;
                const bool copy = isDepth ? dt.copySource : o.color[t].copySource;
                const WGPUTextureUsage usage = wgpuTextureGetUsage(ti->texture);
                ok = (!sampled || (usage & WGPUTextureUsage_TextureBinding)) && (!copy || (usage & WGPUTextureUsage_CopySrc))
                    && (!(isDepth && copy) || (usage & WGPUTextureUsage_TextureBinding));
                // 스텐실 읽기(spec-38 GB④): 원본도 그 표시로 만들었어야 함(TextureBinding·스텐실 저장)
                if(isDepth && dt.stencilSampledAfter) ok = ok && src->options.depth.stencilSampledAfter;
            }
            if(!ok) {
                LOGWITH("shareFrom does not match: the source must be a current off-screen pass of the same size, sample count and format,"
                    " with keepSamples for a multisampled body and the same usage for a single-sample image; target", t);
                detail::setGfxResult(GfxResult::INVALID_ARGUMENT, GfxReason::SHARED_TARGET);
                return {};
            }
            borrowed[t] = *image;
        }

        // ---- MSAA 의 LOAD·resolve(spec-04q G9b): LOAD 는 본체가 남아 있을 때만(자기 본체 keepSamples, 빌린 본체는 위에서 봄).
        //      깊이 결과는 늘 셰이더 resolve, 색은 평균이면 resolveTarget·표본 0 이면 셰이더 ----
        const bool depthResult = msaa && hasDepth && (dt.store == StoreOp::STORE || dt.sampledAfter || dt.copySource);
        const RenderPassObject* const revived = revivingPass;   // 있으면 타깃은 모두 그것의 텍스처(공유한 원본이 이미 놓였어도 됨)
        if(msaa && !revived) {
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

        // ---- 타깃: 텍스처 객체로(빌린 것은 참조만). 첨부용 보기는 패스가, sampledAfter 면 셰이더용 보기(깊이·스텐실이면 깊이만 — Vulkan 이
        //      깊이만의 보기를 따로 둔 것과 같은 자리)와 기본 샘플러는 텍스처 객체가 듭니다. copySource 는 COPY_SRC 용도(G5 의 읽기 때 씀).
        //      MSAA 본체는 셰이더 resolve 하거나 남기면 TextureBinding(셰이더 resolve 가 읽음) ----
        for(uint32_t t = 0; t <= DEPTH_T; ++t) {
            const bool isDepth = t == DEPTH_T;
            if(isDepth ? !hasDepth : t >= colorCount) continue;
            const TextureFormat format = isDepth ? dt.format : o.color[t].format;
            const bool shaderResolve = msaa && (isDepth ? depthResult : o.color[t].resolve == ColorResolve::SAMPLE_ZERO);
            for(uint32_t role = 0; role < 2; ++role) {   // 0 = 그리는 면, 1 = MSAA 결과
                if(role == 1 && (!msaa || (isDepth && !depthResult))) continue;
                const bool body = msaa && role == 0;
                Texture& slot = isDepth ? (body ? p->msaaDepth : p->depth) : (body ? p->msaaColors[t] : p->colors[t]);
                if(texTarget[t]) {   // 텍스처 타깃(spec-38 GB①, 표본 1 이라 role 0 만): 사용자 텍스처의 참조를 쥐고 첨부 보기는 그 (layer, mip) 하나
                    slot = isDepth ? dt.texture : o.color[t].texture;
                    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                    vd.dimension = WGPUTextureViewDimension_2D;
                    vd.baseMipLevel = isDepth ? dt.mip : o.color[t].mip;
                    vd.mipLevelCount = 1;
                    vd.baseArrayLayer = isDepth ? dt.layer : o.color[t].layer;
                    vd.arrayLayerCount = 1;
                    const WGPUTextureView view = wgpuTextureCreateView(static_cast<const TextureObject*>(slot.get())->texture, &vd);
                    if(isDepth) p->depthView = view;
                    else p->colorViews[t] = view;
                    continue;
                }
                if(role == 0 && borrowed[t]) slot = borrowed[t];
                else if(revived) slot = isDepth ? (body ? revived->msaaDepth : revived->depth) : (body ? revived->msaaColors[t] : revived->colors[t]);
                else {
                    const bool sampled = !body && (isDepth ? dt.sampledAfter : o.color[t].sampledAfter);
                    const bool stencilRead = !body && isDepth && dt.stencilSampledAfter;   // 스텐실 보기(spec-38 GB④)가 읽음
                    const bool copySource = !body && (isDepth ? dt.copySource : o.color[t].copySource);
                    const bool keep = body && (isDepth ? dt.keepSamples : o.color[t].keepSamples);
                    const bool msRead = body && (shaderResolve || keep);
                    auto tex = makeUnique<TextureObject>();
                    tex->width = o.width;
                    tex->height = o.height;
                    tex->kind = isDepth ? TextureKind::DEPTH_2D : formatBaseType(format) == ShaderBaseType::UINT ? TextureKind::UINT_2D : formatBaseType(format) == ShaderBaseType::INT ? TextureKind::SINT_2D : TextureKind::FLOAT_2D;
                    tex->engineFormat = format;
                    tex->keptSamples = keep;
                    tex->msRead = msRead;
                    // 깊이 copySource 는 변환 그리기(복사·읽기 절)가 textureLoad 로 읽으므로 TextureBinding 도
                    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                    td.usage = WGPUTextureUsage_RenderAttachment
                        | (sampled || stencilRead || msRead || (isDepth && copySource) ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None)
                        | (copySource ? WGPUTextureUsage_CopySrc : WGPUTextureUsage_None);
                    YR_CAPTURE(if(!body && detail::gpuCapturePrepared()) td.usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding;)   // 캡처가 읽음(spec-65 FC3)
                    td.dimension = WGPUTextureDimension_2D;
                    td.size = WGPUExtent3D{ o.width, o.height, 1 };
                    td.format = toWGPUFormat(format);
                    td.mipLevelCount = 1;
                    td.sampleCount = body ? samples : 1;
                    tex->texture = wgpuDeviceCreateTexture(ctx->device, &td);
                    if(!tex->texture) {   // 만든 것은 tex·p 의 소멸자가 놓음
                        detail::setGfxResult(GfxResult::BACKEND_ERROR);
                        return {};
                    }
                    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                    vd.dimension = WGPUTextureViewDimension_2D;
                    vd.aspect = isDepth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
                    tex->target = true;
                    if(detail::keepsForRestore()) tex->recipe = makeUnique<TargetRecipe>(td, sampled ? &vd : nullptr);
                    if(sampled) {
                        tex->view = wgpuTextureCreateView(tex->texture, &vd);
                        tex->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                        if(!tex->defaultSampler) return {};   // 결과는 createSampler 가 남김
                    }
                    tex->generation = ctx->generation;
                    ctx->live.link(tex.get());
                    slot = Texture(tex.release());
                }
                // 첨부 보기: 그리는 면은 색이면 msaaViews(MSAA)·colorViews(표본 1), 깊이는 depthView. MSAA 결과는 색 colorViews·깊이 resultDepthView
                const WGPUTextureView view = wgpuTextureCreateView(static_cast<const TextureObject*>(slot.get())->texture, nullptr);
                if(isDepth) (role == 0 ? p->depthView : p->resultDepthView) = view;
                else (body ? p->msaaViews[t] : p->colorViews[t]) = view;
            }
            if(!shaderResolve) continue;
            // 셰이더 resolve: (결과 포맷, 종류) 파이프라인(처음 쓸 때 컨텍스트에 만듦)과 본체를 읽는 그룹
            if(borrowed[t] && !static_cast<const TextureObject*>(borrowed[t].get())->msRead) {   // keepSamples 본체는 늘 읽을 수 있어 닿지 않음
                detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOLVE_MODE);
                return {};
            }
            WebGPUContext::ResolveKit& kit = ctx->resolve;
            const uint32_t kind = !isDepth ? 0u : dt.resolve == DepthResolve::NEAREST ? 1u : dt.resolve == DepthResolve::SAMPLE_ZERO ? 2u : 3u;
            const WGPUTextureFormat resultFormat = toWGPUFormat(format);
            WGPURenderPipeline pipeline = nullptr;
            for(const WebGPUContext::ResolveKit::Entry& e : kit.entries) if(e.format == resultFormat && e.kind == kind) pipeline = e.pipeline;
            if(!pipeline) {
                if(!kit.groupLayout) {
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = 0;
                    e.visibility = WGPUShaderStage_Fragment;
                    e.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;   // 깊이 포맷도 이 표본 종류로 묶일 수 있음
                    e.texture.viewDimension = WGPUTextureViewDimension_2D;
                    e.texture.multisampled = true;
                    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
                    ld.entryCount = 1;
                    ld.entries = &e;
                    kit.groupLayout = wgpuDeviceCreateBindGroupLayout(ctx->device, &ld);
                    WGPUPipelineLayoutDescriptor pl = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
                    pl.bindGroupLayoutCount = 1;
                    pl.bindGroupLayouts = &kit.groupLayout;
                    kit.layout = wgpuDeviceCreatePipelineLayout(ctx->device, &pl);
                }
                const unsigned char* const blobData[WebGPUContext::ResolveKit::KINDS + 1] = { msaa_resolve_color_frag_yrsh, msaa_resolve_depth_nearest_frag_yrsh,
                    msaa_resolve_depth_sample0_frag_yrsh, msaa_resolve_depth_farthest_frag_yrsh, msaa_resolve_vert_yrsh };
                const size_t blobSize[WebGPUContext::ResolveKit::KINDS + 1] = { msaa_resolve_color_frag_yrsh_size, msaa_resolve_depth_nearest_frag_yrsh_size,
                    msaa_resolve_depth_sample0_frag_yrsh_size, msaa_resolve_depth_farthest_frag_yrsh_size, msaa_resolve_vert_yrsh_size };
                for(uint32_t k : { kind, WebGPUContext::ResolveKit::KINDS }) {
                    WGPUShaderModule& m = k == WebGPUContext::ResolveKit::KINDS ? kit.vs : kit.fs[k];
                    if(m) continue;
                    ShaderBlob blob;
                    size_t size = 0;
                    const void* code = ShaderBlob::open(blobData[k], blobSize[k], &blob) == ShaderBlob::Result::OK ? blob.code(ShaderTarget::WGSL, &size) : nullptr;
                    if(!code) {
                        detail::setGfxResult(GfxResult::NO_SHADER_BLOB);
                        return {};
                    }
                    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
                    src.code = WGPUStringView{ static_cast<const char*>(code), size };
                    WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
                    sd.nextInChain = &src.chain;
                    m = wgpuDeviceCreateShaderModule(ctx->device, &sd);
                }
                WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
                target.format = resultFormat;
                WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
                fs.module = kit.fs[kind];
                fs.entryPoint = WGPUStringView{ "main", WGPU_STRLEN };
                fs.targetCount = isDepth ? 0 : 1;
                fs.targets = isDepth ? nullptr : &target;
                WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
                ds.format = resultFormat;
                ds.depthWriteEnabled = WGPUOptionalBool_True;
                ds.depthCompare = WGPUCompareFunction_Always;
                WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
                pd.layout = kit.layout;
                pd.vertex.module = kit.vs;
                pd.vertex.entryPoint = WGPUStringView{ "main", WGPU_STRLEN };
                pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
                pd.multisample.count = 1;
                pd.depthStencil = isDepth ? &ds : nullptr;
                pd.fragment = &fs;
                pipeline = wgpuDeviceCreateRenderPipeline(ctx->device, &pd);
                kit.entries.pushBack({ resultFormat, kind, pipeline });
            }
            p->resolvePipelines[t] = pipeline;
            WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            vd.dimension = WGPUTextureViewDimension_2D;
            vd.aspect = isDepth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
            const WGPUTextureView bodyView = wgpuTextureCreateView(static_cast<const TextureObject*>((isDepth ? p->msaaDepth : p->msaaColors[t]).get())->texture, &vd);
            WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
            be.binding = 0;
            be.textureView = bodyView;
            WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            gd.layout = kit.groupLayout;
            gd.entryCount = 1;
            gd.entries = &be;
            p->resolveGroups[t] = wgpuDeviceCreateBindGroup(ctx->device, &gd);
            wgpuTextureViewRelease(bodyView);   // 그룹이 참조를 쥠
        }
        // 스텐실 보기(spec-38 GB④): 텍스처 타깃이면 그 텍스처의 것(층·밉 통째), 아니면 깊이 텍스처(빌린 것 포함)의 것
        if(dt.stencilSampledAfter) {
            if(texTarget[DEPTH_T]) p->stencil = dt.texture.stencil();
            else if(revived) p->stencil = revived->stencil;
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
        static_cast<WebGPUObject*>(get())->dispose();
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

    // WebGPU 에는 표면 프리로테이션이 없습니다.
    uint32_t RenderPass::rotationQuarters() const {
        if(!get()) { YR_DEBUG_ALERT("empty RenderPass handle"); }
        return 0;
    }

    // 화면·오프스크린 패스 모두 빌드된 백엔드의 규약입니다(STANDARD: z 0~1, NDC y 위, 프레임버퍼 원점 왼쪽 위).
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
    // 세트는 bindSet 이 정해 두기만 하고 그리기 직전에 묶습니다. 지금 파이프라인이 선언한 자리만 묶으므로 파이프라인보다 먼저
    // 정해도 되고, 갱신 가능 UBO 의 변형(사본 조합)도 그리기 때의 사본으로 고릅니다. 파이프라인 레이아웃의 선언하지 않은 그룹 자리에는
    // 빈 그룹을 묶습니다(WebGPU 는 레이아웃의 모든 그룹이 묶여 있어야 그림). 쓴 사본에는 이 제출의 번호를 찍습니다.

    void RenderPass::setViewport(float x, float y, float width, float height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_VIEWPORT); cap.realArg("x", x).realArg("y", y).realArg("width", width).realArg("height", height);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::setViewport outside recording"); return; }
        wgpuRenderPassEncoderSetViewport(p->encoder, x, y, width, height, 0.0f, 1.0f);
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::SET_SCISSOR); cap.intArg("x", x).intArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::setScissor outside recording"); return; }
        // WebGPU 는 가위가 타깃 안에 있어야 하므로 화면 밖 부분을 잘라 냄(Vulkan 과 같은 결과)
        const int64_t w = p->options.width, h = p->options.height;
        const int64_t left = yr::clamp<int64_t>(x, 0, w), top = yr::clamp<int64_t>(y, 0, h);
        const int64_t right = yr::clamp<int64_t>(int64_t(x) + width, left, w), bottom = yr::clamp<int64_t>(int64_t(y) + height, top, h);
        wgpuRenderPassEncoderSetScissorRect(p->encoder, uint32_t(left), uint32_t(top), uint32_t(right - left), uint32_t(bottom - top));
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::bindPipeline(const Pipeline& pipeline) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::bindPipeline outside recording"); return; }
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
        wgpuRenderPassEncoderSetPipeline(p->encoder, po->pipeline);
        // 스텐실 기준값·블렌드 상수는 WebGPU 에서 패스의 동적 상태(Vulkan 은 파이프라인에 구움)
        wgpuRenderPassEncoderSetStencilReference(p->encoder, po->stencilRef);
        wgpuRenderPassEncoderSetBlendConstant(p->encoder, &po->blendConstant);
        p->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

#if YR_GPU_CAPTURE
    namespace {
        /// 묶은 세트의 내용(spec-65 FC2): 유니폼 칸의 바이트는 지금, 고른 텍스처·저장 버퍼는 노드 끝에 뜨게 적어 둠.
        void captureBuffer(GpuCaptureToken at, GpuCaptureContent c, const BufferObject* b, uint64_t from);   // 아래 읽기 절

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
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::bindSet outside recording"); return; }
        if(slot >= SHADER_SET_COUNT) { YR_DEBUG_ALERT("RenderPass::bindSet slot out of range:", slot); return; }
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) {   // 직전에 묶은 것으로 그리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(s, "ShaderResourceSet");
            YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle");
            p->wanted[slot] = RenderPassObject::WantedSet{};
            return;
        }
        // 동적 UBO, 이어서 동적 저장 버퍼마다 칸 번호 하나(세트를 만들 때의 순서 = 바인딩 순이라 동적 오프셋 순서와 같음).
        // 칸 범위를 넘으면 알리고 이 바인딩을 버림(직전 것 유지)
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
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::push outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::push without a (matching) pipeline"); return; }
        const uint32_t pushSize = p->pipeline->layout->pushSize;
        // 오프셋·크기 4 의 배수는 Vulkan 계약(WebGPU 는 상관없지만 같은 규칙으로 알림)
        if(!data || size == 0 || offset % 4 || size % 4 || offset > pushSize || size > pushSize - offset) {
            YR_DEBUG_ALERT("RenderPass::push range", offset, "+", size, "does not fit the pipeline's push size", pushSize, "(or not 4-byte aligned)");
            return;
        }
        std::memcpy(ctx->pushShadow + offset, data, size);
        ctx->pushDirty = true;   // 그리기 직전에 링의 새 칸으로 옮김
        YR_CAPTURE(cap.sent();)
    }

    void RenderPass::draw(const Mesh* mesh, uint32_t first, uint32_t count, const Mesh* instances, uint32_t firstInstance, uint32_t instanceCount) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.uintArg("first", first).uintArg("count", count).uintArg("firstInstance", firstInstance).uintArg("instanceCount", instanceCount);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::draw outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::draw without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: WebGPU 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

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

        // ---- 세트: 파이프라인 레이아웃의 그룹마다. 선언한 자리는 정해 둔 세트의 지금 변형, 아닌 자리는 빈 그룹(push 자리는 아래) ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        const uint64_t use = ctx->submitSerial + 1;   // 이 그리기가 실릴 제출의 번호
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->pushSize && s == SHADER_WGSL_PUSH_GROUP) continue;
            RenderPassObject::BoundSet& b = p->bound[s];
            if(l->sets[s] == ctx->emptySet) {
                if(b.group != ctx->emptyGroup || b.offsetCount) {
                    wgpuRenderPassEncoderSetBindGroup(p->encoder, s, ctx->emptyGroup, 0, nullptr);
                    b = RenderPassObject::BoundSet{ ctx->emptyGroup, 0, {} };
                }
                continue;
            }
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout (counts or texture/sampler kinds)"); return; }
            const WGPUBindGroup group = w.set->current();
            uint32_t offsets[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.indexCount; ++i) {
                const UniformBuffer* u = i < nu ? &w.set->dynamicUniformBuffers[i] : nullptr;
                auto buffer = static_cast<const BufferObject*>(u ? u->get() : w.set->dynamicStorageBuffers[i - nu].get());
                offsets[i] = w.indices[i] * buffer->elementStride;
            }
            if(b.group != group || b.offsetCount != w.indexCount || std::memcmp(b.offsets, offsets, sizeof(uint32_t) * w.indexCount) != 0) {
                // 이 패스의 타깃을 읽는 세트(피드백 루프)는 사용 범위 오류라 알리고 건너뜀. 묶을 때만 보면 됨(생략은 이미 본 것)
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 붙는 것(보기가 있는 칸)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && p->depthView && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->colorViews[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                wgpuRenderPassEncoderSetBindGroup(p->encoder, s, group, w.indexCount, offsets);
                b.group = group;
                b.offsetCount = w.indexCount;
                std::memcpy(b.offsets, offsets, sizeof(uint32_t) * w.indexCount);
            }
            for(const BufferObject* u : w.set->updatable) const_cast<BufferObject*>(u)->copies[u->current].graphicsUse = use;
        }

        // ---- push: 그룹 3. 바뀌었으면(또는 제출 뒤 처음) 링의 새 칸에 옮기고 그 오프셋으로 묶음 ----
        if(l->pushSize) {
            if(ctx->pushDirty) {
                if(ctx->pushTail + PUSH_SLOT > PUSH_RING_SIZE) {   // 이번 제출에서 링이 참: 다음 버퍼로
                    ++ctx->pushBuffer;
                    ctx->pushTail = 0;
                }
                if(ctx->pushBuffer >= ctx->pushBuffers.size()) {   // 처음 쓰는 링 버퍼: 만들고 그 바인드 그룹도
                    WebGPUContext::PushBuffer pb;
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                    bd.size = PUSH_RING_SIZE;
                    pb.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!pb.buffer) { LOGWITH("Failed to create a push constant buffer"); return; }
                    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = 0;
                    e.buffer = pb.buffer;
                    e.size = SHADER_PUSH_CONSTANT_MAX;   // WGSL push 구조체 크기(16 의 배수로 올림)는 128 이하
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = ctx->pushLayout;
                    gd.entryCount = 1;
                    gd.entries = &e;
                    pb.group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                    pb.staging.assign(PUSH_RING_SIZE, 0);
                    ctx->pushBuffers.pushBack(std::move(pb));
                }
                std::memcpy(ctx->pushBuffers[ctx->pushBuffer].staging.data() + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += PUSH_SLOT;
                ctx->pushDirty = false;
            }
            RenderPassObject::BoundSet& b = p->bound[SHADER_WGSL_PUSH_GROUP];
            const WGPUBindGroup group = ctx->pushBuffers[ctx->pushBuffer].group;
            if(b.group != group || b.offsetCount != 1 || b.offsets[0] != ctx->pushOffset) {
                wgpuRenderPassEncoderSetBindGroup(p->encoder, SHADER_WGSL_PUSH_GROUP, group, 1, &ctx->pushOffset);
                b = RenderPassObject::BoundSet{ group, 1, { ctx->pushOffset } };
            }
        }

        // ---- 버퍼: 같은 사본이면 생략. 쓴 사본에 번호를 찍음 ----
        if(m) {
            if(mc->buffer != p->boundVertex) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, 0, mc->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                wgpuRenderPassEncoderSetIndexBuffer(p->encoder, mc->buffer, m->indexSize == 2 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32,
                    m->indexOffset, WGPU_WHOLE_SIZE);
                p->boundIndex = mc->buffer;
            }
            mc->graphicsUse = use;
        }
        if(inst) {
            if(ic->buffer != p->boundInstance || po->instanceSlot != p->boundInstanceSlot) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, po->instanceSlot, ic->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundInstance = ic->buffer;
                p->boundInstanceSlot = po->instanceSlot;
                if(po->instanceSlot == 0) p->boundVertex = nullptr;   // 정점 자리를 덮었음
            }
            ic->graphicsUse = use;
        }
        // 정점·인스턴스 번호(vertex_index·instance_index)는 Vulkan 처럼 시작 값을 포함합니다(사양 draw 의 instanceIndex = raw + firstInstance).
        YR_CAPTURE(if(!cap.uintArg("count", count).uintArg("instanceCount", instanceCount).drawn()) return;)
        if(indexed) wgpuRenderPassEncoderDrawIndexed(p->encoder, count, instanceCount, first, 0, firstInstance);
        else wgpuRenderPassEncoderDraw(p->encoder, count, instanceCount, first, firstInstance);
    }

    // 간접 그리기(spec-34 IBa): draw 와 같은 기록 + drawIndirect·drawIndexedIndirect(하나씩 — 다중은 선택 기능이라 IBb 가 하나씩 부름).
    // 인자의 firstInstance 가 0 이 아니면 indirect-first-instance 기능 없이는 그리기가 무시됩니다(사양).
    void RenderPass::drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, uint32_t drawCount, uint32_t stride, const Mesh* instances) {
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).uintArg("drawCount", drawCount).uintArg("stride", stride);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::drawIndirect outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirect without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: WebGPU 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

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
        BufferCopy* mc = m ? &m->copies[m->fixed ? 0 : m->current] : nullptr;
        BufferCopy* ic = inst ? &inst->copies[inst->fixed ? 0 : inst->current] : nullptr;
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

        // ---- 세트: 파이프라인 레이아웃의 그룹마다. 선언한 자리는 정해 둔 세트의 지금 변형, 아닌 자리는 빈 그룹(push 자리는 아래) ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        const uint64_t use = ctx->submitSerial + 1;   // 이 그리기가 실릴 제출의 번호
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->pushSize && s == SHADER_WGSL_PUSH_GROUP) continue;
            RenderPassObject::BoundSet& b = p->bound[s];
            if(l->sets[s] == ctx->emptySet) {
                if(b.group != ctx->emptyGroup || b.offsetCount) {
                    wgpuRenderPassEncoderSetBindGroup(p->encoder, s, ctx->emptyGroup, 0, nullptr);
                    b = RenderPassObject::BoundSet{ ctx->emptyGroup, 0, {} };
                }
                continue;
            }
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout (counts or texture/sampler kinds)"); return; }
            const WGPUBindGroup group = w.set->current();
            uint32_t offsets[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.indexCount; ++i) {
                const UniformBuffer* u = i < nu ? &w.set->dynamicUniformBuffers[i] : nullptr;
                auto buffer = static_cast<const BufferObject*>(u ? u->get() : w.set->dynamicStorageBuffers[i - nu].get());
                offsets[i] = w.indices[i] * buffer->elementStride;
            }
            if(b.group != group || b.offsetCount != w.indexCount || std::memcmp(b.offsets, offsets, sizeof(uint32_t) * w.indexCount) != 0) {
                // 이 패스의 타깃을 읽는 세트(피드백 루프)는 사용 범위 오류라 알리고 건너뜀. 묶을 때만 보면 됨(생략은 이미 본 것)
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 붙는 것(보기가 있는 칸)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && p->depthView && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->colorViews[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                wgpuRenderPassEncoderSetBindGroup(p->encoder, s, group, w.indexCount, offsets);
                b.group = group;
                b.offsetCount = w.indexCount;
                std::memcpy(b.offsets, offsets, sizeof(uint32_t) * w.indexCount);
            }
            for(const BufferObject* u : w.set->updatable) const_cast<BufferObject*>(u)->copies[u->current].graphicsUse = use;
        }

        // ---- push: 그룹 3. 바뀌었으면(또는 제출 뒤 처음) 링의 새 칸에 옮기고 그 오프셋으로 묶음 ----
        if(l->pushSize) {
            if(ctx->pushDirty) {
                if(ctx->pushTail + PUSH_SLOT > PUSH_RING_SIZE) {   // 이번 제출에서 링이 참: 다음 버퍼로
                    ++ctx->pushBuffer;
                    ctx->pushTail = 0;
                }
                if(ctx->pushBuffer >= ctx->pushBuffers.size()) {   // 처음 쓰는 링 버퍼: 만들고 그 바인드 그룹도
                    WebGPUContext::PushBuffer pb;
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                    bd.size = PUSH_RING_SIZE;
                    pb.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!pb.buffer) { LOGWITH("Failed to create a push constant buffer"); return; }
                    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = 0;
                    e.buffer = pb.buffer;
                    e.size = SHADER_PUSH_CONSTANT_MAX;   // WGSL push 구조체 크기(16 의 배수로 올림)는 128 이하
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = ctx->pushLayout;
                    gd.entryCount = 1;
                    gd.entries = &e;
                    pb.group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                    pb.staging.assign(PUSH_RING_SIZE, 0);
                    ctx->pushBuffers.pushBack(std::move(pb));
                }
                std::memcpy(ctx->pushBuffers[ctx->pushBuffer].staging.data() + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += PUSH_SLOT;
                ctx->pushDirty = false;
            }
            RenderPassObject::BoundSet& b = p->bound[SHADER_WGSL_PUSH_GROUP];
            const WGPUBindGroup group = ctx->pushBuffers[ctx->pushBuffer].group;
            if(b.group != group || b.offsetCount != 1 || b.offsets[0] != ctx->pushOffset) {
                wgpuRenderPassEncoderSetBindGroup(p->encoder, SHADER_WGSL_PUSH_GROUP, group, 1, &ctx->pushOffset);
                b = RenderPassObject::BoundSet{ group, 1, { ctx->pushOffset } };
            }
        }

        // ---- 버퍼: 같은 사본이면 생략. 쓴 사본에 번호를 찍음 ----
        if(m) {
            if(mc->buffer != p->boundVertex) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, 0, mc->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                wgpuRenderPassEncoderSetIndexBuffer(p->encoder, mc->buffer, m->indexSize == 2 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32,
                    m->indexOffset, WGPU_WHOLE_SIZE);
                p->boundIndex = mc->buffer;
            }
            mc->graphicsUse = use;
        }
        if(inst) {
            if(ic->buffer != p->boundInstance || po->instanceSlot != p->boundInstanceSlot) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, po->instanceSlot, ic->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundInstance = ic->buffer;
                p->boundInstanceSlot = po->instanceSlot;
                if(po->instanceSlot == 0) p->boundVertex = nullptr;   // 정점 자리를 덮었음
            }
            ic->graphicsUse = use;
        }
        // 정점·인스턴스 번호(vertex_index·instance_index)는 Vulkan 처럼 시작 값을 포함합니다(사양 draw 의 instanceIndex = raw + firstInstance).
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        ac.graphicsUse = use;
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); if(!cap.drawn()) return;)
        // multi-draw-indirect 는 간격이 구조체 크기 고정 — 다르거나 기능이 없으면 하나씩(결과 같음)
        if(ctx->multiDrawIndirect && stride == argSize) {
            if(indexed) wgpuRenderPassEncoderMultiDrawIndexedIndirect(p->encoder, ac.buffer, offset, drawCount, nullptr, 0);
            else wgpuRenderPassEncoderMultiDrawIndirect(p->encoder, ac.buffer, offset, drawCount, nullptr, 0);
        }
        else {
            for(uint32_t i = 0; i < drawCount; ++i) {
                const uint64_t at = offset + uint64_t(stride) * i;
                if(indexed) wgpuRenderPassEncoderDrawIndexedIndirect(p->encoder, ac.buffer, at);
                else wgpuRenderPassEncoderDrawIndirect(p->encoder, ac.buffer, at);
            }
        }
    }

    // 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같은 기록 + multiDraw(Indexed)Indirect 의 개수 버퍼.
    void RenderPass::drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                                       uint32_t maxDrawCount, uint32_t stride, const Mesh* instances) {
        const uint32_t drawCount = maxDrawCount;
        auto p = static_cast<RenderPassObject*>(get());
        YR_CAPTURE(detail::GpuCaptureCommand cap(p ? p->captureNode : nullptr, GpuCaptureOp::DRAW_INDIRECT_COUNT); if(mesh) cap.resourceArg("mesh", *mesh); if(instances) cap.resourceArg("instances", *instances); cap.resourceArg("args", args).uintArg("offset", offset).resourceArg("count", count).uintArg("countOffset", countOffset).uintArg("maxDrawCount", maxDrawCount).uintArg("stride", stride);)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount outside recording"); return; }
        if(!p->pipeline) { YR_DEBUG_ALERT("RenderPass::drawIndirectCount without a (matching) pipeline — is this a mistake?"); return; }
        const PipelineObject* po = p->pipeline;
        if(po->cullAll) return;   // Culling::ALL: WebGPU 에 없는 상태라 그리기를 건너뜀(yr_gfx_resource.h)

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
        BufferCopy* mc = m ? &m->copies[m->fixed ? 0 : m->current] : nullptr;
        BufferCopy* ic = inst ? &inst->copies[inst->fixed ? 0 : inst->current] : nullptr;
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

        // ---- 세트: 파이프라인 레이아웃의 그룹마다. 선언한 자리는 정해 둔 세트의 지금 변형, 아닌 자리는 빈 그룹(push 자리는 아래) ----
        const LayoutCache::PipelineLayoutEntry* l = po->layout;
        const uint64_t use = ctx->submitSerial + 1;   // 이 그리기가 실릴 제출의 번호
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->pushSize && s == SHADER_WGSL_PUSH_GROUP) continue;
            RenderPassObject::BoundSet& b = p->bound[s];
            if(l->sets[s] == ctx->emptySet) {
                if(b.group != ctx->emptyGroup || b.offsetCount) {
                    wgpuRenderPassEncoderSetBindGroup(p->encoder, s, ctx->emptyGroup, 0, nullptr);
                    b = RenderPassObject::BoundSet{ ctx->emptyGroup, 0, {} };
                }
                continue;
            }
            RenderPassObject::WantedSet& w = p->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout (counts or texture/sampler kinds)"); return; }
            const WGPUBindGroup group = w.set->current();
            uint32_t offsets[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.indexCount; ++i) {
                const UniformBuffer* u = i < nu ? &w.set->dynamicUniformBuffers[i] : nullptr;
                auto buffer = static_cast<const BufferObject*>(u ? u->get() : w.set->dynamicStorageBuffers[i - nu].get());
                offsets[i] = w.indices[i] * buffer->elementStride;
            }
            if(b.group != group || b.offsetCount != w.indexCount || std::memcmp(b.offsets, offsets, sizeof(uint32_t) * w.indexCount) != 0) {
                // 이 패스의 타깃을 읽는 세트(피드백 루프)는 사용 범위 오류라 알리고 건너뜀. 묶을 때만 보면 됨(생략은 이미 본 것)
                // 사슬 서브패스의 패스는 모든 첨부를 들지만 붙는 것(보기가 있는 칸)은 그 서브패스가 쓰는 것뿐이라 그것만 봅니다
                for(const Array<Texture>* list : { &w.set->textures, &w.set->inputAttachments }) {
                    for(const Texture& t : *list) {
                        bool own = p->depth && p->depthView && t.get() == p->depth.get();
                        for(uint32_t i = 0; i < p->colorCount && !own; ++i) own = p->colorViews[i] && t.get() == p->colors[i].get();
                        if(own) { YR_DEBUG_ALERT("set", s, "reads a target of the pass being recorded"); return; }
                    }
                }
                wgpuRenderPassEncoderSetBindGroup(p->encoder, s, group, w.indexCount, offsets);
                b.group = group;
                b.offsetCount = w.indexCount;
                std::memcpy(b.offsets, offsets, sizeof(uint32_t) * w.indexCount);
            }
            for(const BufferObject* u : w.set->updatable) const_cast<BufferObject*>(u)->copies[u->current].graphicsUse = use;
        }

        // ---- push: 그룹 3. 바뀌었으면(또는 제출 뒤 처음) 링의 새 칸에 옮기고 그 오프셋으로 묶음 ----
        if(l->pushSize) {
            if(ctx->pushDirty) {
                if(ctx->pushTail + PUSH_SLOT > PUSH_RING_SIZE) {   // 이번 제출에서 링이 참: 다음 버퍼로
                    ++ctx->pushBuffer;
                    ctx->pushTail = 0;
                }
                if(ctx->pushBuffer >= ctx->pushBuffers.size()) {   // 처음 쓰는 링 버퍼: 만들고 그 바인드 그룹도
                    WebGPUContext::PushBuffer pb;
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                    bd.size = PUSH_RING_SIZE;
                    pb.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!pb.buffer) { LOGWITH("Failed to create a push constant buffer"); return; }
                    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = 0;
                    e.buffer = pb.buffer;
                    e.size = SHADER_PUSH_CONSTANT_MAX;   // WGSL push 구조체 크기(16 의 배수로 올림)는 128 이하
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = ctx->pushLayout;
                    gd.entryCount = 1;
                    gd.entries = &e;
                    pb.group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                    pb.staging.assign(PUSH_RING_SIZE, 0);
                    ctx->pushBuffers.pushBack(std::move(pb));
                }
                std::memcpy(ctx->pushBuffers[ctx->pushBuffer].staging.data() + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += PUSH_SLOT;
                ctx->pushDirty = false;
            }
            RenderPassObject::BoundSet& b = p->bound[SHADER_WGSL_PUSH_GROUP];
            const WGPUBindGroup group = ctx->pushBuffers[ctx->pushBuffer].group;
            if(b.group != group || b.offsetCount != 1 || b.offsets[0] != ctx->pushOffset) {
                wgpuRenderPassEncoderSetBindGroup(p->encoder, SHADER_WGSL_PUSH_GROUP, group, 1, &ctx->pushOffset);
                b = RenderPassObject::BoundSet{ group, 1, { ctx->pushOffset } };
            }
        }

        // ---- 버퍼: 같은 사본이면 생략. 쓴 사본에 번호를 찍음 ----
        if(m) {
            if(mc->buffer != p->boundVertex) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, 0, mc->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundVertex = mc->buffer;
            }
            if(indexed && mc->buffer != p->boundIndex) {
                wgpuRenderPassEncoderSetIndexBuffer(p->encoder, mc->buffer, m->indexSize == 2 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32,
                    m->indexOffset, WGPU_WHOLE_SIZE);
                p->boundIndex = mc->buffer;
            }
            mc->graphicsUse = use;
        }
        if(inst) {
            if(ic->buffer != p->boundInstance || po->instanceSlot != p->boundInstanceSlot) {
                wgpuRenderPassEncoderSetVertexBuffer(p->encoder, po->instanceSlot, ic->buffer, 0, WGPU_WHOLE_SIZE);
                p->boundInstance = ic->buffer;
                p->boundInstanceSlot = po->instanceSlot;
                if(po->instanceSlot == 0) p->boundVertex = nullptr;   // 정점 자리를 덮었음
            }
            ic->graphicsUse = use;
        }
        // 정점·인스턴스 번호(vertex_index·instance_index)는 Vulkan 처럼 시작 값을 포함합니다(사양 draw 의 instanceIndex = raw + firstInstance).
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        ac.graphicsUse = use;
        BufferCopy& cc = cb->copies[cb->fixed ? 0 : cb->current];
        cc.graphicsUse = use;
        YR_CAPTURE(cap.indirect(args, offset, uint64_t(stride) * (drawCount - 1) + argSize); cap.indirect(count, countOffset, 4); if(!cap.drawn()) return;)
        // 개수 버퍼는 multi-draw-indirect 에만(간격은 구조체 크기 고정). 아니면 count 를 보지 않고 maxDrawCount 개를 하나씩(안 쓴 칸 0 은 쓰는 쪽)
        if(ctx->multiDrawIndirect && stride == argSize) {
            if(indexed) wgpuRenderPassEncoderMultiDrawIndexedIndirect(p->encoder, ac.buffer, offset, maxDrawCount, cc.buffer, countOffset);
            else wgpuRenderPassEncoderMultiDrawIndirect(p->encoder, ac.buffer, offset, maxDrawCount, cc.buffer, countOffset);
        }
        else {
            for(uint32_t i = 0; i < drawCount; ++i) {
                const uint64_t at = offset + uint64_t(stride) * i;
                if(indexed) wgpuRenderPassEncoderDrawIndexedIndirect(p->encoder, ac.buffer, at);
                else wgpuRenderPassEncoderDrawIndirect(p->encoder, ac.buffer, at);
            }
        }
    }

#if YR_GPU_PROFILE
    // GPU 측정 구간(spec-29 GT ②c): WebGPU 는 패스 안에서 시각을 못 찍음 — 모듈이 GPU_PROFILE_SCOPE_IN_PASS 로 한 번 알리고 줄은 없음
    void RenderPass::beginGpuScope(const char* name) {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->encoder) rp->profile.begin(nullptr, name);
    }
    void RenderPass::endGpuScope() {
        auto rp = static_cast<RenderPassObject*>(get());
        if(rp && rp->encoder) rp->profile.end(nullptr);
    }
#endif

    void RenderPass::record(const DrawItem& item) {
        auto p = static_cast<RenderPassObject*>(get());
        if(!p || !p->encoder) { YR_DEBUG_ALERT("RenderPass::record outside recording"); return; }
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
    //   BUFFER : CopySrc | CopyDst 버퍼. 텍셀 원본은 copyTextureToBuffer 의 배치(행 간격 256 정렬)대로 담고, 읽기가 행 패딩을 풉니다.
    //   TEXTURE: 같은 포맷 텍스처로 copyTextureToTexture(깊이 D32F 통째는 Depth32Float, 셰이더 읽기는 깊이만의 보기).
    //   AUTO   : 직접 복사가 되면 BUFFER, 변환 그리기가 필요하면 TEXTURE(R32F 를 샘플링할 수 없는 장치면 BUFFER).
    // 깊이(사용자 2026-11-07): WebGPU 는 depth24plus 의 깊이를 복사할 수 없고, 깊이 포맷은 서브리소스 통째로만 복사합니다. 그래서
    //   D24 이거나 사각형이 타깃 전체가 아니면 DepthConvertPipeline(texture_depth_2d 를 textureLoad → R32F)으로 그립니다. 받는 쪽 포맷은
    //   R32_FLOAT 로 알립니다(CopyTarget::format). D32F 통째는 직접 복사(깊이 면)이고 포맷은 D32_FLOAT 그대로입니다.
    //   depth24plus 는 구현이 고른 정밀도(24비트 또는 float)의 값 그대로입니다.
    // 배리어가 없습니다(구현이 사용을 추적). 노드 안의 복사는 그 노드의 인코더에 이어 기록해 함께 제출합니다.
    // 읽기: 요청 때 원본 → MapRead 버퍼 복사를 따로 인코딩해 바로 제출하고 mapAsync 를 겁니다. 노드가 기록 중이어도 그 인코더와 push 링을
    //   건드리지 않게 ctx->submit 이 아니라 큐에 바로 냅니다(제출 번호도 올리지 않음 — 링 사본을 쓰지 않으므로). 맵이 끝나면 펌프가 콜백.

    namespace {
        struct CopyTargetObject : WebGPUObject {
#if YR_GPU_PROFILE
            void applyDebugName(const char* n) override;
#endif
            enum class Source : uint32_t { COLOR, DEPTH, TEXTURE, BUFFER };
            Source source = Source::COLOR;
            CopyTargetKind kind = CopyTargetKind::BUFFER;
            TextureFormat format = TextureFormat::NONE;         // 알리는 포맷(변환하면 R32_FLOAT)
            TextureFormat sourceFormat = TextureFormat::NONE;   // 원본의 포맷
            uint32_t width = 0, height = 0;
            uint32_t mip = 0;                                   // 저장 텍스처 원본의 밉(createCopyTarget, spec-04r G10b)
            uint64_t size = 0;           // BUFFER 의 바이트 수
            uint32_t rowPitch = 0;       // BUFFER + 텍셀 원본: 행 간격(256 정렬)
            bool convert = false;        // 깊이: 변환 그리기(R32F)
            WGPUBuffer buffer{};         // BUFFER
            WGPUTexture converted{};     // BUFFER + convert: 변환 그리기를 받는 R32F 텍스처(그다음 버퍼로 복사)
            WGPUTextureView convertedView{};
            Texture texture;             // TEXTURE

            ~CopyTargetObject() override { releaseGpu(); }
            void releaseGpu() override {
                if(convertedView) { wgpuTextureViewRelease(convertedView); convertedView = nullptr; }
                if(converted) {
                    if(!ctx->recording) wgpuTextureDestroy(converted);
                    wgpuTextureRelease(converted);
                    converted = nullptr;
                }
                if(buffer) {
                    if(!ctx->recording) wgpuBufferDestroy(buffer);
                    wgpuBufferRelease(buffer);
                    buffer = nullptr;
                }
            }

            /// 필드를 채운 뒤 GPU 쪽을 만듭니다. TEXTURE 는 만든 텍스처 객체를 *made 로 돌려줍니다(핸들은 Graphics 가 씌움 — 생성자가 friend 전용).
            /// WebGPU 는 실패해도 오류 객체를 돌려주므로 null 일 때만 false.
            bool allocate(TextureObject** made) {
                const WGPUTextureFormat texFormat = convert ? WGPUTextureFormat_R32Float : toWGPUFormat(sourceFormat);
                if(kind == CopyTargetKind::BUFFER) {
                    if(source != Source::BUFFER) {
                        rowPitch = uint32_t(alignUp(uint64_t(width) * formatBytes(convert ? TextureFormat::R32_FLOAT : sourceFormat), 256));
                        size = uint64_t(rowPitch) * height;
                    }
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
                    bd.size = size;
                    buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!buffer) return false;
                    if(convert) {
                        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                        td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
                        td.dimension = WGPUTextureDimension_2D;
                        td.size = WGPUExtent3D{ width, height, 1 };
                        td.format = texFormat;
                        td.mipLevelCount = 1;
                        td.sampleCount = 1;
                        converted = wgpuDeviceCreateTexture(ctx->device, &td);
                        if(!converted) return false;
                        convertedView = wgpuTextureCreateView(converted, nullptr);
                    }
                    return true;
                }
                const bool depthTexture = source == Source::DEPTH && !convert;   // D32F 통째
                auto t = makeUnique<TextureObject>();
                t->width = width;
                t->height = height;
                t->kind = depthTexture ? TextureKind::DEPTH_2D : formatBaseType(format) == ShaderBaseType::UINT ? TextureKind::UINT_2D : formatBaseType(format) == ShaderBaseType::INT ? TextureKind::SINT_2D : TextureKind::FLOAT_2D;
                t->engineFormat = format;
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return false;
                WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc
                    | (convert ? WGPUTextureUsage_RenderAttachment : WGPUTextureUsage_None);
                td.dimension = WGPUTextureDimension_2D;
                td.size = WGPUExtent3D{ width, height, 1 };
                td.format = texFormat;
                td.mipLevelCount = 1;
                td.sampleCount = 1;
                t->texture = wgpuDeviceCreateTexture(ctx->device, &td);
                if(!t->texture) return false;   // t 의 소멸자가 놓음
                WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                vd.dimension = WGPUTextureViewDimension_2D;
                vd.aspect = depthTexture ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
                t->view = wgpuTextureCreateView(t->texture, &vd);
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                *made = t.release();
                return true;
            }
        };

        /// 빈 핸들·옛 디바이스의 핸들이면 nullptr.
        CopyTargetObject* liveCopyTarget(detail::GfxObject* o) {
            auto c = static_cast<CopyTargetObject*>(o);
            return c && c->isCurrent() ? c : nullptr;
        }

        /// 복사 기록. 복사 노드·패스 노드의 일회성 복사·읽기가 주어진 인코더에 기록합니다. 검사에 걸리면 알리고 false(기록 안 함).
        struct TransferRecording {
            /// 텍스처 src(밉 0, 면 aspect)의 (x, y) 부터 w × h 를 버퍼 dst 의 0 부터 행 간격 rowPitch 로.
            /// mip·z 는 원본의 밉·층/z 조각(저장 텍스처 원본, spec-04r G10b — 그 밖은 0).
            static void copyImageToBuffer(WGPUCommandEncoder cmd, WGPUTexture src, WGPUTextureAspect aspect, uint32_t x, uint32_t y,
                uint32_t w, uint32_t h, WGPUBuffer dst, uint32_t rowPitch, uint32_t mip = 0, uint32_t z = 0) {
                WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture = src;
                from.mipLevel = mip;
                from.origin = WGPUOrigin3D{ x, y, z };
                from.aspect = aspect;
                WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
                to.buffer = dst;
                to.layout.bytesPerRow = rowPitch;
                to.layout.rowsPerImage = h;
                const WGPUExtent3D extent{ w, h, 1 };
                wgpuCommandEncoderCopyTextureToBuffer(cmd, &from, &to, &extent);
            }

            /// 깊이 텍스처 src 의 (x, y) 부터 dst 크기만큼을 R32F 보기 dst 로 변환해 그립니다(DepthConvertPipeline, 처음 쓸 때 만듦).
            static void convertDepth(WGPUCommandEncoder cmd, WGPUTexture src, uint32_t x, uint32_t y, WGPUTextureView dst, uint32_t mip = 0, uint32_t layer = 0) {
                WebGPUContext::DepthConvertPipeline& d = ctx->depthConvert;
                if(!d.pipeline) {
                    // 원점은 인스턴스 번호에 x | y << 16 으로 실어 조각으로 넘깁니다(버퍼 없이). 깊이 텍스처 한도(8192)가 16비트에 듦.
                    static const char WGSL[] =
                        "@group(0) @binding(0) var depthTex: texture_depth_2d;\n"
                        "struct V { @builtin(position) pos: vec4f, @location(0) @interpolate(flat) origin: vec2i };\n"
                        "@vertex fn vs(@builtin(vertex_index) i: u32, @builtin(instance_index) o: u32) -> V {\n"
                        "    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));\n"
                        "    var v: V;\n"
                        "    v.pos = vec4f(p * 2.0 - 1.0, 0.0, 1.0);\n"
                        "    v.origin = vec2i(i32(o & 0xFFFFu), i32(o >> 16u));\n"
                        "    return v;\n"
                        "}\n"
                        "@fragment fn fs(v: V) -> @location(0) f32 {\n"
                        "    return textureLoad(depthTex, vec2i(v.pos.xy) + v.origin, 0);\n"
                        "}\n";
                    WGPUShaderSourceWGSL code = WGPU_SHADER_SOURCE_WGSL_INIT;
                    code.code = WGPUStringView{ WGSL, WGPU_STRLEN };
                    WGPUShaderModuleDescriptor sd = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
                    sd.nextInChain = &code.chain;
                    WGPUShaderModule module = wgpuDeviceCreateShaderModule(ctx->device, &sd);
                    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                    e.binding = 0;
                    e.visibility = WGPUShaderStage_Fragment;
                    e.texture.sampleType = WGPUTextureSampleType_Depth;
                    e.texture.viewDimension = WGPUTextureViewDimension_2D;
                    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
                    ld.entryCount = 1;
                    ld.entries = &e;
                    d.groupLayout = wgpuDeviceCreateBindGroupLayout(ctx->device, &ld);
                    WGPUPipelineLayoutDescriptor pl = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
                    pl.bindGroupLayoutCount = 1;
                    pl.bindGroupLayouts = &d.groupLayout;
                    d.layout = wgpuDeviceCreatePipelineLayout(ctx->device, &pl);
                    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
                    target.format = WGPUTextureFormat_R32Float;
                    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
                    fs.module = module;
                    fs.entryPoint = WGPUStringView{ "fs", WGPU_STRLEN };
                    fs.targetCount = 1;
                    fs.targets = &target;
                    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
                    pd.layout = d.layout;
                    pd.vertex.module = module;
                    pd.vertex.entryPoint = WGPUStringView{ "vs", WGPU_STRLEN };
                    pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
                    pd.multisample.count = 1;
                    pd.fragment = &fs;
                    d.pipeline = wgpuDeviceCreateRenderPipeline(ctx->device, &pd);
                    wgpuShaderModuleRelease(module);
                }
                WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                vd.dimension = WGPUTextureViewDimension_2D;
                vd.aspect = WGPUTextureAspect_DepthOnly;
                vd.baseMipLevel = mip;
                vd.mipLevelCount = 1;
                vd.baseArrayLayer = layer;
                vd.arrayLayerCount = 1;
                WGPUTextureView view = wgpuTextureCreateView(src, &vd);
                WGPUBindGroupEntry be = WGPU_BIND_GROUP_ENTRY_INIT;
                be.binding = 0;
                be.textureView = view;
                WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                gd.layout = d.groupLayout;
                gd.entryCount = 1;
                gd.entries = &be;
                WGPUBindGroup group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                ca.view = dst;
                ca.loadOp = WGPULoadOp_Clear;
                ca.storeOp = WGPUStoreOp_Store;
                WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                rd.colorAttachmentCount = 1;
                rd.colorAttachments = &ca;
                WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(cmd, &rd);
                wgpuRenderPassEncoderSetPipeline(pass, d.pipeline);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
                wgpuRenderPassEncoderDraw(pass, 3, 1, 0, x | (y << 16));
                wgpuRenderPassEncoderEnd(pass);
                wgpuRenderPassEncoderRelease(pass);
                wgpuBindGroupRelease(group);   // 인코더가 참조를 쥠
                wgpuTextureViewRelease(view);
            }

            /// 받는 쪽으로의 텍셀 복사 하나. 받는 쪽의 출처·포맷·크기가 맞는지는 부르는 쪽이 봤습니다.
            static void copyToTarget(WGPUCommandEncoder cmd, WGPUTexture src, bool depth, uint32_t x, uint32_t y, CopyTargetObject* c,
                uint32_t mip = 0, uint32_t z = 0) {
                auto t = static_cast<TextureObject*>(c->texture.get());
                if(c->convert) {
                    convertDepth(cmd, src, x, y, t ? t->view : c->convertedView);
                    if(!t) copyImageToBuffer(cmd, c->converted, WGPUTextureAspect_All, 0, 0, c->width, c->height, c->buffer, c->rowPitch);
                    return;
                }
                const WGPUTextureAspect aspect = depth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
                if(!t) {
                    copyImageToBuffer(cmd, src, aspect, x, y, c->width, c->height, c->buffer, c->rowPitch, mip, z);
                    return;
                }
                WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture = src;
                from.mipLevel = mip;
                from.origin = WGPUOrigin3D{ x, y, z };
                from.aspect = aspect;
                WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                to.texture = t->texture;
                to.aspect = aspect;
                const WGPUExtent3D extent{ c->width, c->height, 1 };
                wgpuCommandEncoderCopyTextureToTexture(cmd, &from, &to, &extent);
            }

            /// 패스 색 타깃 i → 받는 쪽.
            static bool copyColor(WGPUCommandEncoder cmd, RenderPassObject* rp, uint32_t i, CopyTargetObject* c, uint32_t x, uint32_t y) {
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
                copyToTarget(cmd, static_cast<TextureObject*>(rp->colors[i].get())->texture, false, x, y, c);
                return true;
            }

            /// 패스 깊이 타깃 → 받는 쪽.
            static bool copyDepth(WGPUCommandEncoder cmd, RenderPassObject* rp, CopyTargetObject* c, uint32_t x, uint32_t y) {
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
                copyToTarget(cmd, static_cast<TextureObject*>(rp->depth.get())->texture, true, x, y, c);
                return true;
            }
        };

        /// mapAsync 의 끝. userdata1 은 표, userdata2 는 요청 세대(free 뒤의 응답은 버림).
        void onReadbackMapped(WGPUMapAsyncStatus status, WGPUStringView, void* ticket, void* serial) {
            if(!isCurrent(serial)) return;
            for(WebGPUContext::PendingReadback& p : ctx->readbacks) {
                if(uintptr_t(p.ticket) != reinterpret_cast<uintptr_t>(ticket)) continue;
                if(status == WGPUMapAsyncStatus_Success) p.mapped = true;
                else p.lost = true;
            }
        }

        // ---- 읽기 요청 하나(Graphics::readback 세 갈래가 함께 씀) ----
        struct ReadbackRequest {
            WebGPUContext::ReadbackStaging staging;
            WGPUCommandEncoder cmd{};

            /// need 바이트가 드는 MapRead 버퍼를 고르고(없으면 만듦) 인코더를 엽니다. 실패하면 false.
            bool open(uint64_t need) {
                need = alignUp(yr::max<uint64_t>(need, 4), 4);
                Array<WebGPUContext::ReadbackStaging>& pool = ctx->freeStaging;
                size_t best = pool.size();
                for(size_t i = 0; i < pool.size(); ++i) {
                    if(pool[i].capacity >= need && (best == pool.size() || pool[i].capacity < pool[best].capacity)) best = i;
                }
                if(best < pool.size()) {
                    staging = pool[best];
                    pool.erase(pool.begin() + static_cast<ptrdiff_t>(best));
                }
                else {
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
                    bd.size = need;
                    staging.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    staging.capacity = need;
                    if(!staging.buffer) return false;
                }
                cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
                return true;
            }

            /// 인코딩을 끝내 큐에 바로 내고(머리 주석) mapAsync 를 건 뒤 기다리는 읽기로 쌓아 표를 돌려줍니다.
            ReadbackTicket submit(ReadbackCallback callback, void* user, const ReadbackResult& meta, uint32_t rowPitch, uint64_t bytes) {
                WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
                wgpuQueueSubmit(ctx->queue, 1, &buffer);
                wgpuCommandBufferRelease(buffer);
                wgpuCommandEncoderRelease(cmd);
                WebGPUContext::PendingReadback p;
                p.ticket = detail::issueReadbackTicket();
                p.callback = callback;
                p.user = user;
                p.staging = staging.buffer;
                p.stagingSize = staging.capacity;
                p.rowPitch = rowPitch;
                p.meta = meta;
                p.mapSize = alignUp(yr::max<uint64_t>(bytes, 4), 4);
                ctx->readbacks.pushBack(p);
                WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
                cb.mode = WGPUCallbackMode_AllowSpontaneous;
                cb.callback = onReadbackMapped;
                cb.userdata1 = reinterpret_cast<void*>(uintptr_t(p.ticket));
                cb.userdata2 = reinterpret_cast<void*>(requestSerial);
                wgpuBufferMapAsync(staging.buffer, WGPUMapMode_Read, 0, size_t(p.mapSize), cb);
                detail::setGfxResult(GfxResult::OK);
                return { p.ticket };
            }
        };
    }

#if YR_GPU_CAPTURE
    // ---- 프레임 캡처의 내용(spec-65 FC3) ----
    // 노드를 낸 바로 뒤에 읽기 요청과 같은 길로 옮깁니다. 사슬은 서브패스 사이를 끊지 않게 끝에서 한 번에 합니다.

    namespace {
        /// 자리를 잡고 need 바이트를 받을 버퍼와 인코더를 엽니다. 담을 것이 없으면(까닭만·상한) 0.
        uint32_t captureOpen(GpuCaptureToken at, const GpuCaptureContent& c, ReadbackRequest& q, uint64_t need) {
            const uint32_t id = detail::gpuCaptureContentAdd(at, c);
            if(!id || q.open(need)) return id;
            ReadbackResult r;
            r.result = GfxResult::BACKEND_ERROR;
            detail::gpuCaptureArrived(r, reinterpret_cast<void*>(uintptr_t(id)));
            return 0;
        }

        /// 텍스처의 밉·층(3D 는 z 조각) 하나. 깊이는 R32F 로 변환해 그린 것을 옮깁니다(depth24plus 는 버퍼로 옮길 수 없음).
        void captureImage(GpuCaptureToken at, GpuCaptureContent c, const TextureObject* t, uint32_t mip, uint32_t layer) {
            const bool depth = isDepthFormat(t->engineFormat);
            const TextureFormat format = depth ? TextureFormat::D32_FLOAT : t->engineFormat;
            c.mip = mip;
            c.layer = layer;
            c.width = yr::max(t->width >> mip, 1u);
            c.height = yr::max(t->height >> mip, 1u);
            c.format = detail::gpuCaptureFormatName(format);
            if(!c.missing) {
                const WGPUTextureUsage needed = depth ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_CopySrc;
                if(isCompressedFormat(t->engineFormat)) c.missing = "a compressed format";
                else if(t->stencilOnly) c.missing = "a stencil view";
                else if(t->keptSamples) c.missing = "a multisampled image";
                else if(!(wgpuTextureGetUsage(t->texture) & needed)) c.missing = "created before GpuCapture::prepare, or its contents are discarded";
            }
            const uint32_t rowBytes = c.missing ? 0 : c.width * formatBytes(format);
            c.size = uint64_t(rowBytes) * c.height;
            const uint32_t rowPitch = uint32_t(alignUp(uint64_t(rowBytes), 256));
            const uint64_t need = uint64_t(rowPitch) * c.height;
            ReadbackRequest q;
            const uint32_t id = captureOpen(at, c, q, need);
            if(!id) return;
            WGPUTexture converted{};
            if(depth) {
                WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
                td.dimension = WGPUTextureDimension_2D;
                td.size = WGPUExtent3D{ c.width, c.height, 1 };
                td.format = WGPUTextureFormat_R32Float;
                converted = wgpuDeviceCreateTexture(ctx->device, &td);
                WGPUTextureView view = wgpuTextureCreateView(converted, nullptr);
                TransferRecording::convertDepth(q.cmd, t->texture, 0, 0, view, mip, layer);
                wgpuTextureViewRelease(view);
                TransferRecording::copyImageToBuffer(q.cmd, converted, WGPUTextureAspect_All, 0, 0, c.width, c.height, q.staging.buffer, rowPitch);
            }
            else TransferRecording::copyImageToBuffer(q.cmd, t->texture, WGPUTextureAspect_All, 0, 0, c.width, c.height, q.staging.buffer, rowPitch, mip, layer);
            ReadbackResult meta;
            meta.width = c.width;
            meta.height = c.height;
            meta.rowBytes = rowBytes;
            meta.size = size_t(c.size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, rowPitch, need);
            if(converted) {   // 이미 낸 일이 끝날 때까지 구현이 살려 둠
                wgpuTextureDestroy(converted);
                wgpuTextureRelease(converted);
            }
        }

        /// 버퍼(지금 사본)의 from 부터 c.size 바이트. 복사는 4 의 배수라 올려 옮깁니다(버퍼 크기도 4 의 배수).
        void captureBuffer(GpuCaptureToken at, GpuCaptureContent c, const BufferObject* b, uint64_t from) {
            if(!c.size) return;
            if(!c.missing && !(b->usage & WGPUBufferUsage_CopySrc)) c.missing = "created before GpuCapture::prepare";
            const uint64_t bytes = alignUp(c.size, 4);
            ReadbackRequest q;
            const uint32_t id = captureOpen(at, c, q, bytes);
            if(!id) return;
            wgpuCommandEncoderCopyBufferToBuffer(q.cmd, b->copies[b->fixed ? 0 : b->current].buffer, from, q.staging.buffer, 0, bytes);
            ReadbackResult meta;
            meta.size = size_t(c.size);
            q.submit(detail::gpuCaptureArrived, reinterpret_cast<void*>(uintptr_t(id)), meta, 0, bytes);
        }

        /// 노드가 쓴 고른 자원과 간접 인자(gpuCaptureTouched)를 뜨고 비웁니다. captureResource 의 gpuCaptureReadNow 이기도 합니다.
        void captureTouched() {
            Array<detail::GpuCaptureTouch> list;
            list.swap(detail::gpuCaptureTouched());
            if(!ctx || !ctx->device || ctx->lost) return;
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
                if((isDepth ? o.depth.format : o.color[i].format) == TextureFormat::NONE && (isDepth || !rp->screen)) continue;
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
        if(!ctx || !ctx->device || ctx->lost) {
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
        c->format = c->sourceFormat = format;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        if(!c->allocate(&made)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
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
        if(!ctx || !ctx->device || ctx->lost) {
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
        // depth24plus 이거나 부분 사각형이면 변환 그리기(머리 주석)
        const bool convert = format != TextureFormat::D32_FLOAT || width != rp->options.width || height != rp->options.height;
        const TextureFormat stored = convert ? TextureFormat::R32_FLOAT : format;
        const bool sampleable = supportsFormat(stored, FormatUsage::SAMPLED);   // R32F 는 float32-filterable 이 있어야 함
        if(kind == CopyTargetKind::TEXTURE && !sampleable) {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_SAMPLED);
            return {};
        }
        auto c = makeUnique<CopyTargetObject>();
        c->source = CopyTargetObject::Source::DEPTH;
        c->kind = kind == CopyTargetKind::AUTO ? (convert && sampleable ? CopyTargetKind::TEXTURE : CopyTargetKind::BUFFER) : kind;
        c->convert = convert;
        c->format = stored;   // 바뀐 포맷을 알림(사용자 2026-11-07)
        c->sourceFormat = format;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        if(!c->allocate(&made)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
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
        if(!ctx || !ctx->device || ctx->lost) {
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
        c->format = c->sourceFormat = t->engineFormat;
        c->width = width;
        c->height = height;
        TextureObject* made = nullptr;
        if(!c->allocate(&made)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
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
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return {};
        }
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
        if(!c->allocate(&made)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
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
        static_cast<WebGPUObject*>(get())->dispose();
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
        if(!ctx || !ctx->device || ctx->lost) {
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

        // 텍셀 원본은 행 간격 256 배치로: BUFFER 는 이미 그 배치, TEXTURE 는 같은 배치로 옮김
        const uint32_t rowPitch = buffer ? 0 : uint32_t(alignUp(uint64_t(c->width) * formatBytes(c->format), 256));
        const uint64_t need = buffer ? c->size : uint64_t(rowPitch) * c->height;
        ReadbackRequest q;
        if(!q.open(need)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return detail::failReadback(callback, user, GfxResult::BACKEND_ERROR);
        }
        if(c->kind == CopyTargetKind::BUFFER) {
            wgpuCommandEncoderCopyBufferToBuffer(q.cmd, c->buffer, 0, q.staging.buffer, 0, need);
        }
        else {
            const bool depthTexture = depth && !c->convert;
            TransferRecording::copyImageToBuffer(q.cmd, static_cast<TextureObject*>(c->texture.get())->texture,
                depthTexture ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All, 0, 0, c->width, c->height, q.staging.buffer, rowPitch);
        }
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, rowPitch, need);
    }

    ReadbackTicket Graphics::readback(const Texture& texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
        ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", texture).uintArg("x", x).uintArg("y", y).uintArg("width", width).uintArg("height", height);)
        if(!callback) return {};
        if(!ctx || !ctx->device || ctx->lost) {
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

        const uint32_t rowPitch = uint32_t(alignUp(meta.rowBytes, 256));
        const uint64_t need = uint64_t(rowPitch) * height;
        ReadbackRequest q;
        if(!q.open(need)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return detail::failReadback(callback, user, GfxResult::BACKEND_ERROR);
        }
        TransferRecording::copyImageToBuffer(q.cmd, t->texture, WGPUTextureAspect_All, x, y, width, height, q.staging.buffer, rowPitch);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, rowPitch, need);
    }

    ReadbackTicket Graphics::readback(const StorageBuffer& buffer, uint64_t offset, uint64_t size, ReadbackCallback callback, void* user) {
        YR_GFX_TICK_ONLY(ReadbackTicket{});
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::READBACK); cap.resourceArg("source", buffer).uintArg("offset", offset).uintArg("size", size);)
        if(!callback) return {};
        if(!ctx || !ctx->device || ctx->lost) {
            detail::setGfxResult(GfxResult::DEVICE_LOST);
            return detail::failReadback(callback, user, GfxResult::DEVICE_LOST);
        }
        auto b = static_cast<BufferObject*>(buffer.get());
        if(!b || !b->isCurrent() || offset % 4 || size % 4 || offset >= b->size || size > b->size - offset) {
            detail::setGfxResult(GfxResult::INVALID_ARGUMENT);
            return detail::failReadback(callback, user, GfxResult::INVALID_ARGUMENT);
        }
        if(size == 0) size = b->size - offset;
        ReadbackResult meta;
        meta.size = static_cast<size_t>(size);

        ReadbackRequest q;
        if(!q.open(size)) {
            detail::setGfxResult(GfxResult::BACKEND_ERROR);
            return detail::failReadback(callback, user, GfxResult::BACKEND_ERROR);
        }
        const BufferCopy& src = b->copies[b->fixed ? 0 : b->current];   // 갱신 가능 버퍼는 지금 사본
        wgpuCommandEncoderCopyBufferToBuffer(q.cmd, src.buffer, offset, q.staging.buffer, 0, size);
        YR_CAPTURE(cap.sent();)
        return q.submit(callback, user, meta, 0, size);
    }

    void detail::pollReadbacks() {
        if(!ctx) return;
        // 맵이 끝난 것(또는 잃은 것)을 요청 순서대로 떼어 낸 뒤 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다(다음 펌프에서).
        Array<WebGPUContext::PendingReadback> done;
        Array<WebGPUContext::PendingReadback>& v = ctx->readbacks;
        for(size_t i = 0; i < v.size();) {
            if(v[i].mapped || v[i].lost) {
                done.pushBack(v[i]);
                v.erase(v.begin() + static_cast<ptrdiff_t>(i));
            }
            else ++i;
        }
        Array<uint8_t> packed;
        for(WebGPUContext::PendingReadback& p : done) {
            ReadbackResult res = p.meta;
            const uint8_t* src = p.mapped && p.staging ? static_cast<const uint8_t*>(wgpuBufferGetConstMappedRange(p.staging, 0, size_t(p.mapSize))) : nullptr;
            if(!src) {
                res = ReadbackResult{};
                res.result = GfxResult::DEVICE_LOST;
            }
            else {
                if(p.rowPitch && p.rowPitch != res.rowBytes) {   // 행 패딩을 풂
                    packed.resize(res.size);
                    for(uint32_t y = 0; y < res.height; ++y) std::memcpy(packed.data() + size_t(y) * res.rowBytes, src + size_t(y) * p.rowPitch, res.rowBytes);
                    src = packed.data();
                }
                res.data = src;
            }
            retireReadbackTicket(p.ticket);
            p.callback(res, p.user);
            if(!p.staging) continue;
            if(p.mapped) wgpuBufferUnmap(p.staging);
            if(ctx && ctx->device && p.mapped && ctx->freeStaging.size() < 4) ctx->freeStaging.pushBack({ p.staging, p.stagingSize });   // 링: 넷까지
            else {
                wgpuBufferDestroy(p.staging);
                wgpuBufferRelease(p.staging);
            }
        }
    }

    // ---- 패스 노드 ----

    void PassGraph::execute() {
        if(!ctx || !ctx->device || ctx->lost) return;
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

        // 디바이스를 되살린 뒤(spec-62) 아직 그리지 않은 타깃을 이어 그리면(LOAD) 내용이 없으므로 지움 값으로 시작. 사슬의 첨부는 되살릴 때 지웠음
        uint32_t restart = 0;   // 비트 = 타깃 칸
        for(uint32_t t = 0; !rp->chain && t <= RenderPassObject::DEPTH_TARGET; ++t) {
            const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
            const Texture& face = isDepth ? (rp->msaaDepth ? rp->msaaDepth : rp->depth) : (rp->msaaColors[t] ? rp->msaaColors[t] : rp->colors[t]);
            auto ti = static_cast<TextureObject*>(face.get());
            if(!ti || ti->noContent.empty()) continue;
            const RenderPassCreationOptions& o = rp->options;
            const size_t at = !(isDepth ? o.depth.texture : o.color[t].texture) ? 0
                : size_t(isDepth ? o.depth.layer : o.color[t].layer) * ti->mipLevels + (isDepth ? o.depth.mip : o.color[t].mip);
            if(ti->noContent[at] && (isDepth ? o.depth.load : o.color[t].load) == LoadOp::LOAD) restart |= 1u << t;
            ti->noContent[at] = 0;
        }

        WGPUCommandEncoder cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
        ctx->recording = true;
#if YR_GPU_CAPTURE
        // 사슬 서브패스로 돌면 SubpassGraph 가 연 자리(닫기가 빈 채로 돌리는 서브패스는 없음)
        void* const captureNode = rp->chainRun ? ctx->captureSubpassNode : detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PASS, debugName(), false);
        detail::gpuCaptureTargets(captureNode, pass, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
#if YR_GPU_PROFILE
        // GPU 측정(spec-29 GT ②c): 노드 = 이 렌더 패스(셰이더 resolve·복사는 빠짐). 사슬 서브패스로 돌면 SubpassGraph 의 노드(그 이름 —
        // 닫기가 빈 채로 돌리는 서브패스는 재지 않음)
        const char* profileName = rp->chainRun ? ctx->profileSubpassName : debugName();
        GpuProfilePassMark profileMark(cmd, !rp->chainRun || profileName, rp->chainRun ? GpuProfileKind::SUBPASS : GpuProfileKind::PASS, profileName);
        rp->profile.start(profileMark.id());
        rp->open(cmd, profileMark.writes(), restart);
        if(recorder) recorder->record(pass);
        rp->close();
        profileMark.done();
#else
        rp->open(cmd, nullptr, restart);
        if(recorder) recorder->record(pass);
        rp->close();
#endif
        // 셰이더 resolve(spec-04q G9b — 색 SAMPLE_ZERO·깊이 결과): 결과마다 그것 하나를 첨부로 한 렌더 패스에 본체를 읽는 전체 화면 삼각형
        for(uint32_t t = 0; t <= RenderPassObject::DEPTH_TARGET; ++t) {
            if(!rp->resolveGroups[t]) continue;
            const bool isDepth = t == RenderPassObject::DEPTH_TARGET;
            WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            ca.view = isDepth ? nullptr : rp->colorViews[t];
            ca.loadOp = WGPULoadOp_Clear;   // 다 덮음(타일 GPU 에서 가장 쌈)
            ca.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            da.view = rp->resultDepthView;
            da.depthLoadOp = WGPULoadOp_Clear;
            da.depthStoreOp = WGPUStoreOp_Store;
            da.depthClearValue = 0.0f;
            if(hasStencil(rp->options.depth.format)) {   // 결과의 스텐실은 정해지지 않음(resolve 하지 않음)
                da.stencilLoadOp = WGPULoadOp_Clear;
                da.stencilStoreOp = WGPUStoreOp_Discard;
            }
            WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            rd.colorAttachmentCount = isDepth ? 0 : 1;
            rd.colorAttachments = isDepth ? nullptr : &ca;
            rd.depthStencilAttachment = isDepth ? &da : nullptr;
            WGPURenderPassEncoder e = wgpuCommandEncoderBeginRenderPass(cmd, &rd);
            wgpuRenderPassEncoderSetPipeline(e, rp->resolvePipelines[t]);
            wgpuRenderPassEncoderSetBindGroup(e, 0, rp->resolveGroups[t], 0, nullptr);
            wgpuRenderPassEncoderDraw(e, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(e);
            wgpuRenderPassEncoderRelease(e);
        }
        // 일회성 복사(copyColorAfter·copyDepthAfter): 복사 노드와 같은 기록을 이 인코더에 이어서. 이 실행이 소비합니다
        if(!copyRequests.empty()) {
            Array<detail::PassCopyRequest> copies;
            copies.swap(copyRequests);
            for(const detail::PassCopyRequest& q : copies) {
                CopyTargetObject* t = liveCopyTarget(q.target.get());
                const bool isDepth = q.colorIndex == detail::PassCopyRequest::DEPTH;
                YR_CAPTURE(detail::GpuCaptureCommand cap(captureNode, isDepth ? GpuCaptureOp::COPY_DEPTH : GpuCaptureOp::COPY_COLOR);
                           cap.resourceArg("pass", pass); if(!isDepth) cap.uintArg("color", q.colorIndex);
                           cap.resourceArg("target", q.target).uintArg("x", q.x).uintArg("y", q.y);)
                [[maybe_unused]] const bool copied = isDepth ? TransferRecording::copyDepth(cmd, rp, t, q.x, q.y)
                                                             : TransferRecording::copyColor(cmd, rp, q.colorIndex, t, q.x, q.y);
                YR_CAPTURE(if(copied) cap.sent();)
            }
        }
        WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
        ctx->submit(buffer);
        ctx->recording = false;
        wgpuCommandBufferRelease(buffer);
        wgpuCommandEncoderRelease(cmd);
        YR_CAPTURE(if(!rp->chainRun && detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   if(!rp->chainRun) detail::gpuCaptureNodeClose(captureNode);)
    }

    // =====================================================================
    // 컴퓨트 패스·노드 (spec-04j G5e)
    // =====================================================================
    //
    // 패스 노드와 같은 기록형입니다. 노드가 명령 인코더를 열고 컴퓨트 패스 인코더를 시작해 기록 콜백을 부르고, 끝내고 제출합니다.
    // 배리어가 없습니다: 디스패치마다 사용 범위가 따로라 구현이 디스패치 사이·노드 사이 위험을 맞춥니다(memoryBarrier 는 할 일이 없음).
    // 세트·push 묶기는 RenderPass::draw 와 같은 규칙입니다(파이프라인 레이아웃의 모든 그룹을 묶음, 선언하지 않은 자리는 빈 그룹).

    namespace {
        /// 컴퓨트 노드의 기록 상태(노드가 record 를 부르는 동안만, execute 의 지역 변수). ComputePass 의 state 가 이것을 가리킵니다.
        struct ComputeData {
            WGPUComputePassEncoder encoder{};   // 기록 중일 때만
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 노드의 목록 자리. 안 잡으면 nullptr
#endif
            const ComputePipelineObject* pipeline = nullptr;
            RenderPassObject::WantedSet wanted[SHADER_SET_COUNT];   // 패스와 같은 규칙(정해 두고 디스패치 직전에 묶음)
            RenderPassObject::BoundSet bound[SHADER_SET_COUNT];
        };
    }

    void ComputePass::bindPipeline(const ComputePipeline& pipeline) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_PIPELINE); cap.resourceArg("pipeline", pipeline);)
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::bindPipeline outside recording"); return; }
        auto po = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!po || !po->isCurrent()) {   // 직전에 묶은 것으로 돌리지 않게 자리를 비움(spec-62)
            detail::logStaleHandle(po, "ComputePipeline");
            YR_DEBUG_ALERT("empty or stale ComputePipeline handle");
            d->pipeline = nullptr;
            return;
        }
        if(d->pipeline == po) {
            YR_CAPTURE(cap.sent();)   // 묶인 상태는 같으므로 캡처에는 한 것으로
            return;   // 같은 파이프라인은 생략
        }
        wgpuComputePassEncoderSetPipeline(d->encoder, po->pipeline);
        d->pipeline = po;
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices, uint32_t dynamicIndexCount) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::BIND_SET); cap.uintArg("slot", slot).resourceArg("set", set).uintsArg("dynamicIndices", dynamicIndices, dynamicIndexCount);)
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::bindSet outside recording"); return; }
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
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::push outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::push without a pipeline"); return; }
        const uint32_t pushSize = d->pipeline->layout->pushSize;
        if(!data || size == 0 || offset % 4 || size % 4 || offset > pushSize || size > pushSize - offset) {
            YR_DEBUG_ALERT("ComputePass::push range", offset, "+", size, "does not fit the pipeline's push size", pushSize, "(or not 4-byte aligned)");
            return;
        }
        std::memcpy(ctx->pushShadow + offset, data, size);
        ctx->pushDirty = true;   // 디스패치 직전에 링의 새 칸으로 옮김
        YR_CAPTURE(cap.sent();)
    }

    void ComputePass::dispatch(uint32_t x, uint32_t y, uint32_t z) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH); cap.uintArg("x", x).uintArg("y", y).uintArg("z", z);)
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::dispatch outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatch without a pipeline — is this a mistake?"); return; }
        const uint32_t* maxGroups = ctx->gfxLimits.maxDispatchGroups;
        if(x == 0 || y == 0 || z == 0 || x > maxGroups[0] || y > maxGroups[1] || z > maxGroups[2]) {
            YR_DEBUG_ALERT("ComputePass::dispatch group count", x, y, z, "is 0 or exceeds the device limit", maxGroups[0], maxGroups[1], maxGroups[2]);
            return;
        }

        // ---- 세트: 파이프라인 레이아웃의 그룹마다(RenderPass::draw 와 같음) ----
        const LayoutCache::PipelineLayoutEntry* l = d->pipeline->layout;
        const uint64_t use = ctx->submitSerial + 1;   // 이 디스패치가 실릴 제출의 번호
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->pushSize && s == SHADER_WGSL_PUSH_GROUP) continue;
            RenderPassObject::BoundSet& b = d->bound[s];
            if(l->sets[s] == ctx->emptySet) {
                if(b.group != ctx->emptyGroup || b.offsetCount) {
                    wgpuComputePassEncoderSetBindGroup(d->encoder, s, ctx->emptyGroup, 0, nullptr);
                    b = RenderPassObject::BoundSet{ ctx->emptyGroup, 0, {} };
                }
                continue;
            }
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout (counts, kinds or storage access)"); return; }
            const WGPUBindGroup group = w.set->current();
            uint32_t offsets[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.indexCount; ++i) {
                const UniformBuffer* u = i < nu ? &w.set->dynamicUniformBuffers[i] : nullptr;
                auto buffer = static_cast<const BufferObject*>(u ? u->get() : w.set->dynamicStorageBuffers[i - nu].get());
                offsets[i] = w.indices[i] * buffer->elementStride;
            }
            if(b.group != group || b.offsetCount != w.indexCount || std::memcmp(b.offsets, offsets, sizeof(uint32_t) * w.indexCount) != 0) {
                wgpuComputePassEncoderSetBindGroup(d->encoder, s, group, w.indexCount, offsets);
                b.group = group;
                b.offsetCount = w.indexCount;
                std::memcpy(b.offsets, offsets, sizeof(uint32_t) * w.indexCount);
            }
            for(const BufferObject* u : w.set->updatable) const_cast<BufferObject*>(u)->copies[u->current].graphicsUse = use;
        }

        // ---- push: 그룹 3(RenderPass::draw 와 같은 링) ----
        if(l->pushSize) {
            if(ctx->pushDirty) {
                if(ctx->pushTail + PUSH_SLOT > PUSH_RING_SIZE) {   // 이번 제출에서 링이 참: 다음 버퍼로
                    ++ctx->pushBuffer;
                    ctx->pushTail = 0;
                }
                if(ctx->pushBuffer >= ctx->pushBuffers.size()) {   // 처음 쓰는 링 버퍼: 만들고 그 바인드 그룹도
                    WebGPUContext::PushBuffer pb;
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                    bd.size = PUSH_RING_SIZE;
                    pb.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!pb.buffer) { LOGWITH("Failed to create a push constant buffer"); return; }
                    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = 0;
                    e.buffer = pb.buffer;
                    e.size = SHADER_PUSH_CONSTANT_MAX;
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = ctx->pushLayout;
                    gd.entryCount = 1;
                    gd.entries = &e;
                    pb.group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                    pb.staging.assign(PUSH_RING_SIZE, 0);
                    ctx->pushBuffers.pushBack(std::move(pb));
                }
                std::memcpy(ctx->pushBuffers[ctx->pushBuffer].staging.data() + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += PUSH_SLOT;
                ctx->pushDirty = false;
            }
            RenderPassObject::BoundSet& b = d->bound[SHADER_WGSL_PUSH_GROUP];
            const WGPUBindGroup group = ctx->pushBuffers[ctx->pushBuffer].group;
            if(b.group != group || b.offsetCount != 1 || b.offsets[0] != ctx->pushOffset) {
                wgpuComputePassEncoderSetBindGroup(d->encoder, SHADER_WGSL_PUSH_GROUP, group, 1, &ctx->pushOffset);
                b = RenderPassObject::BoundSet{ group, 1, { ctx->pushOffset } };
            }
        }
        wgpuComputePassEncoderDispatchWorkgroups(d->encoder, x, y, z);
        YR_CAPTURE(cap.sent();)
    }

    // 간접 디스패치(spec-34 IBa): dispatch 와 같은 기록 + dispatchWorkgroupsIndirect.
    void ComputePass::dispatchIndirect(const StorageBuffer& args, uint32_t offset) {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::DISPATCH_INDIRECT); cap.resourceArg("args", args).uintArg("offset", offset);)
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect outside recording"); return; }
        if(!d->pipeline) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect without a pipeline — is this a mistake?"); return; }
        BufferObject* a = liveBuffer(args.get());
        if(!a) return;
        if(!a->indirect) { YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args is not an indirect storage buffer"); return; }
        if(offset % 4 || offset > a->size || a->size - offset < sizeof(DispatchIndirectArgs)) {
            YR_DEBUG_ALERT("ComputePass::dispatchIndirect: args offset", offset, "does not fit the buffer of", a->size, "bytes (or not 4-byte aligned)");
            return;
        }

        // ---- 세트: 파이프라인 레이아웃의 그룹마다(RenderPass::draw 와 같음) ----
        const LayoutCache::PipelineLayoutEntry* l = d->pipeline->layout;
        const uint64_t use = ctx->submitSerial + 1;   // 이 디스패치가 실릴 제출의 번호
        for(uint32_t s = 0; s < l->setCount; ++s) {
            if(l->pushSize && s == SHADER_WGSL_PUSH_GROUP) continue;
            RenderPassObject::BoundSet& b = d->bound[s];
            if(l->sets[s] == ctx->emptySet) {
                if(b.group != ctx->emptyGroup || b.offsetCount) {
                    wgpuComputePassEncoderSetBindGroup(d->encoder, s, ctx->emptyGroup, 0, nullptr);
                    b = RenderPassObject::BoundSet{ ctx->emptyGroup, 0, {} };
                }
                continue;
            }
            RenderPassObject::WantedSet& w = d->wanted[s];
            if(!w.set) { YR_DEBUG_ALERT("the pipeline uses set", s, "but no set is bound there"); return; }
            if(w.set->layout != l->sets[s]) { YR_DEBUG_ALERT("set", s, "does not match the pipeline's set layout (counts, kinds or storage access)"); return; }
            const WGPUBindGroup group = w.set->current();
            uint32_t offsets[RenderPassObject::MAX_DYNAMIC_INDICES]{};
            const uint32_t nu = static_cast<uint32_t>(w.set->dynamicUniformBuffers.size());
            for(uint32_t i = 0; i < w.indexCount; ++i) {
                const UniformBuffer* u = i < nu ? &w.set->dynamicUniformBuffers[i] : nullptr;
                auto buffer = static_cast<const BufferObject*>(u ? u->get() : w.set->dynamicStorageBuffers[i - nu].get());
                offsets[i] = w.indices[i] * buffer->elementStride;
            }
            if(b.group != group || b.offsetCount != w.indexCount || std::memcmp(b.offsets, offsets, sizeof(uint32_t) * w.indexCount) != 0) {
                wgpuComputePassEncoderSetBindGroup(d->encoder, s, group, w.indexCount, offsets);
                b.group = group;
                b.offsetCount = w.indexCount;
                std::memcpy(b.offsets, offsets, sizeof(uint32_t) * w.indexCount);
            }
            for(const BufferObject* u : w.set->updatable) const_cast<BufferObject*>(u)->copies[u->current].graphicsUse = use;
        }

        // ---- push: 그룹 3(RenderPass::draw 와 같은 링) ----
        if(l->pushSize) {
            if(ctx->pushDirty) {
                if(ctx->pushTail + PUSH_SLOT > PUSH_RING_SIZE) {   // 이번 제출에서 링이 참: 다음 버퍼로
                    ++ctx->pushBuffer;
                    ctx->pushTail = 0;
                }
                if(ctx->pushBuffer >= ctx->pushBuffers.size()) {   // 처음 쓰는 링 버퍼: 만들고 그 바인드 그룹도
                    WebGPUContext::PushBuffer pb;
                    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
                    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
                    bd.size = PUSH_RING_SIZE;
                    pb.buffer = wgpuDeviceCreateBuffer(ctx->device, &bd);
                    if(!pb.buffer) { LOGWITH("Failed to create a push constant buffer"); return; }
                    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
                    e.binding = 0;
                    e.buffer = pb.buffer;
                    e.size = SHADER_PUSH_CONSTANT_MAX;
                    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    gd.layout = ctx->pushLayout;
                    gd.entryCount = 1;
                    gd.entries = &e;
                    pb.group = wgpuDeviceCreateBindGroup(ctx->device, &gd);
                    pb.staging.assign(PUSH_RING_SIZE, 0);
                    ctx->pushBuffers.pushBack(std::move(pb));
                }
                std::memcpy(ctx->pushBuffers[ctx->pushBuffer].staging.data() + ctx->pushTail, ctx->pushShadow, sizeof(ctx->pushShadow));
                ctx->pushOffset = ctx->pushTail;
                ctx->pushTail += PUSH_SLOT;
                ctx->pushDirty = false;
            }
            RenderPassObject::BoundSet& b = d->bound[SHADER_WGSL_PUSH_GROUP];
            const WGPUBindGroup group = ctx->pushBuffers[ctx->pushBuffer].group;
            if(b.group != group || b.offsetCount != 1 || b.offsets[0] != ctx->pushOffset) {
                wgpuComputePassEncoderSetBindGroup(d->encoder, SHADER_WGSL_PUSH_GROUP, group, 1, &ctx->pushOffset);
                b = RenderPassObject::BoundSet{ group, 1, { ctx->pushOffset } };
            }
        }
        BufferCopy& ac = a->copies[a->fixed ? 0 : a->current];
        ac.graphicsUse = use;
        wgpuComputePassEncoderDispatchWorkgroupsIndirect(d->encoder, ac.buffer, offset);
        YR_CAPTURE(cap.indirect(args, offset, sizeof(DispatchIndirectArgs)); cap.sent();)
    }

    // 디스패치마다 사용 범위가 따로라 구현이 맞춥니다(위 머리 주석).
    void ComputePass::memoryBarrier() {
        auto d = static_cast<ComputeData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::MEMORY_BARRIER);)
        if(!d->encoder) { YR_DEBUG_ALERT("ComputePass::memoryBarrier outside recording"); return; }
        YR_CAPTURE(cap.sent();)
    }

    void ComputeGraph::execute() {
        if(!ctx || !ctx->device || ctx->lost) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a compute node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
        WGPUCommandEncoder cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
        ctx->recording = true;
        ComputeData d;
        YR_CAPTURE(d.captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::COMPUTE, debugName(), false);)
#if YR_GPU_PROFILE
        GpuProfilePassMark profileMark(cmd, true, GpuProfileKind::COMPUTE, debugName());   // 노드 = 이 컴퓨트 패스(spec-29 GT ②c)
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        cd.timestampWrites = profileMark.writes();
        d.encoder = wgpuCommandEncoderBeginComputePass(cmd, &cd);
#else
        d.encoder = wgpuCommandEncoderBeginComputePass(cmd, nullptr);
#endif
        if(recorder) {
            ComputePass pass(&d);
            recorder->record(pass);
        }
        wgpuComputePassEncoderEnd(d.encoder);
        wgpuComputePassEncoderRelease(d.encoder);
        d.encoder = nullptr;
#if YR_GPU_PROFILE
        profileMark.done();
#endif
        WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
        ctx->submit(buffer);
        ctx->recording = false;
        wgpuCommandBufferRelease(buffer);
        wgpuCommandEncoderRelease(cmd);
        YR_CAPTURE(if(detail::gpuCaptureWants(d.captureNode)) captureTouched();
                   detail::gpuCaptureNodeClose(d.captureNode);)
    }

    // =====================================================================
    // 복사 노드 (spec-04n G8b)
    // =====================================================================
    //
    // 컴퓨트 노드와 같은 기록형입니다. 인코더를 열고 기록 콜백의 복사를 이어 기록한 뒤(복사·읽기 절의 TransferRecording) 제출합니다.
    // 배리어가 없습니다(구현이 사용을 추적).

    namespace {
        /// 복사 노드의 기록 상태(execute 의 지역 변수). TransferPass 의 state 가 이것을 가리킵니다. 기록 중 여부는 cmd 로 봅니다.
        struct TransferData {
            WGPUCommandEncoder cmd{};
#if YR_GPU_CAPTURE
            void* captureNode = nullptr;   // 프레임 캡처(spec-65 FC): 이 노드의 목록 자리. 안 잡으면 nullptr
#endif
        };
    }

    void TransferPass::copyColor(const RenderPass& pass, uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_COLOR); cap.resourceArg("pass", pass).uintArg("color", colorIndex).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->cmd) { YR_DEBUG_ALERT("TransferPass::copyColor outside recording"); return; }
        [[maybe_unused]] const bool copied = TransferRecording::copyColor(d->cmd, static_cast<RenderPassObject*>(pass.get()), colorIndex, liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copyDepth(const RenderPass& pass, const CopyTarget& target, uint32_t x, uint32_t y) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_DEPTH); cap.resourceArg("pass", pass).resourceArg("target", target).uintArg("x", x).uintArg("y", y);)
        if(!d->cmd) { YR_DEBUG_ALERT("TransferPass::copyDepth outside recording"); return; }
        [[maybe_unused]] const bool copied = TransferRecording::copyDepth(d->cmd, static_cast<RenderPassObject*>(pass.get()), liveCopyTarget(target.get()), x, y);
        YR_CAPTURE(if(copied) cap.sent();)
    }

    void TransferPass::copy(const Texture& texture, const CopyTarget& target, uint32_t x, uint32_t y, uint32_t layer, uint32_t mip) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_TEXTURE); cap.resourceArg("texture", texture).resourceArg("target", target).uintArg("x", x).uintArg("y", y).uintArg("layer", layer).uintArg("mip", mip);)
        if(!d->cmd) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale Texture handle"); return; }
        if(!t->storage) { YR_DEBUG_ALERT("TransferPass::copy: the texture is not a storage texture"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::TEXTURE || c->sourceFormat != t->engineFormat || c->mip != mip) {
            YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage texture of this format and mip", mip); return;
        }
        const uint32_t mw = yr::max(1u, t->width >> mip), mh = yr::max(1u, t->height >> mip);
        const uint32_t slices = t->volume ? yr::max(1u, t->depth >> mip) : t->layers;   // 3D 는 z 조각, 그 밖은 층(spec-04r G10b)
        if(mip >= t->mipLevels || layer >= slices) { YR_DEBUG_ALERT("TransferPass::copy: layer", layer, "mip", mip, "out of range"); return; }
        if(x > mw || c->width > mw - x || y > mh || c->height > mh - y) {
            YR_DEBUG_ALERT("TransferPass::copy: rectangle", x, y, c->width, c->height, "exceeds the mip", mw, mh); return;
        }
        TransferRecording::copyToTarget(d->cmd, t->texture, false, x, y, c, mip, layer);   // 층·z 조각 모두 origin.z
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::generateMips(const Texture& texture, uint32_t firstLayer, uint32_t layerCount) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::GENERATE_MIPS); cap.resourceArg("texture", texture).uintArg("firstLayer", firstLayer).uintArg("layerCount", layerCount);)
        if(!d->cmd) { YR_DEBUG_ALERT("TransferPass::generateMips outside recording"); return; }
        auto t = static_cast<TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("TransferPass::generateMips: empty or stale Texture handle"); return; }
        if(!t->generateMips) { YR_DEBUG_ALERT("TransferPass::generateMips: the texture was not created with generateMips"); return; }
        if(firstLayer >= t->layers) { YR_DEBUG_ALERT("TransferPass::generateMips: firstLayer", firstLayer, "out of", t->layers); return; }
        if(t->mipLevels == 1) return;
        const MipChain chain{ t, firstLayer, yr::min(layerCount, t->layers - firstLayer) };
        chain.record(d->cmd);
        for(uint32_t i = firstLayer; !t->noContent.empty() && i < firstLayer + chain.layerCount; ++i) {
            for(uint32_t mip = 1; mip < t->mipLevels; ++mip) t->noContent[size_t(i) * t->mipLevels + mip] = 0;
        }
        YR_CAPTURE(cap.sent();)
    }

    void TransferPass::copy(const StorageBuffer& buffer, const CopyTarget& target, uint64_t offset) {
        auto d = static_cast<TransferData*>(state);
        YR_CAPTURE(detail::GpuCaptureCommand cap(d->captureNode, GpuCaptureOp::COPY_BUFFER); cap.resourceArg("buffer", buffer).resourceArg("target", target).uintArg("offset", offset);)
        if(!d->cmd) { YR_DEBUG_ALERT("TransferPass::copy outside recording"); return; }
        auto b = static_cast<BufferObject*>(buffer.get());
        CopyTargetObject* c = liveCopyTarget(target.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale StorageBuffer handle"); return; }
        if(!c) { YR_DEBUG_ALERT("TransferPass::copy: empty or stale CopyTarget handle"); return; }
        if(c->source != CopyTargetObject::Source::BUFFER) { YR_DEBUG_ALERT("TransferPass::copy: the CopyTarget was not made for a storage buffer"); return; }
        if(offset % 4 || offset > b->size || c->size > b->size - offset) {
            YR_DEBUG_ALERT("TransferPass::copy: range", offset, "+", c->size, "exceeds the buffer of", b->size, "bytes (or not 4-byte aligned)"); return;
        }
        BufferCopy& src = b->copies[b->fixed ? 0 : b->current];   // 갱신 가능 버퍼는 지금 사본. 제출 전에 덮지 않게 이 제출에 씀을 찍음
        src.graphicsUse = ctx->submitSerial + 1;
        wgpuCommandEncoderCopyBufferToBuffer(d->cmd, src.buffer, offset, c->buffer, 0, c->size);
        YR_CAPTURE(cap.sent();)
    }

    void TransferGraph::execute() {
        if(!ctx || !ctx->device || ctx->lost) return;
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a transfer node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }
#if YR_GPU_PROFILE
        // GPU 측정(spec-29 GT ②c): 복사만 있고 패스가 없어 시각을 달 자리가 없음 — 재지 않고 한 번 알림
        static bool profileWarned = false;
        if(!profileWarned && detail::gpuProfileEnabled()) {
            LOGWITH("GPU profile: transfer nodes are not measured on WebGPU (no pass to hold timestamps), GfxReason",
                static_cast<unsigned>(GfxReason::TIMESTAMP_QUERY));
            profileWarned = true;
        }
#endif
        TransferData d;
        YR_CAPTURE(d.captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::TRANSFER, debugName(), false);)
        d.cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
        ctx->recording = true;
#if YR_GPU_PROFILE
        GpuProfileWebGpuPass profileLabel{ d.cmd, nullptr };   // 패스 표시(③c — 시간은 재지 않아도 인코더 묶음은 됨)
        detail::gpuProfileLabelBegin(&profileLabel, debugName(), GpuProfileKind::TRANSFER);
#endif
        if(recorder) {
            TransferPass pass(&d);
            recorder->record(pass);
        }
#if YR_GPU_PROFILE
        detail::gpuProfileLabelEnd(&profileLabel);
#endif
        WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(d.cmd, nullptr);
        ctx->submit(buffer);
        ctx->recording = false;
        wgpuCommandBufferRelease(buffer);
        wgpuCommandEncoderRelease(d.cmd);
        d.cmd = nullptr;
        YR_CAPTURE(if(detail::gpuCaptureWants(d.captureNode)) captureTouched();
                   detail::gpuCaptureNodeClose(d.captureNode);)
    }

    // =====================================================================
    // 화면 패스·present 노드 (설계 03 U13, spec-04h G4e-2)
    // =====================================================================
    //
    // 표면은 노드가 가집니다. 화면 패스는 표면의 현재 텍스처를 색 타깃 0 으로 하는 RenderPassObject 이고 원시 함수가 오프스크린
    // 패스와 같습니다. 다른 점은 셋입니다.
    //   - 색 타깃 0 의 보기는 프레임마다 표면 텍스처에서 만들어 빌려 넣습니다.
    //   - 구성(setPassOptions)의 색 타깃 0 은 불러오기·지울 값·저장만 쓰고(포맷은 표면), 색 타깃 1~3 은 쓰지 않습니다.
    //   - 표면을 다시 설정했거나 구성이 바뀌면 패스(깊이 타깃 포함)를 새로 만듭니다(놓아도 제출한 일은 안전).
    // 표면 포맷은 브라우저 선호 포맷(데스크톱 BGRA8, android RGBA8)이고, 그 밖이면 BGRA8 을 고릅니다(캔버스는 둘 다 받음).
    // present 는 암묵입니다(rAF 콜백이 끝나면 브라우저가 합성). 탭이 숨으면 rAF 가 멈춰 불리지 않습니다.

    namespace {
        /// 노드별 백엔드 상태의 공통 기반(PresentData 뿐). 디바이스를 놓을 때 목록으로 훑습니다(yr_gfx_node_data.h).
        using NodeData = detail::GfxNodeData;

        struct PresentData : NodeData {
            WGPUSurface surface{};
            WGPUTextureFormat format = WGPUTextureFormat_Undefined;
            uint32_t width = 0, height = 0;
            uint32_t generation = 0;   // 설정에 쓴 디바이스의 세대. 0 = 설정 안 됨. 다르면 다시 설정
            uint32_t serial = 0;       // 설정할 때마다 +1. 화면 패스를 새로 만들 때를 가림
            // ---- 화면 패스. 깊이 타깃을 든 RenderPassObject 의 핸들 ----
            RenderPass screen;
            uint32_t screenSerial = 0;
            uint32_t screenOptionsVersion = 0;
            /// 구성의 표본 수를 표면 포맷·깊이 포맷이 못 함(spec-04q G9a): 표본 수를 내리지 않고, 지우기·표시만 하며 기록 콜백을 부르지 않음.
            bool screenUnsupported = false;

            void releaseDeviceObjects() override {
                screen = RenderPass{};   // 다음 execute 가 표면 설정과 함께 다시 만듦
                if(surface && generation) wgpuSurfaceUnconfigure(surface);
                generation = 0;
            }
            ~PresentData() override {
                if(!surface) return;
                if(generation) wgpuSurfaceUnconfigure(surface);
                wgpuSurfaceRelease(surface);
            }
        };

        /// 지금 디바이스로 표면을 설정합니다.
        void configure(PresentData& p, uint32_t width, uint32_t height) {
            if(p.format == WGPUTextureFormat_Undefined) {
                WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
                if(wgpuSurfaceGetCapabilities(p.surface, ctx->adapter, &caps) == WGPUStatus_Success && caps.formatCount
                    && (caps.formats[0] == WGPUTextureFormat_BGRA8Unorm || caps.formats[0] == WGPUTextureFormat_RGBA8Unorm)) {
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
            ++p.serial;
        }
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 큐 하나 + 제출 순서라 동기화 객체가 없습니다 -------
    // data 는 PresentGraph 만 씁니다(PresentData). 다른 GfxGraph 는 nullptr 로 둡니다.
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<NodeData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // 표면 자체는 인스턴스만 있으면 만들 수 있으므로 노드 초기화 때 만들고, 설정(configure)은 디바이스가 준비된 뒤 execute 가 합니다.
    void PresentGraph::createSwapchain() {
        if(!ctx || data) return;
        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!h.canvas) return;

        WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
        source.selector = WGPUStringView{ h.canvas, WGPU_STRLEN };
        WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
        desc.nextInChain = &source.chain;

        auto p = makeUnique<PresentData>();
        p->surface = wgpuInstanceCreateSurface(ctx->instance, &desc);
        if(!p->surface) {
            LOGWITH("Failed to create WebGPU surface");
            return;
        }
        data = p.release();
    }

    void PresentGraph::execute() {
        if(!ctx) { status = SurfaceStatus::LOST; return; }
        if(ctx->failed || ctx->lost || (!ctx->device && ctx->generation)) { status = SurfaceStatus::DEVICE_LOST; return; }   // 잃어서 회수했음
        if(!ctx->device) { status = SurfaceStatus::LOST; return; }   // 아직 준비 중
        if(ctx->openChain) {   // 사슬 서브패스 사이에 다른 노드(yr_gfx_pass.h 사슬 절)
            LOGWITH("a present node ran inside an open render pass chain; closing the chain");
            ctx->openChain->close();
        }

        const detail::NativeHandle h = detail::nativeHandle(getWindow());
        if(!h.canvas) { status = SurfaceStatus::LOST; return; }
        createSwapchain();
        auto p = static_cast<PresentData*>(data);
        if(!p) { status = SurfaceStatus::LOST; return; }

        if(h.width <= 0 || h.height <= 0) { status = SurfaceStatus::MINIMIZED; return; }
        const uint32_t width = static_cast<uint32_t>(h.width), height = static_cast<uint32_t>(h.height);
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

        // ---- 화면 패스: 설정·구성이 바뀌었으면 패스(깊이 타깃 포함)를 새로 ----
        // 핸들 생성자가 이 클래스에만 열려 있어 여기서 만듭니다. 깊이 이미지 생성은 Graphics::createRenderPass 와 같은 꼴입니다.
        if(!p->screen || p->screenSerial != p->serial || p->screenOptionsVersion != passOptionsVersion) {
            p->screen = RenderPass{};
            p->screenSerial = p->serial;
            p->screenOptionsVersion = passOptionsVersion;

            // 구성: 크기는 표면, 색 타깃 0 은 표면, 1~3 은 없음. 잘못된 깊이 타깃은 알리고 깊이 없이 그림
            auto sp = makeUnique<RenderPassObject>();
            RenderPassCreationOptions& o = sp->options;
            o = *passOptions;
            o.width = p->width;
            o.height = p->height;
            o.color[0].format = p->format == WGPUTextureFormat_RGBA8Unorm ? TextureFormat::RGBA8_UNORM : TextureFormat::BGRA8_UNORM;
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
            // 표본 수(spec-04q G9a): MSAA 색 본체 → 표면 텍스처로 resolveTarget. 잘못된 구성은 위와 같이 알리고 고쳐 그리고, 장치가 그 표본 수를
            // 못 하면(WebGPU 는 4 만) 내리지 않고 지우기·표시만 합니다.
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
            p->screenUnsupported = o.sampleCount > 1 && (!Graphics::supportsFormat(o.color[0].format, FormatUsage::COLOR_TARGET, o.sampleCount)
                || (dt.format != TextureFormat::NONE && !Graphics::supportsFormat(dt.format, FormatUsage::DEPTH_TARGET, o.sampleCount)));
            if(p->screenUnsupported) {
                LOGWITH("The device does not support", o.sampleCount, "samples for the screen pass; clearing and presenting without the recorder");
                o.sampleCount = 1;
            }
            const uint32_t samples = o.sampleCount;
            sp->colorCount = 1;
            sp->borrowedColor = true;
            sp->screen = true;
            sp->layout.color[0] = o.color[0].format;
            sp->layout.depthStencil = dt.format;
            if(samples > 1) {   // MSAA 색 본체(표면 크기·포맷, 첨부로만)
                WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                td.usage = WGPUTextureUsage_RenderAttachment;
                td.dimension = WGPUTextureDimension_2D;
                td.size = WGPUExtent3D{ p->width, p->height, 1 };
                td.format = p->format;
                td.mipLevelCount = 1;
                td.sampleCount = samples;
                auto body = makeUnique<TextureObject>();
                body->width = p->width;
                body->height = p->height;
                body->target = true;
                body->texture = wgpuDeviceCreateTexture(ctx->device, &td);
                if(!body->texture) {   // 다음 프레임에 다시 시도
                    LOGWITH("Failed to create the multisampled color target of the screen pass");
                    wgpuTextureRelease(st.texture);
                    status = SurfaceStatus::LOST;
                    return;
                }
                sp->msaaViews[0] = wgpuTextureCreateView(body->texture, nullptr);
                body->generation = ctx->generation;
                ctx->live.link(body.get());
                sp->msaaColors[0] = Texture(body.release());
            }

            // 깊이 타깃 이미지: 텍스처 객체로(sampledAfter 면 깊이만의 셰이더용 보기 + 기본 샘플러), 크기는 표면과 같음
            if(dt.format != TextureFormat::NONE) {
                auto t = makeUnique<TextureObject>();
                t->width = p->width;
                t->height = p->height;
                t->kind = TextureKind::DEPTH_2D;
                t->engineFormat = dt.format;
                t->target = true;
                WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
                td.usage = WGPUTextureUsage_RenderAttachment | (dt.sampledAfter ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None)
                    | (dt.copySource ? WGPUTextureUsage_CopySrc : WGPUTextureUsage_None);
                YR_CAPTURE(if(samples == 1 && detail::gpuCapturePrepared()) td.usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding;)   // 캡처가 읽음(spec-65 FC3)
                td.dimension = WGPUTextureDimension_2D;
                td.size = WGPUExtent3D{ p->width, p->height, 1 };
                td.format = toWGPUFormat(dt.format);
                td.mipLevelCount = 1;
                td.sampleCount = samples;
                t->texture = wgpuDeviceCreateTexture(ctx->device, &td);
                if(t->texture) {
                    sp->depthView = wgpuTextureCreateView(t->texture, nullptr);
                    if(dt.sampledAfter) {
                        WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                        vd.dimension = WGPUTextureViewDimension_2D;
                        vd.aspect = WGPUTextureAspect_DepthOnly;
                        t->view = wgpuTextureCreateView(t->texture, &vd);
                        t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                    }
                }
                if(!t->texture || (dt.sampledAfter && !t->defaultSampler)) {   // 다음 프레임에 다시 시도. 만든 것은 소멸자가 놓음
                    LOGWITH("Failed to create the depth target of the screen pass");
                    wgpuTextureRelease(st.texture);
                    status = SurfaceStatus::LOST;
                    return;
                }
                t->generation = ctx->generation;
                ctx->live.link(t.get());
                sp->depth = Texture(t.release());
            }
            sp->generation = ctx->generation;
            ctx->live.link(sp.get());
            p->screen = RenderPass(sp.release());
        }

        auto rp = static_cast<RenderPassObject*>(p->screen.get());
        WGPUTextureView view = wgpuTextureCreateView(st.texture, nullptr);
        rp->colorViews[0] = view;   // 표면 텍스처의 보기를 빌려 넣음
        rp->screenTexture = st.texture;

        // 패스 열기 → 기록 콜백(없으면 지우기만 하고 표시) → 패스 닫기 → 제출
        WGPUCommandEncoder cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
        ctx->recording = true;
#if YR_GPU_CAPTURE
        void* const captureNode = detail::gpuCaptureNodeOpen(this, GpuCaptureNodeKind::PRESENT, debugName(), false);
        detail::gpuCaptureTargets(captureNode, p->screen, rp->options, rp->colors, rp->colorCount, rp->depth);
        rp->captureNode = captureNode;
#endif
#if YR_GPU_PROFILE
        GpuProfilePassMark profileMark(cmd, true, GpuProfileKind::PRESENT, debugName());   // 노드 = 화면 렌더 패스(spec-29 GT ②c)
        rp->profile.start(profileMark.id());
        rp->open(cmd, profileMark.writes());
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->close();
        profileMark.done();
#else
        rp->open(cmd);
        if(recorder && !p->screenUnsupported) recorder->record(p->screen);
        rp->close();
#endif
        WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
        ctx->submit(buffer);
        ctx->recording = false;
        wgpuCommandBufferRelease(buffer);
        wgpuCommandEncoderRelease(cmd);
        YR_CAPTURE(if(detail::gpuCaptureWants(captureNode)) capturePassContents(captureNode, rp);
                   detail::gpuCaptureNodeClose(captureNode);)

        rp->colorViews[0] = nullptr;
        rp->screenTexture = nullptr;
        wgpuTextureViewRelease(view);
        wgpuTextureRelease(st.texture);
        status = result;
    }

    TargetLayout PresentGraph::targetLayout() const {
        auto p = static_cast<const PresentData*>(data);
        TargetLayout t;
        t.color[0] = !p || !p->generation ? TextureFormat::NONE
            : p->format == WGPUTextureFormat_RGBA8Unorm ? TextureFormat::RGBA8_UNORM : TextureFormat::BGRA8_UNORM;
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
    // 저수준 접근 (spec-04l G6b, yr_gfx_webgpu.h)
    // =====================================================================
    //
    // 엔진이 들고 있는 것을 참조를 늘리지 않고 그대로 돌려줍니다(세트 변형만 없으면 만듦). 화면 패스는 색 타깃 0 이 표면 텍스처라
    // colors[0] 이 비어 있고(borrowedColor), 지금 텍스처·보기는 화면 노드가 record 동안 screenTexture·colorViews[0] 에 둡니다.

    WGPUInstance GfxLowLevel::getInstance() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->instance : nullptr;
    }

    WGPUAdapter GfxLowLevel::getAdapter() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->adapter : nullptr;
    }

    WGPUDevice GfxLowLevel::getDevice() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx ? ctx->device : nullptr;
    }

    WGPUQueue GfxLowLevel::getQueue() {
        YR_GFX_TICK_ONLY(nullptr);
        return ctx && ctx->device ? ctx->queue : nullptr;
    }

    void GfxLowLevel::forgetState() {}

    WGPURenderPassEncoder GfxLowLevel::getRenderPassEncoder(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("GfxLowLevel::getRenderPassEncoder outside recording"); return nullptr; }
        return p->encoder;
    }

    WGPUComputePassEncoder GfxLowLevel::getComputePassEncoder(const ComputePass& pass) {
        auto d = static_cast<const ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->encoder) { YR_DEBUG_ALERT("GfxLowLevel::getComputePassEncoder outside recording"); return nullptr; }
        return d->encoder;
    }

    WGPUTexture GfxLowLevel::getColorTexture(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorTexture index", i, "out of range; the pass has", p->colorCount, "color targets"); return nullptr; }
        if(p->colors[i]) return static_cast<const TextureObject*>(p->colors[i].get())->texture;
        if(!p->screenTexture) YR_DEBUG_ALERT("GfxLowLevel::getColorTexture of the screen pass outside recording");
        return p->screenTexture;
    }

    WGPUTextureView GfxLowLevel::getColorView(const RenderPass& pass, uint32_t i) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(i >= p->colorCount) { YR_DEBUG_ALERT("GfxLowLevel::getColorView index", i, "out of range; the pass has", p->colorCount, "color targets"); return nullptr; }
        if(!p->colorViews[i]) YR_DEBUG_ALERT("GfxLowLevel::getColorView of the screen pass outside recording");
        return p->colorViews[i];
    }

    WGPUTexture GfxLowLevel::getDepthTexture(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(!p->depth) { YR_DEBUG_ALERT("GfxLowLevel::getDepthTexture: the pass has no depth target"); return nullptr; }
        return static_cast<const TextureObject*>(p->depth.get())->texture;
    }

    WGPUTextureView GfxLowLevel::getDepthView(const RenderPass& pass) {
        auto p = static_cast<const RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale RenderPass handle"); return nullptr; }
        if(!p->depthView) { YR_DEBUG_ALERT("GfxLowLevel::getDepthView: the pass has no depth target"); return nullptr; }
        return p->depthView;
    }

    void GfxLowLevel::forgetState(RenderPass& pass) {
        auto p = static_cast<RenderPassObject*>(pass.get());
        YR_CAPTURE(detail::GpuCaptureCommand(p ? p->captureNode : nullptr, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!p || !p->encoder) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(RenderPass) outside recording"); return; }
        p->pipeline = nullptr;
        for(RenderPassObject::BoundSet& b : p->bound) b = RenderPassObject::BoundSet{};
        p->boundVertex = p->boundInstance = p->boundIndex = nullptr;
        p->boundInstanceSlot = 0;
    }

    void GfxLowLevel::forgetState(ComputePass& pass) {
        auto d = static_cast<ComputeData*>(pass.state);
        YR_CAPTURE(detail::GpuCaptureCommand(d->captureNode, GpuCaptureOp::LOW_LEVEL).sent();)
        if(!d->encoder) { YR_DEBUG_ALERT("GfxLowLevel::forgetState(ComputePass) outside recording"); return; }
        d->pipeline = nullptr;
        for(RenderPassObject::BoundSet& b : d->bound) b = RenderPassObject::BoundSet{};
    }

    WGPUBuffer GfxLowLevel::getBuffer(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return nullptr; }
        return b->copies[b->current].buffer;
    }

    WGPUBuffer GfxLowLevel::getBuffer(const UniformBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale UniformBuffer handle"); return nullptr; }
        return b->copies[b->current].buffer;
    }

    WGPUBuffer GfxLowLevel::getBuffer(const StorageBuffer& buffer) {
        auto b = static_cast<const BufferObject*>(buffer.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale StorageBuffer handle"); return nullptr; }
        return b->copies[b->current].buffer;
    }

    uint64_t GfxLowLevel::getIndexOffset(const Mesh& mesh) {
        auto b = static_cast<const BufferObject*>(mesh.get());
        if(!b || !b->isCurrent()) { YR_DEBUG_ALERT("empty or stale Mesh handle"); return 0; }
        return b->indexCapacity ? b->indexOffset : 0;
    }

    WGPUTexture GfxLowLevel::getTexture(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->texture;
    }

    WGPUTextureView GfxLowLevel::getTextureView(const Texture& texture) {
        auto t = static_cast<const TextureObject*>(texture.get());
        if(!t || !t->isCurrent()) { YR_DEBUG_ALERT("empty or stale Texture handle"); return nullptr; }
        return t->view;
    }

    WGPUSampler GfxLowLevel::getSampler(const Sampler& sampler) {
        auto s = static_cast<const SamplerObject*>(sampler.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale Sampler handle"); return nullptr; }
        return s->sampler;
    }

    WGPURenderPipeline GfxLowLevel::getRenderPipeline(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->pipeline;
    }

    WGPUComputePipeline GfxLowLevel::getComputePipeline(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        return p->pipeline;
    }

    WGPUPipelineLayout GfxLowLevel::getPipelineLayout(const Pipeline& pipeline) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        return p->layout->layout;
    }

    WGPUPipelineLayout GfxLowLevel::getPipelineLayout(const ComputePipeline& pipeline) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        return p->layout->layout;
    }

    WGPUBindGroupLayout GfxLowLevel::getBindGroupLayout(const Pipeline& pipeline, uint32_t group) {
        auto p = static_cast<const PipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale Pipeline handle"); return nullptr; }
        const LayoutCache::PipelineLayoutEntry* l = p->layout;
        if(group >= l->setCount) { YR_DEBUG_ALERT("GfxLowLevel::getBindGroupLayout group", group, "out of range; the layout has", l->setCount, "groups"); return nullptr; }
        // acquirePipeline 과 같은 규칙: push 가 있으면 그룹 3 은 push 레이아웃
        return (l->pushSize && group == SHADER_WGSL_PUSH_GROUP) ? ctx->pushLayout : l->sets[group]->layout;
    }

    WGPUBindGroupLayout GfxLowLevel::getBindGroupLayout(const ComputePipeline& pipeline, uint32_t group) {
        auto p = static_cast<const ComputePipelineObject*>(pipeline.get());
        if(!p || !p->isCurrent()) { YR_DEBUG_ALERT("empty or stale ComputePipeline handle"); return nullptr; }
        const LayoutCache::PipelineLayoutEntry* l = p->layout;
        if(group >= l->setCount) { YR_DEBUG_ALERT("GfxLowLevel::getBindGroupLayout group", group, "out of range; the layout has", l->setCount, "groups"); return nullptr; }
        return (l->pushSize && group == SHADER_WGSL_PUSH_GROUP) ? ctx->pushLayout : l->sets[group]->layout;
    }

    WGPUBindGroup GfxLowLevel::getBindGroup(const ShaderResourceSet& set) {
        auto s = static_cast<SetObject*>(set.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return nullptr; }
        return s->current();
    }

    WGPUBindGroupLayout GfxLowLevel::getBindGroupLayout(const ShaderResourceSet& set) {
        auto s = static_cast<const SetObject*>(set.get());
        if(!s || !s->isCurrent()) { YR_DEBUG_ALERT("empty or stale ShaderResourceSet handle"); return nullptr; }
        return s->layout->layout;
    }
}

// =====================================================================
// 렌더 패스 사슬·서브패스 노드 (spec-06f S7a) — 폴백
// =====================================================================
//
// 엮지 않습니다(supports(SUBPASS) 거짓). 첨부는 텍스처이고, 서브패스마다 패스 하나(passes[k])를 사슬의 내부 노드(nodes[k])가 패스 노드
// 실행 그대로 돕니다. 서브패스 패스는 그 서브패스가 쓰는 첨부만 첨부 보기로 붙이고(칸 = 첨부 번호, 빈칸은 null 보기 = 빈 첨부 — 파이프라인의
// 빈칸은 format Undefined), 불러오기·저장은
//   처음 쓰는(앞 서브패스가 쓰지도 읽지도 않은) 서브패스: 사슬의 load / 그 뒤: LOAD
//   뒤 서브패스가 쓰지도 읽지도 않는 마지막 서브패스: 사슬의 store(sampledAfter 면 STORE) / 그 앞: STORE
// 입니다. 입력으로 읽는 첨부는 텍스처 보기(셰이더의 텍스처 판 — 같은 픽셀 textureLoad)이고, 사용 추적은 구현이 합니다.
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

        /// 앱이 쥔 서브패스 패스와 그것을 도는 내부 노드도 제자리에 둡니다.
        bool ChainObject::takeBody(WebGPUObject* o) {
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
    }

    // ---- 디바이스 잃음(spec-62) ----

    void detail::reclaimGraphicsDevice() {
        if(!ctx || !ctx->device) return;
        ++requestSerial;   // 옛 디바이스의 콜백(잃음·읽기 맵)은 버리게 함
        ctx->releaseDevice();
    }

    // 어댑터·디바이스 요청이 비동기라 두 번에 나눕니다: 처음 부름이 요청을 걸고, 응답(onDevice)이 오면 다음 부름이 넘겨받습니다.
    detail::DeviceRecreate detail::recreateGraphicsDevice() {
        if(!ctx) return DeviceRecreate::FAILED;
        if(ctx->restoring) {
            if(!ctx->device && !ctx->failed) return DeviceRecreate::PENDING;
            ctx->restoring = false;
            return ctx->device ? DeviceRecreate::DONE : DeviceRecreate::FAILED;
        }
        if(ctx->device) return DeviceRecreate::FAILED;
        if(ctx->adapter) { wgpuAdapterRelease(ctx->adapter); ctx->adapter = nullptr; }   // 앞의 요청이 디바이스에서 실패했음
        ctx->failed = false;
        ctx->restoring = true;
        void* serial = reinterpret_cast<void*>(++requestSerial);
        WGPURequestAdapterOptions opt = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        opt.powerPreference = WGPUPowerPreference_HighPerformance;
        WGPURequestAdapterCallbackInfo cb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowSpontaneous;
        cb.callback = onAdapter;
        cb.userdata1 = serial;
        wgpuInstanceRequestAdapter(ctx->instance, &opt, cb);
        return DeviceRecreate::PENDING;
    }

#ifndef NDEBUG
    // 디바이스를 없애 진짜로 잃습니다(잃음 콜백이 이유 Destroyed 로 옴).
    bool detail::simulateDeviceLost() {
        if(!ctx || !ctx->device || ctx->lost) return false;
        wgpuDeviceDestroy(ctx->device);
        return true;
    }
#endif

    // ---- 되살리기 (spec-62 3·4단계) ----
    // Vulkan 과 같은 꼴입니다(그쪽 머리말). 다른 자원 없이 만들 수 있는 것은 reviveGraphicsObjects 가, 다른 자원을 든 것은 그 자원이 모두
    // 살아난 뒤 reviveResourceSets 가 제자리에 다시 만듭니다. GPU 가 쓴 내용은 돌아오지 않습니다(TextureObject::noContent).

    bool detail::isLostObject(const GfxObject* o) noexcept { return o && !static_cast<const WebGPUObject*>(o)->isCurrent(); }

    bool detail::moveIntoLost(GfxObject* lostObject, GfxObject* freshObject) {
        auto l = static_cast<WebGPUObject*>(lostObject), f = static_cast<WebGPUObject*>(freshObject);
        if(!l || !f || !(ctx && ctx->device) || l->isCurrent() || !f->isCurrent() || f->refs != 1 || !l->takeBody(f)) return false;
        ctx->live.revive(l, lostObjects, ctx->generation);
        return true;
    }

    void detail::reviveGraphicsObjects() {
        if(!ctx || !ctx->device || !lostObjects.head) return;
        Array<WebGPUObject*> todo;   // 되살리면 목록에서 빠지므로 먼저 모음
        // 1. CPU 사본이 있는 버퍼와 0 으로 시작한 고정 버퍼(WebGPU 버퍼는 0 으로 시작). 링 사본은 하나부터 다시 늘어납니다.
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) {
            auto b = dynamic_cast<BufferObject*>(o);
            if(b && (!b->shadow.empty() || b->zeroed)) todo.pushBack(o);
        }
        for(WebGPUObject* o : todo) {
            auto b = static_cast<BufferObject*>(o);
            BufferCopy c{};
            c.vertexCount = b->copies[b->current].vertexCount;
            c.indexCount = b->copies[b->current].indexCount;
            if(!b->createCopy(&c)) {
                setGfxResult(GfxResult::BACKEND_ERROR);
                continue;
            }
            b->writeCopy(c, 0, b->shadow.data(), b->shadow.size());
            for(BufferCopy& old : b->copies) old = BufferCopy{};
            b->copies[0] = c;
            b->copyCount = 1;
            b->current = 0;
            ctx->live.revive(o, lostObjects, ctx->generation);
        }
        // 2. 샘플러. 옵션이 같은 잃은 것이 여럿일 수 있어, 있는 것을 돌려받지 않게 합치기 표를 잠시 비웁니다.
        todo.clear();
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) if(dynamic_cast<SamplerObject*>(o)) todo.pushBack(o);
        Array<WebGPUObject*> table;
        table.swap(ctx->samplers);
        for(WebGPUObject* o : todo) {
            const Sampler fresh = Graphics::createSampler(static_cast<SamplerObject*>(o)->options);
            if(fresh && moveIntoLost(o, fresh.get())) table.pushBack(o);
        }   // fresh 는 놓이며 표에서 스스로 빠짐
        table.swap(ctx->samplers);
        // 3. 재료가 있는 것(패스의 타깃 포함 — TargetRecipe). 렌더 타깃은 아직 그린 것이 없음.
        for(int order = 0; order < GfxRecipe::ORDERS; ++order) {
            todo.clear();
            for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) if(o->recipe && o->recipe->order == order) todo.pushBack(o);
            for(WebGPUObject* o : todo) {
                if(!o->recipe->remake(o)) continue;
                auto t = dynamic_cast<TextureObject*>(o);
                if(t && (t->target || t->renderTarget)) t->noContent.assign(size_t(t->layers) * t->mipLevels, 1);
            }
        }
    }

    void detail::reviveResourceSets() {
        if(!ctx || !ctx->device || !lostObjects.head) return;
        Array<WebGPUObject*> todo;
        // 1. 스텐실 보기(보기 하나) — 원래 텍스처가 살아난 뒤
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) {
            auto t = dynamic_cast<TextureObject*>(o);
            if(t && t->stencilOnly && !isLostObject(t->owner.get())) todo.pushBack(o);
        }
        for(WebGPUObject* o : todo) {
            TextureObject* const fresh = createStencilView(static_cast<TextureObject*>(o)->owner);
            if(!fresh) continue;   // 결과는 createStencilView 가 남김
            moveIntoLost(o, fresh);
            fresh->dispose();   // 옮겼으면 빈 껍데기
        }
        // 2. 렌더 패스(텍스처 타깃은 주인이 다시 채울 수 있음)·사슬. 화면 패스는 화면 노드가 스스로, 사슬의 서브패스는 사슬과 함께.
        todo.clear();
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) {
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
        for(WebGPUObject* o : todo) {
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
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) if(dynamic_cast<CopyTargetObject*>(o)) todo.pushBack(o);
        for(WebGPUObject* o : todo) {
            auto c = static_cast<CopyTargetObject*>(o);
            TextureObject* made = nullptr;
            if(!c->allocate(&made)) {
                c->releaseGpu();
                setGfxResult(GfxResult::BACKEND_ERROR);
                continue;
            }
            const bool ok = !made || moveIntoLost(c->texture.get(), made);
            if(made) made->dispose();   // 옮겼으면 빈 껍데기
            if(ok) ctx->live.revive(c, lostObjects, ctx->generation);
        }
        // 4. 세트: 레이아웃을 새 디바이스의 표에서 다시 얻음. 바인드 그룹은 처음 묶을 때 핸들에서 다시 만듦(SetObject::current).
        todo.clear();
        for(WebGPUObject* o = lostObjects.head; o; o = o->liveNext) {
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
        for(WebGPUObject* o : todo) {
            auto s = static_cast<SetObject*>(o);
            s->layout = ctx->layouts.acquireSet(ctx->device, s->desc, s->kinds);
            ctx->live.revive(s, lostObjects, ctx->generation);
        }
    }

    void detail::flushGraphicsFrame() {
        if(!ctx || !ctx->device || ctx->lost || !ctx->openChain) return;
        LOGWITH("the frame ended while a render pass chain ran only part of its subpasses; closing the chain");
        ctx->openChain->close();
    }

    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions& o) {
        YR_CAPTURE(detail::GpuCaptureCommand cap(detail::gpuCaptureOutside(), GpuCaptureOp::CREATE); cap.options(o);)
        if(!ctx || !ctx->device || ctx->lost) {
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
        // 사슬 MSAA(spec-04q G9c-b): 결과는 색 평균만, 본체를 남기거나 이어 쓰기(LOAD)·깊이 결과는 아직 없음(Vulkan·D3D·GL 과 같음)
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
            if(isDepthFormat(c.format) || toWGPUFormat(c.format) == WGPUTextureFormat_Undefined) {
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

        const ChainObject* const revived = revivingChain;   // 되살리는 사슬(spec-62): 첨부 텍스처는 이미 제자리에서 살아났음
        // ---- 첨부 이미지: 텍스처 객체(sampledAfter·입력이면 셰이더용 보기, 깊이는 깊이만 — createRenderPass 와 같음) ----
        for(uint32_t a = 0; a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            const TextureFormat format = isDepth ? dt.format : o.color[a].format;
            if(format == TextureFormat::NONE) continue;
            if(revived) {
                (isDepth ? c->depth : c->colors[a]) = isDepth ? revived->depth : revived->colors[a];
                continue;
            }
            const bool sampledAfter = samples == 1 && (isDepth ? dt.sampledAfter : o.color[a].sampledAfter);   // 표본 > 1 이면 결과가 읽힘
            const bool sampled = sampledAfter || ((inputs >> a) & 1u);
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->kind = isDepth ? TextureKind::DEPTH_2D : TextureKind::FLOAT_2D;
            t->engineFormat = format;
            WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
            td.usage = WGPUTextureUsage_RenderAttachment | (sampled ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None);
            YR_CAPTURE(if(samples == 1 && detail::gpuCapturePrepared()) td.usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding;)   // 캡처가 읽음(spec-65 FC3)
            td.dimension = WGPUTextureDimension_2D;
            td.size = WGPUExtent3D{ o.width, o.height, 1 };
            td.format = toWGPUFormat(format);
            td.mipLevelCount = 1;
            td.sampleCount = samples;
            t->texture = wgpuDeviceCreateTexture(ctx->device, &td);
            if(!t->texture) {   // 만든 것은 t·c 의 소멸자가 놓음
                detail::setGfxResult(GfxResult::BACKEND_ERROR);
                return {};
            }
            WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            vd.dimension = WGPUTextureViewDimension_2D;
            vd.aspect = isDepth ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
            if(sampled) t->view = wgpuTextureCreateView(t->texture, &vd);
            t->target = true;
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(td, sampled ? &vd : nullptr);
            if(sampledAfter) {
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return {};   // 결과는 createSampler 가 남김
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            (isDepth ? c->depth : c->colors[a]) = Texture(t.release());
        }
        // ---- resolve 결과(표본 > 1, layout.resolveMask): 단일 표본 색(sampledAfter 면 셰이더용 보기·기본 샘플러) ----
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            if(!((layout.resolveMask >> a) & 1u)) continue;
            if(revived) {
                c->results[a] = revived->results[a];
                continue;
            }
            const bool sampledAfter = o.color[a].sampledAfter;
            auto t = makeUnique<TextureObject>();
            t->width = o.width;
            t->height = o.height;
            t->kind = TextureKind::FLOAT_2D;
            t->engineFormat = o.color[a].format;
            WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
            td.usage = WGPUTextureUsage_RenderAttachment | (sampledAfter ? WGPUTextureUsage_TextureBinding : WGPUTextureUsage_None);
            YR_CAPTURE(if(detail::gpuCapturePrepared()) td.usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding;)   // 캡처가 읽음(spec-65 FC3)
            td.dimension = WGPUTextureDimension_2D;
            td.size = WGPUExtent3D{ o.width, o.height, 1 };
            td.format = toWGPUFormat(o.color[a].format);
            td.mipLevelCount = 1;
            td.sampleCount = 1;
            t->texture = wgpuDeviceCreateTexture(ctx->device, &td);
            if(!t->texture) {
                detail::setGfxResult(GfxResult::BACKEND_ERROR);
                return {};
            }
            WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            vd.dimension = WGPUTextureViewDimension_2D;
            vd.aspect = WGPUTextureAspect_All;
            t->target = true;
            if(detail::keepsForRestore()) t->recipe = makeUnique<TargetRecipe>(td, sampledAfter ? &vd : nullptr);
            if(sampledAfter) {
                t->view = wgpuTextureCreateView(t->texture, &vd);
                t->defaultSampler = Graphics::createSampler(SamplerCreationOptions{});
                if(!t->defaultSampler) return {};
            }
            t->generation = ctx->generation;
            ctx->live.link(t.get());
            c->results[a] = Texture(t.release());
        }
        uint32_t lastWrite[MAX_COLOR];   // 색 첨부 a 를 마지막으로 쓰는 서브패스(resolve 자리)
        for(uint32_t a = 0; a < MAX_COLOR; ++a) {
            lastWrite[a] = UINT32_MAX;
            for(uint32_t k = 0; k < layout.subpassCount; ++k) if((layout.subpasses[k].colorMask >> a) & 1u) lastWrite[a] = k;
        }

        // ---- 서브패스마다 패스: 그 서브패스가 쓰는 첨부의 첨부 보기, 불러오기·저장은 절 머리의 규칙 ----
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
            for(uint32_t a = 0; a < MAX_COLOR; ++a) {
                RenderPassCreationOptions::ColorTarget& ct = p->options.color[a];
                ct = o.color[a];
                p->colors[a] = c->colors[a];
                if(!((sp.colorMask >> a) & 1u)) continue;   // 빈칸(보기 null)
                if((earlier >> a) & 1u) ct.load = LoadOp::LOAD;
                if(samples > 1) {
                    // 표본 > 1: 본체에 그림(msaaViews), 마지막으로 쓰는 resolve 첨부면 결과가 resolveTarget(colorViews, store STORE).
                    // 본체는 뒤 서브패스가 쓰거나 읽으면 저장(keepSamples)
                    const bool resolveHere = ((layout.resolveMask >> a) & 1u) && lastWrite[a] == k;
                    ct.keepSamples = ((later >> a) & 1u) != 0;
                    ct.store = resolveHere ? StoreOp::STORE : StoreOp::DISCARD;
                    p->msaaViews[a] = wgpuTextureCreateView(static_cast<TextureObject*>(c->colors[a].get())->texture, nullptr);
                    if(resolveHere) {
                        p->colors[a] = c->results[a];
                        p->colorViews[a] = wgpuTextureCreateView(static_cast<TextureObject*>(c->results[a].get())->texture, nullptr);
                    }
                    continue;
                }
                ct.store = ((later >> a) & 1u) || ct.sampledAfter ? StoreOp::STORE : o.color[a].store;
                p->colorViews[a] = wgpuTextureCreateView(static_cast<TextureObject*>(c->colors[a].get())->texture, nullptr);
            }
            p->options.depth = dt;
            p->depth = c->depth;
            if(sp.depth == SubpassDepth::READ_WRITE || sp.depth == SubpassDepth::READ_ONLY) {   // 깊이 입력(INPUT)은 붙이지 않고 텍스처로 읽음
                if(depthEarlier) p->options.depth.load = LoadOp::LOAD;
                p->options.depth.store = depthLater || dt.sampledAfter ? StoreOp::STORE : dt.store;
                p->depthView = wgpuTextureCreateView(static_cast<TextureObject*>(c->depth.get())->texture, nullptr);
            }
            p->colorCount = MAX_COLOR;
            p->layout = layout.targetLayout(c->layoutId, k);
            p->chain = c.get();
            p->generation = ctx->generation;
            ctx->live.link(p.get());
            c->passes[k] = RenderPass(p.release());
            c->nodes[k] = makeUnique<ChainPassGraph>(c->passes[k]);
        }
        // 되살린 사슬: 이어 그리는(LOAD) 첨부는 내용이 없으므로 지움 값으로(그것을 쓰는 서브패스의 보기로)
        for(uint32_t a = 0; revived && a <= MAX_COLOR; ++a) {
            const bool isDepth = a == MAX_COLOR;
            if((isDepth ? dt.format : o.color[a].format) == TextureFormat::NONE) continue;
            for(uint32_t k = 0; (isDepth ? dt.load : o.color[a].load) == LoadOp::LOAD && k < layout.subpassCount; ++k) {
                auto w = static_cast<const RenderPassObject*>(c->passes[k].get());
                const WGPUTextureView view = isDepth ? w->depthView : samples > 1 ? w->msaaViews[a] : w->colorViews[a];
                if(!view) continue;
                WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                if(isDepth) {
                    da.view = view;
                    da.depthLoadOp = WGPULoadOp_Clear;
                    da.depthStoreOp = WGPUStoreOp_Store;
                    da.depthClearValue = dt.clearDepth;
                    if(hasStencil(dt.format)) {
                        da.stencilLoadOp = WGPULoadOp_Clear;
                        da.stencilStoreOp = WGPUStoreOp_Store;
                        da.stencilClearValue = dt.clearStencil;
                    }
                    rd.depthStencilAttachment = &da;
                }
                else {
                    ca.view = view;
                    ca.loadOp = WGPULoadOp_Clear;
                    ca.storeOp = WGPUStoreOp_Store;
                    ca.clearValue = WGPUColor{ o.color[a].clear[0], o.color[a].clear[1], o.color[a].clear[2], o.color[a].clear[3] };
                    rd.colorAttachmentCount = 1;
                    rd.colorAttachments = &ca;
                }
                const WGPUCommandEncoder cmd = wgpuDeviceCreateCommandEncoder(ctx->device, nullptr);
                const WGPURenderPassEncoder e = wgpuCommandEncoderBeginRenderPass(cmd, &rd);
                wgpuRenderPassEncoderEnd(e);
                wgpuRenderPassEncoderRelease(e);
                const WGPUCommandBuffer buffer = wgpuCommandEncoderFinish(cmd, nullptr);
                wgpuQueueSubmit(ctx->queue, 1, &buffer);
                wgpuCommandBufferRelease(buffer);
                wgpuCommandEncoderRelease(cmd);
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
        static_cast<WebGPUObject*>(get())->dispose();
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
        if(!ctx || !ctx->device || ctx->lost) return;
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
        ctx->profileSubpassName = debugName();   // GPU 측정: 안쪽 패스(PassGraph::execute)가 이 이름으로 잼(GT ②c)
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
#if YR_GPU_PROFILE
        ctx->profileSubpassName = nullptr;
#endif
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
            for(uint32_t i = 0; i < copyCount; ++i) nameObj(n, GpuDebugObjectType::BUFFER, copies[i].buffer);
        }
        void SamplerObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SAMPLER, sampler);
        }
        void TextureObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::TEXTURE, texture);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, view);
        }
        void ShaderModuleObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::SHADER, module);
        }
        void PipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::PIPELINE, pipeline);
        }
        void ComputePipelineObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::COMPUTE_PIPELINE, pipeline);
        }
        void ChainObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
        }
        void SetObject::applyDebugName(const char* n) {
            for(const Variant& v : variants) nameObj(n, GpuDebugObjectType::SET, v.group);
        }
        void RenderPassObject::applyDebugName(const char* n) {
            for(const Texture& t : colors) nameTarget(t, n);
            nameTarget(depth, n);
            for(const Texture& t : msaaColors) nameTarget(t, n);
            nameTarget(msaaDepth, n);
            for(uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) if(!(i == 0 && borrowedColor)) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, colorViews[i]);   // 화면 패스는 표면 것을 빌림
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, depthView);
            for(WGPUTextureView v : msaaViews) nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, v);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, resultDepthView);
        }
        void CopyTargetObject::applyDebugName(const char* n) {
            nameObj(n, GpuDebugObjectType::BUFFER, buffer);
            nameObj(n, GpuDebugObjectType::TEXTURE, converted);
            nameObj(n, GpuDebugObjectType::TEXTURE_VIEW, convertedView);
            nameTarget(texture, n);
        }
    }

    void detail::gfxDebugNameChanged(GfxObject* o) noexcept { static_cast<WebGPUObject*>(o)->applyDebugName(o->debugName.cStr()); }
#endif
}
