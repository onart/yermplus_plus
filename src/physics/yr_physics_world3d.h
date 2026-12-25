#ifndef YR_PHYSICS_WORLD3D_H_
#define YR_PHYSICS_WORLD3D_H_

// 3D 물리 맥락(spec-59 PJ, Jolt v5.7.0 — externals/jolt). 최상위 옵션 YERM_PHYSICS3D(코드 정의 YR_PHYSICS3D). 틀은 2D(spec-52,
// yr_physics_world2d.h)와 같습니다.
//
//   PhysicsWorld3D physics;                       // 월드 하나(Jolt PhysicsSystem), 60Hz 고정 스텝 작업을 듦
//   physics.registerParts(parts);                 // RigidBody3D·…Collider3D 일곱·CharacterController3D 를 등록표에(3D 맥락 StageSceneContext 와 같은 등록표)
//   level.load(assets, "stages/room.yrstage", parts);
//   physics.setDebugDraw(&draw, PhysicsWorld3D::DRAW_SHAPES);   // DebugDraw3D(yr_debug_draw3d.h)로 — 끄려면 nullptr 이나 flags 0
//
// 단위·좌표(축 5): 1 = 1 m, kg, 초. 중력 기본 (0, −9.81, 0). 엔진 3D 좌표(왼손, Y-up, 앞 +Z)를 그대로 Jolt 에 넘깁니다(물리 법칙은 거울상에서도
//   성립 — PJ1 부호 시험). 회전·각속도는 엔진 quat·vec3 과 같은 뜻(+Y 둘레 양의 각은 +Z 를 +X 쪽으로), 앞면은 엔진 규약(시계 방향).
// 이 헤더는 Jolt 헤더를 넣지 않습니다. Jolt API 를 직접 부를 곳만 yr_physics_world3d_jolt.h 를 넣습니다.
//
// 월드(축 3): 맥락마다 하나. 그 등록표로 놓이는 모든 장(프리팹·따로 읽은 장)이 같은 월드를 나눕니다.
// 스텝(축 5): 맥락이 주기 작업(기본 16,667µs = 60Hz, PRIORITY_PHYSICS3D)을 들고 Jolt 를 충돌 스텝 1(기본, Jolt 권장 — 60Hz 에 1)로
//   돌립니다. 렌더 보간은 하지 않습니다(Transform 이 물리 참값). 대기 꼴 루프(EL)와 관계를 짓지 않습니다. 등록표가 편집 표식(툴)이면
//   스텝 작업을 돌리지 않습니다(놓은 모양은 만들어 디버그 그리기·질의에 씀).
// 스레드·결정성(축 10): API 는 tick 스레드 전용. Jolt 를 단일 스레드 작업 시스템으로 스텝합니다. Jolt 는 플랫폼 사이 결정성 빌드
//   (JPH_CROSS_PLATFORM_DETERMINISTIC)이고, 우리 층의 셈(자세 맞춤·모양 틀)도 FMA 축약 없이 같은 차례로 합니다. 같은 놓기·같은 입력이면
//   자세·이벤트 차례가 비트로 같습니다. 콜백(접촉·걸러내기)은 ECS 를 만지지 않고 레코드에 넣어 둔 값만 읽습니다.
//
// 부품(파일의 type)과 칸(축 3):
//   RigidBody3D   kind(STATIC·KINEMATIC·DYNAMIC, 기본 DYNAMIC)·linearVelocity·angularVelocity(놓을 때 처음 값, 라디안/초)·
//                 linearDamping·angularDamping(기본 0.05 — Jolt 기본)·gravityScale(기본 1)·fixedRotation(회전 잠금)·bullet(연속 충돌 —
//                 Jolt LinearCast)·allowSleep(기본 켬)·awake(기본 켬).
//   모양 공통     friction(기본 0.6 — 2D 와 같음)·restitution·density(기본 1000 kg/m³)·sensor·category(기본 1)·mask(기본 전부, 32 비트)·
//                 contactEvents(기본 켬)·hitEvents(기본 끔)·sensorEvents(기본 켬 — 센서도 상대도 켜야 감지)·tangentSpeed(모양 지역 축의 표면
//                 속도 m/s, 컨베이어 — 법선 성분은 버림)·oneWay(한 방향 통과 노드 지역 법선, 0 = 끔 — 아래 「발판」). 두 모양의 friction 은
//                 기하 평균, restitution 은 큰 쪽(Jolt 기본 합치기)입니다.
//   SphereCollider3D    center·radius(기본 0.5).
//   BoxCollider3D       size(기본 1×1×1)·center·rotation(quat). 모서리 둥글림은 Jolt 기본(0.05 m, 반 크기보다 작게 줄임).
//   CapsuleCollider3D   center·rotation·halfHeight(원기둥 부분의 반 길이, 기본 0.5)·radius(기본 0.25). 축은 지역 Y.
//   CylinderCollider3D  center·rotation·halfHeight(기본 0.5)·radius(기본 0.5). 축은 지역 Y.
//   ConvexHullCollider3D points(4 개 이상, 지역 — 볼록 껍질을 씀).
//   MeshCollider3D      mesh(메시 애셋 — CPU 사본이 있어야 함, yr_gltf --cpu-copy)·lod(기본 0)·part(기본 −1 = 그 단계의 모든 부분)·
//                       convex(기본 끔). 정적·키네마틱 몸이면 Jolt MeshShape(삼각형 그대로, 엔진 앞면 = 시계 감김), 동적 몸 아래이거나
//                       convex 면 그 삼각형들이 쓰는 정점의 볼록 껍질(PJ3 축 6). 정점은 노드 변환(스케일·전단 포함)으로 옮기고, 변환이
//                       뒤집기(행렬식 음수)면 감김을 바꿉니다. 퇴화·겹친 삼각형은 Jolt 가 지웁니다.
//   HeightFieldCollider3D heights(N×N 표본, 행 우선 — 표본 (x, z) 는 heights[z·N + x], N ≥ 3 — Jolt 가 블록(2) 둘 이상을 요구)·scale(칸 x·높이 배율·칸 z, 기본 1)·
//                       offset(기본 0)·holeBelow(이 값보다 낮은 표본은 구멍 — 충돌 없음, 기본 끔). 표면은 offset + scale·(x, h, z),
//                       x·z ∈ [0, N−1]. 노드 변환은 회전·축 길이만(전단 버림). 정적·키네마틱 몸 전용(동적 몸 아래면 만들기 실패로 셈).
//                       Jolt 가 표본을 블록 배수로 늘리고(늘린 칸은 구멍) 블록마다 8 비트로 양자화합니다(Jolt 기본).
//   놓기         노드 하나에 모양 하나. 모양은 Transform 사슬로 가장 가까운 조상(자기 노드 포함) RigidBody3D 에 붙고, 없으면 그 모양만의
//                정적 몸을 만듭니다. 몸 하나에 모양이 여럿이면 Jolt 컴파운드(StaticCompoundShape)로 묶습니다(모양 하나면 그 모양 — 틀이
//                몸과 다르면 RotatedTranslatedShape). Transform 이 없는 노드의 모양은 같은 노드의 몸에 붙거나(없으면 정적 몸) 원점의
//                월드 좌표입니다. 몸·모양은 놓기 훅이 쌓아 두고 다음 스텝 앞(또는 질의·flush)에서 놓인 차례대로 만듭니다. 모양이 하나도
//                없는 몸은 Jolt 몸을 만들지 않습니다(모양이 붙으면 만듦, 모양을 다 잃으면 지움 — 속도는 사라짐).
//   스케일       모양은 노드의 전역 변환을 몸의 강체 틀로 옮겨 만듭니다. 볼록 껍질은 점을 그 변환(스케일·전단 포함) 그대로 옮기고, 나머지는
//                축 길이를 곱합니다 — 구 반지름은 세 축 중 큰 것, 상자 크기는 축마다, 캡슐·원기둥은 길이에 Y 축, 반지름에 X·Z 중 큰 것.
//                회전은 변환의 열을 직교화한 것입니다(전단은 버림). 몸 틀에 견준 변환이 바뀌면 스텝 앞에서 다시 만듭니다.
//   걸러내기(축 4) category·mask 는 모양마다(두 모양 a·b 는 (a.category & b.mask) && (b.category & a.mask) 일 때만 닿음). Jolt 의 넓은
//                단계는 몸 단위라 몸의 모양들 category·mask 의 합으로 거르고, 모양 짝은 Jolt 모양 걸러내기(SimShapeFilter)가 정확히 거릅니다.
//                넓은 단계 층은 둘(움직임·정지 — 정적 몸만 정지)입니다. ObjectLayer 값은 (category 합, mask 합, 정지?) 표의 번호입니다.
//   센서         모양마다(Jolt 접촉 설정의 mIsSensor). 센서 모양이 든 몸은 키네마틱·정적 상대도 감지합니다(mCollideKinematicVsNonDynamic).
//   동기화(축 3) 동적: 스텝 뒤 물리 자세 → Transform 전역(부모 링크를 둔 채 지역을 역산 — 부모가 회전 + 비균일 스케일이면 회전은 근사).
//                키네마틱: 스텝 앞 Transform 전역 → 목표 자세(MoveKinematic, 목표 속도). 정적: 만들 때 한 번, Transform 이 바뀌면 스텝 앞에서 옮김.
//   칸 고침     모든 칸이 놓을 때만 듣는 칸입니다(편집 setField 는 노드를 다시 놓음). 실행 중 바꿈은 Jolt 핸들로 합니다.
//
// 발판(축 7·8, PJ4 — 2D PH3 와 같은 꼴):
//   한 방향     oneWay 가 0 이 아닌 모양은 상대가 그 법선(모양 노드의 변환으로 돌린 것 — 역전치, 몸과 함께 돎) 앞쪽에서 올 때만 막습니다:
//               접촉 법선(발판 → 상대)이 법선과 45° 안이고 침투가 얕을 때(Jolt 투기 거리 0.02 m + 두 쪽의 스텝 앞 속력 합 × dt 안)만
//               받습니다. 지난 스텝 끝에 이미 닿아 있던 상대(모양 단위 — 메시 삼각형이 바뀌어도 같은 상대)는 깊이를 보지 않습니다.
//               몸은 Jolt 접촉 확인 콜백(OnContactValidate — 연속 충돌도 같은 콜백), 캐릭터는 CharacterContactListener 의 같은 콜백에서
//               거릅니다. 몸 짝 캐시는 확인 콜백을 건너뛰므로 oneWay 모양이 붙은 몸(자기 정적 몸 포함)은 스텝마다 캐시를 무효로 합니다
//               (그 몸의 다른 접촉도 캐시하지 않음 — 2D 의 접촉 재활용 끔과 같은 뜻). 콜백은 ECS 를 만지지 않고 레코드 값만 읽습니다.
//   내려 통과   passThrough(몸이나 캐릭터 노드, 발판 노드) — 그 몸(의 모든 모양)이나 캐릭터와 그 발판(oneWay 모양만) 사이 접촉을 둘의
//               경계 상자가 떨어질 때까지 끕니다. 스텝 끝에 떨어진 짝을 풉니다. 몸·모양·캐릭터를 지우면 그 짝도 사라집니다.
//   컨베이어    tangentSpeed(위 모양 공통 칸). 실려 가기는 키네마틱 몸의 목표 속도 + 마찰(몸), 땅 속도(캐릭터).
//
// 캐릭터(축 7, PJ4): CharacterController3D 는 Jolt CharacterVirtual 을 감쌉니다. 모양은 부품 안의 캡슐(발이 노드 원점 — 모양 부품과 따로),
//   위는 +Y 고정, 노드 회전은 쓰지 않습니다(보이는 방향은 게임 몫).
//   칸: radius(기본 0.3)·halfHeight(원기둥 부분 반 길이, 기본 0.6 — 키 1.8 m)·maxSlope(걸을 수 있는 경사, 도, 기본 50)·stepHeight(계단,
//       기본 0.4)·stickDown(바닥 붙기 내림, 기본 0.5)·mass(kg, 기본 70 — 밟은 몸을 누름)·maxStrength(밀 수 있는 힘 N, 기본 100)·
//       gravityScale(기본 1)·category·mask·contactEvents(기본 켬)·sensorEvents(기본 켬).
//   움직임: 게임은 setWalk(원하는 수평 속도 m/s — y 는 버림)와 jump(위 속도 m/s — 다음 스텝에 땅에 있으면 씀, 스텝마다 비움)만 줍니다.
//       스텝마다(Jolt 스텝 앞, 캐릭터 풀 차례 — 결정적) 땅에 있고 땅에서 멀어지는 중이 아니면 속도 = 땅 속도(실려 가기) + jump, 아니면 지금 세로
//       속도를 두고 중력 × gravityScale × dt 를 더한 뒤 걸음을 더해 Jolt ExtendedUpdate(계단·바닥 붙기)로 옮기고 Transform 전역 위치에
//       씁니다. 게임이 Transform 을 옮기면(마지막으로 쓴 위치와 다르면) 그 자리로 순간 이동합니다.
//   상태: groundState(ON_GROUND·ON_STEEP_GROUND·NOT_SUPPORTED·IN_AIR — Jolt 와 같은 뜻)·groundNormal·groundVelocity·velocity(마지막 스텝 뒤).
//   안쪽 몸: 캐릭터마다 같은 캡슐의 키네마틱 몸(Jolt mInnerBodyShape)을 둡니다. 레이·겹침·모양 던지기 질의와 센서 이벤트가 이 몸으로
//       캐릭터를 봅니다(node·body 모두 캐릭터 노드). 동적 몸은 그 몸에 얹히고 밀립니다(Jolt 키네마틱 — 캐릭터가 미는 힘은 maxStrength).
//       캐릭터끼리는 Jolt CharacterVsCharacterCollisionSimple 로 부딪힙니다(다른 캐릭터의 안쪽 몸은 무시).
//   이벤트: 캐릭터의 접촉 시작·끝·hit 는 CharacterVirtual 접촉(정적 몸 포함 — 상대 모양의 hitEvents 로 hit)에서, 센서 시작·끝은 안쪽 몸에서
//       나옵니다(안쪽 몸의 몸 접촉 이벤트는 남기지 않음). 캐릭터끼리는 Jolt ID 가 작은 쪽이 A 인 이벤트 하나입니다.
//
// 이벤트(축 9): 스텝마다 Jolt 접촉 콜백을 우리 꼴(PhysicsEvent3D)로 옮겨 쌓습니다. 차례는 콜백 차례(결정적) 안에서 접촉 시작 → 끝 → hit →
//   센서 시작 → 끝. 접촉 단위는 모양 짝(컴파운드의 모양 하나하나)입니다. 두 보기 — stepEvents(마지막 스텝 몫)와 tickEvents(이번 tick 의
//   모든 스텝 누적 — PRIORITY_PHYSICS3D_TICK 에서 비움). 모양을 지우면 그 모양을 가리키는 이벤트의 valid 칸이 꺼집니다.
//   contactEvents 는 두 모양 중 하나라도 켜면, hitEvents 도 하나라도 켜면 남깁니다. 센서는 센서 쪽과 상대 쪽이 다 sensorEvents 를 켜야 합니다.
//
// 디버그 그리기(축 11): Jolt DebugRenderer 를 DebugDraw3D 로 넘깁니다(모든 빌드에 켬). 스텝마다(또는 debugDrawNow) 다시 모아 올립니다.
//
// 수명: 레코드 풀은 맥락과 부품이 함께 쥡니다. 맥락을 먼저 없애면 월드가 사라지고 부품은 빈 핸들이 됩니다.

