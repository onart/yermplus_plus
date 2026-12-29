#ifndef YR_STAGE_SCENE_H_
#define YR_STAGE_SCENE_H_

// 초기화의 장의 빌트인 부품(spec-12 J2, 축 2·3·7): Transform·렌더 항목·빛·가리개·카메라.
//
//   Scene3D<> scene;
//   StageSceneContext ctx(&scene);                       // 놓을 씬은 윗단이 정함(엔진이 고르지 않음). 풀·기본 도형 캐시를 듦
//   ctx.registerParts<LitMaterial>(parts);               // 빌트인 부품을 등록표에 넣음. 머티리얼 애셋 형식도 윗단이 정함
//   level.load(assets, "stages/level1.yrstage", parts);  // Stage 그대로
//   level.find(StageKey("cam")).getComponent<StageCamera>()->applyTo(view);   // 카메라 연결은 윗단
//
// 참조 컴포넌트(축 2): 실제 객체(Transform3D<>·RenderItem3D<>·SceneLight<>·SceneOccluder<>)는 맥락의 고정 주소 풀(TicketVector)에
// 있고, 노드 엔티티에는 그 칸을 가리키는 컴포넌트(period NEVER)만 붙습니다. 컴포넌트가 떨어지거나 수거되면 티켓이 풀 칸을 놓고,
// 객체 소멸이 씬 등록을 풉니다(RenderItem3D 등의 소멸자). 풀은 조각마다 연속이라 씬의 당김이 흩어지지 않습니다.
// 객체를 바꾸려면 컴포넌트의 포인터로 직접 부릅니다(getComponent<StageLight>()->light->setColor(…)).
//
// 부품(파일의 type)과 칸:
//   Transform   position(vec3)·rotation(quat)·scale(vec3). 노드 부모도 Transform 이 있으면 그 자식으로 잇습니다(칸 값은 지역).
//               부모에 Transform 이 없으면 뿌리입니다(조상을 더 거슬러 찾지 않음).
//   RenderItem  mesh(애셋 경로 MeshAsset, 또는 기본 도형 "yr:…")·material(애셋 경로, registerParts 의 형식)·motion(STATIC·DYNAMIC·SEMI)·
//               boundsMin·boundsMax(vec3, 안 주면 메시 경계)·first·count(인덱스 범위, count 0 이면 메시 전체)·
//               model(애셋 경로 ModelAsset)·form(FLAT·EXPAND, 모델일 때).
//               노드의 Transform 에 출처를 붙이고(없으면 항등) 씬에 등록합니다. 경계가 비면 등록하지 않고 칸 오류로 셉니다.
//               단 registerParts 때 등록표가 편집 표식(툴)이었으면 mesh·model 이 다 빈 RenderItem 은 오류 없이 붙이고 씬에 등록하지 않습니다
//               (편집 중간 상태 — mesh 를 고르면 다시 놓여 그려짐).
//               mesh 와 model 은 하나만(둘 다면 칸 오류, 아무것도 등록하지 않음). 모델이면 material·bounds·first·count 는 쓰지 않고(머티리얼은
//               모델이 든 칸 → 경로, 인스턴스별 덮어쓰기 없음) motion 은 모델의 모든 항목에 갑니다. 모델의 메시·머티리얼은 모델을 받은 뒤
//               장이 더 주문해 다 받은 뒤 놓습니다(하나라도 못 받으면 부품을 붙이지 않음). 같은 모델 경로는 장 안에서 해석 데이터 하나.
//     FLAT    노드 하나에 그대로: 모델 노드마다 안쪽 Transform 풀 칸(inner, 장 노드로 드러나지 않음)을 모델 계층대로 노드의 Transform
//             밑에 잇고(미리 곱하지 않음 — 손으로 펼친 것과 같은 곱), 메시 노드의 LOD 0 부분마다 항목 하나(items)를 그 칸에 붙입니다.
//     EXPAND  모델 노드 트리를 장 노드로 펼칩니다(Part::expand): 열쇠 "노드 경로/모델 노드 이름", 아이마다 StageTransform(지역 = 모델 노드
//             값)과 메시 노드면 StageRenderItem(items, 같은 해석 데이터). 펼친 노드는 write 가 쓰지 않습니다(모델 경로 + form 만).
//   Light       kind(DIRECTIONAL·POINT·SPOT)·color(vec3)·intensity·range·spotAngles(vec2 안쪽·바깥 반각)·motion·rayShadow(bool, setRayShadow)·
//               contactShadow(BY_TYPE·ON·OFF, setContactShadow — J4). 그림자 칸(setShadow)은 윗단 코드.
//   Occluder    shape(BOX·QUAD·SPHERE)·center(vec3)·extent(vec3 반 크기, 구는 x 가 반지름)·motion.
//   Camera      projection(PERSPECTIVE·ORTHOGRAPHIC)·fovY·near·far(0 이면 무한 원근)·height(직교 세로 높이). 노드에 Transform 이
//               있어야 합니다(없으면 칸 오류). 보기에 거는 것은 윗단이 applyTo 로 합니다.
// 장 파일 없이 모델 펼치기(spec-54 GL3): ctx.spawnModel(모델, 메시, 머티리얼, 옵션, &엔티티) 가 EXPAND 와 같은 것(모델 노드마다 엔티티 +
//   StageTransform, 메시 노드면 StageRenderItem — LOD 0 부분마다 항목)을 만듭니다. 도구로 구운 모델이든 런타임 가져오기(GltfImportResult::spawn)든
//   됩니다. 엔티티는 모델 노드 차례이고, 지우는 것은 윗단이 destroy 합니다(부품은 장의 노드와 같은 수거 규칙).
// 칸 값은 객체의 setter 를 거칩니다. setter 가 거절하면(음수 색 등) 그 칸만 버리고 칸 오류로 셉니다. write 는 객체의 지금 값을 씁니다.
//
// 기본 도형(축 7 (가)): 메시 경로가 "yr:" 로 시작하면 관리자에 주문하지 않고 맥락이 정점을 만들어 올립니다(경로별 캐시, 맥락 수명).
//   yr:box hx hy hz      상자(면 +X −X +Y −Y +Z −Z, 면마다 사각형 둘)
//   yr:plane hx hz       XZ 판, 법선 +Y
//   yr:quad hx hy        XY 판, 법선 −Z
//   yr:sphere r 경도 위도  UV 구(경도 ≥ 3, 위도 ≥ 2)
//   yr:quad4 x0 y0 z0 x1 y1 z1 x2 y2 z2 x3 y3 z3 nx ny nz   준 네 꼭짓점·법선 그대로의 사각형(J4, 인덱스 0 1 2 0 2 3, 수는 유한하면 됨) —
//                        꼭짓점에 월드 좌표를 넣던 손 사각형을 항등 Transform 노드에 놓아 위치 바이트를 그대로 지킴(가운데 도형 + 이동은 끝자리가 달라짐)
// 정점은 48B(위치·법선·uv·접선 (0, 0, 0, 1)), 인덱스 u16 입니다. 사각형 면의 uv 는 꼭짓점 차례로 (0,0)·(1,0)·(1,1)·(0,1) 입니다. 상자·판은 GPU 시험 블록(lighting·deferred·shadow)이 손으로 만드는
// 배열과 같은 바이트입니다(J3 의 전후 이미지 차 0).
//
// 수명: 풀은 맥락과 참조 컴포넌트가 함께 쥡니다(공유). 엔티티는 죽은 뒤 다음 수거 패스에서야 컴포넌트가 떨어지므로, 장을 내리고 바로
//       맥락을 없애도 됩니다 — 풀은 마지막 컴포넌트가 떨어질 때 풀립니다. 맥락이 사라지면 기본 도형 캐시도 사라지지만, 놓인 항목은 메시
//       핸들을 따로 쥡니다. 씬은 맥락·항목보다 먼저 사라져도 됩니다(씬이 남은 등록을 지움). 스레드: tick 전용.

