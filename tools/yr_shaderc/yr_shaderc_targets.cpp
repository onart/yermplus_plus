#include "yr_shaderc_targets.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <spirv_glsl.hpp>
#include <spirv_hlsl.hpp>

#include "src/tint/lang/core/ir/module.h"
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/program/program.h"
#include "src/tint/lang/wgsl/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"
#include "src/tint/utils/diagnostic/source.h"

#include "yr_shaderc_compile.h"
#include "yr_shaderc_container.h"

#if defined(YRSC_HAS_D3D)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#   include <d3dcompiler.h>
#   include <dxcapi.h>
#endif

namespace yrsc {

    namespace {

        uint32_t bit(yr::ShaderTarget t) { return 1u << static_cast<uint32_t>(t); }

        const char* const TARGET_NAMES[yr::SHADER_TARGET_COUNT] = { "spirv", "glsl", "essl", "dxbc", "dxil", "wgsl", "essl_fetch" };

        void appendText(yr::StringView text, yr::Array<uint8_t>* out) {
            out->assign(reinterpret_cast<const uint8_t*>(text.data()), text.size());
        }

        // ------------------------------------------------------------ GL·GLES·WebGL

        yr::String blockName(uint32_t set, uint32_t binding) {
            return "yr_s" + yr::String::number(set) + "_b" + yr::String::number(binding);
        }

        /// 결합 샘플러 이름은 쌍의 내용으로 짓습니다(yr_shader_format.h 의 ShaderCombinedPair). 링크하면 단계 사이 같은 이름의 유니폼이
        /// 하나로 합쳐지므로, 번호로 지으면 정점·조각 셰이더의 다른 쌍이 한 이름이 됩니다.
        yr::String combinedName(const yr::ShaderCombinedPair& p) {
            yr::String name = "yr_cs_t" + yr::String::number(p.textureSet) + "_" + yr::String::number(p.textureBinding);
            if(p.samplerSet == yr::SHADER_NO_REGISTER) { return name + "_n"; }
            return name + "_s" + yr::String::number(p.samplerSet) + "_" + yr::String::number(p.samplerBinding);
        }

        /// SPIRV-Cross 로 GLSL 460 또는 ESSL 300. 이름 규칙과 GLSL 의 바인딩 굽기 규칙은 yr_shader_format.h 머리 주석.
        bool makeGl(const yr::String& path, const yr::Array<uint32_t>& spirv, const Layout& layout, bool es, yr::String* out,
                    yr::Array<yr::ShaderCombinedPair>* pairs) {
            spirv_cross::CompilerGLSL comp(spirv.data(), spirv.size());
            spirv_cross::CompilerGLSL::Options opts = comp.get_common_options();
            opts.version = es ? 300 : 460;
            opts.es = es;
            opts.vulkan_semantics = false;
            opts.enable_420pack_extension = false;
            opts.emit_push_constant_as_uniform_buffer = true;
            opts.separate_shader_objects = false;
            opts.fragment.default_float_precision = spirv_cross::CompilerGLSL::Options::Highp;
            opts.fragment.default_int_precision = spirv_cross::CompilerGLSL::Options::Highp;
            comp.set_common_options(opts);
            // ESSL 300 은 보수적 깊이(depth_less·depth_greater)를 GL_EXT_conservative_depth 의 require 로 내므로 확장이 없는 기기에서
            // 컴파일이 깨집니다. 표시는 힌트라 지워도 결과 픽셀이 같으므로 ESSL 에서는 지우고 일반 깊이 쓰기로 굽습니다(spec-09a RT0
            // 결정 4). GLSL 460 은 4.2 코어라 그대로 둡니다.
            if(es) {
                comp.unset_execution_mode(spv::ExecutionModeDepthLess);
                comp.unset_execution_mode(spv::ExecutionModeDepthGreater);
            }

            // UBO·저장 버퍼 블록, 결합 샘플러(원본에서부터 결합형)·저장 텍스처 이름. 엔진이 이 이름으로 바인딩 포인트·유닛을 정합니다.
            // 저장 버퍼·저장 텍스처는 GLSL 460 에서도 굽지 않으므로 원본의 binding 을 지웁니다(엔진이 링크 뒤 차례로 매김).
            for(const LayoutResource& r : layout.resources) {
                if(r.type == yr::ShaderResourceType::STATIC_UBO || r.type == yr::ShaderResourceType::DYNAMIC_UBO) {
                    comp.set_name(r.blockTypeId, blockName(r.set, r.binding).cStr());
                }
                else if(r.type == yr::ShaderResourceType::STATIC_STORAGE || r.type == yr::ShaderResourceType::DYNAMIC_STORAGE) {
                    comp.set_name(r.blockTypeId, blockName(r.set, r.binding).cStr());
                    comp.unset_decoration(r.id, spv::DecorationBinding);
                }
                else if(r.type == yr::ShaderResourceType::STORAGE_TEXTURE) {
                    comp.set_name(r.id, blockName(r.set, r.binding).cStr());
                    comp.unset_decoration(r.id, spv::DecorationBinding);
                }
                else if(r.type == yr::ShaderResourceType::COMBINED_SAMPLER) {
                    comp.set_name(r.id, blockName(r.set, r.binding).cStr());
                }
            }
            if(layout.pushId) { comp.set_name(layout.pushBlockTypeId, "yr_push"); }

            // GLSL 460: UBO 바인딩 지점을 단계와 무관한 규칙으로 굽습니다(push 는 SHADER_GL_PUSH_BINDING, 세트 s 의 UBO 는
            // 1 + s × SHADER_GL_UBO_SET_STRIDE 부터 정적 UBO 칸, 이어서 동적 UBO 칸). 결합 샘플러 유닛은 쌍을 만든 뒤 아래에서.
            // ESSL 300 에는 binding 한정자가 없어 엔진이 링크 뒤 이름으로 정합니다.
            if(!es) {
                for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) {
                    const yr::ShaderSetLayout& set = layout.sets[s];
                    const uint32_t ubos = uint32_t(set.count[uint32_t(yr::ShaderResourceType::STATIC_UBO)]) +
                                          set.count[uint32_t(yr::ShaderResourceType::DYNAMIC_UBO)];
                    const uint32_t textures = uint32_t(set.count[uint32_t(yr::ShaderResourceType::COMBINED_SAMPLER)]) +
                                              set.count[uint32_t(yr::ShaderResourceType::SAMPLED_TEXTURE)] +
                                              set.count[uint32_t(yr::ShaderResourceType::INPUT_ATTACHMENT)];
                    if(ubos > yr::SHADER_GL_UBO_SET_STRIDE || textures > yr::SHADER_GL_TEXTURE_SET_STRIDE) {
                        std::fprintf(stderr, "%s (GLSL 460): 세트 %u 의 UBO %u 개·텍스처(결합 샘플러 포함) %u 개가 GL 세트당 칸(UBO %u, 텍스처 %u)을 넘습니다.\n",
                                     path.cStr(), s, ubos, textures, yr::SHADER_GL_UBO_SET_STRIDE, yr::SHADER_GL_TEXTURE_SET_STRIDE);
                        return false;
                    }
                }
                for(const LayoutResource& r : layout.resources) {
                    const yr::ShaderSetLayout& set = layout.sets[r.set];
                    if(r.type == yr::ShaderResourceType::STATIC_UBO) {
                        comp.set_decoration(r.id, spv::DecorationBinding, 1 + r.set * yr::SHADER_GL_UBO_SET_STRIDE);
                    }
                    else if(r.type == yr::ShaderResourceType::DYNAMIC_UBO) {
                        comp.set_decoration(r.id, spv::DecorationBinding, 1 + r.set * yr::SHADER_GL_UBO_SET_STRIDE +
                                            set.count[uint32_t(yr::ShaderResourceType::STATIC_UBO)]);
                    }
                    else if(r.type == yr::ShaderResourceType::COMBINED_SAMPLER) {
                        comp.set_decoration(r.id, spv::DecorationBinding, r.set * yr::SHADER_GL_TEXTURE_SET_STRIDE);
                    }
                }
                if(layout.pushId) { comp.set_decoration(layout.pushId, spv::DecorationBinding, yr::SHADER_GL_PUSH_BINDING); }
            }

