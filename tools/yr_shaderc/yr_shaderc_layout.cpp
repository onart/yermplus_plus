#include "yr_shaderc_layout.h"

#include "../../src/core/yr_algorithm.h"
#include <cstdio>

#include <spirv_cross.hpp>

namespace yrsc {

    namespace {

        const char* const TYPE_NAMES[yr::SHADER_RESOURCE_TYPE_COUNT] = {
            "정적 UBO", "동적 UBO", "결합 샘플러", "입력 첨부", "정적 저장 버퍼", "동적 저장 버퍼", "텍스처", "샘플러", "저장 텍스처", "가속 구조", "자원 표",
        };
        static_assert(sizeof(TYPE_NAMES) / sizeof(TYPE_NAMES[0]) == yr::SHADER_RESOURCE_TYPE_COUNT, "타입 이름");

        constexpr char DYNAMIC_PREFIX[] = "yr_dyn_";

        uint32_t bit(yr::ShaderTarget t) { return 1u << static_cast<uint32_t>(t); }

        bool startsWith(yr::StringView s, const char* prefix) {
            return s.startsWith(prefix);
        }

        /// 변수 하나를 읽어 LayoutResource 로. 배열은 1차원·고정 크기만 받습니다. runtime 이면 크기 없는 배열(자원 표)만 받습니다(개수 1).
        bool readResource(const yr::String& path, const spirv_cross::Compiler& comp, const spirv_cross::Resource& r,
                          yr::ShaderResourceType type, bool block, LayoutResource* out, bool runtime = false) {
            const spirv_cross::SPIRType& t = comp.get_type(r.type_id);
            if(!comp.has_decoration(r.id, spv::DecorationBinding)) {
                std::fprintf(stderr, "%s: '%s' 에 binding 이 없습니다. layout(set = s, binding = b) 를 쓰십시오.\n", path.cStr(), r.name.c_str());
                return false;
            }
            out->id = r.id;
            out->blockTypeId = block ? uint32_t(r.base_type_id) : 0u;
            out->set = comp.get_decoration(r.id, spv::DecorationDescriptorSet);
            out->binding = comp.get_decoration(r.id, spv::DecorationBinding);
            out->type = type;
            out->name = yr::String(r.name.data(), r.name.size());
            out->arraySize = 1;
            if(t.array.size() > 1) {
                std::fprintf(stderr, "%s: '%s' 는 다차원 배열입니다(1차원만 됨).\n", path.cStr(), r.name.c_str());
                return false;
            }
            if(runtime) {
                if(t.array.size() != 1 || !t.array_size_literal[0] || t.array[0] != 0) {
                    std::fprintf(stderr, "%s: '%s' — 자원 표는 크기 없는 배열이어야 합니다(YR_TEXTURE_TABLE 로 선언).\n", path.cStr(), r.name.c_str());
                    return false;
                }
            }
            else if(t.array.size() == 1) {
                if(!t.array_size_literal[0] || t.array[0] == 0) {
                    std::fprintf(stderr, "%s: '%s' 의 배열 크기가 고정 상수가 아닙니다(특수화 상수는 안 됨, 크기 없는 텍스처 배열은 #pragma yr_texture_table + YR_TEXTURE_TABLE 로만).\n",
                                 path.cStr(), r.name.c_str());
                    return false;
                }
                out->arraySize = t.array[0];
            }
            if(out->arraySize > 0xFFFF) {
                std::fprintf(stderr, "%s: '%s' 의 배열이 너무 큽니다.\n", path.cStr(), r.name.c_str());
                return false;
            }
            if(out->set >= yr::SHADER_SET_COUNT) {
                std::fprintf(stderr, "%s: '%s' 의 세트 %u — 세트는 0~%u 만 됩니다.\n", path.cStr(), r.name.c_str(), out->set,
                             yr::SHADER_SET_COUNT - 1);
                return false;
            }
            return true;
        }

        bool rejectAll(const yr::String& path, const spirv_cross::SmallVector<spirv_cross::Resource>& list, const char* what) {
            for(const spirv_cross::Resource& r : list) {
                std::fprintf(stderr, "%s: '%s' — %s 은 아직 지원하지 않습니다.\n", path.cStr(), r.name.c_str(), what);
            }
            return list.empty();
        }