#include <cstdint>
#include "../core/yr_device_lost.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_string.h"

#include "yr_material.h"
#include "yr_scene.h"
#include "../core/yr_mesh_asset.h"
#include "../core/yr_model_asset.h"
#include "../core/yr_stage.h"
#include "../core/yr_ticket_vector.h"

namespace yr {

    class StageSceneContext;
    class View3D;

    namespace detail {
        /// 모델 칸의 해석 데이터(장 안 같은 경로는 하나). 모델·메시·머티리얼 애셋 참조를 쥐고, 놓인 부품들이 함께 쥡니다.
        struct StageModelData {
            AssetRef<ModelAsset> model;
            /// ModelAsset::mesh 번호 차례.
            Array<AssetRef<MeshAsset>> meshes;
            /// ModelAsset::slotPath 번호 차례(registerParts 의 형식의 StageAssetRef 와 그 Material 포인터).
            Array<UniquePtr<StageAssetHold>> materialHolds;
            Array<Material*> materials;
        };
        /// 풀 칸: 객체 + 씬에 등록했는지.
        template<class T> struct StageSlot {
            T object;
            bool registered = false;
        };
        /// 맥락의 고정 주소 풀. 맥락과 참조 컴포넌트가 함께 쥡니다.
        struct StageScenePools {
            TicketVector<Transform3D<>> transforms;
            TicketVector<StageSlot<RenderItem3D<>>> items;
            TicketVector<StageSlot<SceneLight<>>> lights;
            TicketVector<StageSlot<SceneOccluder<>>> occluders;
        };
    }