            // 단계 사이 입출력은 ESSL 300 에서 location 이 아니라 이름으로 맞물리므로 위치로 이름을 짓습니다(GLSL 460 은 location 으로도 맞지만 같게 둠).
            spirv_cross::ShaderResources res = comp.get_shader_resources();
            if(layout.stage != yr::ShaderStage::VERTEX) {
                for(const spirv_cross::Resource& r : res.stage_inputs) {
                    comp.set_name(r.id, "yr_io" + std::to_string(comp.get_decoration(r.id, spv::DecorationLocation)));
                }
            }
            if(layout.stage != yr::ShaderStage::FRAGMENT) {
                for(const spirv_cross::Resource& r : res.stage_outputs) {
                    comp.set_name(r.id, "yr_io" + std::to_string(comp.get_decoration(r.id, spv::DecorationLocation)));
                }
            }

            // 분리형 (텍스처, 샘플러) → 실제로 쓰는 쌍마다 결합 샘플러 하나. 샘플러 없이 쓰는 텍스처(texelFetch)는 가짜 샘플러와 짝짓습니다.
            uint32_t dummy = comp.build_dummy_sampler_for_combined_images();
            comp.build_combined_image_samplers();
            pairs->clear();
            const auto& combined = comp.get_combined_image_samplers();
            for(size_t i = 0; i < combined.size(); ++i) {
                const spirv_cross::CombinedImageSampler& c = combined[i];
                yr::ShaderCombinedPair p{};
                p.textureSet = static_cast<uint8_t>(comp.get_decoration(c.image_id, spv::DecorationDescriptorSet));
                p.textureBinding = static_cast<uint8_t>(comp.get_decoration(c.image_id, spv::DecorationBinding));
                if(dummy && uint32_t(c.sampler_id) == dummy) {
                    p.samplerSet = yr::SHADER_NO_REGISTER;
                    p.samplerBinding = yr::SHADER_NO_REGISTER;
                }
                else {
                    p.samplerSet = static_cast<uint8_t>(comp.get_decoration(c.sampler_id, spv::DecorationDescriptorSet));
                    p.samplerBinding = static_cast<uint8_t>(comp.get_decoration(c.sampler_id, spv::DecorationBinding));
                }
                const spirv_cross::SPIRType& t = comp.get_type_from_variable(c.combined_id);
                p.arraySize = t.array.empty() ? 1 : t.array[0];
                comp.set_name(c.combined_id, combinedName(p).cStr());
                pairs->pushBack(p);
            }

            // GLSL 460: 결합 샘플러의 유닛은 짝의 텍스처 칸으로 정합니다(세트 s 의 텍스처 칸 k → s × SHADER_GL_TEXTURE_SET_STRIDE +
            // 그 세트의 결합 샘플러 수 + k). 쌍 배열은 텍스처 배열 전체라 칸 0 부터입니다. 한 텍스처를 다른 샘플러 둘과 짝지으면
            // 유닛 하나에 샘플러가 둘이 되므로 굽지 않습니다(가짜 샘플러와의 짝은 샘플러를 보지 않으므로 겹쳐도 됨).
            if(!es) {
                for(size_t i = 0; i < pairs->size(); ++i) {
                    const yr::ShaderCombinedPair& p = (*pairs)[i];
                    for(size_t j = 0; j < i; ++j) {
                        const yr::ShaderCombinedPair& q = (*pairs)[j];
                        if(p.textureSet == q.textureSet && p.textureBinding == q.textureBinding && p.samplerSet != yr::SHADER_NO_REGISTER &&
                           q.samplerSet != yr::SHADER_NO_REGISTER && (p.samplerSet != q.samplerSet || p.samplerBinding != q.samplerBinding)) {
                            std::fprintf(stderr, "%s (GLSL 460): 세트 %u 바인딩 %u 의 텍스처를 서로 다른 샘플러 둘과 씁니다. GL 은 텍스처 유닛 하나에 샘플러 하나뿐입니다.\n",
                                         path.cStr(), uint32_t(p.textureSet), uint32_t(p.textureBinding));
                            return false;
                        }
                    }
                    // 입력 첨부(텍스처 판)는 그 세트의 텍스처 칸 뒤 유닛입니다.
                    const yr::ShaderSetLayout& ts = layout.sets[p.textureSet];
                    uint32_t unit = p.textureSet * yr::SHADER_GL_TEXTURE_SET_STRIDE + ts.count[uint32_t(yr::ShaderResourceType::COMBINED_SAMPLER)];
                    // 텍스처 변수가 여럿이면(yr_shader_format.h "바인딩 모델") 그 변수의 첫 원소만큼 뒤입니다.
                    for(const LayoutResource& r : layout.resources) {
                        if(r.set != p.textureSet || r.binding != p.textureBinding) { continue; }
                        if(r.type == yr::ShaderResourceType::INPUT_ATTACHMENT) {
                            unit += ts.count[uint32_t(yr::ShaderResourceType::SAMPLED_TEXTURE)];
                        }
                        else if(r.type == yr::ShaderResourceType::SAMPLED_TEXTURE) {
                            unit += r.elementOffset;
                        }
                    }
                    comp.set_decoration(combined[i].combined_id, spv::DecorationBinding, unit);
                }
            }

            const std::string glsl = comp.compile();
            *out = yr::StringView(glsl.data(), glsl.size());
            return validateGlGlsl(*out, layout.stage, path + (es ? " (ESSL 300)" : " (GLSL 460)"));
        }

        // ------------------------------------------------------------ D3D11·D3D12

        enum class RegisterClass { B, T, S, U };

