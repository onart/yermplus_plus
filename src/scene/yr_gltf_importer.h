#ifndef YR_GLTF_IMPORTER_H_
#define YR_GLTF_IMPORTER_H_

// 런타임 glTF 가져오기(spec-54 GL2): 앱이 고른 glTF 2.0 하나(.glb 또는 .gltf + 바깥 파일)를 굽지 않고 바로 씁니다. 변환은 굽기 도구와 같은
// bakeGltf(yr_gltf_import.h)이고, 나온 구운 꼴 바이트를 기존 로더 길(MeshAsset::open·createMesh, ModelAsset::open, MaterialAsset::open,
// AssetLoader<LitMaterial>)로 만듭니다. 애셋 관리자 표에는 넣지 않습니다(가상 경로는 결과 안에서만 뜻이 있음).
//
//   GltfImporter importer(1);                                  // 작업 스레드 1(0 이면 부른 자리에서 굽고 디코드, web)
//   GltfImportOptions o;
//   o.read = readSibling; o.readUser = &folder;                // 바깥 버퍼·이미지(.gltf 기준 상대 경로) — 작업 스레드에서 불림
//   o.lit = &litPipeline;                                       // 주면 머티리얼을 LitMaterial 로도 만듦
//   importer.importGltf(std::move(bytes), o, [](GltfImportResult&& r) { ... });   // 프레임 맨 앞(또는 wait)에 이 스레드에서
//
// 단계: 작업 스레드에서 bakeGltf + 구운 꼴 열기 + 이미지 풀기(PNG·JPEG 는 stb_image, KTX2 는 Ktx2File::open). 관리자 스레드(부른 스레드,
// 프레임 맨 앞 PRIORITY_ASSET 또는 wait 자리)에서 텍스처·메시·머티리얼 GPU 생성과 완료 콜백.
// 기술: options.descriptor(.yrpipe 를 읽은 PipelineDescriptor) — 없으면 엔진에 심은 src/scene/lit.yrpipe. 정점 꼴·텍스처 키·값 키·알파·양면이
// 굽기 프로필이 됩니다(도구에 같은 기술 하나를 준 것과 같은 바이트). lit 을 주면 기술의 정점 꼴이 그 파이프라인과 같아야 합니다.
// 텍스처: PNG·JPEG 는 RGBA8(머티리얼 칸이 sRGB 면 RGBA8_SRGB) + 밉 생성(GB②, 장치가 못 하면 밉 1 + 알림), KTX2(KHR_texture_basisu)는
// Ktx2File::createTexture(기본 포맷 순서), WebP 와 풀지 못한 이미지는 텍스처 없이(그 칸은 빈 자리) 알림만 남깁니다.
// 실패: 굽기 실패(받지 않는 필수 확장·점·선 primitive·깨진 glb·없는 바깥 버퍼 등)·구운 꼴 열기·GPU 생성 실패는 결과 전체가 실패입니다.
// 디바이스를 잃으면(spec-62): 결과의 메시·텍스처는 원본을 남기지 않아 엔진이 되살리지 못합니다(그것을 쓰는 그리기는 건너뜀). 앱이 onDeviceRestored 에서
//   같은 파일을 다시 가져와 새로 펼칩니다.
//
// 수명: options 의 descriptor·lit·readUser 는 완료 콜백이 불리거나 cancel 할 때까지 살아 있어야 합니다(작업 스레드도 읽음). read 는 작업
// 스레드에서 불리므로 앱 쪽에서 스레드 안전해야 합니다. 결과 핸들은 AssetRef(원자 아닌 카운터)라 관리자 스레드에서만 씁니다.
// 가져오기는 그 스레드 하나에서만 부릅니다(애셋 관리자와 같음).
// 펼치기: 받은 결과를 r.spawn(장 씬 맥락, 옵션, &엔티티) 로 씬에 놓습니다(모델 노드마다 엔티티, yr_stage_scene.h 의 spawnModel).
// 애니메이션(spec-58 AN5): glTF animations 는 굽기가 낸 클립(.yranim)을 연 clips 에 듭니다(이름은 구운 파일 이름과 같은 "<번호>_<이름>" — 번호는 glTF
//   animations 차례, 이름은 소문자로 바꾸고 [a-z0-9_.-] 밖은 '_', 이름이 없으면 번호만. 예: Fox 의 Run → "2_run". findClip 은 이 이름으로, 원래 이름은 GltfImportedClip::sourceName).
//   r.spawnAnimated(맥락, 옵션, &엔티티, skinning) 은 spawn 뒤 뿌리 엔티티((*out)[0])에 Animator3D 를 붙여 펼친 노드로 잇고(bindSpawned —
//   골격이 있으면 스킨, Skinning 이 없거나 컴퓨트가 없으면 정점 길), 클립이 있으면 첫 클립을 기본 반복으로 걸어 재생합니다. 바꾸기·
//   크로스페이드는 그 엔티티의 Animator3D 로(getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>). skinning 은 엔티티보다
//   오래 살아야 합니다.

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_function.h"
#include "../core/yr_string.h"