    /// 기본 도형. 예약 경로를 읽고 정점·인덱스를 만듭니다(GPU 없이). 맥락이 이것으로 메시를 올립니다.
    class BuiltinShape {
    public:
        /// 예약 경로 앞머리.
        static constexpr const char* PREFIX = "yr:";
        /// 정점 하나(48B).
        struct Vertex {
            float px, py, pz;
            float nx, ny, nz;
            float u, v;
            float tx, ty, tz, tw;
        };
        enum class Kind : uint8_t { BOX, PLANE, QUAD, SPHERE, QUAD4 };

        /// 예약 경로(PREFIX 로 시작)인가.
        static bool isReserved(StringView path);
        /// 예약 경로를 읽습니다. 도형 이름·수의 개수·범위(크기 > 0, 유한, 구 분할 경도 3~255·위도 2~255, quad4 는 유한)가 맞지 않으면 false.
        static bool parse(const String& path, BuiltinShape* out);
        /// 정점·인덱스를 만듭니다(덮어씀).
        void build(Array<Vertex>* vertices, Array<uint16_t>* indices) const;
        /// 지역 경계.
        AABB3D bounds() const;

        Kind kind = Kind::BOX;
        /// 상자 hx hy hz, 판 hx hz, 사각형 hx hy, 구 r.
        float size[3] = { 0.5f, 0.5f, 0.5f };
        /// 구의 경도·위도 분할.
        uint32_t slices = 0;
        uint32_t stacks = 0;
        /// quad4 의 네 꼭짓점(x y z × 4) + 법선(x y z). 다른 도형은 0.
        float quad[15] = {};
    };

    /// Transform 부품. 풀의 Transform3D<> 를 가리킵니다.
    struct StageTransform {
        Transform3D<>* transform = nullptr;
        /// 풀(티켓보다 늦게 소멸).
        SharedPtr<detail::StageScenePools> pools;
        /// 풀 칸의 소유자(마지막에 선언 — 먼저 소멸해 객체를 놓음).
        UniqueTicket ticket;
    };

    /// 모델 칸의 애셋 값(type 은 typeId<StageModelHold>()). 모델을 받으면 메시·머티리얼 칸을 비운 채 만들고 장이 더 받아 채웁니다.
    struct StageModelHold final : StageAssetHold {
        SharedPtr<detail::StageModelData> data;
        /// 모델 칸의 주문(StageFieldDesc::assetLoad 자리).
        static AssetOrder load(AssetManager& assets, const char* path, StageAssetDone done);
    };

    /// RenderItem 부품. 풀의 RenderItem3D<> 를 가리키고, 메시·머티리얼 애셋 참조를 쥡니다.
    struct StageRenderItem {
        enum class Form : uint8_t { FLAT, EXPAND };