        bool registerClassOf(yr::ShaderResourceType type, bool readonly, RegisterClass* cls) {
            if(type == yr::ShaderResourceType::STATIC_UBO || type == yr::ShaderResourceType::DYNAMIC_UBO) { *cls = RegisterClass::B; return true; }
            if(type == yr::ShaderResourceType::STATIC_STORAGE || type == yr::ShaderResourceType::DYNAMIC_STORAGE) {
                *cls = readonly ? RegisterClass::T : RegisterClass::U;
                return true;
            }
            // 입력 첨부는 텍스처 판(Texture2D 배열)이라 t 입니다.
            if(type == yr::ShaderResourceType::SAMPLED_TEXTURE || type == yr::ShaderResourceType::INPUT_ATTACHMENT) { *cls = RegisterClass::T; return true; }
            if(type == yr::ShaderResourceType::SAMPLER) { *cls = RegisterClass::S; return true; }
            if(type == yr::ShaderResourceType::STORAGE_TEXTURE) {
                *cls = readonly ? RegisterClass::T : RegisterClass::U;
                return true;
            }
            // 가속 구조는 SRV(RaytracingAccelerationStructure)라 t 입니다. DXIL(D3D12)만 닿습니다(supportedTargets 가 DXBC 를 뺌).
            if(type == yr::ShaderResourceType::ACCELERATION_STRUCTURE) { *cls = RegisterClass::T; return true; }
            // 자원 표(spec-34 IBc)는 크기 없는 Texture2D 배열(SRV)이라 t 이고, 세트를 통째로 차지해 space 안 t0 입니다(DXIL 만 — supportedTargets).
            if(type == yr::ShaderResourceType::TEXTURE_TABLE) { *cls = RegisterClass::T; return true; }
            // 결합 샘플러는 supportedTargets 가 이미 D3D 를 뺐습니다.
            return false;
        }

        /// 레지스터를 매깁니다. D3D11 은 단계 안에서 세트를 이어 평탄화(b0 은 push), D3D12 는 세트마다 0 부터(space = 세트).
        bool assignRegisters(const yr::String& path, bool d3d12, Layout* layout) {
            // D3D11 단계당 한도: 상수 버퍼 14, SRV 128, 샘플러 16, UAV 8(11.0 기준).
            const uint32_t LIMIT[4] = { 14, 128, 16, 8 };
            const char* const CLASS_NAMES = "btsu";
            uint32_t next[4] = { d3d12 ? 0u : yr::SHADER_D3D11_PUSH_REGISTER + 1, 0, 0, 0 };
            for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) {
                if(d3d12) { next[0] = next[1] = next[2] = next[3] = 0; }
                yr::ShaderSetLayout& set = layout->sets[s];
                for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    if(set.count[t] == 0) { continue; }
                    auto type = static_cast<yr::ShaderResourceType>(t);
                    bool readonly = (type == yr::ShaderResourceType::STATIC_STORAGE && (set.readonlyStorage & 1u)) ||
                                    (type == yr::ShaderResourceType::DYNAMIC_STORAGE && (set.readonlyStorage & 2u)) ||
                                    (type == yr::ShaderResourceType::STORAGE_TEXTURE &&
                                     set.storageTextureAccess == static_cast<uint8_t>(yr::ShaderStorageAccess::READ_ONLY));
                    RegisterClass cls;
                    if(!registerClassOf(type, readonly, &cls)) { return false; }
                    uint32_t c = static_cast<uint32_t>(cls);
                    if(next[c] + set.count[t] > (d3d12 ? 255u : LIMIT[c])) {
                        std::fprintf(stderr, "%s: D3D%s 레지스터 %c 가 한도를 넘습니다(%u 개 필요, 한도 %u).\n", path.cStr(), d3d12 ? "12" : "11",
                                     CLASS_NAMES[c], next[c] + set.count[t], d3d12 ? 255u : LIMIT[c]);
                        return false;
                    }
                    (d3d12 ? set.d3d12Register : set.d3d11Register)[t] = static_cast<uint8_t>(next[c]);
                    next[c] += set.count[t];
                }
            }
            return true;
        }

        bool makeHlsl(const yr::String& path, const yr::Array<uint32_t>& spirv, bool d3d12, bool rayQuery, Layout* layout, yr::String* out) {
            if(!assignRegisters(path, d3d12, layout)) { return false; }
            spirv_cross::CompilerHLSL comp(spirv.data(), spirv.size());
            spirv_cross::CompilerHLSL::Options hopts = comp.get_hlsl_options();
            hopts.shader_model = d3d12 ? (rayQuery ? 65 : 60) : 50;
            // 읽기만 하는 저장 텍스처는 SRV(Texture2D)로. 레지스터 매김(assignRegisters 의 t)과 짝입니다.
            hopts.nonwritable_uav_texture_as_srv = true;
            comp.set_hlsl_options(hopts);

            spv::ExecutionModel model = comp.get_execution_model();
            for(const LayoutResource& r : layout->resources) {
                const yr::ShaderSetLayout& set = layout->sets[r.set];
                uint32_t t = static_cast<uint32_t>(r.type);
                spirv_cross::HLSLResourceBinding b;
                b.stage = model;
                b.desc_set = r.set;
                b.binding = r.binding;
                spirv_cross::HLSLResourceBinding::Binding reg;
                reg.register_space = d3d12 ? r.set : 0;
                reg.register_binding = (d3d12 ? set.d3d12Register[t] : set.d3d11Register[t]) + r.elementOffset;   // 변수가 여럿이면 이어서
                b.cbv = b.srv = b.uav = b.sampler = reg;
                comp.add_hlsl_resource_binding(b);
            }
            if(layout->pushId) {
                spirv_cross::HLSLResourceBinding b;
                b.stage = model;
                b.desc_set = spirv_cross::ResourceBindingPushConstantDescriptorSet;
                b.binding = spirv_cross::ResourceBindingPushConstantBinding;
                b.cbv.register_space = d3d12 ? yr::SHADER_D3D12_PUSH_SPACE : 0;
                b.cbv.register_binding = d3d12 ? yr::SHADER_D3D12_PUSH_REGISTER : yr::SHADER_D3D11_PUSH_REGISTER;
                comp.add_hlsl_resource_binding(b);
            }
            const std::string hlsl = comp.compile();
            *out = yr::StringView(hlsl.data(), hlsl.size());
            // 보수적 깊이(layout(depth_less)·depth_greater → SV_DepthLessEqual·SV_DepthGreaterEqual)를 쓰면 FXC·DXC 가 기본 보간
            // (linear)인 SV_Position 입력을 거절합니다. 입력 선언에 noperspective centroid 를 붙입니다(spec-09a RT0 결정 3:
            // MSAA 가장자리 픽셀에서 FragCoord.xy 가 centroid 가 되는 것은 받아들임). FragCoord 를 읽지 않으면 선언이 없어 그대로입니다.
            if(out->find("SV_DepthLessEqual") != yr::String::NPOS || out->find("SV_DepthGreaterEqual") != yr::String::NPOS) {
                const yr::String decl = "float4 gl_FragCoord : SV_Position;";
                size_t at = out->find(decl);
                if(at != yr::String::NPOS) { out->insert(at, "noperspective centroid "); }
            }
            return true;
        }