#include "../core/yr_asset_manager.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_material_asset.h"
#include "../core/yr_mesh_asset.h"
#include "../core/yr_model_asset.h"
#include "yr_anim_clip.h"
#include "yr_gltf_import.h"
#include "yr_lit.h"
#include "yr_stage_scene.h"

namespace yr {

    class PipelineDescriptor;
    class Skinning;

    struct GltfImportOptions {
        /// 결과의 가상 경로 머리(앞뒤 '/' 없음). 모델 <path>, 메시 <path>/meshes/…, 머티리얼 <path>/materials/…, 텍스처 <path>/textures/….
        StringView path = "gltf";
        /// 굽기 기술. nullptr 이면 엔진에 심은 lit.yrpipe.
        const PipelineDescriptor* descriptor = nullptr;
        /// 주면 머티리얼마다 LitMaterial 도 만듭니다(AssetLoader<LitMaterial> 와 같은 규칙 — 기술은 위 descriptor 또는 심은 lit).
        const LitPipeline* lit = nullptr;
        /// 바깥 버퍼·이미지 읽기(.gltf 기준 상대 경로, 퍼센트 풀림). 작업 스레드에서 불립니다. 없으면 바깥 파일이 있는 glTF 는
        /// 버퍼면 실패, 이미지면 텍스처 없이 알림.
        GltfReadFile read = nullptr;
        void* readUser = nullptr;
        /// 위치·이동에 곱함(glTF 1 단위 = 1 m).
        float scale = 1.0f;
        /// 메시에 CPU 사본(위치 f32×3 + u32 인덱스)도 담음(MeshAsset::cpuPositions).
        bool cpuCopy = false;
        /// CPU 사본만(GPU 메시 없음).
        bool cpuOnly = false;
        /// 인덱스를 늘 4 바이트로.
        bool index32 = false;
        /// 구운 꼴 바이트를 GltfImportResult::baked 에도 남김(앱의 저장·진단, 도구 산출과 맞대는 시험).
        bool keepBaked = false;
    };

    struct GltfImportedMesh {
        String path;
        AssetRef<MeshAsset> mesh;
    };
    struct GltfImportedMaterial {
        String path;
        /// 속성 표(늘 있음).
        AssetRef<MaterialAsset> table;
        /// GltfImportOptions::lit 을 줬을 때만.
        AssetRef<LitMaterial> lit;
    };
    struct GltfImportedClip {
        /// 가상 경로(<path>/anims/<이름>).
        String path;
        /// glTF 에 적힌 이름 그대로(UTF-8, 화면에 보이는 용도). 없으면 비어 있고, 겹칠 수 있습니다. 찾기는 findClip(구운 이름)으로.
        String sourceName;
        AssetRef<AnimClipAsset> clip;
    };
    struct GltfImportedTexture {
        String path;
        /// 만들지 못했으면(WebP·풀기 실패 — warnings 에 까닭) 비어 있습니다.
        AssetRef<Texture> texture;
    };

    struct GltfImportResult {
        enum class Status : uint32_t {
            OK,
            /// bakeGltf 실패(error 가 까닭).
            BAKE,
            /// 구운 꼴을 다시 열지 못함(있을 수 없는 일 — 굽기와 로더가 어긋남). detail 은 그 형식의 Result.
            OPEN,
            /// 메시 GPU 생성 실패(detail 은 MeshAsset::Result, Graphics::lastResult()·lastReason()).
            MESH,
            /// LitMaterial 생성 실패(detail 은 MaterialAsset::Result 또는 LitMaterialLoadResult).
            MATERIAL,
        };
        Status status = Status::OK;
        uint32_t detail = 0;
        String error;
        /// 실패가 아닌 알림(굽기가 뺀 것·바꾼 것, 만들지 못한 텍스처).
        Array<String> warnings;