        AssetRef<MeshAsset> mesh;
        /// 기본 도형(맥락 캐시, 맥락 수명).
        const void* shape = nullptr;
        /// 머티리얼 애셋 참조(registerParts 의 형식).
        UniquePtr<StageAssetHold> material;
        /// 놓는 동안 모은 boundsMin·boundsMax(빈 AABB 면 메시 경계를 씀). 놓은 뒤의 경계는 item 의 값입니다.
        AABB3D bounds;
        /// mesh 칸의 항목(모델이면 놓을 때 놓아 nullptr).
        RenderItem3D<>* item = nullptr;
        SharedPtr<detail::StageScenePools> pools;
        UniqueTicket ticket;
        /// 모델 칸(있으면). 펼친 아이 노드의 부품도 같은 것을 쥡니다.
        SharedPtr<detail::StageModelData> model;
        Form form = Form::FLAT;
        /// 모델일 때 motion 칸 값(item 을 놓은 뒤 읽기).
        SceneMotion modelMotion = SceneMotion::STATIC;
        /// FLAT: 모델 노드 차례의 안쪽 Transform. EXPAND 아이: 비어 있음(노드의 StageTransform 에 붙음).
        Array<Transform3D<>*> inner;
        /// 모델 항목(노드 차례 → LOD 0 부분 차례).
        Array<RenderItem3D<>*> items;
        /// 풀 칸 소유자. 항목이 먼저 놓이도록 inner 뒤에 선언합니다.
        Array<UniqueTicket> innerTickets;
        Array<UniqueTicket> itemTickets;
    };

    /// Light 부품. 풀의 SceneLight<> 를 가리킵니다.
    struct StageLight {
        SceneLight<>* light = nullptr;
        SharedPtr<detail::StageScenePools> pools;
        UniqueTicket ticket;
    };

    /// Occluder 부품. 풀의 SceneOccluder<> 를 가리킵니다.
    struct StageOccluder {
        SceneOccluder<>* occluder = nullptr;
        SharedPtr<detail::StageScenePools> pools;
        UniqueTicket ticket;
    };

    /// Camera 부품. 투영 값과 노드의 Transform(풀 칸, 놓을 때 잡음)을 듭니다. 풀 객체가 따로 없습니다(엔진의 카메라는 View3D 의 말단).
    struct StageCamera {
        enum class Projection : uint8_t { PERSPECTIVE, ORTHOGRAPHIC };
        Projection projection = Projection::PERSPECTIVE;
        float fovY = 1.04719755f;
        float zNear = 0.1f;
        /// 0 이면 무한 원근(원근만).
        float zFar = 0.0f;
        float height = 10.0f;
        /// 노드의 Transform. 노드에서 Transform 을 떼면 가리키는 것이 사라집니다(applyTo 전에 윗단이 확인).
        Transform3D<>* transform = nullptr;

        /// view.camera 를 노드의 Transform 에 붙이고 투영을 정합니다. Transform 이 없거나 값이 잘못되면(보기가 알림) false.
        bool applyTo(View3D& view) const;
    };

    /// StageSceneContext::spawnModel 의 옵션.
    struct ModelSpawnOptions {
        /// 뿌리 노드(부모 없는 모델 노드)를 이을 Transform. nullptr 이면 뿌리는 부모가 없습니다.
        Transform3D<>* parent = nullptr;
        /// 모든 항목의 움직임 구분(장 파일 RenderItem 의 motion).
        SceneMotion motion = SceneMotion::STATIC;
    };

    /// 빌트인 부품의 놓기 맥락. 씬 하나와 고정 주소 풀·기본 도형 캐시를 듭니다. 복사·이동하지 않습니다.
    class StageSceneContext : DeviceListener {
    public:
        /// Manager 인자(getComponent 에 같은 인자로 씀).
        static constexpr uint32_t PERIOD = NEVER;

        /// 놓을 씬(nullptr 이면 씬에 등록하지 않고 풀만 씀 — 시험·툴).
        explicit StageSceneContext(Scene3D<>* scene);
        ~StageSceneContext() override;
        StageSceneContext(const StageSceneContext&) = delete;
        StageSceneContext& operator=(const StageSceneContext&) = delete;