#if defined(YRSC_HAS_D3D)
        /// sm6 이면 DXC 프로필(rayQuery 면 *_6_5 — #pragma yr_ray_query), 아니면 FXC *_5_0.
        const char* profileOf(yr::ShaderStage stage, bool sm6, bool rayQuery = false) {
            if(stage == yr::ShaderStage::VERTEX) { return sm6 ? (rayQuery ? "vs_6_5" : "vs_6_0") : "vs_5_0"; }
            if(stage == yr::ShaderStage::FRAGMENT) { return sm6 ? (rayQuery ? "ps_6_5" : "ps_6_0") : "ps_5_0"; }
            if(stage == yr::ShaderStage::COMPUTE) { return sm6 ? (rayQuery ? "cs_6_5" : "cs_6_0") : "cs_5_0"; }
            return nullptr;
        }

        bool compileFxc(const yr::String& path, const yr::String& hlsl, yr::ShaderStage stage, yr::Array<uint8_t>* out) {
            ID3DBlob* code = nullptr;
            ID3DBlob* errors = nullptr;
            HRESULT hr = D3DCompile(hlsl.data(), hlsl.size(), path.cStr(), nullptr, nullptr, "main", profileOf(stage, false),
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            bool ok = SUCCEEDED(hr) && code;
            if(!ok) {
                if(errors) { std::fprintf(stderr, "%s", static_cast<const char*>(errors->GetBufferPointer())); }
                std::fprintf(stderr, "%s: FXC 실패(0x%08lX)\n--- HLSL ---\n%s\n", path.cStr(), static_cast<unsigned long>(hr), hlsl.cStr());
            }
            else {
                const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
                out->assign(p, code->GetBufferSize());
            }
            if(code) { code->Release(); }
            if(errors) { errors->Release(); }
            return ok;
        }

        bool compileDxc(const yr::String& path, const yr::String& hlsl, yr::ShaderStage stage, bool rayQuery, yr::Array<uint8_t>* out) {
            IDxcCompiler3* compiler = nullptr;
            if(FAILED(DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), reinterpret_cast<void**>(&compiler)))) {
                std::fprintf(stderr, "%s: DXC(dxcompiler.dll)를 열 수 없습니다. 도구 옆에 dxcompiler.dll·dxil.dll 이 있어야 합니다.\n", path.cStr());
                return false;
            }
            std::wstring profile;
            for(const char* c = profileOf(stage, true, rayQuery); *c; ++c) { profile += static_cast<wchar_t>(*c); }
            LPCWSTR args[] = { L"-E", L"main", L"-T", profile.c_str(), L"-O3", L"-Qstrip_debug", L"-Qstrip_reflect" };
            DxcBuffer source{ hlsl.data(), hlsl.size(), DXC_CP_UTF8 };
            IDxcResult* result = nullptr;
            HRESULT hr = compiler->Compile(&source, args, static_cast<UINT32>(sizeof(args) / sizeof(args[0])), nullptr, __uuidof(IDxcResult),
                                           reinterpret_cast<void**>(&result));
            compiler->Release();
            HRESULT status = E_FAIL;
            if(SUCCEEDED(hr) && result) { result->GetStatus(&status); }

            bool ok = SUCCEEDED(status);
            IDxcBlobUtf8* errors = nullptr;
            if(result) { result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8), reinterpret_cast<void**>(&errors), nullptr); }
            if(!ok) {
                if(errors && errors->GetStringLength()) { std::fprintf(stderr, "%s", errors->GetStringPointer()); }
                std::fprintf(stderr, "%s: DXC 실패\n--- HLSL ---\n%s\n", path.cStr(), hlsl.cStr());
            }
            else {
                IDxcBlob* object = nullptr;
                result->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob), reinterpret_cast<void**>(&object), nullptr);
                if(object) {
                    const uint8_t* p = static_cast<const uint8_t*>(object->GetBufferPointer());
                    out->assign(p, object->GetBufferSize());
                    object->Release();
                }
                // DXIL 컨테이너 머리: 'DXBC' + 16바이트 다이제스트. 다이제스트가 0 이면 dxil.dll 이 서명하지 못한 것입니다.
                bool signedBlob = false;
                if(out->size() >= 20) {
                    for(size_t i = 4; i < 20; ++i) { signedBlob = signedBlob || (*out)[i] != 0; }
                }
                if(!signedBlob) {
                    std::fprintf(stderr, "%s: DXIL 이 서명되지 않았습니다. 도구 옆에 dxil.dll 이 있어야 합니다.\n", path.cStr());
                    ok = false;
                }
            }
            if(errors) { errors->Release(); }
            if(result) { result->Release(); }
            return ok;
        }
