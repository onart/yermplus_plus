// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 gltf: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../scene/yr_gltf_importer.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::GltfImportResult::*)() const>(&::yr::GltfImportResult::ok)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::GltfImporter::*)(::yr::GltfImportOrder)>(&::yr::GltfImporter::wait)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<void (::yr::GltfImporter::*)(::yr::GltfImportOrder)>(&::yr::GltfImporter::cancel)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::GltfImportOptions", "struct", "", sizeof(::yr::GltfImportOptions), alignof(::yr::GltfImportOptions), ::yr::scriptapi::TypeOf<::yr::GltfImportOptions>::ops(), &::yr::typeId<::yr::GltfImportOptions>, ::yr::scriptapi::TypeOf<::yr::GltfImportOptions>::flags(false) },
        { "yr::GltfImportedMesh", "struct", "", sizeof(::yr::GltfImportedMesh), alignof(::yr::GltfImportedMesh), ::yr::scriptapi::TypeOf<::yr::GltfImportedMesh>::ops(), &::yr::typeId<::yr::GltfImportedMesh>, ::yr::scriptapi::TypeOf<::yr::GltfImportedMesh>::flags(false) },
        { "yr::GltfImportedMaterial", "struct", "", sizeof(::yr::GltfImportedMaterial), alignof(::yr::GltfImportedMaterial), ::yr::scriptapi::TypeOf<::yr::GltfImportedMaterial>::ops(), &::yr::typeId<::yr::GltfImportedMaterial>, ::yr::scriptapi::TypeOf<::yr::GltfImportedMaterial>::flags(false) },
        { "yr::GltfImportedTexture", "struct", "", sizeof(::yr::GltfImportedTexture), alignof(::yr::GltfImportedTexture), ::yr::scriptapi::TypeOf<::yr::GltfImportedTexture>::ops(), &::yr::typeId<::yr::GltfImportedTexture>, ::yr::scriptapi::TypeOf<::yr::GltfImportedTexture>::flags(false) },
        { "yr::GltfImportResult", "struct", "", sizeof(::yr::GltfImportResult), alignof(::yr::GltfImportResult), ::yr::scriptapi::TypeOf<::yr::GltfImportResult>::ops(), &::yr::typeId<::yr::GltfImportResult>, ::yr::scriptapi::TypeOf<::yr::GltfImportResult>::flags(false) },
        { "yr::GltfImportOrder", "alias", "uint64_t", sizeof(::yr::GltfImportOrder), alignof(::yr::GltfImportOrder), ::yr::scriptapi::TypeOf<::yr::GltfImportOrder>::ops(), &::yr::typeId<::yr::GltfImportOrder>, ::yr::scriptapi::TypeOf<::yr::GltfImportOrder>::flags(false) },
        { "yr::GltfImporter", "class", "", sizeof(::yr::GltfImporter), alignof(::yr::GltfImporter), ::yr::scriptapi::TypeOf<::yr::GltfImporter>::ops(), &::yr::typeId<::yr::GltfImporter>, ::yr::scriptapi::TypeOf<::yr::GltfImporter>::flags(false) },
        { "yr::AssetRef<MaterialAsset>", "class", "", sizeof(::yr::AssetRef<MaterialAsset>), alignof(::yr::AssetRef<MaterialAsset>), ::yr::scriptapi::TypeOf<::yr::AssetRef<MaterialAsset>>::ops(), &::yr::typeId<::yr::AssetRef<MaterialAsset>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<MaterialAsset>>::flags(false) },
        { "yr::AssetRef<LitMaterial>", "class", "", sizeof(::yr::AssetRef<LitMaterial>), alignof(::yr::AssetRef<LitMaterial>), ::yr::scriptapi::TypeOf<::yr::AssetRef<LitMaterial>>::ops(), &::yr::typeId<::yr::AssetRef<LitMaterial>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<LitMaterial>>::flags(false) },
        { "yr::AssetRef<ModelAsset>", "class", "", sizeof(::yr::AssetRef<ModelAsset>), alignof(::yr::AssetRef<ModelAsset>), ::yr::scriptapi::TypeOf<::yr::AssetRef<ModelAsset>>::ops(), &::yr::typeId<::yr::AssetRef<ModelAsset>>, ::yr::scriptapi::TypeOf<::yr::AssetRef<ModelAsset>>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::GltfImportOptions", "path", "StringView", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->path)); } },
        { "yr::GltfImportOptions", "scale", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->scale)); } },
        { "yr::GltfImportOptions", "cpuCopy", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->cpuCopy)); } },
        { "yr::GltfImportOptions", "cpuOnly", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->cpuOnly)); } },
        { "yr::GltfImportOptions", "index32", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->index32)); } },
        { "yr::GltfImportOptions", "keepBaked", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportOptions*>(o)->keepBaked)); } },
        { "yr::GltfImportedMesh", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedMesh*>(o)->path)); } },
        { "yr::GltfImportedMesh", "mesh", "AssetRef<MeshAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedMesh*>(o)->mesh)); } },
        { "yr::GltfImportedMaterial", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedMaterial*>(o)->path)); } },
        { "yr::GltfImportedMaterial", "table", "AssetRef<MaterialAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedMaterial*>(o)->table)); } },
        { "yr::GltfImportedMaterial", "lit", "AssetRef<LitMaterial>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedMaterial*>(o)->lit)); } },
        { "yr::GltfImportedTexture", "path", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedTexture*>(o)->path)); } },
        { "yr::GltfImportedTexture", "texture", "AssetRef<Texture>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportedTexture*>(o)->texture)); } },
        { "yr::GltfImportResult", "detail", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportResult*>(o)->detail)); } },
        { "yr::GltfImportResult", "error", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportResult*>(o)->error)); } },
        { "yr::GltfImportResult", "model", "AssetRef<ModelAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::GltfImportResult*>(o)->model)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "yr::GltfImportResult", "ok", "bool () const noexcept", ::yr::YRSA_0, uint8_t(0 | 0) },
        { "yr::GltfImporter", "wait", "bool (GltfImportOrder)", ::yr::YRSA_1, uint8_t(0 | 0) },
        { "yr::GltfImporter", "cancel", "void (GltfImportOrder)", ::yr::YRSA_2, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_gltf;
    const ScriptApiModule YRS_API_gltf = { "gltf", TYPES, 10, FIELDS, 16, FUNCTIONS, 3 };
}