        /// 빌트인 부품 다섯을 registry 에 넣습니다. M 은 머티리얼 애셋 형식(Material 을 이은 것, 관리자에 그 로더가 있어야 함).
        /// 이때 registry 의 편집 표식을 기억합니다(위 RenderItem 의 빈 메시).
        /// 모델 칸을 쓰면 관리자에 ModelAsset·MeshAsset 로더도 있어야 합니다(모델의 머티리얼 칸도 M 으로 받음).
        /// 이름이 이미 있으면 그 부품만 알리고 넘어가며 false.
        template<class M> bool registerParts(StageRegistry& registry);

        Scene3D<>* scene() const noexcept { return scene_; }

        /// 장 파일 없이 모델을 펼칩니다(머리말). meshes 는 ModelAsset::mesh 번호 차례, materials 는 slotPath 번호 차례(M 은 Material 을 이은 것)
        /// 이고 다 차 있어야 합니다. 모든 부분의 머티리얼 칸이 모델 칸 안이어야 합니다. 맞지 않거나 항목 경계·씬 등록이 실패하면 만든 엔티티를
        /// destroy 하고 false(out 은 그대로). 성공이면 out 끝에 모델 노드 차례로 엔티티를 붙입니다. 부품은 애셋 참조를 쥡니다. tick 전용.
        template<class M> bool spawnModel(const AssetRef<ModelAsset>& model, const Array<AssetRef<MeshAsset>>& meshes,
                                          const Array<AssetRef<M>>& materials, const ModelSpawnOptions& options, Array<Entity>* out);

        /// 진단용 수치(풀에 산 칸, 그중 씬에 등록된 것, 기본 도형 캐시). 내린 장의 칸은 수거 패스 뒤에 빠집니다.
        struct Stats {
            uint32_t transforms = 0;
            uint32_t items = 0;
            uint32_t lights = 0;
            uint32_t occluders = 0;
            uint32_t itemsRegistered = 0;
            uint32_t lightsRegistered = 0;
            uint32_t occludersRegistered = 0;
            uint32_t shapes = 0;
            /// 메시 생성에 실패한 기본 도형 수(캐시에 실패로 남음).
            uint32_t shapeFailures = 0;
        };
        Stats stats();

        /// 기본 도형 캐시의 하나(맥락 수명). hold 의 type 은 typeId<BuiltinShape>().
        struct ShapeMesh {
            Mesh mesh;
            uint32_t indexCount = 0;
            AABB3D bounds;
        };

    private:

        /// 부품 다섯의 기술(yr_stage_scene.cpp). material 은 registerParts 가 만든 머티리얼 칸.
        bool registerCommon(StageRegistry& registry, StageFieldDesc&& material, StageFieldDesc&& model);
        /// spawnModel 의 타입과 무관한 몸통(yr_stage_scene.cpp).
        bool spawnData(const SharedPtr<detail::StageModelData>& data, const ModelSpawnOptions& options, Array<Entity>* out);

        /// 디바이스를 되살린 뒤(spec-62) 기본 도형 메시를 제자리에서 다시 채웁니다(앱의 onDeviceRestored 앞).
        void onDeviceRestored() override;

        Scene3D<>* scene_;
        /// registerParts 때 등록표가 편집 표식이었는지.
        bool editing = false;
        SharedPtr<detail::StageScenePools> pools;
        HashMap<String, UniquePtr<ShapeMesh>> shapes;
        uint32_t shapeFailures = 0;
    };

    template<class M> bool StageSceneContext::spawnModel(const AssetRef<ModelAsset>& model, const Array<AssetRef<MeshAsset>>& meshes,
                                                         const Array<AssetRef<M>>& materials, const ModelSpawnOptions& options, Array<Entity>* out) {
        static_assert(std::is_base_of_v<Material, M>, "머티리얼 형식은 Material 을 이어야 합니다");
        if (!model || meshes.size() != model->meshCount() || materials.size() != model->slotCount()) { return false; }
        SharedPtr<detail::StageModelData> data = makeShared<detail::StageModelData>();
        data->model = model;
        data->meshes.reserve(meshes.size());
        for (const AssetRef<MeshAsset>& m : meshes) {
            if (!m) { return false; }
            data->meshes.pushBack(m);
        }
        data->materialHolds.reserve(materials.size());
        data->materials.reserve(materials.size());
        for (const AssetRef<M>& m : materials) {
            if (!m) { return false; }
            auto h = makeUnique<StageAssetRef<M>>();
            h->type = typeId<M>();
            h->ref = m;
            data->materials.pushBack(h->ref.get());
            data->materialHolds.pushBack(std::move(h));
        }
        return spawnData(data, options, out);
    }

