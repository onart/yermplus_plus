#ifndef YR_MODEL_ASSET_H_
#define YR_MODEL_ASSET_H_

// 모델(.yrmodel, 꼴은 yr_model_format.h)의 애셋(spec-07b K6c Q1). 노드 트리와, 메시마다 머티리얼 칸 → 머티리얼 경로를 드는 불변 데이터입니다.
// 의존을 내지 않습니다(경로만 듦). 메시·머티리얼은 윗단이 골라 따로 부릅니다(load<MeshAsset>, load<LitMaterial> 또는 자기 변환기의 타입 —
// 한 식별자는 한때 한 T 라서 모델이 머티리얼의 T 를 정할 수 없음). 씬에 펼치는 것도 윗단입니다(엔진의 돕는 함수 없음).
//
//   assets.addLoader<ModelAsset>();
//   assets.load<ModelAsset>("model", [](AssetRef<ModelAsset> m, AssetLoadResult r, uint32_t detail) { ... });   // detail 은 ModelAsset::Result
//
// 노드는 부모가 자식보다 앞입니다(차례대로 돌며 부모의 월드 변환을 곱하면 됨). 변환은 엔진 규약(왼손, Y 위)이고 지역 = 이동 · 회전 · 크기.

#include <cstddef>
#include <cstdint>
#include <utility>
#include "yr_array.h"
#include "yr_string.h"

#include "yr_asset_manager.h"
#include "yr_model_format.h"

namespace yr {

    /// 모델의 메시 하나: 메시 애셋 경로와 그 칸들의 머티리얼 경로(ModelAsset::slotPath(firstSlot + 칸)).
    struct ModelMesh {
        String path;
        uint32_t firstSlot = 0;
        uint32_t slotCount = 0;
    };

    /// 노드 하나.
    struct ModelNode {
        String name;
        /// 부모 노드 번호(이 노드보다 작음) 또는 MODEL_FILE_NONE.
        uint32_t parent = MODEL_FILE_NONE;
        /// ModelAsset::mesh 번호 또는 MODEL_FILE_NONE.
        uint32_t mesh = MODEL_FILE_NONE;
        float translation[3] = { 0, 0, 0 };
        /// 쿼터니언 (x, y, z, w).
        float rotation[4] = { 0, 0, 0, 1 };
        float scale[3] = { 1, 1, 1 };
        /// ModelAsset::skin 번호 또는 MODEL_FILE_NONE(스킨 메시 노드만).
        uint32_t skin = MODEL_FILE_NONE;
        /// 스킨 경계(노드 지역, 스킨 메시 노드만): 쉼 자세와 같은 원본의 모든 클립을 덮는 고정 AABB(yr_model_format.h 머리말).
        float skinBoundsMin[3] = { 0, 0, 0 };
        float skinBoundsMax[3] = { 0, 0, 0 };
    };
    /// 골격 하나(spec-58 AN1). 관절 i 의 행렬 = 노드 joints[i] 의 모델 공간 변환 · inverseBinds[i](행 우선 4x4, 16 개씩).
    struct ModelSkin {
        /// 관절 노드 번호(정점 JOINTS0 번호 차례).
        Array<uint32_t> joints;
        /// jointCount × 16(행 우선).
        Array<float> inverseBinds;
        /// 골격 뿌리 노드 또는 MODEL_FILE_NONE(참고용).
        uint32_t skeleton = MODEL_FILE_NONE;
    };

    class ModelAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// 머리·표·글자 칸이 파일보다 김.
            TRUNCATED,
            /// .yrmodel 식별자가 아님.
            BAD_MAGIC,
            /// 모르는 형식 판. 다시 굽습니다.
            BAD_VERSION,
            /// 값이 맞지 않음(글자 칸 밖, 칸 범위가 표 밖, 부모가 뒤에 있음, 메시·골격·관절 번호 밖, 빈 경로, 파일이 내용보다 김 등).
            CORRUPT,
        };

        ModelAsset() = default;

        /// 바이트를 검사해 표를 꺼냅니다. 아무 스레드에서나 됩니다. 실패하면 out 은 그대로입니다.
        static Result open(const uint8_t* data, size_t size, ModelAsset* out);

        uint32_t meshCount() const noexcept { return uint32_t(meshes_.size()); }
        const ModelMesh& mesh(uint32_t i) const noexcept { return meshes_[i]; }
        uint32_t slotCount() const noexcept { return uint32_t(slots_.size()); }
        /// 칸 i 의 머티리얼 애셋 경로.
        const String& slotPath(uint32_t i) const noexcept { return slots_[i]; }
        uint32_t nodeCount() const noexcept { return uint32_t(nodes_.size()); }
        const ModelNode& node(uint32_t i) const noexcept { return nodes_[i]; }
        uint32_t skinCount() const noexcept { return uint32_t(skins_.size()); }
        const ModelSkin& skin(uint32_t i) const noexcept { return skins_[i]; }

    private:
        Array<ModelMesh> meshes_;
        Array<String> slots_;
        Array<ModelNode> nodes_;
        Array<ModelSkin> skins_;
    };

    /// 실패의 세부 값은 ModelAsset::Result.
    template<> struct AssetLoader<ModelAsset> {
        static constexpr AssetType TYPE = AssetType::MODEL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = ModelAsset;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const ModelAsset::Result r = ModelAsset::open(bytes.data(), bytes.size(), out);
            *detail = uint32_t(r);
            return r == ModelAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, ModelAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_MODEL_ASSET_H_
