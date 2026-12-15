// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 asset: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../core/yr_asset_manager.h"
#include "../../core/yr_gfx_resource.h"
#include "../../core/yr_mesh_asset.h"
#include "../../core/yr_texture_asset.h"
#include "../../core/yr_model_asset.h"
#include "../../core/yr_material_asset.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<::yr::AssetDeadline (*)(::yr::Duration, int)>(&::yr::AssetDeadline::afterTime)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<uint32_t (*)(::yr::TextureFormat)>(&::yr::formatBytes)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<uint32_t (*)(::yr::TextureFormat)>(&::yr::formatBlockWidth)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<uint32_t (*)(::yr::TextureFormat)>(&::yr::formatBlockHeight)>::get();
    constexpr ::yr::ScriptThunk YRSA_4 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::TextureFormat)>(&::yr::isCompressedFormat)>::get();
    constexpr ::yr::ScriptThunk YRSA_5 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::TextureFormat)>(&::yr::isDepthFormat)>::get();
    constexpr ::yr::ScriptThunk YRSA_6 = ::yr::scriptapi::Thunk<static_cast<bool (*)(::yr::TextureFormat)>(&::yr::hasStencil)>::get();
    constexpr ::yr::ScriptThunk YRSA_7 = ::yr::scriptapi::Thunk<static_cast<::yr::AlphaBlend (*)()>(&::yr::AlphaBlend::overwrite)>::get();
    constexpr ::yr::ScriptThunk YRSA_8 = ::yr::scriptapi::Thunk<static_cast<::yr::AlphaBlend (*)()>(&::yr::AlphaBlend::normal)>::get();
    constexpr ::yr::ScriptThunk YRSA_9 = ::yr::scriptapi::Thunk<static_cast<::yr::AlphaBlend (*)()>(&::yr::AlphaBlend::pma)>::get();
    constexpr ::yr::ScriptThunk YRSA_10 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Mesh::*)() const>(&::yr::Mesh::isUploaded)>::get();
    constexpr ::yr::ScriptThunk YRSA_11 = ::yr::scriptapi::Thunk<static_cast<::yr::MeshByteLayout (::yr::Mesh::*)() const>(&::yr::Mesh::byteLayout)>::get();
    constexpr ::yr::ScriptThunk YRSA_12 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::UniformBuffer::*)() const>(&::yr::UniformBuffer::isUploaded)>::get();
    constexpr ::yr::ScriptThunk YRSA_13 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::StorageBuffer::*)() const>(&::yr::StorageBuffer::isUploaded)>::get();
    constexpr ::yr::ScriptThunk YRSA_14 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::Texture::*)() const>(&::yr::Texture::width)>::get();
    constexpr ::yr::ScriptThunk YRSA_15 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::Texture::*)() const>(&::yr::Texture::height)>::get();
    constexpr ::yr::ScriptThunk YRSA_16 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::Texture::*)() const>(&::yr::Texture::isUploaded)>::get();
    constexpr ::yr::ScriptThunk YRSA_17 = ::yr::scriptapi::Thunk<static_cast<::yr::Texture (::yr::Texture::*)() const>(&::yr::Texture::stencil)>::get();
    constexpr ::yr::ScriptThunk YRSA_18 = ::yr::scriptapi::Thunk<static_cast<::yr::CopyTargetKind (::yr::CopyTarget::*)() const>(&::yr::CopyTarget::kind)>::get();
    constexpr ::yr::ScriptThunk YRSA_19 = ::yr::scriptapi::Thunk<static_cast<::yr::TextureFormat (::yr::CopyTarget::*)() const>(&::yr::CopyTarget::format)>::get();
    constexpr ::yr::ScriptThunk YRSA_20 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::CopyTarget::*)() const>(&::yr::CopyTarget::width)>::get();
    constexpr ::yr::ScriptThunk YRSA_21 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::CopyTarget::*)() const>(&::yr::CopyTarget::height)>::get();
    constexpr ::yr::ScriptThunk YRSA_22 = ::yr::scriptapi::Thunk<static_cast<::yr::Texture (::yr::CopyTarget::*)() const>(&::yr::CopyTarget::texture)>::get();
    constexpr ::yr::ScriptThunk YRSA_23 = ::yr::scriptapi::Thunk<static_cast<::yr::AccelerationStructureKind (::yr::AccelerationStructure::*)() const>(&::yr::AccelerationStructure::kind)>::get();
    constexpr ::yr::ScriptThunk YRSA_24 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::AccelerationStructure::*)() const>(&::yr::AccelerationStructure::capacity)>::get();
    constexpr ::yr::ScriptThunk YRSA_25 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::AccelerationStructure::*)() const>(&::yr::AccelerationStructure::instanceCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_26 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::AccelerationStructure::*)() const>(&::yr::AccelerationStructure::isBuilt)>::get();
    constexpr ::yr::ScriptThunk YRSA_27 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::TextureTable::*)() const>(&::yr::TextureTable::slotCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_28 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::TextureTable::*)(const ::yr::Texture &)>(&::yr::TextureTable::add)>::get();
    constexpr ::yr::ScriptThunk YRSA_29 = ::yr::scriptapi::Thunk<static_cast<void (::yr::TextureTable::*)(uint32_t, const ::yr::Texture &)>(&::yr::TextureTable::replace)>::get();
    constexpr ::yr::ScriptThunk YRSA_30 = ::yr::scriptapi::Thunk<static_cast<void (::yr::TextureTable::*)(uint32_t)>(&::yr::TextureTable::remove)>::get();
    constexpr ::yr::ScriptThunk YRSA_31 = ::yr::scriptapi::Thunk<static_cast<const ::yr::Mesh & (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::mesh)>::get();
    constexpr ::yr::ScriptThunk YRSA_32 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::hasGpu)>::get();
    constexpr ::yr::ScriptThunk YRSA_33 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::vertexCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_34 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::vertexStride)>::get();
    constexpr ::yr::ScriptThunk YRSA_35 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::indexCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_36 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::indexSize)>::get();
    constexpr ::yr::ScriptThunk YRSA_37 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::positionOffset)>::get();
    constexpr ::yr::ScriptThunk YRSA_38 = ::yr::scriptapi::Thunk<static_cast<::yr::MeshPositionFormat (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::positionFormat)>::get();
    constexpr ::yr::ScriptThunk YRSA_39 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::attributeCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_40 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::MeshAsset::*)(const ::yr::PipelineCreationOptions &) const>(&::yr::MeshAsset::matchesVertexLayout)>::get();
    constexpr ::yr::ScriptThunk YRSA_41 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::materialSlotCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_42 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::partCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_43 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::lodCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_44 = ::yr::scriptapi::Thunk<static_cast<const ::yr::MeshLod & (::yr::MeshAsset::*)(uint32_t) const>(&::yr::MeshAsset::lod)>::get();
    constexpr ::yr::ScriptThunk YRSA_45 = ::yr::scriptapi::Thunk<static_cast<const ::yr::MeshPart & (::yr::MeshAsset::*)(uint32_t, uint32_t) const>(&::yr::MeshAsset::part)>::get();
    constexpr ::yr::ScriptThunk YRSA_46 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::MeshAsset::*)() const>(&::yr::MeshAsset::hasCpuCopy)>::get();
    constexpr ::yr::ScriptThunk YRSA_47 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::ModelAsset::*)() const>(&::yr::ModelAsset::meshCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_48 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ModelMesh & (::yr::ModelAsset::*)(uint32_t) const>(&::yr::ModelAsset::mesh)>::get();
    constexpr ::yr::ScriptThunk YRSA_49 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::ModelAsset::*)() const>(&::yr::ModelAsset::slotCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_50 = ::yr::scriptapi::Thunk<static_cast<const ::yr::String & (::yr::ModelAsset::*)(uint32_t) const>(&::yr::ModelAsset::slotPath)>::get();
    constexpr ::yr::ScriptThunk YRSA_51 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::ModelAsset::*)() const>(&::yr::ModelAsset::nodeCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_52 = ::yr::scriptapi::Thunk<static_cast<const ::yr::ModelNode & (::yr::ModelAsset::*)(uint32_t) const>(&::yr::ModelAsset::node)>::get();
    constexpr ::yr::ScriptThunk YRSA_53 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MaterialAsset::*)() const>(&::yr::MaterialAsset::propertyCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_54 = ::yr::scriptapi::Thunk<static_cast<const ::yr::MaterialProperty & (::yr::MaterialAsset::*)(uint32_t) const>(&::yr::MaterialAsset::property)>::get();
    constexpr ::yr::ScriptThunk YRSA_55 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::MaterialAsset::*)() const>(&::yr::MaterialAsset::textureCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_56 = ::yr::scriptapi::Thunk<static_cast<const ::yr::MaterialTexture & (::yr::MaterialAsset::*)(uint32_t) const>(&::yr::MaterialAsset::texture)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::AssetId", "struct", "", sizeof(::yr::AssetId), alignof(::yr::AssetId), ::yr::scriptapi::TypeOf<::yr::AssetId>::ops(), &::yr::typeId<::yr::AssetId>, ::yr::scriptapi::TypeOf<::yr::AssetId>::flags(false) },
        { "yr::AssetLoadResult", "enum", "", sizeof(::yr::AssetLoadResult), alignof(::yr::AssetLoadResult), ::yr::scriptapi::TypeOf<::yr::AssetLoadResult>::ops(), &::yr::typeId<::yr::AssetLoadResult>, ::yr::scriptapi::TypeOf<::yr::AssetLoadResult>::flags(false) },
        { "yr::AssetReloadReport", "struct", "", sizeof(::yr::AssetReloadReport), alignof(::yr::AssetReloadReport), ::yr::scriptapi::TypeOf<::yr::AssetReloadReport>::ops(), &::yr::typeId<::yr::AssetReloadReport>, ::yr::scriptapi::TypeOf<::yr::AssetReloadReport>::flags(false) },
        { "yr::AssetOrder", "alias", "uint64_t", sizeof(::yr::AssetOrder), alignof(::yr::AssetOrder), ::yr::scriptapi::TypeOf<::yr::AssetOrder>::ops(), &::yr::typeId<::yr::AssetOrder>, ::yr::scriptapi::TypeOf<::yr::AssetOrder>::flags(false) },
        { "yr::AssetDeadline", "struct", "", sizeof(::yr::AssetDeadline), alignof(::yr::AssetDeadline), ::yr::scriptapi::TypeOf<::yr::AssetDeadline>::ops(), &::yr::typeId<::yr::AssetDeadline>, ::yr::scriptapi::TypeOf<::yr::AssetDeadline>::flags(false) },
        { "yr::Blob", "struct", "", sizeof(::yr::Blob), alignof(::yr::Blob), ::yr::scriptapi::TypeOf<::yr::Blob>::ops(), &::yr::typeId<::yr::Blob>, ::yr::scriptapi::TypeOf<::yr::Blob>::flags(false) },
        { "yr::AccelerationStructure", "class", "", sizeof(::yr::AccelerationStructure), alignof(::yr::AccelerationStructure), ::yr::scriptapi::TypeOf<::yr::AccelerationStructure>::ops(), &::yr::typeId<::yr::AccelerationStructure>, ::yr::scriptapi::TypeOf<::yr::AccelerationStructure>::flags(false) },
        { "yr::GfxResult", "enum", "", sizeof(::yr::GfxResult), alignof(::yr::GfxResult), ::yr::scriptapi::TypeOf<::yr::GfxResult>::ops(), &::yr::typeId<::yr::GfxResult>, ::yr::scriptapi::TypeOf<::yr::GfxResult>::flags(false) },
        { "yr::GfxReason", "enum", "", sizeof(::yr::GfxReason), alignof(::yr::GfxReason), ::yr::scriptapi::TypeOf<::yr::GfxReason>::ops(), &::yr::typeId<::yr::GfxReason>, ::yr::scriptapi::TypeOf<::yr::GfxReason>::flags(false) },
        { "yr::GfxLimits", "struct", "", sizeof(::yr::GfxLimits), alignof(::yr::GfxLimits), ::yr::scriptapi::TypeOf<::yr::GfxLimits>::ops(), &::yr::typeId<::yr::GfxLimits>, ::yr::scriptapi::TypeOf<::yr::GfxLimits>::flags(false) },
        { "yr::GfxFeature", "enum", "", sizeof(::yr::GfxFeature), alignof(::yr::GfxFeature), ::yr::scriptapi::TypeOf<::yr::GfxFeature>::ops(), &::yr::typeId<::yr::GfxFeature>, ::yr::scriptapi::TypeOf<::yr::GfxFeature>::flags(false) },
        { "yr::TextureFormat", "enum", "", sizeof(::yr::TextureFormat), alignof(::yr::TextureFormat), ::yr::scriptapi::TypeOf<::yr::TextureFormat>::ops(), &::yr::typeId<::yr::TextureFormat>, ::yr::scriptapi::TypeOf<::yr::TextureFormat>::flags(false) },
        { "yr::FormatUsage", "enum", "", sizeof(::yr::FormatUsage), alignof(::yr::FormatUsage), ::yr::scriptapi::TypeOf<::yr::FormatUsage>::ops(), &::yr::typeId<::yr::FormatUsage>, ::yr::scriptapi::TypeOf<::yr::FormatUsage>::flags(false) },
        { "yr::Topology", "enum", "", sizeof(::yr::Topology), alignof(::yr::Topology), ::yr::scriptapi::TypeOf<::yr::Topology>::ops(), &::yr::typeId<::yr::Topology>, ::yr::scriptapi::TypeOf<::yr::Topology>::flags(false) },
        { "yr::CompareOp", "enum", "", sizeof(::yr::CompareOp), alignof(::yr::CompareOp), ::yr::scriptapi::TypeOf<::yr::CompareOp>::ops(), &::yr::typeId<::yr::CompareOp>, ::yr::scriptapi::TypeOf<::yr::CompareOp>::flags(false) },
        { "yr::StencilOp", "enum", "", sizeof(::yr::StencilOp), alignof(::yr::StencilOp), ::yr::scriptapi::TypeOf<::yr::StencilOp>::ops(), &::yr::typeId<::yr::StencilOp>, ::yr::scriptapi::TypeOf<::yr::StencilOp>::flags(false) },
        { "yr::BlendOperator", "enum", "", sizeof(::yr::BlendOperator), alignof(::yr::BlendOperator), ::yr::scriptapi::TypeOf<::yr::BlendOperator>::ops(), &::yr::typeId<::yr::BlendOperator>, ::yr::scriptapi::TypeOf<::yr::BlendOperator>::flags(false) },
        { "yr::BlendFactor", "enum", "", sizeof(::yr::BlendFactor), alignof(::yr::BlendFactor), ::yr::scriptapi::TypeOf<::yr::BlendFactor>::ops(), &::yr::typeId<::yr::BlendFactor>, ::yr::scriptapi::TypeOf<::yr::BlendFactor>::flags(false) },
        { "yr::Culling", "enum", "", sizeof(::yr::Culling), alignof(::yr::Culling), ::yr::scriptapi::TypeOf<::yr::Culling>::ops(), &::yr::typeId<::yr::Culling>, ::yr::scriptapi::TypeOf<::yr::Culling>::flags(false) },
        { "yr::FrontFace", "enum", "", sizeof(::yr::FrontFace), alignof(::yr::FrontFace), ::yr::scriptapi::TypeOf<::yr::FrontFace>::ops(), &::yr::typeId<::yr::FrontFace>, ::yr::scriptapi::TypeOf<::yr::FrontFace>::flags(false) },
        { "yr::DepthStencilTesting", "struct", "", sizeof(::yr::DepthStencilTesting), alignof(::yr::DepthStencilTesting), ::yr::scriptapi::TypeOf<::yr::DepthStencilTesting>::ops(), &::yr::typeId<::yr::DepthStencilTesting>, ::yr::scriptapi::TypeOf<::yr::DepthStencilTesting>::flags(false) },
        { "yr::AlphaBlend", "struct", "", sizeof(::yr::AlphaBlend), alignof(::yr::AlphaBlend), ::yr::scriptapi::TypeOf<::yr::AlphaBlend>::ops(), &::yr::typeId<::yr::AlphaBlend>, ::yr::scriptapi::TypeOf<::yr::AlphaBlend>::flags(false) },
        { "yr::TargetLayout", "struct", "", sizeof(::yr::TargetLayout), alignof(::yr::TargetLayout), ::yr::scriptapi::TypeOf<::yr::TargetLayout>::ops(), &::yr::typeId<::yr::TargetLayout>, ::yr::scriptapi::TypeOf<::yr::TargetLayout>::flags(false) },
        { "yr::VertexType", "enum", "", sizeof(::yr::VertexType), alignof(::yr::VertexType), ::yr::scriptapi::TypeOf<::yr::VertexType>::ops(), &::yr::typeId<::yr::VertexType>, ::yr::scriptapi::TypeOf<::yr::VertexType>::flags(false) },
        { "yr::VertexAttribute", "struct", "", sizeof(::yr::VertexAttribute), alignof(::yr::VertexAttribute), ::yr::scriptapi::TypeOf<::yr::VertexAttribute>::ops(), &::yr::typeId<::yr::VertexAttribute>, ::yr::scriptapi::TypeOf<::yr::VertexAttribute>::flags(false) },
        { "yr::MeshPositionFormat", "enum", "", sizeof(::yr::MeshPositionFormat), alignof(::yr::MeshPositionFormat), ::yr::scriptapi::TypeOf<::yr::MeshPositionFormat>::ops(), &::yr::typeId<::yr::MeshPositionFormat>, ::yr::scriptapi::TypeOf<::yr::MeshPositionFormat>::flags(false) },
        { "yr::MeshCreationOptions", "struct", "", sizeof(::yr::MeshCreationOptions), alignof(::yr::MeshCreationOptions), ::yr::scriptapi::TypeOf<::yr::MeshCreationOptions>::ops(), &::yr::typeId<::yr::MeshCreationOptions>, ::yr::scriptapi::TypeOf<::yr::MeshCreationOptions>::flags(false) },
        { "yr::MeshByteLayout", "struct", "", sizeof(::yr::MeshByteLayout), alignof(::yr::MeshByteLayout), ::yr::scriptapi::TypeOf<::yr::MeshByteLayout>::ops(), &::yr::typeId<::yr::MeshByteLayout>, ::yr::scriptapi::TypeOf<::yr::MeshByteLayout>::flags(false) },
        { "yr::Mesh", "class", "", sizeof(::yr::Mesh), alignof(::yr::Mesh), ::yr::scriptapi::TypeOf<::yr::Mesh>::ops(), &::yr::typeId<::yr::Mesh>, ::yr::scriptapi::TypeOf<::yr::Mesh>::flags(false) },
        { "yr::UniformBufferCreationOptions", "struct", "", sizeof(::yr::UniformBufferCreationOptions), alignof(::yr::UniformBufferCreationOptions), ::yr::scriptapi::TypeOf<::yr::UniformBufferCreationOptions>::ops(), &::yr::typeId<::yr::UniformBufferCreationOptions>, ::yr::scriptapi::TypeOf<::yr::UniformBufferCreationOptions>::flags(false) },
        { "yr::UniformBuffer", "class", "", sizeof(::yr::UniformBuffer), alignof(::yr::UniformBuffer), ::yr::scriptapi::TypeOf<::yr::UniformBuffer>::ops(), &::yr::typeId<::yr::UniformBuffer>, ::yr::scriptapi::TypeOf<::yr::UniformBuffer>::flags(false) },
        { "yr::StorageBufferCreationOptions", "struct", "", sizeof(::yr::StorageBufferCreationOptions), alignof(::yr::StorageBufferCreationOptions), ::yr::scriptapi::TypeOf<::yr::StorageBufferCreationOptions>::ops(), &::yr::typeId<::yr::StorageBufferCreationOptions>, ::yr::scriptapi::TypeOf<::yr::StorageBufferCreationOptions>::flags(false) },
        { "yr::DrawIndirectArgs", "struct", "", sizeof(::yr::DrawIndirectArgs), alignof(::yr::DrawIndirectArgs), ::yr::scriptapi::TypeOf<::yr::DrawIndirectArgs>::ops(), &::yr::typeId<::yr::DrawIndirectArgs>, ::yr::scriptapi::TypeOf<::yr::DrawIndirectArgs>::flags(false) },
        { "yr::DrawIndexedIndirectArgs", "struct", "", sizeof(::yr::DrawIndexedIndirectArgs), alignof(::yr::DrawIndexedIndirectArgs), ::yr::scriptapi::TypeOf<::yr::DrawIndexedIndirectArgs>::ops(), &::yr::typeId<::yr::DrawIndexedIndirectArgs>, ::yr::scriptapi::TypeOf<::yr::DrawIndexedIndirectArgs>::flags(false) },
        { "yr::DispatchIndirectArgs", "struct", "", sizeof(::yr::DispatchIndirectArgs), alignof(::yr::DispatchIndirectArgs), ::yr::scriptapi::TypeOf<::yr::DispatchIndirectArgs>::ops(), &::yr::typeId<::yr::DispatchIndirectArgs>, ::yr::scriptapi::TypeOf<::yr::DispatchIndirectArgs>::flags(false) },
        { "yr::StorageBuffer", "class", "", sizeof(::yr::StorageBuffer), alignof(::yr::StorageBuffer), ::yr::scriptapi::TypeOf<::yr::StorageBuffer>::ops(), &::yr::typeId<::yr::StorageBuffer>, ::yr::scriptapi::TypeOf<::yr::StorageBuffer>::flags(false) },
        { "yr::Filter", "enum", "", sizeof(::yr::Filter), alignof(::yr::Filter), ::yr::scriptapi::TypeOf<::yr::Filter>::ops(), &::yr::typeId<::yr::Filter>, ::yr::scriptapi::TypeOf<::yr::Filter>::flags(false) },
        { "yr::AddressMode", "enum", "", sizeof(::yr::AddressMode), alignof(::yr::AddressMode), ::yr::scriptapi::TypeOf<::yr::AddressMode>::ops(), &::yr::typeId<::yr::AddressMode>, ::yr::scriptapi::TypeOf<::yr::AddressMode>::flags(false) },
        { "yr::SamplerCreationOptions", "struct", "", sizeof(::yr::SamplerCreationOptions), alignof(::yr::SamplerCreationOptions), ::yr::scriptapi::TypeOf<::yr::SamplerCreationOptions>::ops(), &::yr::typeId<::yr::SamplerCreationOptions>, ::yr::scriptapi::TypeOf<::yr::SamplerCreationOptions>::flags(false) },
        { "yr::Sampler", "class", "", sizeof(::yr::Sampler), alignof(::yr::Sampler), ::yr::scriptapi::TypeOf<::yr::Sampler>::ops(), &::yr::typeId<::yr::Sampler>, ::yr::scriptapi::TypeOf<::yr::Sampler>::flags(false) },
        { "yr::TextureType", "enum", "", sizeof(::yr::TextureType), alignof(::yr::TextureType), ::yr::scriptapi::TypeOf<::yr::TextureType>::ops(), &::yr::typeId<::yr::TextureType>, ::yr::scriptapi::TypeOf<::yr::TextureType>::flags(false) },
        { "yr::TextureCreationOptions", "struct", "", sizeof(::yr::TextureCreationOptions), alignof(::yr::TextureCreationOptions), ::yr::scriptapi::TypeOf<::yr::TextureCreationOptions>::ops(), &::yr::typeId<::yr::TextureCreationOptions>, ::yr::scriptapi::TypeOf<::yr::TextureCreationOptions>::flags(false) },
        { "yr::Texture", "class", "", sizeof(::yr::Texture), alignof(::yr::Texture), ::yr::scriptapi::TypeOf<::yr::Texture>::ops(), &::yr::typeId<::yr::Texture>, ::yr::scriptapi::TypeOf<::yr::Texture>::flags(false) },
        { "yr::CopyTargetKind", "enum", "", sizeof(::yr::CopyTargetKind), alignof(::yr::CopyTargetKind), ::yr::scriptapi::TypeOf<::yr::CopyTargetKind>::ops(), &::yr::typeId<::yr::CopyTargetKind>, ::yr::scriptapi::TypeOf<::yr::CopyTargetKind>::flags(false) },
        { "yr::CopyTarget", "class", "", sizeof(::yr::CopyTarget), alignof(::yr::CopyTarget), ::yr::scriptapi::TypeOf<::yr::CopyTarget>::ops(), &::yr::typeId<::yr::CopyTarget>, ::yr::scriptapi::TypeOf<::yr::CopyTarget>::flags(false) },
        { "yr::ReadbackResult", "struct", "", sizeof(::yr::ReadbackResult), alignof(::yr::ReadbackResult), ::yr::scriptapi::TypeOf<::yr::ReadbackResult>::ops(), &::yr::typeId<::yr::ReadbackResult>, ::yr::scriptapi::TypeOf<::yr::ReadbackResult>::flags(false) },
        { "yr::ReadbackTicket", "struct", "", sizeof(::yr::ReadbackTicket), alignof(::yr::ReadbackTicket), ::yr::scriptapi::TypeOf<::yr::ReadbackTicket>::ops(), &::yr::typeId<::yr::ReadbackTicket>, ::yr::scriptapi::TypeOf<::yr::ReadbackTicket>::flags(false) },
        { "yr::ShaderModuleCreationOptions", "struct", "", sizeof(::yr::ShaderModuleCreationOptions), alignof(::yr::ShaderModuleCreationOptions), ::yr::scriptapi::TypeOf<::yr::ShaderModuleCreationOptions>::ops(), &::yr::typeId<::yr::ShaderModuleCreationOptions>, ::yr::scriptapi::TypeOf<::yr::ShaderModuleCreationOptions>::flags(false) },
        { "yr::ShaderModule", "class", "", sizeof(::yr::ShaderModule), alignof(::yr::ShaderModule), ::yr::scriptapi::TypeOf<::yr::ShaderModule>::ops(), &::yr::typeId<::yr::ShaderModule>, ::yr::scriptapi::TypeOf<::yr::ShaderModule>::flags(false) },
        { "yr::PipelineCreationOptions", "struct", "", sizeof(::yr::PipelineCreationOptions), alignof(::yr::PipelineCreationOptions), ::yr::scriptapi::TypeOf<::yr::PipelineCreationOptions>::ops(), &::yr::typeId<::yr::PipelineCreationOptions>, ::yr::scriptapi::TypeOf<::yr::PipelineCreationOptions>::flags(false) },
        { "yr::Pipeline", "class", "", sizeof(::yr::Pipeline), alignof(::yr::Pipeline), ::yr::scriptapi::TypeOf<::yr::Pipeline>::ops(), &::yr::typeId<::yr::Pipeline>, ::yr::scriptapi::TypeOf<::yr::Pipeline>::flags(false) },
        { "yr::ComputePipelineCreationOptions", "struct", "", sizeof(::yr::ComputePipelineCreationOptions), alignof(::yr::ComputePipelineCreationOptions), ::yr::scriptapi::TypeOf<::yr::ComputePipelineCreationOptions>::ops(), &::yr::typeId<::yr::ComputePipelineCreationOptions>, ::yr::scriptapi::TypeOf<::yr::ComputePipelineCreationOptions>::flags(false) },
        { "yr::ComputePipeline", "class", "", sizeof(::yr::ComputePipeline), alignof(::yr::ComputePipeline), ::yr::scriptapi::TypeOf<::yr::ComputePipeline>::ops(), &::yr::typeId<::yr::ComputePipeline>, ::yr::scriptapi::TypeOf<::yr::ComputePipeline>::flags(false) },
        { "yr::ShaderResourceSetCreationOptions", "struct", "", sizeof(::yr::ShaderResourceSetCreationOptions), alignof(::yr::ShaderResourceSetCreationOptions), ::yr::scriptapi::TypeOf<::yr::ShaderResourceSetCreationOptions>::ops(), &::yr::typeId<::yr::ShaderResourceSetCreationOptions>, ::yr::scriptapi::TypeOf<::yr::ShaderResourceSetCreationOptions>::flags(false) },
        { "yr::ShaderResourceSet", "class", "", sizeof(::yr::ShaderResourceSet), alignof(::yr::ShaderResourceSet), ::yr::scriptapi::TypeOf<::yr::ShaderResourceSet>::ops(), &::yr::typeId<::yr::ShaderResourceSet>, ::yr::scriptapi::TypeOf<::yr::ShaderResourceSet>::flags(false) },
        { "yr::AccelerationStructureKind", "enum", "", sizeof(::yr::AccelerationStructureKind), alignof(::yr::AccelerationStructureKind), ::yr::scriptapi::TypeOf<::yr::AccelerationStructureKind>::ops(), &::yr::typeId<::yr::AccelerationStructureKind>, ::yr::scriptapi::TypeOf<::yr::AccelerationStructureKind>::flags(false) },
        { "yr::BottomLevelCreationOptions", "struct", "", sizeof(::yr::BottomLevelCreationOptions), alignof(::yr::BottomLevelCreationOptions), ::yr::scriptapi::TypeOf<::yr::BottomLevelCreationOptions>::ops(), &::yr::typeId<::yr::BottomLevelCreationOptions>, ::yr::scriptapi::TypeOf<::yr::BottomLevelCreationOptions>::flags(false) },
        { "yr::TopLevelCreationOptions", "struct", "", sizeof(::yr::TopLevelCreationOptions), alignof(::yr::TopLevelCreationOptions), ::yr::scriptapi::TypeOf<::yr::TopLevelCreationOptions>::ops(), &::yr::typeId<::yr::TopLevelCreationOptions>, ::yr::scriptapi::TypeOf<::yr::TopLevelCreationOptions>::flags(false) },
        { "yr::AccelerationInstance", "struct", "", sizeof(::yr::AccelerationInstance), alignof(::yr::AccelerationInstance), ::yr::scriptapi::TypeOf<::yr::AccelerationInstance>::ops(), &::yr::typeId<::yr::AccelerationInstance>, ::yr::scriptapi::TypeOf<::yr::AccelerationInstance>::flags(false) },
        { "yr::TextureTableCreationOptions", "struct", "", sizeof(::yr::TextureTableCreationOptions), alignof(::yr::TextureTableCreationOptions), ::yr::scriptapi::TypeOf<::yr::TextureTableCreationOptions>::ops(), &::yr::typeId<::yr::TextureTableCreationOptions>, ::yr::scriptapi::TypeOf<::yr::TextureTableCreationOptions>::flags(false) },
        { "yr::TextureTable", "class", "", sizeof(::yr::TextureTable), alignof(::yr::TextureTable), ::yr::scriptapi::TypeOf<::yr::TextureTable>::ops(), &::yr::typeId<::yr::TextureTable>, ::yr::scriptapi::TypeOf<::yr::TextureTable>::flags(false) },
        { "yr::UploadBatch", "class", "", sizeof(::yr::UploadBatch), alignof(::yr::UploadBatch), ::yr::scriptapi::TypeOf<::yr::UploadBatch>::ops(), &::yr::typeId<::yr::UploadBatch>, ::yr::scriptapi::TypeOf<::yr::UploadBatch>::flags(false) },
        { "yr::MeshVertexAttribute", "struct", "", sizeof(::yr::MeshVertexAttribute), alignof(::yr::MeshVertexAttribute), ::yr::scriptapi::TypeOf<::yr::MeshVertexAttribute>::ops(), &::yr::typeId<::yr::MeshVertexAttribute>, ::yr::scriptapi::TypeOf<::yr::MeshVertexAttribute>::flags(false) },
        { "yr::MeshPart", "struct", "", sizeof(::yr::MeshPart), alignof(::yr::MeshPart), ::yr::scriptapi::TypeOf<::yr::MeshPart>::ops(), &::yr::typeId<::yr::MeshPart>, ::yr::scriptapi::TypeOf<::yr::MeshPart>::flags(false) },
        { "yr::MeshLod", "struct", "", sizeof(::yr::MeshLod), alignof(::yr::MeshLod), ::yr::scriptapi::TypeOf<::yr::MeshLod>::ops(), &::yr::typeId<::yr::MeshLod>, ::yr::scriptapi::TypeOf<::yr::MeshLod>::flags(false) },
        { "yr::MeshAsset", "class", "", sizeof(::yr::MeshAsset), alignof(::yr::MeshAsset), ::yr::scriptapi::TypeOf<::yr::MeshAsset>::ops(), &::yr::typeId<::yr::MeshAsset>, ::yr::scriptapi::TypeOf<::yr::MeshAsset>::flags(false) },
        { "yr::ModelMesh", "struct", "", sizeof(::yr::ModelMesh), alignof(::yr::ModelMesh), ::yr::scriptapi::TypeOf<::yr::ModelMesh>::ops(), &::yr::typeId<::yr::ModelMesh>, ::yr::scriptapi::TypeOf<::yr::ModelMesh>::flags(false) },
        { "yr::ModelNode", "struct", "", sizeof(::yr::ModelNode), alignof(::yr::ModelNode), ::yr::scriptapi::TypeOf<::yr::ModelNode>::ops(), &::yr::typeId<::yr::ModelNode>, ::yr::scriptapi::TypeOf<::yr::ModelNode>::flags(false) },
        { "yr::ModelAsset", "class", "", sizeof(::yr::ModelAsset), alignof(::yr::ModelAsset), ::yr::scriptapi::TypeOf<::yr::ModelAsset>::ops(), &::yr::typeId<::yr::ModelAsset>, ::yr::scriptapi::TypeOf<::yr::ModelAsset>::flags(false) },
        { "yr::MaterialTexture", "struct", "", sizeof(::yr::MaterialTexture), alignof(::yr::MaterialTexture), ::yr::scriptapi::TypeOf<::yr::MaterialTexture>::ops(), &::yr::typeId<::yr::MaterialTexture>, ::yr::scriptapi::TypeOf<::yr::MaterialTexture>::flags(false) },
        { "yr::MaterialProperty", "struct", "", sizeof(::yr::MaterialProperty), alignof(::yr::MaterialProperty), ::yr::scriptapi::TypeOf<::yr::MaterialProperty>::ops(), &::yr::typeId<::yr::MaterialProperty>, ::yr::scriptapi::TypeOf<::yr::MaterialProperty>::flags(false) },
        { "yr::MaterialAsset", "class", "", sizeof(::yr::MaterialAsset), alignof(::yr::MaterialAsset), ::yr::scriptapi::TypeOf<::yr::MaterialAsset>::ops(), &::yr::typeId<::yr::MaterialAsset>, ::yr::scriptapi::TypeOf<::yr::MaterialAsset>::flags(false) },
        { "yr::AssetRef<MeshAsset>", "class", "", sizeof(::yr::AssetRef<MeshAsset>), alignof(::yr::AssetRef<MeshAsset>), ::yr::scriptapi::TypeOf<::yr::AssetRef<MeshAsset>>::ops(), &::yr::typeId<::yr::AssetRef<MeshAsset>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<MeshAsset>>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::AssetId", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AssetId*>(o)->path)); } },
        { "yr::AssetDeadline", "time", "Duration", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AssetDeadline*>(o)->time)); } },
        { "yr::AssetDeadline", "priority", "int", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AssetDeadline*>(o)->priority)); } },
        { "yr::GfxLimits", "maxUniformBufferBinding", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxUniformBufferBinding)); } },
        { "yr::GfxLimits", "minStorageBufferOffsetAlignment", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->minStorageBufferOffsetAlignment)); } },
        { "yr::GfxLimits", "minUniformBufferOffsetAlignment", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->minUniformBufferOffsetAlignment)); } },
        { "yr::GfxLimits", "maxTexture2D", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTexture2D)); } },
        { "yr::GfxLimits", "maxTexture3D", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTexture3D)); } },
        { "yr::GfxLimits", "maxTextureCube", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTextureCube)); } },
        { "yr::GfxLimits", "maxTextureArrayLayers", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTextureArrayLayers)); } },
        { "yr::GfxLimits", "maxTargetWidth", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTargetWidth)); } },
        { "yr::GfxLimits", "maxTargetHeight", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTargetHeight)); } },
        { "yr::GfxLimits", "colorSampleCounts", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->colorSampleCounts)); } },
        { "yr::GfxLimits", "depthSampleCounts", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->depthSampleCounts)); } },
        { "yr::GfxLimits", "maxWorkgroupInvocations", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxWorkgroupInvocations)); } },
        { "yr::GfxLimits", "maxWorkgroupSharedBytes", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxWorkgroupSharedBytes)); } },
        { "yr::GfxLimits", "maxAnisotropy", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxAnisotropy)); } },
        { "yr::GfxLimits", "maxVertexAttributes", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxVertexAttributes)); } },
        { "yr::GfxLimits", "maxVertexStride", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxVertexStride)); } },
        { "yr::GfxLimits", "maxAccelInstances", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxAccelInstances)); } },
        { "yr::GfxLimits", "maxDrawIndirectCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxDrawIndirectCount)); } },
        { "yr::GfxLimits", "maxTextureTableSlots", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GfxLimits*>(o)->maxTextureTableSlots)); } },
        { "yr::DepthStencilTesting", "comparison", "CompareOp", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->comparison)); } },
        { "yr::DepthStencilTesting", "depthTest", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->depthTest)); } },
        { "yr::DepthStencilTesting", "depthWrite", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->depthWrite)); } },
        { "yr::DepthStencilTesting", "depthBiasConstant", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->depthBiasConstant)); } },
        { "yr::DepthStencilTesting", "depthBiasSlope", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->depthBiasSlope)); } },
        { "yr::DepthStencilTesting", "depthBiasClamp", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->depthBiasClamp)); } },
        { "yr::DepthStencilTesting", "stencilTest", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DepthStencilTesting*>(o)->stencilTest)); } },
        { "yr::AlphaBlend", "colorOp", "BlendOperator", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->colorOp)); } },
        { "yr::AlphaBlend", "alphaOp", "BlendOperator", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->alphaOp)); } },
        { "yr::AlphaBlend", "srcColorFactor", "BlendFactor", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->srcColorFactor)); } },
        { "yr::AlphaBlend", "dstColorFactor", "BlendFactor", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->dstColorFactor)); } },
        { "yr::AlphaBlend", "srcAlphaFactor", "BlendFactor", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->srcAlphaFactor)); } },
        { "yr::AlphaBlend", "dstAlphaFactor", "BlendFactor", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AlphaBlend*>(o)->dstAlphaFactor)); } },
        { "yr::TargetLayout", "depthStencil", "TextureFormat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TargetLayout*>(o)->depthStencil)); } },
        { "yr::TargetLayout", "samples", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TargetLayout*>(o)->samples)); } },
        { "yr::TargetLayout", "subpass", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TargetLayout*>(o)->subpass)); } },
        { "yr::TargetLayout", "chain", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TargetLayout*>(o)->chain)); } },
        { "yr::VertexAttribute", "location", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::VertexAttribute*>(o)->location)); } },
        { "yr::VertexAttribute", "offset", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::VertexAttribute*>(o)->offset)); } },
        { "yr::VertexAttribute", "components", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::VertexAttribute*>(o)->components)); } },
        { "yr::VertexAttribute", "type", "VertexType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::VertexAttribute*>(o)->type)); } },
        { "yr::VertexAttribute", "normalized", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::VertexAttribute*>(o)->normalized)); } },
        { "yr::MeshCreationOptions", "vertexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->vertexCount)); } },
        { "yr::MeshCreationOptions", "vertexStride", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->vertexStride)); } },
        { "yr::MeshCreationOptions", "indexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->indexCount)); } },
        { "yr::MeshCreationOptions", "indexSize", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->indexSize)); } },
        { "yr::MeshCreationOptions", "fixed", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->fixed)); } },
        { "yr::MeshCreationOptions", "positionOffset", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->positionOffset)); } },
        { "yr::MeshCreationOptions", "positionFormat", "MeshPositionFormat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCreationOptions*>(o)->positionFormat)); } },
        { "yr::MeshByteLayout", "vertexStride", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->vertexStride)); } },
        { "yr::MeshByteLayout", "vertexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->vertexCount)); } },
        { "yr::MeshByteLayout", "indexOffset", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->indexOffset)); } },
        { "yr::MeshByteLayout", "indexSize", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->indexSize)); } },
        { "yr::MeshByteLayout", "indexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->indexCount)); } },
        { "yr::MeshByteLayout", "positionOffset", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->positionOffset)); } },
        { "yr::MeshByteLayout", "positionFormat", "MeshPositionFormat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->positionFormat)); } },
        { "yr::MeshByteLayout", "size", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshByteLayout*>(o)->size)); } },
        { "yr::UniformBufferCreationOptions", "size", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::UniformBufferCreationOptions*>(o)->size)); } },
        { "yr::UniformBufferCreationOptions", "count", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::UniformBufferCreationOptions*>(o)->count)); } },
        { "yr::UniformBufferCreationOptions", "dynamic", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::UniformBufferCreationOptions*>(o)->dynamic)); } },
        { "yr::UniformBufferCreationOptions", "fixed", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::UniformBufferCreationOptions*>(o)->fixed)); } },
        { "yr::StorageBufferCreationOptions", "size", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->size)); } },
        { "yr::StorageBufferCreationOptions", "count", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->count)); } },
        { "yr::StorageBufferCreationOptions", "dynamic", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->dynamic)); } },
        { "yr::StorageBufferCreationOptions", "writable", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->writable)); } },
        { "yr::StorageBufferCreationOptions", "fixed", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->fixed)); } },
        { "yr::StorageBufferCreationOptions", "indirect", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::StorageBufferCreationOptions*>(o)->indirect)); } },
        { "yr::DrawIndirectArgs", "vertexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndirectArgs*>(o)->vertexCount)); } },
        { "yr::DrawIndirectArgs", "instanceCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndirectArgs*>(o)->instanceCount)); } },
        { "yr::DrawIndirectArgs", "firstVertex", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndirectArgs*>(o)->firstVertex)); } },
        { "yr::DrawIndirectArgs", "firstInstance", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndirectArgs*>(o)->firstInstance)); } },
        { "yr::DrawIndexedIndirectArgs", "indexCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndexedIndirectArgs*>(o)->indexCount)); } },
        { "yr::DrawIndexedIndirectArgs", "instanceCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndexedIndirectArgs*>(o)->instanceCount)); } },
        { "yr::DrawIndexedIndirectArgs", "firstIndex", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndexedIndirectArgs*>(o)->firstIndex)); } },
        { "yr::DrawIndexedIndirectArgs", "vertexOffset", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndexedIndirectArgs*>(o)->vertexOffset)); } },
        { "yr::DrawIndexedIndirectArgs", "firstInstance", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DrawIndexedIndirectArgs*>(o)->firstInstance)); } },
        { "yr::DispatchIndirectArgs", "x", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DispatchIndirectArgs*>(o)->x)); } },
        { "yr::DispatchIndirectArgs", "y", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DispatchIndirectArgs*>(o)->y)); } },
        { "yr::DispatchIndirectArgs", "z", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::DispatchIndirectArgs*>(o)->z)); } },
        { "yr::SamplerCreationOptions", "magFilter", "Filter", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->magFilter)); } },
        { "yr::SamplerCreationOptions", "minFilter", "Filter", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->minFilter)); } },
        { "yr::SamplerCreationOptions", "mipFilter", "Filter", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->mipFilter)); } },
        { "yr::SamplerCreationOptions", "addressU", "AddressMode", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->addressU)); } },
        { "yr::SamplerCreationOptions", "addressV", "AddressMode", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->addressV)); } },
        { "yr::SamplerCreationOptions", "addressW", "AddressMode", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->addressW)); } },
        { "yr::SamplerCreationOptions", "maxAnisotropy", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->maxAnisotropy)); } },
        { "yr::SamplerCreationOptions", "minLod", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->minLod)); } },
        { "yr::SamplerCreationOptions", "maxLod", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->maxLod)); } },
        { "yr::SamplerCreationOptions", "compare", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->compare)); } },
        { "yr::SamplerCreationOptions", "compareOp", "CompareOp", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SamplerCreationOptions*>(o)->compareOp)); } },
        { "yr::TextureCreationOptions", "type", "TextureType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->type)); } },
        { "yr::TextureCreationOptions", "format", "TextureFormat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->format)); } },
        { "yr::TextureCreationOptions", "width", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->width)); } },
        { "yr::TextureCreationOptions", "height", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->height)); } },
        { "yr::TextureCreationOptions", "mipLevels", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->mipLevels)); } },
        { "yr::TextureCreationOptions", "arrayLayers", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->arrayLayers)); } },
        { "yr::TextureCreationOptions", "depth", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->depth)); } },
        { "yr::TextureCreationOptions", "defaultSampler", "Sampler", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->defaultSampler)); } },
        { "yr::TextureCreationOptions", "storage", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->storage)); } },
        { "yr::TextureCreationOptions", "renderTarget", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->renderTarget)); } },
        { "yr::TextureCreationOptions", "generateMips", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->generateMips)); } },
        { "yr::TextureCreationOptions", "updatable", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->updatable)); } },
        { "yr::TextureCreationOptions", "stencilSampledAfter", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureCreationOptions*>(o)->stencilSampledAfter)); } },
        { "yr::ReadbackResult", "result", "GfxResult", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ReadbackResult*>(o)->result)); } },
        { "yr::ReadbackResult", "format", "TextureFormat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ReadbackResult*>(o)->format)); } },
        { "yr::ReadbackResult", "width", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ReadbackResult*>(o)->width)); } },
        { "yr::ReadbackResult", "height", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ReadbackResult*>(o)->height)); } },
        { "yr::ReadbackResult", "rowBytes", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ReadbackResult*>(o)->rowBytes)); } },
        { "yr::PipelineCreationOptions", "vertexAttributes", "const VertexAttribute *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->vertexAttributes)); } },
        { "yr::PipelineCreationOptions", "vertexAttributeCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->vertexAttributeCount)); } },
        { "yr::PipelineCreationOptions", "vertexStride", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->vertexStride)); } },
        { "yr::PipelineCreationOptions", "instanceAttributes", "const VertexAttribute *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->instanceAttributes)); } },
        { "yr::PipelineCreationOptions", "instanceAttributeCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->instanceAttributeCount)); } },
        { "yr::PipelineCreationOptions", "instanceStride", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->instanceStride)); } },
        { "yr::PipelineCreationOptions", "vertexShader", "const ShaderModule *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->vertexShader)); } },
        { "yr::PipelineCreationOptions", "fragmentShader", "const ShaderModule *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->fragmentShader)); } },
        { "yr::PipelineCreationOptions", "topology", "Topology", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->topology)); } },
        { "yr::PipelineCreationOptions", "depthStencil", "DepthStencilTesting", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->depthStencil)); } },
        { "yr::PipelineCreationOptions", "cullMode", "Culling", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->cullMode)); } },
        { "yr::PipelineCreationOptions", "frontFace", "FrontFace", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->frontFace)); } },
        { "yr::PipelineCreationOptions", "alphaToCoverage", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->alphaToCoverage)); } },
        { "yr::PipelineCreationOptions", "targets", "TargetLayout", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PipelineCreationOptions*>(o)->targets)); } },
        { "yr::ComputePipelineCreationOptions", "computeShader", "const ShaderModule *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ComputePipelineCreationOptions*>(o)->computeShader)); } },
        { "yr::ShaderResourceSetCreationOptions", "shader", "const ShaderModule *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->shader)); } },
        { "yr::ShaderResourceSetCreationOptions", "set", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->set)); } },
        { "yr::ShaderResourceSetCreationOptions", "uniformBufferCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->uniformBufferCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "dynamicUniformBufferCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->dynamicUniformBufferCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "textureCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->textureCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "samplerCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->samplerCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "storageBufferCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->storageBufferCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "dynamicStorageBufferCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->dynamicStorageBufferCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "storageTextureCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->storageTextureCount)); } },
        { "yr::ShaderResourceSetCreationOptions", "inputSubpass", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->inputSubpass)); } },
        { "yr::ShaderResourceSetCreationOptions", "accelerationStructureCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ShaderResourceSetCreationOptions*>(o)->accelerationStructureCount)); } },
        { "yr::BottomLevelCreationOptions", "first", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BottomLevelCreationOptions*>(o)->first)); } },
        { "yr::BottomLevelCreationOptions", "count", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BottomLevelCreationOptions*>(o)->count)); } },
        { "yr::TopLevelCreationOptions", "preferFastTrace", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TopLevelCreationOptions*>(o)->preferFastTrace)); } },
        { "yr::AccelerationInstance", "customIndex", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AccelerationInstance*>(o)->customIndex)); } },
        { "yr::AccelerationInstance", "bottomLevel", "const AccelerationStructure *", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::AccelerationInstance*>(o)->bottomLevel)); } },
        { "yr::TextureTableCreationOptions", "slotCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TextureTableCreationOptions*>(o)->slotCount)); } },
        { "yr::MeshVertexAttribute", "type", "VertexType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshVertexAttribute*>(o)->type)); } },
        { "yr::MeshVertexAttribute", "components", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshVertexAttribute*>(o)->components)); } },
        { "yr::MeshVertexAttribute", "normalized", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshVertexAttribute*>(o)->normalized)); } },
        { "yr::MeshVertexAttribute", "offset", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshVertexAttribute*>(o)->offset)); } },
        { "yr::MeshPart", "first", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshPart*>(o)->first)); } },
        { "yr::MeshPart", "count", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshPart*>(o)->count)); } },
        { "yr::MeshPart", "materialSlot", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshPart*>(o)->materialSlot)); } },
        { "yr::MeshLod", "error", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshLod*>(o)->error)); } },
        { "yr::ModelMesh", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelMesh*>(o)->path)); } },
        { "yr::ModelMesh", "firstSlot", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelMesh*>(o)->firstSlot)); } },
        { "yr::ModelMesh", "slotCount", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelMesh*>(o)->slotCount)); } },
        { "yr::ModelNode", "name", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelNode*>(o)->name)); } },
        { "yr::ModelNode", "parent", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelNode*>(o)->parent)); } },
        { "yr::ModelNode", "mesh", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ModelNode*>(o)->mesh)); } },
        { "yr::MaterialTexture", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->path)); } },
        { "yr::MaterialTexture", "source", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->source)); } },
        { "yr::MaterialTexture", "baked", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->baked)); } },
        { "yr::MaterialTexture", "srgb", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->srgb)); } },
        { "yr::MaterialTexture", "transform", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->transform)); } },
        { "yr::MaterialTexture", "texCoord", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->texCoord)); } },
        { "yr::MaterialTexture", "magFilter", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->magFilter)); } },
        { "yr::MaterialTexture", "minFilter", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->minFilter)); } },
        { "yr::MaterialTexture", "wrapS", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->wrapS)); } },
        { "yr::MaterialTexture", "wrapT", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->wrapT)); } },
        { "yr::MaterialTexture", "rotation", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->rotation)); } },
        { "yr::MaterialTexture", "transformTexCoord", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialTexture*>(o)->transformTexCoord)); } },
        { "yr::MaterialProperty", "key", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialProperty*>(o)->key)); } },
        { "yr::MaterialProperty", "integer", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialProperty*>(o)->integer)); } },
        { "yr::MaterialProperty", "text", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialProperty*>(o)->text)); } },
        { "yr::MaterialProperty", "texture", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MaterialProperty*>(o)->texture)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "yr::AssetDeadline", "afterTime", "AssetDeadline (Duration, int)", ::yr::YRSA_0, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "", "yr::formatBytes", "uint32_t (TextureFormat)", ::yr::YRSA_1, uint8_t(0 | 0) },
        { "", "yr::formatBlockWidth", "uint32_t (TextureFormat)", ::yr::YRSA_2, uint8_t(0 | 0) },
        { "", "yr::formatBlockHeight", "uint32_t (TextureFormat)", ::yr::YRSA_3, uint8_t(0 | 0) },
        { "", "yr::isCompressedFormat", "bool (TextureFormat)", ::yr::YRSA_4, uint8_t(0 | 0) },
        { "", "yr::isDepthFormat", "bool (TextureFormat)", ::yr::YRSA_5, uint8_t(0 | 0) },
        { "", "yr::hasStencil", "bool (TextureFormat)", ::yr::YRSA_6, uint8_t(0 | 0) },
        { "yr::AlphaBlend", "overwrite", "AlphaBlend ()", ::yr::YRSA_7, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::AlphaBlend", "normal", "AlphaBlend ()", ::yr::YRSA_8, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::AlphaBlend", "pma", "AlphaBlend ()", ::yr::YRSA_9, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::Mesh", "isUploaded", "bool () const", ::yr::YRSA_10, uint8_t(0 | 0) },
        { "yr::Mesh", "byteLayout", "MeshByteLayout () const", ::yr::YRSA_11, uint8_t(0 | 0) },
        { "yr::UniformBuffer", "isUploaded", "bool () const", ::yr::YRSA_12, uint8_t(0 | 0) },
        { "yr::StorageBuffer", "isUploaded", "bool () const", ::yr::YRSA_13, uint8_t(0 | 0) },
        { "yr::Texture", "width", "uint32_t () const", ::yr::YRSA_14, uint8_t(0 | 0) },
        { "yr::Texture", "height", "uint32_t () const", ::yr::YRSA_15, uint8_t(0 | 0) },
        { "yr::Texture", "isUploaded", "bool () const", ::yr::YRSA_16, uint8_t(0 | 0) },
        { "yr::Texture", "stencil", "Texture () const", ::yr::YRSA_17, uint8_t(0 | 0) },
        { "yr::CopyTarget", "kind", "CopyTargetKind () const", ::yr::YRSA_18, uint8_t(0 | 0) },
        { "yr::CopyTarget", "format", "TextureFormat () const", ::yr::YRSA_19, uint8_t(0 | 0) },
        { "yr::CopyTarget", "width", "uint32_t () const", ::yr::YRSA_20, uint8_t(0 | 0) },
        { "yr::CopyTarget", "height", "uint32_t () const", ::yr::YRSA_21, uint8_t(0 | 0) },
        { "yr::CopyTarget", "texture", "Texture () const", ::yr::YRSA_22, uint8_t(0 | 0) },
        { "yr::AccelerationStructure", "kind", "AccelerationStructureKind () const", ::yr::YRSA_23, uint8_t(0 | 0) },
        { "yr::AccelerationStructure", "capacity", "uint32_t () const", ::yr::YRSA_24, uint8_t(0 | 0) },
        { "yr::AccelerationStructure", "instanceCount", "uint32_t () const", ::yr::YRSA_25, uint8_t(0 | 0) },
        { "yr::AccelerationStructure", "isBuilt", "bool () const", ::yr::YRSA_26, uint8_t(0 | 0) },
        { "yr::TextureTable", "slotCount", "uint32_t () const", ::yr::YRSA_27, uint8_t(0 | 0) },
        { "yr::TextureTable", "add", "uint32_t (const Texture &)", ::yr::YRSA_28, uint8_t(0 | 0) },
        { "yr::TextureTable", "replace", "void (uint32_t, const Texture &)", ::yr::YRSA_29, uint8_t(0 | 0) },
        { "yr::TextureTable", "remove", "void (uint32_t)", ::yr::YRSA_30, uint8_t(0 | 0) },
        { "yr::MeshAsset", "mesh", "const Mesh &() const noexcept", ::yr::YRSA_31, uint8_t(0 | 0) },
        { "yr::MeshAsset", "hasGpu", "bool () const noexcept", ::yr::YRSA_32, uint8_t(0 | 0) },
        { "yr::MeshAsset", "vertexCount", "uint32_t () const noexcept", ::yr::YRSA_33, uint8_t(0 | 0) },
        { "yr::MeshAsset", "vertexStride", "uint32_t () const noexcept", ::yr::YRSA_34, uint8_t(0 | 0) },
        { "yr::MeshAsset", "indexCount", "uint32_t () const noexcept", ::yr::YRSA_35, uint8_t(0 | 0) },
        { "yr::MeshAsset", "indexSize", "uint32_t () const noexcept", ::yr::YRSA_36, uint8_t(0 | 0) },
        { "yr::MeshAsset", "positionOffset", "uint32_t () const noexcept", ::yr::YRSA_37, uint8_t(0 | 0) },
        { "yr::MeshAsset", "positionFormat", "MeshPositionFormat () const noexcept", ::yr::YRSA_38, uint8_t(0 | 0) },
        { "yr::MeshAsset", "attributeCount", "uint32_t () const noexcept", ::yr::YRSA_39, uint8_t(0 | 0) },
        { "yr::MeshAsset", "matchesVertexLayout", "bool (const PipelineCreationOptions &) const noexcept", ::yr::YRSA_40, uint8_t(0 | 0) },
        { "yr::MeshAsset", "materialSlotCount", "uint32_t () const noexcept", ::yr::YRSA_41, uint8_t(0 | 0) },
        { "yr::MeshAsset", "partCount", "uint32_t () const noexcept", ::yr::YRSA_42, uint8_t(0 | 0) },
        { "yr::MeshAsset", "lodCount", "uint32_t () const noexcept", ::yr::YRSA_43, uint8_t(0 | 0) },
        { "yr::MeshAsset", "lod", "const MeshLod &(uint32_t) const noexcept", ::yr::YRSA_44, uint8_t(0 | 0) },
        { "yr::MeshAsset", "part", "const MeshPart &(uint32_t, uint32_t) const noexcept", ::yr::YRSA_45, uint8_t(0 | 0) },
        { "yr::MeshAsset", "hasCpuCopy", "bool () const noexcept", ::yr::YRSA_46, uint8_t(0 | 0) },
        { "yr::ModelAsset", "meshCount", "uint32_t () const noexcept", ::yr::YRSA_47, uint8_t(0 | 0) },
        { "yr::ModelAsset", "mesh", "const ModelMesh &(uint32_t) const noexcept", ::yr::YRSA_48, uint8_t(0 | 0) },
        { "yr::ModelAsset", "slotCount", "uint32_t () const noexcept", ::yr::YRSA_49, uint8_t(0 | 0) },
        { "yr::ModelAsset", "slotPath", "const String &(uint32_t) const noexcept", ::yr::YRSA_50, uint8_t(0 | 0) },
        { "yr::ModelAsset", "nodeCount", "uint32_t () const noexcept", ::yr::YRSA_51, uint8_t(0 | 0) },
        { "yr::ModelAsset", "node", "const ModelNode &(uint32_t) const noexcept", ::yr::YRSA_52, uint8_t(0 | 0) },
        { "yr::MaterialAsset", "propertyCount", "uint32_t () const noexcept", ::yr::YRSA_53, uint8_t(0 | 0) },
        { "yr::MaterialAsset", "property", "const MaterialProperty &(uint32_t) const noexcept", ::yr::YRSA_54, uint8_t(0 | 0) },
        { "yr::MaterialAsset", "textureCount", "uint32_t () const noexcept", ::yr::YRSA_55, uint8_t(0 | 0) },
        { "yr::MaterialAsset", "texture", "const MaterialTexture &(uint32_t) const noexcept", ::yr::YRSA_56, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_asset;
    const ScriptApiModule YRS_API_asset = { "asset", TYPES, 73, FIELDS, 172, FUNCTIONS, 57 };
}