#include <cstdint>

#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_mesh_asset.h"   // MeshCollider3D 의 AssetRef<MeshAsset> 칸(장 애셋 칸이 AssetLoader 를 씀)
#include "../core/yr_shared_ptr.h"
#include "../core/yr_stage.h"
#include "../core/yr_ticket_vector.h"
#include "../core/yr_time.h"
#include "../core/yr_transform.h"
#include "../core/yr_unique_ptr.h"

namespace yr {

    class PhysicsWorld3D;
    class DebugDraw3D;

    /// RigidBody3D 의 종류(Jolt EMotionType 과 같은 차례).
    enum class RigidBody3DType : uint8_t { STATIC, KINEMATIC, DYNAMIC };

    /// 모양 종류.
    enum class Collider3DKind : uint8_t { SPHERE, BOX, CAPSULE, CYLINDER, CONVEX_HULL, MESH, HEIGHT_FIELD };

    /// 모양 공통 칸(축 3·4·8·9).
    struct Collider3DMaterial {
        float friction = 0.6f;
        float restitution = 0.0f;
        /// kg/m³.
        float density = 1000.0f;
        bool sensor = false;
        uint32_t category = 1;
        uint32_t mask = 0xFFFFFFFFu;
        bool contactEvents = true;
        bool hitEvents = false;
        /// 센서가 이 모양을 감지하려면 켜져 있어야 합니다(센서 모양 자신도 켜야 이벤트가 남).
        bool sensorEvents = true;
        /// 표면 속도(모양 지역 축, m/s — 컨베이어). 접촉 법선 방향 성분은 버립니다.
        vec3 tangentSpeed{ 0, 0, 0 };
        /// 한 방향 통과 법선(노드 지역, 0 = 끔). 상대가 이 쪽에서 올 때만 막습니다.
        vec3 oneWay{ 0, 0, 0 };
    };