        AssetRef<ModelAsset> model;
        /// 메시(glTF 번호 차례 — 모델의 ModelMesh::path 로 찾음).
        Array<GltfImportedMesh> meshes;
        /// 머티리얼(glTF 번호 차례, 기본 머티리얼이 있으면 끝).
        Array<GltfImportedMaterial> materials;
        /// 텍스처(가상 경로 차례).
        Array<GltfImportedTexture> textures;
        /// 애니메이션 클립(glTF animations 차례, spec-58 AN5).
        Array<GltfImportedClip> clips;
        /// keepBaked 일 때 구운 꼴 바이트(GltfBakeResult::files 차례 — 머티리얼, 메시, 모델). 굽기가 된 뒤면 실패여도 남습니다.
        Array<GltfBakeFile> baked;

        bool ok() const noexcept { return status == Status::OK; }
        /// 가상 경로로 찾기(모델의 ModelMesh::path·slotPath). 없으면 nullptr.
        const GltfImportedMesh* findMesh(StringView path) const noexcept;
        const GltfImportedMaterial* findMaterial(StringView path) const noexcept;
        const GltfImportedTexture* findTexture(StringView path) const noexcept;
        /// 클립을 이름(AnimClipAsset::name — 머리말 "애니메이션"의 "<번호>_<이름>")으로. 없으면 nullptr.
        const GltfImportedClip* findClip(StringView name) const noexcept;
        /// 모델을 씬에 펼칩니다(StageSceneContext::spawnModel 에 메시·LitMaterial 을 모델 차례로 맞춰 넘김, spec-54 GL3). 성공한 결과이고
        /// LitMaterial 을 만들었을 때만(GltfImportOptions::lit) 됩니다 — 아니면 false. 여러 번 펼쳐도 됩니다(애셋은 공유). tick 전용.
        bool spawn(StageSceneContext& context, const ModelSpawnOptions& options, Array<Entity>* out) const;
        /// spawn + 뿌리 엔티티에 Animator3D(머리말 "애니메이션"). spawn 이 되면 true(리그를 짓지 못하면 알리고 Animator 없이 — false 아님).
        bool spawnAnimated(StageSceneContext& context, const ModelSpawnOptions& options, Array<Entity>* out, Skinning* skinning = nullptr) const;
    };

    /// 가져오기 번호. 0 은 없음입니다.
    using GltfImportOrder = uint64_t;

    class GltfImporter {
    public:
        /// 작업 스레드 threads 개(0 이면 importGltf 자리에서 바로 굽고 디코드, web).
        explicit GltfImporter(uint32_t threads);
        /// 남은 가져오기는 콜백 없이 버립니다(도는 작업은 끝나기를 기다림).
        ~GltfImporter();
        GltfImporter(const GltfImporter&) = delete;
        GltfImporter& operator=(const GltfImporter&) = delete;

        /// bytes 는 .glb 또는 .gltf 전체(맡음). 다 되면 프레임 맨 앞(또는 wait)에 done(결과)를 이 스레드에서 부릅니다 — 실패여도 부릅니다.
        /// options.lit 이 기술과 맞지 않으면(AssetLoader<LitMaterial>::checkContext 가 거절 — 알림은 거기서) 0 을 돌려주고 done 은 부르지 않습니다.
        GltfImportOrder importGltf(Array<uint8_t>&& bytes, const GltfImportOptions& options, Function<void(GltfImportResult&&)> done);
        /// 그 가져오기를 지금 그 자리에서 끝내고 done 을 부릅니다. 모르는(이미 넣었거나 취소한) 번호면 false.
        bool wait(GltfImportOrder order);
        /// 거둡니다. done 은 불리지 않습니다(도는 작업은 끝나면 결과를 버림).
        void cancel(GltfImportOrder order);
        /// 넣지 않은 가져오기 수. 시험·진단용.
        size_t pendingCount() const;

    private:
        struct Impl;
        Impl* impl;
    };
}

#endif // YR_GLTF_IMPORTER_H_
