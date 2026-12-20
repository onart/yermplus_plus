#ifndef YR_ANIMATOR3D_H_
#define YR_ANIMATOR3D_H_

// 3D 애니메이션 장 부품(spec-58 AN3): Animator3D 가 모델 노드에 클립을 재생해 노드 TRS 를 움직입니다. 스킨 메시는 AN4 의 Skinning 으로.
//
//   장 파일   같은 노드에 RenderItem(model, form FLAT)과 Animator 를 둡니다. 칸:
//             clip(애셋 경로 AnimClipAsset — 관리자에 addLoader<AnimClipAsset>() 가 있어야 함)·loop(ONCE·REPEAT·PINGPONG, 기본 REPEAT)·
//             speed(배, 기본 1 — 16.16 고정소수로 바꿔 TimelinePlayer 에)·play(놓자마자 재생, 기본 true)·
//             expose(열 관절 "이름:r" 또는 "이름:rw" 를 쉼표로 — spec-58 결정, 붙임점·덮어쓰기).
//             놓을 때(마무리 훅) 그 노드 RenderItem 의 모델로 리그를 짓고, FLAT 의 안쪽 Transform(모델 노드 차례)을 대상으로 잡습니다.
//             EXPAND 는 장 파일에서는 받지 않습니다(칸 오류) — 펼친 노드는 bind 로 잇습니다.
//   코드      spawnModel 로 펼친 엔티티(모델 노드 차례)는 bindSpawned(모델, 메시들, 엔티티들, Skinning*)로(대상 = 엔티티의 StageTransform, 스킨까지 —
//             런타임 glTF 는 GltfImportResult::spawnAnimated 가 이것을 부름), 손으로 고른 Transform 들은 bind(모델, 대상 Transform 들)로 잇고 setClip·play.
//   바꾸기    crossFade(클립, 반복, 길이 ns)는 AnimPlayer::crossFade(지금 클립에서 섞어 넘어감, 사건은 새 클립 것만, 속도 그대로). 섞는 동안과
//             그 뒤 다음 setClip 까지 이전 클립이 닿던 노드도 씁니다(넘어간 뒤 그 노드는 새 클립이 닿지 않으면 쉼 자세).
//
// 한 프레임(update, Manager<Animator3D, 0, ANIMATOR3D_PRIORITY>): player.update(dt) → 클립 채널이 닿는 노드만 대상 Transform 의 지역
// 이동·회전·크기에 씀(나머지 노드는 건드리지 않음 — 장·코드가 놓은 값 그대로). 대상이 nullptr 인 노드는 건너뜁니다.
// 열린 관절(expose)은 AnimPlayer 의 열린 꼴 그대로: READ 는 read·modelMatrix(모델 공간 — 노드의 장 Transform 부모 밑), 붙임점은
// attachPoint(이름)가 그 관절의 대상 Transform 을 줍니다(장 노드를 그 아래에 이음). READ_WRITE 는 write 가 샘플 값을 덮어씀.
// 사건은 player.time().hits() 를 폴링합니다(타임라인과 같은 규칙).
// 스킨(spec-58 AN4): 골격 번호가 있는 메시 노드마다, 프레임마다 관절 행렬(그 노드 모델 행렬의 역 · 관절 행렬)을 올립니다. 두 길:
//   컴퓨트  Skinning 이 있고 supported() 면(registerPart 의 맥락, 코드는 attachSkinning) 일감을 만들어 그 노드 항목 기하를 출력 메시로 바꿈
//           (SceneGeometry::deforming — BLAS refit). Skinning 은 이 부품보다 오래 살아야 합니다.
//   정점    Skinning 이 없거나 컴퓨트가 없는 백엔드(GLES3·WebGL2)면 노드마다 관절 행렬 텍스처(R32_FLOAT 12 × 관절 수)를 두고 항목 머티리얼을
//           스킨 판 사본(Material::createSkinnedCopy — 빌트인 lit 은 lit_skin*.vert)으로 바꿈. 기하는 원본 그대로(BLAS 는 바인드 자세).
//           사본은 이 부품이 쥡니다. 다시 이으면(attachSkinning) 항목 머티리얼을 원래 것으로 되돌리고, 소멸 때는 항목을 건드리지 않습니다
//           (장은 엔티티째로 함께 떼므로 — 코드로 쓸 때는 항목이 이 부품보다 먼저 그려지지 않게 함께 뗌).
//   스킨 원본 꼴(보폭 64)이 아닌 메시, 스킨 판이 없는 머티리얼은 알리고 그 노드를 스킨하지 않습니다.
// 수명: 대상 Transform 은 장 풀 칸이라 부품이 떨어질 때까지 있어야 합니다(같은 노드·펼친 노드가 먼저 떨어지면 bind(…) 를 다시). 스레드: tick 전용.

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_asset_manager.h"
#include "yr_anim_clip.h"
#include "yr_scene.h"

namespace yr {

    class Entity;
    class MeshAsset;
    class ModelAsset;
    class Skinning;
    class StageRegistry;

    /// Animator3D 의 Manager 우선순위(작을수록 먼저 — 씬 갱신보다 먼저 돌게 음수).
    constexpr int ANIMATOR3D_PRIORITY = -64;

    class Animator3D {
    public:
        // ---- 장 칸
        AssetRef<AnimClipAsset> clip;
        AnimLoop loop = AnimLoop::REPEAT;
        float speed = 1.0f;
        bool play = true;
        String expose;

        // ---- 재생
        /// 시각·사건·열린 관절(AnimPlayer 그대로). 리그는 bind 가 지은 것.
        AnimPlayer player;

        Animator3D() = default;
        ~Animator3D();
        Animator3D(Animator3D&& o) noexcept;
        Animator3D& operator=(Animator3D&& o) noexcept;