    /// 캐릭터의 땅 상태(Jolt CharacterBase::EGroundState 와 같은 차례).
    enum class CharacterGround3D : uint8_t {
        /// 걸을 수 있는 땅 위.
        ON_GROUND,
        /// 너무 가파른 경사 위(미끄러짐).
        ON_STEEP_GROUND,
        /// 닿아 있지만 받쳐 주지 않음(옆벽 등).
        NOT_SUPPORTED,
        /// 공중.
        IN_AIR,
    };

    namespace detail {
        struct PhysicsWorld3DPools;
        struct PhysicsShape3DRec;
        struct PhysicsCharacter3DRec;

        /// 몸 레코드(고정 주소 풀 칸). 부품이 티켓으로 쥡니다.
        struct PhysicsBody3DRec {
            PhysicsWorld3DPools* pools = nullptr;
            Entity node{ nullptr };
            /// 노드의 Transform(없으면 nullptr — 원점에 두고 동기화하지 않음).
            Transform3D<>* transform = nullptr;
            RigidBody3DType type = RigidBody3DType::DYNAMIC;
            vec3 linearVelocity{ 0, 0, 0 };
            vec3 angularVelocity{ 0, 0, 0 };
            float linearDamping = 0.05f;
            float angularDamping = 0.05f;
            float gravityScale = 1.0f;
            bool fixedRotation = false;
            bool bullet = false;
            bool allowSleep = true;
            bool awake = true;
            /// 놓임(놓기 훅이 켬 — 모양이 이 몸을 찾음).
            bool placed = false;
            /// 모양 묶음이 바뀌어 Jolt 몸을 만들거나 모양을 바꿔야 함.
            bool dirty = false;
            /// JPH::BodyID 날값(만들지 않았으면 NO_BODY).
            uint32_t id = 0xFFFFFFFFu;
            /// 마지막으로 맞춘 자세(정적·키네마틱이 Transform 바뀜을 볼 때, 모양 틀).
            vec3 position{ 0, 0, 0 };
            quat rotation;
            /// 이번 스텝의 이동 어림(스텝 앞 속력 × dt, m — oneWay 의 침투 허용에 씀).
            float stepTravel = 0.0f;
            /// 붙은 모양(놓인 차례).
            Array<PhysicsShape3DRec*> shapes;