    template<class M> bool StageSceneContext::registerParts(StageRegistry& registry) {
        static_assert(std::is_base_of_v<Material, M>, "머티리얼 형식은 Material 을 이어야 합니다");
        StageFieldDesc d;
        d.name = "material";
        d.type = StageFieldType::ASSET;
        d.assetType = typeId<M>();
        d.assetLoad = &StageAssetOrder<M>::load;
        d.set = +[](void* part, const void* value) -> bool {
            const StageAssetHold* hold = *static_cast<const StageAssetHold* const*>(value);
            if (!hold || hold->type != typeId<M>()) { return false; }
            StageRenderItem& r = *static_cast<StageRenderItem*>(part);
            auto h = makeUnique<StageAssetRef<M>>();
            h->type = typeId<M>();
            h->ref = static_cast<const StageAssetRef<M>*>(hold)->ref;
            r.item->setMaterial(h->ref.get());
            r.material = std::move(h);
            return true;
        };
        // 모델 칸: 모델을 받으면 메시(MeshAsset)·머티리얼(M)을 더 받습니다. 넣기는 메시 번호 다음에 칸 번호.
        StageFieldDesc mo;
        mo.name = "model";
        mo.type = StageFieldType::ASSET;
        mo.assetType = typeId<StageModelHold>();
        mo.assetLoad = &StageModelHold::load;
        mo.set = +[](void* part, const void* value) -> bool {
            const StageAssetHold* hold = *static_cast<const StageAssetHold* const*>(value);
            if (!hold || hold->type != typeId<StageModelHold>()) { return false; }
            static_cast<StageRenderItem*>(part)->model = static_cast<const StageModelHold*>(hold)->data;
            return true;
        };
        mo.assetMore = +[](const StageAssetHold* hold, Array<StageAssetNeed>* out) {
            const ModelAsset& m = *static_cast<const StageModelHold*>(hold)->data->model;
            for (uint32_t i = 0; i < m.meshCount(); ++i) { out->pushBack({ typeId<MeshAsset>(), m.mesh(i).path.clone(), &StageAssetOrder<MeshAsset>::load }); }
            for (uint32_t i = 0; i < m.slotCount(); ++i) { out->pushBack({ typeId<M>(), m.slotPath(i).clone(), &StageAssetOrder<M>::load }); }
        };
        mo.assetJoin = +[](StageAssetHold* hold, size_t index, const StageAssetHold* more) {
            detail::StageModelData& data = *static_cast<StageModelHold*>(hold)->data;
            if (index < data.meshes.size()) {
                data.meshes[index] = static_cast<const StageAssetRef<MeshAsset>*>(more)->ref;
                return;
            }
            const size_t slot = index - data.meshes.size();
            auto h = makeUnique<StageAssetRef<M>>();
            h->type = typeId<M>();
            h->ref = static_cast<const StageAssetRef<M>*>(more)->ref;
            data.materials[slot] = h->ref.get();
            data.materialHolds[slot] = std::move(h);
        };
        return registerCommon(registry, std::move(d), std::move(mo));
    }
}

// 빌트인 부품의 Manager 고르기(spec-37 JIc): 다섯은 NEVER·0·MarkCompact 로 붙으므로, 인자 없는 e.getComponent<StageTransform>() 도 같은 저장소로
// (굽는 스크립트가 빌트인 부품을 꺼낼 때 — 스크립트 부품의 생성 헤더와 같은 꼴).
namespace yr::detail {
    template<> struct ManagerFor<StageTransform, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageTransform, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageRenderItem, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageRenderItem, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageLight, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageLight, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageOccluder, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageOccluder, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageCamera, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageCamera, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
}

#endif // YR_STAGE_SCENE_H_