        /// 모델 노드 계층으로 리그를 짓고 대상(모델 노드 차례, nodeCount 개 — nullptr 은 쓰지 않음)을 잡습니다. 클립은 비웁니다.
        /// 모델의 골격이 리그로 맞지 않거나(AnimRig::fromModel) 대상 수가 다르면 false(그대로).
        bool bind(const ModelAsset& model, const Array<Transform3D<>*>& targets);
        /// 클립을 겁니다(재생은 play — loop·speed 칸은 이 부름의 인자가 이김). nullptr 이면 뗌.
        void setClip(const AnimClipAsset* c, AnimLoop l);
        /// 처음부터 재생(speed 칸을 16.16 으로).
        void start();
        /// 크로스페이드(머리말 "바꾸기"). clip·loop 칸도 바꿉니다(clip 칸이 그 애셋을 쥠 — c 는 관리자 표의 것이든 가져오기 결과의 것이든).
        void crossFade(const AssetRef<AnimClipAsset>& c, AnimLoop l, uint64_t durationNs);
        /// spawnModel 로 펼친 엔티티(모델 노드 차례, StageTransform 이 있어야 함)로 bind, 모델에 골격이 있으면 attachSkinning(skinning — nullptr 이면
        /// 정점 길). 엔티티 수가 노드 수와 다르거나 StageTransform 이 없거나 리그를 짓지 못하면 false(그대로).
        bool bindSpawned(const ModelAsset& model, const Array<const MeshAsset*>& meshes, const Array<Entity>& entities, Skinning* skinning);
        /// expose 칸을 풀어 엽니다(모르는 이름·꼴은 false — 아는 것은 엽니다).
        bool applyExpose();
        /// 관절 이름의 대상 Transform(붙임점). 리그에 그 이름이 하나뿐이고 대상이 있어야 함, 아니면 nullptr.
        Transform3D<>* attachPoint(StringView jointName) const;
        /// 대상 Transform 에 지금 자세를 씁니다(update 가 부름, play·seek 뒤 손으로).
        void apply();
        /// 스키닝을 잇습니다(bind 뒤). meshes 는 ModelAsset::mesh 차례의 메시 애셋(nullptr 은 건너뜀), items 는 메시가 있는 노드 차례 → 그 메시
        /// LOD 0 부분 차례의 항목(StageRenderItem::items 와 같은 차례). 골격 번호가 있는 메시 노드마다 일감을 만들고 그 노드 항목의 기하를 출력
        /// 메시로 바꿉니다(컴퓨트 길). skinning 이 nullptr 이거나 supported() 가 거짓이면 정점 길(머리말 "스킨")입니다. 스킨한 메시 노드 수를
        /// 돌려줍니다(먼저 이은 것은 놓고 항목 머티리얼은 되돌림).
        uint32_t attachSkinning(Skinning* skinning, const ModelAsset& model, const Array<const MeshAsset*>& meshes, const Array<RenderItem3D<>*>& items);
        /// 스킨 일감 수.
        uint32_t skinnedNodeCount() const noexcept { return uint32_t(skinned_.size()); }
        /// 스킨 노드 i 의 Skinning 번호(정점 길이면 Skinning::NONE).
        uint32_t skinJob(uint32_t i) const noexcept { return skinned_[i].job; }
        /// 스킨 노드 i 의 관절 행렬 텍스처(정점 길, 컴퓨트 길이면 빈 핸들).
        const Texture& skinJoints(uint32_t i) const noexcept { return skinned_[i].joints; }
        void update(size_t dtNs, const Entity&);
        /// 장이 놓은 뒤(준비 훅): 같은 노드의 RenderItem 모델(FLAT)로 bind → 칸의 clip·loop·expose → play 면 start.
        /// 잇지 못하면(RenderItem·모델이 없음, EXPAND, 골격이 맞지 않음, 모르는 expose) 알리고 그 몫만 건너뜁니다.
        void onReady(const Entity& e, Skinning* skinning = nullptr);

        /// 장 부품 "Animator" 를 등록합니다(Manager<Animator3D, 0, ANIMATOR3D_PRIORITY>). 관리자에 AnimClipAsset 로더가 있어야 clip 칸을 받습니다.
        /// skinning 이 있으면 놓을 때 스킨 메시 노드를 그것으로 스킨합니다(attachSkinning).
        static bool registerPart(StageRegistry& registry, Skinning* skinning = nullptr);

        const AnimRig* rig() const noexcept { return rig_.get(); }
        uint32_t animatedNodeCount() const noexcept { return uint32_t(animated_.size()); }

    private:
        /// 힙(부품이 Manager 안에서 옮겨져도 player 가 가리키는 자리가 그대로).
        UniquePtr<AnimRig> rig_;
        Array<Transform3D<>*> targets_;
        /// 지금 클립 채널이 닿는 노드(오름차순, 겹침 없음).
        Array<uint32_t> animated_;
        /// 스킨 노드: 메시 노드·골격·Skinning 번호(정점 길이면 NONE)·관절 행렬 텍스처(정점 길).
        struct SkinnedNode { uint32_t node; uint32_t skin; uint32_t job; Texture joints; };
        Skinning* skinning_ = nullptr;
        Array<SkinnedNode> skinned_;
        // 정점 길: 바꾼 항목·원래 머티리얼(같은 자리)·쥔 스킨 판 사본
        Array<RenderItem3D<>*> skinItems_;
        Array<Material*> originalMaterials_;
        Array<UniquePtr<Material>> skinMaterials_;
        Array<float> paletteScratch_;
        void releaseSkinning();
        void uploadPalettes();
    };
}

#endif