            PhysicsBody3DRec() = default;
            ~PhysicsBody3DRec();
            PhysicsBody3DRec(const PhysicsBody3DRec&) = delete;
            PhysicsBody3DRec& operator=(const PhysicsBody3DRec&) = delete;
        };

        /// 모양 레코드.
        struct PhysicsShape3DRec {
            PhysicsWorld3DPools* pools = nullptr;
            Entity node{ nullptr };
            Transform3D<>* transform = nullptr;
            Collider3DKind kind = Collider3DKind::SPHERE;
            Collider3DMaterial material;
            /// 지역 가운데·회전(볼록 껍질은 쓰지 않음).
            vec3 center{ 0, 0, 0 };
            quat rotation;
            /// 상자 크기.
            vec3 size{ 1, 1, 1 };
            float radius = 0.0f;
            float halfHeight = 0.0f;
            /// 볼록 껍질 점(지역).
            Array<vec3> points;
            /// 메시(CPU 사본)·단계·부분(−1 = 모두)·볼록 껍질로.
            AssetRef<MeshAsset> mesh;
            uint32_t lod = 0;
            int32_t part = -1;
            bool convex = false;
            /// 높이장 표본(N×N)·N·배율·자리·구멍 문턱.
            Array<float> heights;
            uint32_t samples = 0;
            vec3 heightScale{ 1, 1, 1 };
            vec3 heightOffset{ 0, 0, 0 };
            float holeBelow = -3.402823466e38f;
            bool pending = false;
            /// 붙은 몸(조상 RigidBody3D). nullptr 이면 ownBody 가 이 모양만의 정적 몸(JPH::BodyID 날값, 없으면 NO_BODY).
            PhysicsBody3DRec* body = nullptr;
            uint32_t ownBody = 0xFFFFFFFFu;
            /// 지은 Jolt 모양(JPH::Shape*, 참조 하나를 쥠 — 제 원점의 모양, 사용자 값은 이 레코드). nullptr = 없음.
            void* shape = nullptr;
            /// 몸 틀 안의 자리(모양 원점의 위치·회전 — 몸의 컴파운드가 씀).
            vec3 placePosition{ 0, 0, 0 };
            quat placeRotation;
            /// 지은 때의 몸 틀 견준 변환(3×4, 열 셋 + 이동). 스케일 바뀜 감지.
            float rel[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
            /// 표면 속도의 몸 틀 축 값(지을 때 계산 — 접촉 콜백이 몸 회전으로 돌림).
            vec3 tangentBody{ 0, 0, 0 };
            /// oneWay 의 월드 단위 법선(스텝 앞에 계산 — 접촉 확인 콜백이 읽음). oneWay 가 0 이면 0.
            vec3 oneWayWorld{ 0, 0, 0 };
            /// 캐릭터 안쪽 몸의 레코드면 그 캐릭터(캐릭터 레코드에 든 것 — 풀에 없음, pools 는 nullptr).
            PhysicsCharacter3DRec* character = nullptr;

            PhysicsShape3DRec() = default;
            ~PhysicsShape3DRec();
            PhysicsShape3DRec(const PhysicsShape3DRec&) = delete;
            PhysicsShape3DRec& operator=(const PhysicsShape3DRec&) = delete;
        };