#endif

        // ------------------------------------------------------------ WebGPU

        constexpr uint32_t OP_TYPE_POINTER = 32;
        constexpr uint32_t OP_VARIABLE = 59;
        constexpr uint32_t OP_DECORATE = 71;
        constexpr uint32_t OP_TYPE_VOID = 19;
        constexpr uint32_t STORAGE_UNIFORM = 2;
        constexpr uint32_t STORAGE_PUSH_CONSTANT = 9;
        constexpr uint32_t DECORATION_BINDING = 33;
        constexpr uint32_t DECORATION_DESCRIPTOR_SET = 34;

        /// push 상수 변수를 @group(SHADER_WGSL_PUSH_GROUP) @binding(0) 의 uniform 으로 바꿉니다.
        /// PushConstant 포인터 타입을 전부 Uniform 으로 돌리고(같은 꼴 포인터가 둘이어도 SPIR-V 에서 됨) 장식 둘을 더합니다.
        bool pushToUniform(const yr::String& path, yr::Array<uint32_t>* spirv, uint32_t pushId) {
            yr::Array<uint32_t>& w = *spirv;
            size_t insertAt = 0;
            for(size_t i = 5; i < w.size();) {
                uint32_t op = w[i] & 0xFFFF;
                uint32_t len = w[i] >> 16;
                if(len == 0 || i + len > w.size()) {
                    std::fprintf(stderr, "%s: SPIR-V 를 읽다가 망가진 명령을 만났습니다.\n", path.cStr());
                    return false;
                }
                if(op == OP_TYPE_POINTER && w[i + 2] == STORAGE_PUSH_CONSTANT) { w[i + 2] = STORAGE_UNIFORM; }
                if(op == OP_VARIABLE && w[i + 3] == STORAGE_PUSH_CONSTANT) { w[i + 3] = STORAGE_UNIFORM; }
                // 장식은 첫 장식 앞에, 장식이 없으면 첫 타입 선언(OpTypeVoid 는 늘 있음) 앞에 넣습니다.
                if(insertAt == 0 && (op == OP_DECORATE || op == OP_TYPE_VOID)) { insertAt = i; }
                i += len;
            }
            if(insertAt == 0) {
                std::fprintf(stderr, "%s: SPIR-V 에 장식을 넣을 자리를 찾지 못했습니다.\n", path.cStr());
                return false;
            }
            const uint32_t decorations[] = {
                (4u << 16) | OP_DECORATE, pushId, DECORATION_DESCRIPTOR_SET, yr::SHADER_WGSL_PUSH_GROUP,
                (4u << 16) | OP_DECORATE, pushId, DECORATION_BINDING, 0,
            };
            w.insert(w.begin() + static_cast<std::ptrdiff_t>(insertAt), decorations, decorations + sizeof(decorations) / sizeof(decorations[0]));
            return true;
        }

        constexpr uint32_t OP_NAME = 5;
        constexpr uint32_t OP_TYPE_IMAGE = 25;
        constexpr uint32_t OP_TYPE_SAMPLER = 26;
        constexpr uint32_t OP_TYPE_ARRAY = 28;
        constexpr uint32_t OP_CONSTANT = 43;
        constexpr uint32_t OP_LOAD = 61;
        constexpr uint32_t OP_ACCESS_CHAIN = 65;
        constexpr uint32_t OP_IN_BOUNDS_ACCESS_CHAIN = 66;
        constexpr uint32_t STORAGE_UNIFORM_CONSTANT = 0;

        /// WGSL 에서 원소마다 따로 바인딩이 되는 배열(텍스처·샘플러). WebGPU 코어에 디스크립터 배열이 없어 이렇게 풉니다.
        bool splitsInWgsl(const LayoutResource& r) {
            return r.arraySize > 1 && (r.type == yr::ShaderResourceType::SAMPLED_TEXTURE || r.type == yr::ShaderResourceType::SAMPLER ||
                                       r.type == yr::ShaderResourceType::INPUT_ATTACHMENT);
        }

        /// 문자열을 SPIR-V 리터럴 단어로(널 포함, 4바이트 채움).
        void pushString(yr::Array<uint32_t>* w, yr::StringView s) {
            const size_t words = s.size() / 4 + 1;
            const size_t at = w->size();
            w->resize(at + words, 0);
            std::memcpy(w->data() + at, s.data(), s.size());
        }

        /// 텍스처·샘플러 배열 변수를 원소마다 따로 변수로 쪼개고, 모든 리소스의 바인딩을 WGSL 번호로 다시 매깁니다.
        /// WGSL 번호: 세트마다 타입 순서(타이트 팩)대로 원소마다 하나씩 0, 1, 2, … (WebGPU 백엔드의 바인드 그룹 항목과 같은 규칙).
        /// 배열 원소는 상수 번호로만 꺼내야 합니다(OpAccessChain 의 번호가 OpConstant). 꺼낸 포인터는 OpLoad 로만 씁니다.
        bool splitArraysForWgsl(const yr::String& path, yr::Array<uint32_t>* spirv, const Layout& layout) {
            yr::Array<uint32_t>& w = *spirv;
            // 1. WGSL 바인딩 번호(변수 id → 첫 번호)와 쪼갤 변수.
            struct Split {
                uint32_t var;
                uint32_t count;
                uint32_t firstBinding;
                uint32_t elemPtr = 0;          // 원소 포인터 타입
                bool newElemPtr = false;       // 이 배열이 원소 포인터 선언을 원소 타입 바로 뒤에 넣음(있던 것이면 옮김)
                uint32_t varPtr = 0;           // 배열 변수의 포인터 타입
                uint32_t elemType = 0;
                uint32_t arrayType = 0;
                yr::Array<uint32_t> vars;    // 원소 변수 id
                yr::String name;
            };
            yr::Array<yr::Pair<uint32_t, uint32_t>> bindingOf;   // (변수, WGSL 번호)
            yr::Array<Split> splits;
            for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) {
                uint32_t next = 0;
                for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    for(const LayoutResource& r : layout.resources) {
                        if(r.set != s || static_cast<uint32_t>(r.type) != t) { continue; }
                        bindingOf.pushBack({ r.id, next });
                        if(splitsInWgsl(r)) {
                            Split sp{};
                            sp.var = r.id;
                            sp.count = r.arraySize;
                            sp.firstBinding = next;
                            sp.name = r.name.clone();
                            splits.pushBack(std::move(sp));
                        }
                        next += r.arraySize;
                    }
                }
            }
            if(splits.empty()) { return true; }

            // 2. 명령 훑기: 상수·포인터 타입·배열 타입·변수의 포인터 타입.
            yr::Array<yr::Pair<size_t, uint32_t>> instr;   // (시작, 길이)
            for(size_t i = 5; i < w.size();) {
                const uint32_t len = w[i] >> 16;
                if(len == 0 || i + len > w.size()) {
                    std::fprintf(stderr, "%s: SPIR-V 를 읽다가 망가진 명령을 만났습니다.\n", path.cStr());
                    return false;
                }
                instr.pushBack({ i, len });
                i += len;
            }
            auto find = [&](uint32_t op, uint32_t resultWord, uint32_t id) -> const uint32_t* {
                for(const auto& in : instr) {
                    if((w[in.first] & 0xFFFF) == op && in.second > resultWord && w[in.first + resultWord] == id) { return &w[in.first]; }
                }
                return nullptr;
            };
            uint32_t bound = w[3];
            for(Split& sp : splits) {
                const uint32_t* var = find(OP_VARIABLE, 2, sp.var);
                const uint32_t* ptr = var ? find(OP_TYPE_POINTER, 1, var[1]) : nullptr;
                const uint32_t* arr = ptr ? find(OP_TYPE_ARRAY, 1, ptr[3]) : nullptr;
                if(!var || !ptr || !arr || var[3] != STORAGE_UNIFORM_CONSTANT) {
                    std::fprintf(stderr, "%s: '%s' 배열을 WGSL 용으로 쪼개지 못했습니다(변수·타입을 찾지 못함).\n", path.cStr(), sp.name.cStr());
                    return false;
                }
                sp.varPtr = var[1];
                sp.arrayType = arr[1];
                const uint32_t elem = sp.elemType = arr[2];
                // 원소 포인터 타입: 같은 원소 타입의 앞 배열이 정했으면 그것. 아니면 있던 것(glslang 은 꺼낼 때 처음 선언해 배열 변수보다
                // 뒤일 수 있으므로 원소 타입 바로 뒤로 옮김) 또는 새 id. 같은 타입을 두 번 선언하지 않습니다.
                for(const Split& q : splits) {
                    if(&q == &sp) { break; }
                    if(q.elemType == elem) { sp.elemPtr = q.elemPtr; break; }
                }
                if(!sp.elemPtr) {
                    for(const auto& in : instr) {
                        const uint32_t* p = &w[in.first];
                        if((p[0] & 0xFFFF) == OP_TYPE_POINTER && p[2] == STORAGE_UNIFORM_CONSTANT && p[3] == elem) { sp.elemPtr = p[1]; break; }
                    }
                    if(!sp.elemPtr) { sp.elemPtr = bound++; }
                    sp.newElemPtr = true;
                }
                for(uint32_t k = 0; k < sp.count; ++k) { sp.vars.pushBack(bound++); }
            }
            auto splitOf = [&](uint32_t id) -> const Split* {
                for(const Split& sp : splits) { if(sp.var == id) { return &sp; } }
                return nullptr;
            };
            auto constantOf = [&](uint32_t id, uint32_t* value) {
                const uint32_t* c = find(OP_CONSTANT, 2, id);
                if(!c || (c[0] >> 16) != 4) { return false; }
                *value = c[3];
                return true;
            };

            // 3. 다시 쓰기.
            yr::Array<yr::Pair<uint32_t, uint32_t>> chainTo;   // (꺼낸 포인터 id, 원소 변수 id)
            yr::Array<uint32_t> o(w.data(), 5);
            for(const auto& in : instr) {
                const uint32_t* p = &w[in.first];
                const uint32_t op = p[0] & 0xFFFF, len = in.second;
                if(op == OP_NAME && splitOf(p[1])) {
                    const Split& sp = *splitOf(p[1]);
                    for(uint32_t k = 0; k < sp.count; ++k) {
                        const size_t at = o.size();
                        o.pushBack(0);
                        o.pushBack(sp.vars[k]);
                        pushString(&o, sp.name + "_" + yr::String::number(k));
                        o[at] = (static_cast<uint32_t>(o.size() - at) << 16) | OP_NAME;
                    }
                    continue;
                }
                if(op == OP_DECORATE && len >= 3 && splitOf(p[1])) {
                    const Split& sp = *splitOf(p[1]);
                    for(uint32_t k = 0; k < sp.count; ++k) {
                        const size_t at = o.size();
                        o.insert(o.end(), p, p + len);
                        o[at + 1] = sp.vars[k];
                        if(p[2] == DECORATION_BINDING) { o[at + 3] = sp.firstBinding + k; }
                    }
                    continue;
                }
                if(op == OP_DECORATE && len == 4 && p[2] == DECORATION_BINDING) {
                    const size_t at = o.size();
                    o.insert(o.end(), p, p + len);
                    for(const auto& b : bindingOf) { if(b.first == p[1]) { o[at + 3] = b.second; } }
                    continue;
                }
                if(op == OP_TYPE_POINTER || op == OP_TYPE_ARRAY) {
                    // 원소 타입 뒤로 옮긴 원소 포인터, 그리고 쪼갠 배열의 타입·포인터 타입(Tint 는 쓰지 않는 핸들 배열 타입도 거부)은 뺍니다.
                    bool drop = false;
                    for(const Split& sp : splits) {
                        drop = drop || (op == OP_TYPE_POINTER && ((sp.newElemPtr && sp.elemPtr == p[1]) || sp.varPtr == p[1]))
                            || (op == OP_TYPE_ARRAY && sp.arrayType == p[1]);
                    }
                    if(drop) { continue; }
                }
                if(op == OP_TYPE_IMAGE || op == OP_TYPE_SAMPLER) {
                    // 새 원소 포인터 타입은 원소 타입 선언 바로 뒤에(쓰는 변수보다 앞). 같은 원소 포인터는 처음 만든 배열만 넣습니다.
                    o.insert(o.end(), p, p + len);
                    for(const Split& sp : splits) {
                        if(sp.newElemPtr && sp.elemType == p[1]) {
                            const uint32_t ins[] = { (4u << 16) | OP_TYPE_POINTER, sp.elemPtr, STORAGE_UNIFORM_CONSTANT, sp.elemType };
                            o.insert(o.end(), ins, ins + 4);
                        }
                    }
                    continue;
                }
                if(op == OP_VARIABLE && splitOf(p[2])) {
                    const Split& sp = *splitOf(p[2]);
                    for(uint32_t k = 0; k < sp.count; ++k) { const uint32_t ins[] = { (4u << 16) | OP_VARIABLE, sp.elemPtr, sp.vars[k], STORAGE_UNIFORM_CONSTANT }; o.insert(o.end(), ins, ins + 4); }
                    continue;
                }
                if((op == OP_ACCESS_CHAIN || op == OP_IN_BOUNDS_ACCESS_CHAIN) && len >= 4 && splitOf(p[3])) {
                    const Split& sp = *splitOf(p[3]);
                    uint32_t k = 0;
                    if(len != 5 || !constantOf(p[4], &k) || k >= sp.count) {
                        std::fprintf(stderr, "%s: WebGPU 용 WGSL 에서는 '%s' 의 원소를 상수 번호(0~%u)로만 꺼낼 수 있습니다.\n", path.cStr(),
                                     sp.name.cStr(), sp.count - 1);
                        return false;
                    }
                    chainTo.pushBack({ p[2], sp.vars[k] });
                    continue;
                }
                if(op == OP_LOAD && len >= 4) {
                    const size_t at = o.size();
                    o.insert(o.end(), p, p + len);
                    for(const auto& c : chainTo) { if(c.first == p[3]) { o[at + 3] = c.second; } }
                    continue;
                }
                o.insert(o.end(), p, p + len);
            }
            o[3] = bound;
            w.swap(o);
            return true;
        }

        bool makeWgsl(const yr::String& path, const yr::Array<uint32_t>& spirv, const Layout& layout, yr::String* out) {
            yr::Array<uint32_t> input = spirv.clone();
            if(!splitArraysForWgsl(path, &input, layout)) { return false; }
            if(layout.pushId) {
                if(layout.usedSetMask & (1u << yr::SHADER_WGSL_PUSH_GROUP)) {
                    std::fprintf(stderr, "%s: WebGPU 에서는 push 상수가 그룹 %u 을 쓰므로, push 를 쓰는 셰이더는 세트 %u 을 쓸 수 없습니다.\n",
                                 path.cStr(), yr::SHADER_WGSL_PUSH_GROUP, yr::SHADER_WGSL_PUSH_GROUP);
                    return false;
                }
                if(!pushToUniform(path, &input, layout.pushId)) { return false; }
            }
            // Tint 는 보수적 깊이 실행 모드(DepthLess·DepthGreater)를 거절합니다. 표시는 힌트라 지워도 결과 픽셀이 같으므로
            // OpExecutionMode 명령을 빼고 일반 깊이 쓰기(frag_depth)로 굽습니다(spec-09a RT0 결정 4).
            {
                const uint32_t OP_EXECUTION_MODE = 16, MODE_DEPTH_GREATER = 14, MODE_DEPTH_LESS = 15;
                yr::Array<uint32_t> o(input.data(), 5);
                for(size_t i = 5; i < input.size();) {
                    const uint32_t len = input[i] >> 16;
                    if(len == 0 || i + len > input.size()) { o.insert(o.end(), input.begin() + i, input.end()); break; }
                    const bool drop = (input[i] & 0xFFFF) == OP_EXECUTION_MODE && len >= 3 &&
                                      (input[i + 2] == MODE_DEPTH_GREATER || input[i + 2] == MODE_DEPTH_LESS);
                    if(!drop) { o.insert(o.end(), input.begin() + i, input.begin() + i + len); }
                    i += len;
                }
                input.swap(o);
            }
            auto ir = tint::spirv::reader::ReadIR(std::vector<uint32_t>(input.begin(), input.end()));
            if(ir != tint::Success) {
                std::fprintf(stderr, "%s: Tint 가 SPIR-V 를 읽지 못했습니다:\n%s\n", path.cStr(), ir.Failure().reason.c_str());
                return false;
            }
            tint::wgsl::writer::Options options;
            auto result = tint::wgsl::writer::WgslFromIR(ir.Get(), options);
            if(result != tint::Success) {
                std::fprintf(stderr, "%s: Tint 가 WGSL 을 쓰지 못했습니다:\n%s\n", path.cStr(), result.Failure().reason.c_str());
                return false;
            }
            *out = yr::StringView(result->wgsl.data(), result->wgsl.size());

            // samplerShadow 를 선언한 세트: 그 단계에서 쓰지 않아 일반 종류로 적힌 깊이·비교 자리의 선언을 깊이·비교로 고칩니다(쓰면 Tint 가
            // 이미 그렇게 적음). 깊이·비교 자리는 그 세트 텍스처·샘플러의 첫 원소입니다(그림자 아틀라스·비교 샘플러 — 텍스처·샘플러 변수가
            // 여럿인 세트(yr_shader_format.h "바인딩 모델")의 나머지는 그대로). 첫 원소가 깊이로 읽을 수 없는 텍스처면 오류입니다.
            for(uint32_t set = 0; set < yr::SHADER_SET_COUNT; ++set) {
                if(!(layout.comparisonSetMask & (1u << set))) { continue; }
                const yr::ShaderSetLayout& sl = layout.sets[set];
                uint32_t firstTexture = 0, firstSampler = 0;   // WGSL 바인딩(원소마다 하나, 타입 순서)
                for(uint32_t t = 0; t < uint32_t(yr::ShaderResourceType::SAMPLED_TEXTURE); ++t) { firstTexture += sl.count[t]; }
                firstSampler = firstTexture + sl.count[uint32_t(yr::ShaderResourceType::SAMPLED_TEXTURE)];
                const yr::String group = "@group(" + yr::String::number(set) + "u)";
                for(size_t at = out->find(group); at != yr::String::NPOS; at = out->find(group, at + 1)) {
                    const size_t end = out->find(';', at);
                    if(end == yr::String::NPOS) { break; }
                    const size_t colon = out->find(" : ", at);
                    if(colon == yr::String::NPOS || colon > end) { continue; }
                    const size_t bindingAt = out->find("@binding(", at);
                    if(bindingAt == yr::String::NPOS || bindingAt > colon) { continue; }
                    const unsigned long binding = std::strtoul(out->cStr() + bindingAt + 9, nullptr, 10);
                    const yr::String type = out->substr(colon + 3, end - colon - 3);
                    if(binding != firstTexture && binding != firstSampler) { continue; }
                    if(type == "texture_2d<f32>") { out->replace(colon + 3, end - colon - 3, "texture_depth_2d"); }
                    else if(type == "sampler") { out->replace(colon + 3, end - colon - 3, "sampler_comparison"); }
                    else if(!type.startsWith("texture_depth") && type != "sampler_comparison" && type.startsWith("texture")) {
                        std::fprintf(stderr, "%s: 세트 %u 에 samplerShadow 가 있어 텍스처는 깊이로만 읽을 수 있습니다(%s).\n", path.cStr(), set, type.cStr());
                        return false;
                    }
                }
            }

            // 만든 WGSL 을 Tint 의 WGSL 읽기(구문 + 의미 검사)로 다시 읽어 봅니다.
            tint::Source::File file(std::string(path.data(), path.size()) + ".wgsl", std::string(out->data(), out->size()));
            tint::Program program = tint::wgsl::reader::Parse(&file);
            if(!program.IsValid()) {
                std::fprintf(stderr, "%s: 만든 WGSL 이 검사를 통과하지 못했습니다:\n%s\n--- WGSL ---\n%s\n", path.cStr(),
                             program.Diagnostics().Str().c_str(), out->cStr());
                return false;
            }
            return true;
        }
    }

    const char* targetName(yr::ShaderTarget target) {
        uint32_t i = static_cast<uint32_t>(target);
        return i < yr::SHADER_TARGET_COUNT ? TARGET_NAMES[i] : "?";
    }

    bool targetFromName(yr::StringView name, yr::ShaderTarget* target) {
        for(uint32_t i = 0; i < yr::SHADER_TARGET_COUNT; ++i) {
            if(name == TARGET_NAMES[i]) {
                *target = static_cast<yr::ShaderTarget>(i);
                return true;
            }
        }
        return false;
    }

    uint32_t hostTargets() {
        uint32_t mask = bit(yr::ShaderTarget::SPIRV) | bit(yr::ShaderTarget::GLSL) | bit(yr::ShaderTarget::ESSL) | bit(yr::ShaderTarget::WGSL) |
                        bit(yr::ShaderTarget::ESSL_FETCH);
#if defined(YRSC_HAS_D3D)
        mask |= bit(yr::ShaderTarget::DXBC) | bit(yr::ShaderTarget::DXIL);
#endif
        return mask;
    }

    bool buildTargets(const yr::String& path, const TargetSources& src, uint32_t mask, TargetBlobs* out) {
        *out = TargetBlobs{};
        bool ok = true;
        const yr::Array<uint32_t>& spirv = *src.vulkan;
        const yr::Array<uint32_t>& texture = *src.texture;
        Layout* layout = src.textureLayout;

        if(mask & bit(yr::ShaderTarget::SPIRV)) {
            setAbortContext(path + " → SPIR-V 검증");
            if(validateSpirv(spirv, path, src.rayQuery)) {
                auto& b = out->blob[static_cast<uint32_t>(yr::ShaderTarget::SPIRV)];
                b.resize(spirv.size() * 4);
                std::memcpy(b.data(), spirv.data(), b.size());
                out->mask |= bit(yr::ShaderTarget::SPIRV);
            }
            else { ok = false; }
        }

        yr::Array<yr::ShaderCombinedPair> pairs[2];
        bool havePairs[2] = { false, false };
        for(int es = 0; es < 2; ++es) {
            yr::ShaderTarget t = es ? yr::ShaderTarget::ESSL : yr::ShaderTarget::GLSL;
            if(!(mask & bit(t))) { continue; }
            yr::String text;
            setAbortContext(path + (es ? " → ESSL 300" : " → GLSL 460"));
            if(makeGl(path, texture, *layout, es != 0, &text, &pairs[es])) {
                appendText(text, &out->blob[static_cast<uint32_t>(t)]);
                out->mask |= bit(t);
                havePairs[es] = true;
            }
            else { ok = false; }
        }
        if(havePairs[0] && havePairs[1] && (pairs[0].size() != pairs[1].size() ||
           (!pairs[0].empty() && std::memcmp(pairs[0].data(), pairs[1].data(), pairs[0].size() * sizeof(yr::ShaderCombinedPair)) != 0))) {
            std::fprintf(stderr, "%s: GLSL 과 ESSL 의 결합 쌍 표가 다릅니다(도구 버그).\n", path.cStr());
            ok = false;
        }
        out->combinedPairs = (havePairs[0] ? pairs[0] : pairs[1]).clone();

        // ESSL_FETCH: fetch 판에서 만든 ESSL 의 입력 첨부 출력 변수를 inout 으로 고치고 확장을 켭니다. 결합 쌍 표는 ESSL 의 것을 같이 씁니다
        // (입력 첨부의 쌍만 이 판에 없음).
        if(mask & bit(yr::ShaderTarget::ESSL_FETCH)) {
            yr::String text;
            yr::Array<yr::ShaderCombinedPair> fetchPairs;
            setAbortContext(path + " → ESSL 300 framebuffer fetch");
            bool fetchOk = makeGl(path, *src.fetch, *src.fetchLayout, true, &text, &fetchPairs);
            for(uint32_t a = 0; fetchOk && a < yr::SHADER_INPUT_ATTACHMENT_MAX; ++a) {
                if(!((src.inputAttachmentMask >> a) & 1u)) { continue; }
                // 선언 줄: "layout(location = a) out [highp ]vec4 yr_input_attachment_a;" — 정밀도는 기본 정밀도에 따라 붙거나 빠집니다.
                const yr::String name = " yr_input_attachment_" + yr::String::number(a) + ";";
                const size_t named = text.find(name);
                const size_t line = named == yr::String::NPOS ? yr::String::NPOS : text.rfind('\n', named);
                const size_t at = named == yr::String::NPOS ? yr::String::NPOS : text.find(") out ", line == yr::String::NPOS ? 0 : line);
                if(at == yr::String::NPOS || at > named) {
                    std::fprintf(stderr, "%s: fetch 판 ESSL 에서 입력 첨부 %u 의 출력 선언을 찾지 못했습니다(도구 버그).\n--- ESSL ---\n%s\n", path.cStr(), a,
                                 text.cStr());
                    fetchOk = false;
                    break;
                }
                text.insert(at + 2, "in");
            }
            const size_t version = text.find('\n');
            if(fetchOk && (version == yr::String::NPOS || !text.startsWith("#version 300 es"))) {
                std::fprintf(stderr, "%s: fetch 판 ESSL 의 첫 줄이 #version 300 es 가 아닙니다(도구 버그).\n", path.cStr());
                fetchOk = false;
            }
            // 깊이 입력: 자리표시 출력(yr_input_depth_fetch, location 7)의 선언 줄을 지우고 쓰임을 gl_LastFragDepthARM 으로 바꿉니다.
            const bool depthInput = (src.inputAttachmentMask & yr::SHADER_INPUT_DEPTH_BIT) != 0;
            if(fetchOk && depthInput) {
                const yr::String name = "yr_input_depth_fetch";
                const size_t named = text.find(" " + name + ";");
                const size_t begin = named == yr::String::NPOS ? yr::String::NPOS : text.rfind('\n', named);
                const size_t end = named == yr::String::NPOS ? yr::String::NPOS : text.find('\n', named);
                if(begin == yr::String::NPOS || end == yr::String::NPOS || text.substr(begin + 1, 7) != "layout(") {
                    std::fprintf(stderr, "%s: fetch 판 ESSL 에서 깊이 입력 자리표시의 선언을 찾지 못했습니다(도구 버그).\n--- ESSL ---\n%s\n", path.cStr(),
                                 text.cStr());
                    fetchOk = false;
                }
                else {
                    text.erase(begin + 1, end - begin);
                    const yr::String with = "vec4(gl_LastFragDepthARM)";
                    const auto ident = [](char c) { return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
                    size_t at = text.find(name);
                    while(at != yr::String::NPOS) {
                        const bool whole = (at == 0 || !ident(text[at - 1])) && (at + name.size() >= text.size() || !ident(text[at + name.size()]));
                        if(whole) { text.replace(at, name.size(), with); at += with.size(); }
                        else { at += name.size(); }
                        at = text.find(name, at);
                    }
                }
            }
            if(fetchOk) {
                if(depthInput) { text.insert(version + 1, "#extension GL_ARM_shader_framebuffer_fetch_depth_stencil : require\n"); }
                text.insert(version + 1, "#extension GL_EXT_shader_framebuffer_fetch : require\n");
                appendText(text, &out->blob[static_cast<uint32_t>(yr::ShaderTarget::ESSL_FETCH)]);
                out->mask |= bit(yr::ShaderTarget::ESSL_FETCH);
            }
            else { ok = false; }
        }

        for(int d3d12 = 0; d3d12 < 2; ++d3d12) {
            yr::ShaderTarget t = d3d12 ? yr::ShaderTarget::DXIL : yr::ShaderTarget::DXBC;
            if(!(mask & bit(t))) { continue; }
#if defined(YRSC_HAS_D3D)
            yr::String hlsl;
            setAbortContext(path + (d3d12 ? (src.rayQuery ? " → HLSL SM 6.5 / DXC" : " → HLSL SM 6.0 / DXC") : " → HLSL SM 5.0 / FXC"));
            auto& b = out->blob[static_cast<uint32_t>(t)];
            if(makeHlsl(path, texture, d3d12 != 0, src.rayQuery, layout, &hlsl) &&
               (d3d12 ? compileDxc(path, hlsl, layout->stage, src.rayQuery, &b) : compileFxc(path, hlsl, layout->stage, &b))) {
                out->mask |= bit(t);
            }
            else { ok = false; }
#else
            std::fprintf(stderr, "%s: %s 는 Windows 호스트에서만 구울 수 있습니다.\n", path.cStr(), targetName(t));
            ok = false;
#endif
        }

        if(mask & bit(yr::ShaderTarget::WGSL)) {
            yr::String text;
            setAbortContext(path + " → WGSL(Tint)");
            if(makeWgsl(path, texture, *layout, &text)) {
                appendText(text, &out->blob[static_cast<uint32_t>(yr::ShaderTarget::WGSL)]);
                out->mask |= bit(yr::ShaderTarget::WGSL);
            }
            else { ok = false; }
        }
        return ok;
    }
}