        bool readVertexInputs(const yr::String& path, const spirv_cross::Compiler& comp,
                              const spirv_cross::SmallVector<spirv_cross::Resource>& inputs, Layout* out) {
            for(const spirv_cross::Resource& r : inputs) {
                const spirv_cross::SPIRType& t = comp.get_type(r.type_id);
                uint8_t base;
                if(t.basetype == spirv_cross::SPIRType::Float) { base = static_cast<uint8_t>(yr::ShaderBaseType::FLOAT); }
                else if(t.basetype == spirv_cross::SPIRType::Int) { base = static_cast<uint8_t>(yr::ShaderBaseType::INT); }
                else if(t.basetype == spirv_cross::SPIRType::UInt) { base = static_cast<uint8_t>(yr::ShaderBaseType::UINT); }
                else {
                    std::fprintf(stderr, "%s: 정점 입력 '%s' 의 타입은 float·int·uint 계열만 됩니다.\n", path.cStr(), r.name.c_str());
                    return false;
                }
                uint32_t location = comp.get_decoration(r.id, spv::DecorationLocation);
                uint32_t elements = t.array.empty() ? 1 : t.array[0];
                for(uint32_t e = 0; e < elements; ++e) {
                    for(uint32_t c = 0; c < t.columns; ++c) {
                        yr::ShaderVertexInput v{};
                        v.location = static_cast<uint8_t>(location++);
                        v.components = static_cast<uint8_t>(t.vecsize);
                        v.baseType = base;
                        out->vertexInputs.pushBack(v);
                    }
                }
            }
            yr::sort(out->vertexInputs.begin(), out->vertexInputs.end(),
                      [](const yr::ShaderVertexInput& a, const yr::ShaderVertexInput& b) { return a.location < b.location; });
            return true;
        }