        /// 캐릭터 레코드.
        struct PhysicsCharacter3DRec {
            PhysicsWorld3DPools* pools = nullptr;
            Entity node{ nullptr };
            Transform3D<>* transform = nullptr;
            float radius = 0.3f;
            float halfHeight = 0.6f;
            /// 라디안.
            float maxSlope = 0.0f;
            float stepHeight = 0.4f;
            float stickDown = 0.5f;
            float mass = 70.0f;
            float maxStrength = 100.0f;
            float gravityScale = 1.0f;
            /// 게임 입력(수평 걸음, 다음 스텝의 점프 속도 — 스텝이 비움).
            vec3 walk{ 0, 0, 0 };
            float jump = 0.0f;
            /// 마지막 스텝 뒤 상태.
            CharacterGround3D ground = CharacterGround3D::IN_AIR;
            vec3 groundNormal{ 0, 0, 0 };
            vec3 groundVelocity{ 0, 0, 0 };
            vec3 velocity{ 0, 0, 0 };
            /// 마지막으로 Transform 에 쓴 위치(게임이 옮긴 것을 봄).
            vec3 position{ 0, 0, 0 };
            /// 이번 스텝의 이동 어림(m).
            float stepTravel = 0.0f;
            /// 지난 스텝 끝에 닿아 있던 oneWay 모양(접촉 확인 콜백이 읽음).
            Array<const PhysicsShape3DRec*> touching;
            bool pending = false;
            /// JPH::CharacterVirtual*(참조 하나를 쥠). nullptr = 아직 없음.
            void* character = nullptr;
            /// 안쪽 몸의 모양 레코드(node 는 캐릭터 노드, material 은 category·mask·이벤트 칸, character 는 이 레코드).
            PhysicsShape3DRec shape;

            PhysicsCharacter3DRec() = default;
            ~PhysicsCharacter3DRec();
            PhysicsCharacter3DRec(const PhysicsCharacter3DRec&) = delete;
            PhysicsCharacter3DRec& operator=(const PhysicsCharacter3DRec&) = delete;
        };
    }

    /// 이벤트 종류.
    enum class PhysicsEvent3DKind : uint8_t {
        /// 두 모양이 닿기 시작(point·normal 은 첫 접점·A→B 법선, strength 는 그 점에서 다가온 속도 m/s).
        CONTACT_BEGIN,
        /// 떨어짐(point·normal·strength 없음).
        CONTACT_END,
        /// 문턱 속도를 넘는 부딪힘(hitEvents 를 켠 모양, strength 는 다가온 속도 m/s).
        HIT,
        /// 센서(A)에 모양(B)이 들어옴(점·법선 없음).
        SENSOR_BEGIN,
        /// 나감.
        SENSOR_END,
    };

    /// 이벤트 하나. node 는 모양 부품이 붙은 노드, body 는 그 모양이 붙은 몸의 노드(이 모양만의 정적 몸이면 빈 핸들).
    struct PhysicsEvent3D {
        PhysicsEvent3DKind kind = PhysicsEvent3DKind::CONTACT_BEGIN;
        /// 모양이 아직 있는지(지운 모양이면 false — node·body 도 빈 핸들).
        bool validA = false;
        bool validB = false;
        Entity nodeA{ nullptr };
        Entity nodeB{ nullptr };
        Entity bodyA{ nullptr };
        Entity bodyB{ nullptr };
        /// (JPH::BodyID 날값 << 32) | JPH::SubShapeID 날값(yr_physics_world3d_jolt.h 의 bodyIdOf·subShapeIdOf 로 풂).
        uint64_t shapeA = 0;
        uint64_t shapeB = 0;
        vec3 point{ 0, 0, 0 };
        vec3 normal{ 0, 0, 0 };
        float strength = 0.0f;
        /// 맥락의 스텝 번호(1 부터).
        uint64_t step = 0;
    };

    /// 질의 걸러내기(모양의 category·mask 와 같은 규칙).
    struct PhysicsQueryFilter3D {
        uint32_t category = 1;
        uint32_t mask = 0xFFFFFFFFu;
    };

    /// 질의 결과 하나.
    struct PhysicsHit3D {
        Entity node{ nullptr };
        Entity body{ nullptr };
        /// PhysicsEvent3D::shapeA 와 같은 꼴.
        uint64_t shape = 0;
        /// 레이·모양 던지기의 맞은 점·법선(맞은 모양 바깥쪽)·비율(0~1). 겹침·점은 0.
        vec3 point{ 0, 0, 0 };
        vec3 normal{ 0, 0, 0 };
        float fraction = 0.0f;
    };

    /// 모양 던지기·겹침에 쓰는 질의 모양.
    struct PhysicsQueryShape3D {
        enum class Kind : uint8_t { SPHERE, BOX, CAPSULE };
        Kind kind = Kind::SPHERE;
        /// 가운데(던지기의 시작)와 회전.
        vec3 center{ 0, 0, 0 };
        quat rotation;
        /// SPHERE·CAPSULE 반지름.
        float radius = 0.5f;
        /// BOX 반 크기.
        vec3 halfExtent{ 0.5f, 0.5f, 0.5f };
        /// CAPSULE 원기둥 부분 반 길이(지역 Y).
        float halfHeight = 0.5f;

        static PhysicsQueryShape3D sphere(const vec3& c, float r) {
            PhysicsQueryShape3D s;
            s.center = c;
            s.radius = r;
            return s;
        }
        static PhysicsQueryShape3D box(const vec3& c, const vec3& halfExtent, const quat& rotation = quat()) {
            PhysicsQueryShape3D s;
            s.kind = Kind::BOX;
            s.center = c;
            s.halfExtent = halfExtent;
            s.rotation = rotation;
            return s;
        }
        static PhysicsQueryShape3D capsule(const vec3& c, float halfHeight, float r, const quat& rotation = quat()) {
            PhysicsQueryShape3D s;
            s.kind = Kind::CAPSULE;
            s.center = c;
            s.halfHeight = halfHeight;
            s.radius = r;
            s.rotation = rotation;
            return s;
        }
    };

    /// RigidBody3D 부품.
    struct RigidBody3D {
        RigidBody3DType type = RigidBody3DType::DYNAMIC;
        vec3 linearVelocity{ 0, 0, 0 };
        vec3 angularVelocity{ 0, 0, 0 };
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
        float gravityScale = 1.0f;
        bool fixedRotation = false;
        bool bullet = false;
        bool allowSleep = true;
        bool awake = true;
        detail::PhysicsBody3DRec* rec = nullptr;
        /// 풀(티켓보다 늦게 소멸).
        SharedPtr<detail::PhysicsWorld3DPools> pools;
        UniqueTicket ticket;

        /// JPH::BodyID 날값(아직 만들지 않았거나 월드가 없으면 0xFFFFFFFF). yr_physics_world3d_jolt.h 의 bodyIdOf 로 풂.
        uint32_t handle() const noexcept { return rec ? rec->id : 0xFFFFFFFFu; }
    };

    /// 모양 부품 공통 꼴.
    struct Collider3DBase {
        Collider3DMaterial material;
        detail::PhysicsShape3DRec* rec = nullptr;
        SharedPtr<detail::PhysicsWorld3DPools> pools;
        UniqueTicket ticket;

        /// 지은 Jolt 모양(const JPH::Shape*, 제 원점 — 몸 틀 안 자리는 rec 의 placePosition·placeRotation, yr_physics_world3d_jolt.h 의
        /// shapeOf 로 풂). 아직 없으면 nullptr.
        const void* handle() const noexcept { return rec ? rec->shape : nullptr; }
    };

    struct SphereCollider3D : Collider3DBase {
        vec3 center{ 0, 0, 0 };
        float radius = 0.5f;
    };
    struct BoxCollider3D : Collider3DBase {
        vec3 size{ 1, 1, 1 };
        vec3 center{ 0, 0, 0 };
        quat rotation;
    };
    struct CapsuleCollider3D : Collider3DBase {
        vec3 center{ 0, 0, 0 };
        quat rotation;
        float halfHeight = 0.5f;
        float radius = 0.25f;
    };
    struct CylinderCollider3D : Collider3DBase {
        vec3 center{ 0, 0, 0 };
        quat rotation;
        float halfHeight = 0.5f;
        float radius = 0.5f;
    };
    struct ConvexHullCollider3D : Collider3DBase {
        Array<vec3> points;
    };
    struct MeshCollider3D : Collider3DBase {
        AssetRef<MeshAsset> mesh;
        uint32_t lod = 0;
        int32_t part = -1;
        bool convex = false;
    };
    struct HeightFieldCollider3D : Collider3DBase {
        Array<float> heights;
        vec3 scale{ 1, 1, 1 };
        vec3 offset{ 0, 0, 0 };
        /// 기본 = 가장 낮은 float(구멍 없음).
        float holeBelow = -3.402823466e38f;
    };

    /// 캐릭터 이동기 부품(Jolt CharacterVirtual — 위 머리말 「캐릭터」).
    struct CharacterController3D {
        float radius = 0.3f;
        float halfHeight = 0.6f;
        /// 도.
        float maxSlope = 50.0f;
        float stepHeight = 0.4f;
        float stickDown = 0.5f;
        float mass = 70.0f;
        float maxStrength = 100.0f;
        float gravityScale = 1.0f;
        uint32_t category = 1;
        uint32_t mask = 0xFFFFFFFFu;
        bool contactEvents = true;
        bool sensorEvents = true;
        detail::PhysicsCharacter3DRec* rec = nullptr;
        SharedPtr<detail::PhysicsWorld3DPools> pools;
        UniqueTicket ticket;

        /// 원하는 수평 속도(m/s, y 는 버림). 바꿀 때까지 이어집니다.
        void setWalk(const vec3& velocity) noexcept {
            if (rec) { rec->walk = vec3(velocity.x, 0.0f, velocity.z); }
        }
        /// 다음 스텝에 땅에 있으면 위로 이 속도(m/s)를 줍니다(그 스텝이 비움 — 공중이면 버림).
        void jump(float speed) noexcept {
            if (rec) { rec->jump = speed; }
        }
        CharacterGround3D groundState() const noexcept { return rec ? rec->ground : CharacterGround3D::IN_AIR; }
        bool onGround() const noexcept { return rec && rec->ground == CharacterGround3D::ON_GROUND; }
        vec3 groundNormal() const noexcept { return rec ? rec->groundNormal : vec3(0, 0, 0); }
        vec3 groundVelocity() const noexcept { return rec ? rec->groundVelocity : vec3(0, 0, 0); }
        vec3 velocity() const noexcept { return rec ? rec->velocity : vec3(0, 0, 0); }
        /// JPH::CharacterVirtual*(yr_physics_world3d_jolt.h 의 characterOf 로 풂). 아직 없으면 nullptr.
        void* handle() const noexcept { return rec ? rec->character : nullptr; }
    };

    namespace detail {
        /// 맥락의 레코드 풀과 이벤트 목록. 맥락·부품이 함께 쥡니다.
        struct PhysicsWorld3DPools {
            TicketVector<PhysicsBody3DRec> bodies;
            TicketVector<PhysicsShape3DRec> shapes;
            /// 몸의 Transform(TransformNode 주소) → 몸.
            HashMap<const void*, PhysicsBody3DRec*> bodyByTransform;
            /// 만들기를 기다리는 모양(놓인 차례)과 모양 묶음이 바뀐 몸(바뀐 차례).
            Array<PhysicsShape3DRec*> pendingShapes;
            Array<PhysicsBody3DRec*> dirtyBodies;
            /// 월드(맥락의 Impl, nullptr = 월드 없음 — 맥락이 사라짐).
            void* world = nullptr;
            Array<PhysicsEvent3D> stepEvents;
            Array<PhysicsEvent3D> tickEvents;
            TicketVector<PhysicsCharacter3DRec> characters;
            /// 만들기를 기다리는 캐릭터(놓인 차례).
            Array<PhysicsCharacter3DRec*> pendingCharacters;
            /// passThrough 로 접촉을 끈 짝(몸이나 캐릭터 하나, 발판 모양). 확인 콜백이 읽고 스텝 끝에 떨어진 것을 풂.
            struct PassPair {
                PhysicsBody3DRec* body;
                PhysicsCharacter3DRec* character;
                PhysicsShape3DRec* platform;
            };
            Array<PassPair> passPairs;