        /// 세트마다 타입당 변수 하나(SAMPLED_TEXTURE·SAMPLER 는 여럿 — 바인딩이 이어짐, yr_shader_format.h "바인딩 모델"), 바인딩은 쓰는
        /// 타입 순서대로, 타입 안에서는 변수 순서대로 0, 1, 2, … 인지 봅니다. 맞으면 세트 레이아웃(원소 수·나눔·저장 정보)을 채우고
        /// 자원마다 타입 안 첫 원소(elementOffset)를 적습니다. 자원은 (세트, 바인딩) 순서로 줄 세웁니다(WGSL 번호 매김이 이 순서를 씀).
        bool checkTightPack(const yr::String& path, Layout* out) {
            bool ok = true;
            yr::stableSort(out->resources.begin(), out->resources.end(), [](const LayoutResource& a, const LayoutResource& b) {
                return a.set != b.set ? a.set < b.set : a.binding < b.binding;
            });
            for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) {
                yr::Array<LayoutResource*> byType[yr::SHADER_RESOURCE_TYPE_COUNT];
                for(LayoutResource& r : out->resources) {
                    if(r.set == s) { byType[static_cast<uint32_t>(r.type)].pushBack(&r); }
                }
                bool setOk = true;
                for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    const bool many = t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE) ||
                                      t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLER);
                    if(byType[t].size() > 1 && !many) {
                        std::fprintf(stderr, "%s: 세트 %u 에 %s 이 둘입니다('%s', '%s'). 이 타입은 세트마다 하나(배열)만 됩니다(여럿은 텍스처·샘플러만).\n",
                                     path.cStr(), s, TYPE_NAMES[t], byType[t][0]->name.cStr(), byType[t][1]->name.cStr());
                        setOk = false;
                    }
                }
                // 자원 표(spec-34 IBc)는 세트를 통째로 차지합니다(바인딩 0, 다른 자원 없음 — 사용자 2026-11-29).
                const uint32_t TABLE = static_cast<uint32_t>(yr::ShaderResourceType::TEXTURE_TABLE);
                if(!byType[TABLE].empty()) {
                    for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                        if(t == TABLE || byType[t].empty()) { continue; }
                        std::fprintf(stderr, "%s: 세트 %u 에 자원 표 '%s' 와 %s '%s' 가 함께 있습니다. 자원 표는 세트를 통째로 차지합니다(다른 자원은 다른 세트로) (table shares a set).\n",
                                     path.cStr(), s, byType[TABLE][0]->name.cStr(), TYPE_NAMES[t], byType[t][0]->name.cStr());
                        setOk = false;
                    }
                }
                if(!setOk) {
                    ok = false;
                    continue;
                }

                bool packed = true;
                uint32_t next = 0;
                for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    for(const LayoutResource* r : byType[t]) {
                        packed = packed && r->binding == next;
                        ++next;
                    }
                }
                if(!packed) {
                    std::fprintf(stderr, "%s: 세트 %u 의 바인딩 번호가 타이트 팩 규칙과 다릅니다. 이래야 합니다:\n", path.cStr(), s);
                    next = 0;
                    for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                        for(const LayoutResource* r : byType[t]) {
                            std::fprintf(stderr, "    %-14s '%s'  binding = %u  (지금 %u)\n", TYPE_NAMES[t], r->name.cStr(), next, r->binding);
                            ++next;
                        }
                    }
                    ok = false;
                    continue;
                }
                for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                    if(byType[t].empty()) { continue; }
                    uint32_t total = 0, splits = 0;
                    for(size_t i = 0; i < byType[t].size(); ++i) {
                        LayoutResource* r = byType[t][i];
                        if(i > 0) {
                            if(total >= yr::SHADER_SPLIT_ELEMENT_MAX) {
                                std::fprintf(stderr, "%s: 세트 %u 의 %s 변수 '%s' 가 원소 %u 에서 시작합니다. 변수가 여럿이면 원소 %u 안에서 시작해야 합니다.\n",
                                             path.cStr(), s, TYPE_NAMES[t], r->name.cStr(), total, yr::SHADER_SPLIT_ELEMENT_MAX);
                                ok = false;
                            }
                            else { splits |= 1u << total; }
                        }
                        r->elementOffset = total;
                        total += r->arraySize;
                    }
                    if(total > 0xFFFF) {
                        std::fprintf(stderr, "%s: 세트 %u 의 %s 원소가 너무 많습니다(%u).\n", path.cStr(), s, TYPE_NAMES[t], total);
                        ok = false;
                        continue;
                    }
                    const LayoutResource* first = byType[t][0];
                    out->sets[s].count[t] = static_cast<uint16_t>(total);
                    out->usedSetMask |= 1u << s;
                    if(t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE)) { out->sets[s].textureSplits = splits; }
                    // 샘플 타입(spec-04r G10c): 세트의 샘플 텍스처·결합 샘플러는 모두 같은 타입이어야 합니다(세트에 한 칸).
                    if(t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE) ||
                       t == static_cast<uint32_t>(yr::ShaderResourceType::COMBINED_SAMPLER)) {
                        const uint32_t other = t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE)
                                                   ? static_cast<uint32_t>(yr::ShaderResourceType::COMBINED_SAMPLER)
                                                   : static_cast<uint32_t>(yr::ShaderResourceType::SAMPLED_TEXTURE);
                        const LayoutResource* base = !byType[other].empty() && other < t ? byType[other][0] : first;
                        for(const LayoutResource* r : byType[t]) {
                            if(r->sampleType != base->sampleType) {
                                std::fprintf(stderr, "%s: 세트 %u 의 '%s' 와 '%s' 의 샘플 타입(sampleType: float·int·uint)이 다릅니다. 한 세트의 텍스처는 샘플 타입이 같아야 합니다"
                                             "(정수 텍스처는 따로 세트에).\n", path.cStr(), s, base->name.cStr(), r->name.cStr());
                                ok = false;
                            }
                        }
                        out->sets[s].sampleType = static_cast<uint8_t>(base->sampleType);
                    }
                    if(t == static_cast<uint32_t>(yr::ShaderResourceType::SAMPLER)) { out->sets[s].samplerSplits = splits; }
                    if(t == static_cast<uint32_t>(yr::ShaderResourceType::STATIC_UBO)) {
                        out->sets[s].staticUboSize = static_cast<uint16_t>(first->blockSize);
                    }
                    if(first->readonly && t == static_cast<uint32_t>(yr::ShaderResourceType::STATIC_STORAGE)) {
                        out->sets[s].readonlyStorage |= 1u;
                    }
                    if(first->readonly && t == static_cast<uint32_t>(yr::ShaderResourceType::DYNAMIC_STORAGE)) {
                        out->sets[s].readonlyStorage |= 2u;
                    }
                    if(t == static_cast<uint32_t>(yr::ShaderResourceType::STORAGE_TEXTURE)) {
                        yr::ShaderStorageAccess access = first->readonly ? yr::ShaderStorageAccess::READ_ONLY
                                                       : first->writeonly ? yr::ShaderStorageAccess::WRITE_ONLY
                                                       : yr::ShaderStorageAccess::READ_WRITE;
                        out->sets[s].storageTextureFormat = static_cast<uint8_t>(first->imageFormat);
                        out->sets[s].storageTextureAccess = static_cast<uint8_t>(access);
                        out->sets[s].storageArray = first->storageArray ? 1u : 0u;
                    }
                }
            }
            return ok;
        }
    }

    bool usesType(const Layout& layout, yr::ShaderResourceType type) {
        for(const LayoutResource& r : layout.resources) {
            if(r.type == type) { return true; }
        }
        return false;
    }

    bool reflectLayout(const yr::String& path, const yr::Array<uint32_t>& spirv, yr::ShaderStage stage, Layout* out, bool checkPack, bool textureTable) {
        *out = Layout{};
        out->stage = stage;
        for(yr::ShaderSetLayout& s : out->sets) {
            yr::fill(s.d3d11Register, s.d3d11Register + sizeof(s.d3d11Register) / sizeof(s.d3d11Register[0]), yr::SHADER_NO_REGISTER);
            yr::fill(s.d3d12Register, s.d3d12Register + sizeof(s.d3d12Register) / sizeof(s.d3d12Register[0]), yr::SHADER_NO_REGISTER);
        }

        spirv_cross::Compiler comp(spirv.data(), spirv.size());
        spirv_cross::ShaderResources res = comp.get_shader_resources();

        bool ok = true;
        ok = rejectAll(path, res.atomic_counters, "원자 카운터") && ok;

        ok = rejectAll(path, res.gl_plain_uniforms, "블록 밖 uniform") && ok;
        ok = rejectAll(path, res.shader_record_buffers, "셰이더 레코드 버퍼") && ok;

        for(const spirv_cross::Resource& r : res.uniform_buffers) {
            const yr::String blockName = comp.get_name(r.base_type_id).c_str();
            auto type = startsWith(blockName, DYNAMIC_PREFIX) ? yr::ShaderResourceType::DYNAMIC_UBO : yr::ShaderResourceType::STATIC_UBO;
            LayoutResource lr;
            ok = readResource(path, comp, r, type, true, &lr) && ok;
            lr.blockSize = static_cast<uint32_t>(comp.get_declared_struct_size(comp.get_type(r.base_type_id)));
            if(type == yr::ShaderResourceType::STATIC_UBO && lr.blockSize > 0xFFFF) {
                std::fprintf(stderr, "%s: 블록 '%s' 가 %u 바이트 — 정적 UBO 는 65535 바이트 이하여야 합니다.\n", path.cStr(), blockName.cStr(), lr.blockSize);
                ok = false;
            }
            out->resources.pushBack(std::move(lr));
        }
        for(const spirv_cross::Resource& r : res.storage_buffers) {
            const yr::String blockName = comp.get_name(r.base_type_id).c_str();
            auto type = startsWith(blockName, DYNAMIC_PREFIX) ? yr::ShaderResourceType::DYNAMIC_STORAGE
                                                              : yr::ShaderResourceType::STATIC_STORAGE;
            LayoutResource lr;
            ok = readResource(path, comp, r, type, true, &lr) && ok;
            lr.readonly = comp.get_buffer_block_flags(r.id).get(spv::DecorationNonWritable);
            out->resources.pushBack(std::move(lr));
        }
        auto readImages = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& list, yr::ShaderResourceType type) {
            for(const spirv_cross::Resource& r : list) {
                if(comp.get_type(r.type_id).image.dim == spv::DimBuffer) {
                    std::fprintf(stderr, "%s: '%s' — 텍셀 버퍼는 아직 지원하지 않습니다.\n", path.cStr(), r.name.c_str());
                    ok = false;
                    continue;
                }
                // 입력 첨부의 텍스처 판(InputVariant::TEXTURE)은 이름 yr_input_attachments 의 texture2D 배열이고, Vulkan 판과 같은 자리라
                // INPUT_ATTACHMENT 로 셉니다.
                const bool input = type == yr::ShaderResourceType::SAMPLED_TEXTURE && r.name == "yr_input_attachments";
                // 자원 표(spec-34 IBc, #pragma yr_texture_table): 크기 없는 texture2D 배열. 표시가 없으면 readResource 가 크기 없는 배열을 거절합니다.
                const spirv_cross::SPIRType& it = comp.get_type(r.type_id);
                const bool table = textureTable && type == yr::ShaderResourceType::SAMPLED_TEXTURE && it.array.size() == 1 && it.array_size_literal[0] &&
                                   it.array[0] == 0;
                if(table && (it.image.dim != spv::Dim2D || it.image.arrayed || it.image.ms || it.image.depth)) {
                    std::fprintf(stderr, "%s: '%s' — 자원 표는 texture2D(2D·배열 아님·다중 표본 아님)만 됩니다.\n", path.cStr(), r.name.c_str());
                    ok = false;
                    continue;
                }
                LayoutResource lr;
                ok = readResource(path, comp, r, input ? yr::ShaderResourceType::INPUT_ATTACHMENT : table ? yr::ShaderResourceType::TEXTURE_TABLE : type,
                                  false, &lr, table) && ok;
                // 샘플 타입(spec-04r G10c): utexture2D = UINT, itexture2D = INT, 나머지(깊이 포함) FLOAT.
                const spirv_cross::SPIRType::BaseType sampled = comp.get_type(comp.get_type(r.type_id).image.type).basetype;
                lr.sampleType = sampled == spirv_cross::SPIRType::UInt ? yr::ShaderBaseType::UINT
                              : sampled == spirv_cross::SPIRType::Int ? yr::ShaderBaseType::INT : yr::ShaderBaseType::FLOAT;
                if(table && lr.sampleType != yr::ShaderBaseType::FLOAT) {
                    std::fprintf(stderr, "%s: '%s' — 자원 표는 float texture2D 만 됩니다(정수 텍스처 표는 없음).\n", path.cStr(), r.name.c_str());
                    ok = false;
                }
                if(lr.sampleType != yr::ShaderBaseType::FLOAT && type == yr::ShaderResourceType::COMBINED_SAMPLER) {
                    std::fprintf(stderr, "%s: '%s' — 정수 결합 샘플러(usampler·isampler)는 안 됩니다. utexture2D·itexture2D 를 texelFetch 로 읽으십시오.\n",
                                 path.cStr(), r.name.c_str());
                    ok = false;
                }
                out->resources.pushBack(std::move(lr));
            }
        };
        readImages(res.sampled_images, yr::ShaderResourceType::COMBINED_SAMPLER);
        readImages(res.separate_images, yr::ShaderResourceType::SAMPLED_TEXTURE);
        for(const spirv_cross::Resource& r : res.separate_samplers) {
            LayoutResource lr;
            ok = readResource(path, comp, r, yr::ShaderResourceType::SAMPLER, false, &lr) && ok;
            out->resources.pushBack(std::move(lr));
        }
        // 저장 텍스처는 2D·2D 배열·3D(다중 표본 아님)만, 포맷 한정자는 엔진 포맷과 맞는 것만 받습니다(3D 는 spec-09b RT3a, 2D 배열은 spec-04r G10).
        for(const spirv_cross::Resource& r : res.storage_images) {
            const spirv_cross::SPIRType& t = comp.get_type(r.type_id);
            if((t.image.dim != spv::Dim2D && t.image.dim != spv::Dim3D) || (t.image.arrayed && t.image.dim != spv::Dim2D) || t.image.ms) {
                std::fprintf(stderr, "%s: '%s' — 저장 텍스처는 image2D·image2DArray·image3D 만 됩니다(큐브·다중 표본·텍셀 버퍼는 안 됨).\n",
                             path.cStr(), r.name.c_str());
                ok = false;
                continue;
            }
            LayoutResource lr;
            ok = readResource(path, comp, r, yr::ShaderResourceType::STORAGE_TEXTURE, false, &lr) && ok;
            lr.storageArray = t.image.arrayed;
            lr.readonly = comp.has_decoration(r.id, spv::DecorationNonWritable);
            lr.writeonly = comp.has_decoration(r.id, spv::DecorationNonReadable);
            if(t.image.format == spv::ImageFormatRgba8) { lr.imageFormat = yr::ShaderImageFormat::RGBA8_UNORM; }
            else if(t.image.format == spv::ImageFormatR8) { lr.imageFormat = yr::ShaderImageFormat::R8_UNORM; }
            else if(t.image.format == spv::ImageFormatRg8) { lr.imageFormat = yr::ShaderImageFormat::RG8_UNORM; }
            else if(t.image.format == spv::ImageFormatRgba16f) { lr.imageFormat = yr::ShaderImageFormat::RGBA16_FLOAT; }
            else if(t.image.format == spv::ImageFormatR32f) { lr.imageFormat = yr::ShaderImageFormat::R32_FLOAT; }
            else if(t.image.format == spv::ImageFormatR32ui) { lr.imageFormat = yr::ShaderImageFormat::R32_UINT; }
            else if(t.image.format == spv::ImageFormatR32i) { lr.imageFormat = yr::ShaderImageFormat::R32_SINT; }
            else if(t.image.format == spv::ImageFormatRg32ui) { lr.imageFormat = yr::ShaderImageFormat::RG32_UINT; }
            else {
                std::fprintf(stderr, "%s: '%s' 의 포맷 한정자 — rgba8·r8·rg8·rgba16f·r32f·r32ui·r32i·rg32ui 중 하나를 layout(...) 에 쓰십시오.\n",
                             path.cStr(), r.name.c_str());
                ok = false;
            }
            if(lr.readonly && lr.writeonly) {
                std::fprintf(stderr, "%s: '%s' 가 readonly 이면서 writeonly 입니다.\n", path.cStr(), r.name.c_str());
                ok = false;
            }
            out->resources.pushBack(std::move(lr));
        }
        // 정수 텍스처는 texelFetch 로만 읽습니다(spec-04r G10c — 정수는 거를 수 없음). 샘플러와 짝지은 쓰임(texture·textureLod·textureGather·
        // textureSize(sampler2D(…)) 등)이 있으면 굽지 않습니다. 짝은 SPIRV-Cross 의 결합 쌍으로 보고, 샘플러 없는 쓰임은 가짜 샘플러와 짝입니다.
        {
            bool anyInteger = false;
            for(const LayoutResource& lr : out->resources) {
                anyInteger = anyInteger || (lr.type == yr::ShaderResourceType::SAMPLED_TEXTURE && lr.sampleType != yr::ShaderBaseType::FLOAT);
            }
            if(anyInteger) {
                spirv_cross::Compiler pairs(spirv.data(), spirv.size());
                const uint32_t dummy = pairs.build_dummy_sampler_for_combined_images();
                pairs.build_combined_image_samplers();
                for(const spirv_cross::CombinedImageSampler& c : pairs.get_combined_image_samplers()) {
                    if(dummy && uint32_t(c.sampler_id) == dummy) { continue; }
                    const spirv_cross::SPIRType& it = pairs.get_type_from_variable(c.image_id);
                    if(pairs.get_type(it.image.type).basetype == spirv_cross::SPIRType::Float) { continue; }
                    std::fprintf(stderr, "%s: 정수 텍스처 '%s' 를 샘플러 '%s' 와 함께 씁니다. 정수 텍스처는 texelFetch(샘플러 없이)로만 읽습니다.\n",
                                 path.cStr(), pairs.get_name(c.image_id).c_str(), pairs.get_name(c.sampler_id).c_str());
                    ok = false;
                }
            }
        }
        for(const spirv_cross::Resource& r : res.subpass_inputs) {
            LayoutResource lr;
            ok = readResource(path, comp, r, yr::ShaderResourceType::INPUT_ATTACHMENT, false, &lr) && ok;
            out->resources.pushBack(std::move(lr));
        }
        // 가속 구조(TLAS)는 ray query 셰이더(#pragma yr_ray_query)만 씁니다. 표시는 main 이 봅니다(대상이 SPIR-V·DXIL 로 좁아짐).
        for(const spirv_cross::Resource& r : res.acceleration_structures) {
            LayoutResource lr;
            ok = readResource(path, comp, r, yr::ShaderResourceType::ACCELERATION_STRUCTURE, false, &lr) && ok;
            out->resources.pushBack(std::move(lr));
        }
        if(!ok) { return false; }

        if(res.push_constant_buffers.size() > 1) {
            std::fprintf(stderr, "%s: push 상수 블록이 둘 이상입니다.\n", path.cStr());
            return false;
        }
        if(!res.push_constant_buffers.empty()) {
            const spirv_cross::Resource& r = res.push_constant_buffers[0];
            out->pushId = r.id;
            out->pushBlockTypeId = r.base_type_id;
            out->pushConstantSize = static_cast<uint32_t>(comp.get_declared_struct_size(comp.get_type(r.base_type_id)));
            if(out->pushConstantSize > yr::SHADER_PUSH_CONSTANT_MAX) {
                std::fprintf(stderr, "%s: push 상수 %u 바이트 — %u 바이트 이하여야 합니다.\n", path.cStr(), out->pushConstantSize,
                             yr::SHADER_PUSH_CONSTANT_MAX);
                return false;
            }
        }

        if(stage == yr::ShaderStage::VERTEX && !readVertexInputs(path, comp, res.stage_inputs, out)) { return false; }
        return !checkPack || checkTightPack(path, out);
    }

    uint32_t supportedTargets(const Layout& layout, yr::Array<yr::String>* why) {
        uint32_t mask = (1u << yr::SHADER_TARGET_COUNT) - 1;
        auto drop = [&](uint32_t bits, const char* reason) {
            if(mask & bits) { why->pushBack(reason); }
            mask &= ~bits;
        };
        const uint32_t D3D = bit(yr::ShaderTarget::DXBC) | bit(yr::ShaderTarget::DXIL);
        const uint32_t GLS = bit(yr::ShaderTarget::GLSL) | bit(yr::ShaderTarget::ESSL);
        const uint32_t ESSL = bit(yr::ShaderTarget::ESSL);
        const uint32_t WGSL = bit(yr::ShaderTarget::WGSL);

        if(layout.stage == yr::ShaderStage::GEOMETRY || layout.stage == yr::ShaderStage::TESS_CONTROL ||
           layout.stage == yr::ShaderStage::TESS_EVALUATION) {
            drop(ESSL, "ESSL 없음: 지오메트리·테셀레이션은 GLES 3.0·WebGL 에 없음");
            drop(D3D, "DXBC·DXIL 없음: SPIRV-Cross 의 HLSL 쓰기가 지오메트리·테셀레이션을 지원하지 않음");
            drop(WGSL, "WGSL 없음: 지오메트리·테셀레이션은 WebGPU 에 없음");
        }
        if(layout.stage == yr::ShaderStage::COMPUTE) {
            drop(ESSL, "ESSL 없음: 컴퓨트는 GLES 3.1 이상(대상은 GLES 3.0·WebGL 2)");
        }
        if(usesType(layout, yr::ShaderResourceType::STATIC_STORAGE) || usesType(layout, yr::ShaderResourceType::DYNAMIC_STORAGE)) {
            drop(ESSL, "ESSL 없음: 저장 버퍼는 GLES 3.1 이상");
        }
        if(usesType(layout, yr::ShaderResourceType::STORAGE_TEXTURE)) {
            drop(ESSL, "ESSL 없음: 저장 텍스처는 GLES 3.1 이상");
        }
        // 입력 첨부: SPIR-V 는 subpassInput, 그 밖은 텍스처 판에서 만들고 ESSL_FETCH 는 fetch 판입니다. 입력 첨부가 없으면 ESSL_FETCH 가 없습니다.
        if(!usesType(layout, yr::ShaderResourceType::INPUT_ATTACHMENT)) {
            mask &= ~bit(yr::ShaderTarget::ESSL_FETCH);
        }
        if(usesType(layout, yr::ShaderResourceType::ACCELERATION_STRUCTURE)) {
            drop(GLS | bit(yr::ShaderTarget::DXBC) | WGSL, "GLSL·ESSL·DXBC·WGSL 없음: 가속 구조는 Vulkan·D3D12 만");
        }
        if(usesType(layout, yr::ShaderResourceType::TEXTURE_TABLE)) {
            drop(GLS | bit(yr::ShaderTarget::DXBC) | WGSL, "GLSL·ESSL·DXBC·WGSL 없음: 자원 표는 Vulkan·D3D12 만(spec-34 IBc)");
        }
        if(usesType(layout, yr::ShaderResourceType::COMBINED_SAMPLER)) {
            drop(D3D | WGSL, "DXBC·DXIL·WGSL 없음: 결합 샘플러는 D3D·WebGPU 에 없음");
        }
        bool samplerArray = false;
        bool otherArray = false;
        for(const LayoutResource& r : layout.resources) {
            samplerArray = samplerArray || (r.type == yr::ShaderResourceType::SAMPLER && r.arraySize > 1);
            // 텍스처·샘플러 배열은 WGSL 에서 원소마다 바인딩으로 풉니다(yr_shaderc_targets.cpp 의 splitArraysForWgsl).
            // 입력 첨부의 텍스처 판도 텍스처 배열이라 같이 풉니다.
            otherArray = otherArray || (r.arraySize > 1 && r.type != yr::ShaderResourceType::SAMPLED_TEXTURE && r.type != yr::ShaderResourceType::SAMPLER &&
                                        r.type != yr::ShaderResourceType::INPUT_ATTACHMENT);
        }
        if(samplerArray) {
            drop(GLS, "GLSL·ESSL 없음: 샘플러 배열은 GL 의 결합 샘플러로 옮길 수 없음(텍스처 배열 + 샘플러 하나는 됨)");
        }
        if(otherArray) {
            drop(WGSL, "WGSL 없음: WebGPU 코어에 디스크립터 배열(binding_array)이 없음(텍스처·샘플러 배열만 원소마다 바인딩으로 풂)");
        }
        return mask;
    }

    bool applyDepthLoads(const yr::String& path, const yr::Array<yr::Pair<uint32_t, uint32_t>>& loads, Layout* layout) {
        for(const auto& load : loads) {
            const LayoutResource* found = nullptr;
            for(const LayoutResource& r : layout->resources) {
                if(r.set == load.first && r.binding == load.second) { found = &r; }
            }
            if(!found) {
                std::fprintf(stderr, "%s: #pragma yr_depth_load(%u, %u) 가 가리키는 자리를 이 단계가 쓰지 않습니다(unused).\n", path.cStr(), load.first, load.second);
                return false;
            }
            if(found->type != yr::ShaderResourceType::SAMPLED_TEXTURE || found->sampleType != yr::ShaderBaseType::FLOAT) {
                std::fprintf(stderr, "%s: #pragma yr_depth_load(%u, %u) 의 '%s' 는 float 샘플 텍스처(float texture2D)여야 합니다.\n", path.cStr(),
                             load.first, load.second, found->name.cStr());
                return false;
            }
            if(found->elementOffset + found->arraySize > yr::SHADER_SPLIT_ELEMENT_MAX) {
                std::fprintf(stderr, "%s: #pragma yr_depth_load(%u, %u) 의 '%s' 원소가 %u 밖입니다.\n", path.cStr(), load.first, load.second,
                             found->name.cStr(), yr::SHADER_SPLIT_ELEMENT_MAX);
                return false;
            }
            for(uint32_t e = 0; e < found->arraySize; ++e) { layout->sets[load.first].depthLoadTextures |= 1u << (found->elementOffset + e); }
        }
        return true;
    }
}