            /// 그 노드의 모양을 가리키는 이벤트를 무효로(모양을 지울 때 — 노드 하나에 모양 하나).
            void invalidateEvents(const Entity& node);
            /// 그 몸·캐릭터·발판이 든 짝을 지움(nullptr 인 것은 보지 않음).
            void dropPassPairs(const void* owner, const PhysicsShape3DRec* platform);
            /// 몸의 모양 묶음이 바뀜(다음 flush 에서 Jolt 몸을 만들거나 모양을 바꿈).
            void markDirty(PhysicsBody3DRec* body);
        };
    }

    class PhysicsWorld3D {
    public:
        /// 부품의 Manager 인자(getComponent 에 같은 인자로 씀).
        static constexpr uint32_t PERIOD = NEVER;
        /// 기본 스텝 주기(60Hz).
        static constexpr Duration DEFAULT_PERIOD = Duration::us(16'667);

        /// 디버그 그리기 고르기(비트).
        enum DebugDrawFlags : uint32_t {
            /// 모양(면 — 움직임 종류·잠듦 색, Jolt 기본 색).
            DRAW_SHAPES = 1u << 0,
            /// 모양 선만(DRAW_SHAPES 와 함께면 선으로).
            DRAW_WIREFRAME = 1u << 1,
            /// 접점(스텝 동안 Jolt 가 그림 — 스텝 뒤 그리기에만 나옴).
            DRAW_CONTACTS = 1u << 2,
            /// 경계 상자.
            DRAW_BOUNDS = 1u << 3,
            /// 질량 중심 틀.
            DRAW_MASS = 1u << 4,
        };

        /// 맥락 만들 때의 한도(Jolt PhysicsSystem::Init).
        struct Limits {
            uint32_t maxBodies = 16384;
            uint32_t maxBodyPairs = 65536;
            /// 접촉 제약 수. 스텝마다 이만큼의 제약 배열을 임시 메모리에서 잡으니(제약 하나 수백 바이트) tempBytes 와 함께 키웁니다.
            uint32_t maxContactConstraints = 20480;
            /// 스텝 임시 메모리(바이트). 기본값들은 Jolt 견본 앱의 크기.
            uint32_t tempBytes = 32u << 20;
        };

        /// 진단용 수치.
        struct Stats {
            /// 몸 부품 수·모양 부품 수.
            uint32_t bodies = 0;
            uint32_t shapes = 0;
            /// Jolt 월드의 몸 수(모양만의 정적 몸 포함).
            uint32_t worldBodies = 0;
            uint32_t pending = 0;
            uint64_t steps = 0;
            /// 만들기에 실패한 모양 수(놓기 훅이 걸러내지 못한 것 — 볼록 껍질이 안 나옴 등).
            uint32_t failures = 0;
            /// ObjectLayer 표의 줄 수.
            uint32_t layers = 0;
            /// 캐릭터 부품 수(만든 것과 기다리는 것).
            uint32_t characters = 0;
            /// passThrough 로 끈 짝 수.
            uint32_t passPairs = 0;
        };

        /// 월드를 만들고(첫 월드면 Jolt 타입을 등록) 스텝 작업을 등록합니다.
        PhysicsWorld3D() : PhysicsWorld3D(Limits()) {}
        explicit PhysicsWorld3D(const Limits& limits);
        ~PhysicsWorld3D();
        PhysicsWorld3D(const PhysicsWorld3D&) = delete;
        PhysicsWorld3D& operator=(const PhysicsWorld3D&) = delete;

        /// RigidBody3D·모양 일곱(Sphere·Box·Capsule·Cylinder·ConvexHull·Mesh·HeightFieldCollider3D)·CharacterController3D 를 등록표에 넣습니다.
        /// 등록표가 편집 표식(툴)이면 스텝 작업을 멈춥니다(setRunning(false)). 이름이 이미 있으면 그 부품만 알리고 넘어가며 false.
        bool registerParts(StageRegistry& registry);

        // ---- 월드 값
        void setGravity(const vec3& g);
        vec3 gravity() const noexcept { return gravity_; }
        /// 스텝 주기(기준 틱 1µs 의 배수로 내림). 0 이하면 false. 다음 스텝부터.
        bool setStepPeriod(Duration period);
        Duration stepPeriod() const noexcept { return period_; }
        /// 충돌 스텝(1 이상, 기본 1 — 한 스텝을 몇으로 나눠 충돌을 볼지).
        bool setCollisionSteps(int count);
        int collisionSteps() const noexcept { return collisionSteps_; }
        /// hit 이벤트 문턱 속도(m/s, 0 이상). 기본 1.
        bool setHitEventThreshold(float speed);
        /// 스텝 작업을 돌릴지(기본 켬, 편집 표식이면 끔). 끄면 step() 을 직접 부를 때만 나아갑니다.
        void setRunning(bool on) noexcept { running_ = on; }
        bool running() const noexcept { return running_; }

        /// 한 스텝 나아갑니다(쌓인 몸·모양·캐릭터 만들기 → 정적·키네마틱 맞춤 → 발판 값 → 캐릭터 → Jolt 스텝 → 동적 쓰기 → 이벤트 →
        /// 내려 통과 짝 풀기 → 디버그 그리기).
        /// 스텝 작업이 부르는 것과 같습니다(시험·스텝 수동).
        void step();
        /// 쌓인 몸·모양을 지금 만듭니다(질의 앞에서도 부름).
        void flush();

        // ---- 질의(축 9) — 앞에서 flush 를 부름. 결과 차례는 결정적(비율, 같으면 shape 값 차례)
        /// from → to 레이의 가장 가까운 맞음. 없으면 false.
        bool rayCast(const vec3& from, const vec3& to, PhysicsHit3D* out, const PhysicsQueryFilter3D& filter = {});
        /// from → to 레이의 모든 맞음(모양마다 하나, 비율 차례). out 을 비우고 채움. 찾은 수.
        uint32_t rayCastAll(const vec3& from, const vec3& to, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter = {});
        /// 질의 모양과 겹치는 모양들(shape 값 차례). out 을 비우고 채움. 질의 모양이 맞지 않으면 알리고 0.
        uint32_t overlap(const PhysicsQueryShape3D& shape, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter = {});
        /// 점을 품은 모양들(shape 값 차례). 찾은 수.
        uint32_t overlapPoint(const vec3& point, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter = {});
        /// 경계 상자가 겹치는 몸들(넓은 단계 — 몸 단위라 걸러내기는 몸의 모양들 category·mask 의 합, 모양 자체는 안 겹칠 수 있음).
        /// node·body 는 몸 노드(모양만의 정적 몸이면 node 는 그 모양 노드, body 는 빈 핸들), shape 의 아래 32 비트는 0xFFFFFFFF. shape 값 차례.
        uint32_t overlapBounds(const vec3& min, const vec3& max, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter = {});
        /// 질의 모양을 translation 만큼 던져 가장 먼저 맞는 것(처음부터 겹친 것은 비율 0). 없으면 false.
        bool shapeCast(const PhysicsQueryShape3D& shape, const vec3& translation, PhysicsHit3D* out, const PhysicsQueryFilter3D& filter = {});

        // ---- 이벤트(축 9)
        /// 마지막 스텝 몫.
        const Array<PhysicsEvent3D>& stepEvents() const noexcept { return pools_->stepEvents; }
        /// 이번 tick 누적(PRIORITY_PHYSICS3D_TICK 프레임 작업이 비움).
        const Array<PhysicsEvent3D>& tickEvents() const noexcept { return pools_->tickEvents; }
        /// tick 누적을 지금 비웁니다(프레임 작업 없이 step() 을 직접 부르는 시험).
        void clearTickEvents() noexcept { pools_->tickEvents.clear(); }

        // ---- 발판(축 8)
        /// body 노드(RigidBody3D 나 CharacterController3D)와 platform 노드의 oneWay 모양 사이 접촉을, 둘의 경계 상자가 떨어질 때까지 끕니다
        /// (다음 스텝부터 — 몸은 깨움). 몸·모양이 없거나 아직 만들지 못했거나 발판이 oneWay 가 아니면 알리고 false. 이미 끈 짝이면 true.
        bool passThrough(const Entity& body, const Entity& platform);

        // ---- 디버그 그리기(축 11)
        /// Jolt DebugRenderer → draw(만든 것이어야 함)의 선·삼각형으로 그립니다. 스텝마다(또는 debugDrawNow) draw 를 비우고 다시 모아
        /// commit 합니다(draw 는 이 맥락 전용으로 씀). flags 0 이나 draw nullptr 이면 끕니다. draw 는 맥락이 끄거나 사라질 때까지 살아 있어야 합니다.
        void setDebugDraw(DebugDraw3D* draw, uint32_t flags);
        uint32_t debugDrawFlags() const noexcept { return drawFlags_; }
        /// 지금 월드로 디버그 그리기를 다시 짓습니다(스텝을 돌리지 않는 툴 보기). 꺼져 있으면 아무것도 하지 않습니다. camera 는 Jolt 의 LOD 고르기
        /// 기준(기본 원점).
        void debugDrawNow();
        void setDebugDrawCamera(const vec3& camera) noexcept { drawCamera_ = camera; }

        /// JPH::PhysicsSystem*(yr_physics_world3d_jolt.h 의 systemOf 로 풂). 월드가 없으면 nullptr.
        void* handle() const noexcept;
        /// Jolt 를 직접 부르는 쪽(몸을 손으로 만드는 길)이 쓸 JPH::ObjectLayer: (category, mask, 정지) 줄의 번호(없으면 표에 더함 — 줄지 않음).
        /// still 은 정적 몸만 true(넓은 단계의 정지 층). 이 층 표의 걸러내기는 모양 부품과 같은 규칙((c1 & m2) && (c2 & m1)).
        uint32_t objectLayer(uint32_t category, uint32_t mask, bool still);
        Stats stats() const;

        struct Impl;

    private:
        /// 몸의 모양 묶음을 Jolt 몸으로(만들거나 모양을 바꾸거나, 모양이 없으면 지움).
        void buildBody(detail::PhysicsBody3DRec& b);
        /// 모양 하나의 Jolt 모양을 짓습니다(몸 틀 = 붙은 몸 자세 또는 노드 자세). 실패하면 알리고 false.
        bool buildShape(detail::PhysicsShape3DRec& s);
        /// 몸 없는 모양의 자기 정적 몸을 만들거나 모양을 바꿉니다.
        void buildOwnBody(detail::PhysicsShape3DRec& s);
        /// 캐릭터의 Jolt CharacterVirtual(과 안쪽 몸)을 만듭니다. 실패하면 알리고 false.
        bool buildCharacter(detail::PhysicsCharacter3DRec& c);
        void drawWorld(bool clear);

        SharedPtr<detail::PhysicsWorld3DPools> pools_;
        vec3 gravity_{ 0.0f, -9.81f, 0.0f };
        Duration period_ = DEFAULT_PERIOD;
        int collisionSteps_ = 1;
        float hitThreshold_ = 1.0f;
        bool running_ = true;
        uint64_t steps_ = 0;
        uint32_t failures_ = 0;
        uint32_t drawFlags_ = 0;
        DebugDraw3D* draw_ = nullptr;
        vec3 drawCamera_{ 0, 0, 0 };
        UniquePtr<Impl> impl_;
    };
}

// 물리 부품의 Manager 고르기(yr_stage_scene.h 끝과 같은 꼴): NEVER·0·MarkCompact 로 붙으므로 인자 없는 getComponent 도 같은 저장소로.
namespace yr::detail {
    template<> struct ManagerFor<RigidBody3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<RigidBody3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<SphereCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<SphereCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<BoxCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<BoxCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<CapsuleCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<CapsuleCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<CylinderCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<CylinderCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<ConvexHullCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<ConvexHullCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<MeshCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<MeshCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<HeightFieldCollider3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<HeightFieldCollider3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<CharacterController3D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<CharacterController3D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
}

#endif
