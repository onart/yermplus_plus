#ifndef YR_PHYSICS_WORLD2D_H_
#define YR_PHYSICS_WORLD2D_H_

// 2D 물리 맥락(spec-52 PH, Box2D v3.2.0 — externals/box2d). 최상위 옵션 YERM_PHYSICS2D(코드 정의 YR_PHYSICS2D).
//
//   PhysicsWorld2D physics;                       // 월드 하나(Box2D 월드), 60Hz 고정 스텝 작업을 듦
//   physics.registerParts(parts);                 // RigidBody2D·…Collider2D 다섯을 등록표에(2D 맥락 StageScene2DContext 와 같은 등록표)
//   level.load(assets, "stages/level1.yrstage", parts);
//   physics.setDebugDraw(&scene, &pipe, PhysicsWorld2D::DRAW_SHAPES);   // 끄려면 flags 0
//
// 단위: 월드 단위 = 픽셀(2D 씬 좌표 그대로, y 아래). Box2D 의 길이 단위(픽셀/미터)를 b2SetLengthUnitsPerMeter 로 맞춰
//   0.1~10 m 에 맞춘 Box2D 의 문턱들이 픽셀 세계에서도 같은 크기로 돕니다. 우리 층에서 단위를 바꾸지 않으므로
//   Box2D 핸들을 직접 쓸 때(yr_physics_world2d_box2d.h)도 같은 단위입니다. 속도 px/s, 밀도 px² 당, 중력 기본 (0, 9.8 × 픽셀/미터) px/s².
//   회전은 Transform2D 와 같은 방향(x 축이 y 축 쪽으로 — y 아래라 화면에서 시계 방향이 양수)입니다.
// 이 헤더는 Box2D 헤더를 넣지 않습니다. Box2D API 를 직접 부를 곳만 yr_physics_world2d_box2d.h 를 넣습니다.
//
// 월드(축 3-4): 맥락마다 하나. 그 등록표로 놓이는 모든 장(프리팹·따로 읽은 장)이 같은 월드를 나눕니다.
// 스텝(축 4): 맥락이 주기 작업(기본 16,667µs = 60Hz, PRIORITY_PHYSICS2D)을 들고 Box2D 를 서브스텝 4 로 돌립니다. 렌더 보간은 하지
//   않습니다(Transform2D 가 물리 참값). 대기 꼴 루프(EL)와 관계를 짓지 않습니다 — 월드가 있는 동안 스텝 작업이 그대로 돕니다.
//   등록표가 편집 표식(툴)이면 스텝 작업을 돌리지 않습니다(놓은 모양은 만들어 디버그 그리기·질의에 씀).
// 스레드(축 9): API 는 tick 스레드 전용. Box2D 작업 콜백을 걸지 않고 단일 스레드로 스텝합니다. 결정성: 같은 빌드·같은 플랫폼에서
//   같은 놓기·같은 입력이면 자세·이벤트 순서가 비트로 같습니다.
//
// 부품(파일의 type)과 칸(축 3):
//   RigidBody2D   kind(STATIC·KINEMATIC·DYNAMIC, 기본 DYNAMIC — 파일의 "type" 은 부품 이름 자리라 Light2D 처럼 kind)·linearVelocity·angularVelocity(놓을 때 처음 값, 라디안/초 — 인스펙터는 도)·
//                 linearDamping·angularDamping·gravityScale(기본 1)·fixedRotation·bullet·allowSleep(기본 켬)·awake(기본 켬).
//   모양 공통     friction(기본 0.6)·restitution·density(기본 1, px² 당)·sensor·category(기본 1)·mask(기본 전부, 32 비트)·
//                 contactEvents(기본 켬)·hitEvents(기본 끔)·sensorEvents(기본 켬 — 센서가 이 모양을 감지하려면 켜져 있어야 함, Box2D 는
//                 센서 쪽과 상대 쪽이 다 켜야 감지)·oneWay(한 방향 통과 지역 법선, 0 = 끔)·tangentSpeed(표면 속도 px/s, 컨베이어).
//   CircleCollider2D   center·radius(기본 16).
//   CapsuleCollider2D  center1·center2·radius.
//   BoxCollider2D      size(기본 32×32)·center·angle(라디안, 인스펙터는 도)·radius(모서리 둥글림).
//   PolygonCollider2D  points(3~8 개 — 볼록 껍질을 씀)·radius.
//   ChainCollider2D    points(열린 사슬 2 개 이상, loop 면 3 개 이상)·loop. 한 면만 막습니다(감김 방향의 오른쪽 법선 — Box2D 체인).
//                      열린 사슬의 유령 점은 양 끝을 곧게 늘려 둡니다. density·sensor·contactEvents·hitEvents 는 쓰지 않습니다(체인엔 없음).
//   놓기         노드 하나에 모양 하나. 모양은 Transform2D 사슬로 가장 가까운 조상(자기 노드 포함) RigidBody2D 에 붙고, 없으면 그 모양만의
//                정적 몸을 만듭니다. Transform2D 가 없는 노드의 모양은 같은 노드의 몸에 붙거나(없으면 정적 몸) 원점의 월드 좌표입니다.
//                몸·모양은 놓기 훅이 쌓아 두고 다음 스텝 앞(또는 질의·flush)에서 놓인 차례대로 만듭니다.
//   스케일       모양 점은 노드의 전역 변환(스케일·전단 포함)을 몸의 강체 틀로 옮겨 만듭니다. 원·캡슐 반지름은 두 축 배율 중 큰 쪽을
//                곱합니다. 상자는 네 귀퉁이를 옮긴 다각형입니다. 스케일이 바뀌면(몸 틀에 견준 변환이 달라지면) 스텝 앞에서 다시 만듭니다.
//   동기화(축 3-3) 동적: 스텝 뒤 물리 자세 → Transform2D 전역(부모 링크를 둔 채 지역을 역산 — 부모가 회전 + 비균일 스케일이면 회전은
//                근사). 키네마틱: 스텝 앞 Transform2D 전역 → 목표 자세(b2Body_SetTargetTransform, 목표 속도). 정적: 만들 때 한 번,
//                Transform2D 가 바뀌면 스텝 앞에서 옮김.
//   칸 고침     모든 칸이 놓을 때만 듣는 칸입니다(편집 setField 는 노드를 다시 놓음). 실행 중 바꿈은 Box2D 핸들로 합니다.
//
// 발판(축 6, PH3):
//   실려 가기   키네마틱 발판의 목표 속도 + 마찰(따로 없음).
//   한 방향     oneWay 가 0 이 아닌 모양은 상대가 그 법선(모양 노드의 변환으로 돌린 것 — 몸과 함께 돎) 앞쪽에서 올 때만 막습니다:
//               접촉 법선(발판 → 상대)이 법선과 45° 안이고 침투가 얕을 때(Box2D 투기 거리 + 두 몸의 스텝 앞 속력 합 × dt 안 —
//               빨리 떨어지는 몸이 처음 닿는 스텝에 이미 박힌 만큼)만 받습니다. 지난 스텝 끝에 이미 닿아 있던 상대는 깊이를 보지 않습니다
//               (얹혀 있다 잠긴 만큼을 부드러운 접촉이 밀어내는 동안 — 상자끼리 접점 번호는 스텝마다 바뀔 수 있어 접점 단위가 아니라
//               상대 모양 단위로 셈). 빠른 몸의 연속 충돌도 같은
//               각으로 거릅니다. 맥락이 사전 풀이 콜백을 월드에 걸고 oneWay 모양만 사전 풀이를 켭니다. 그 모양이 붙은 몸(자기 정적 몸
//               포함)은 접촉 재활용을 끕니다(재활용된 접촉엔 콜백이 불리지 않음 — 그 몸의 다른 모양 접촉도 재활용하지 않음).
//               콜백은 ECS 를 만지지 않고 레코드에 넣어 둔 값만 읽습니다(스텝 앞에 월드 법선을 계산해 둠).
//   내려 통과   passThrough(몸 노드, 발판 노드) — 그 몸의 모든 모양과 그 발판(oneWay 모양만) 사이 접촉을, 둘의 AABB 가 떨어질 때까지
//               끕니다. 스텝 끝에 떨어진 짝을 풉니다. 몸·모양을 지우면 그 짝도 사라집니다.
//   컨베이어    tangentSpeed(Box2D 표면 재질 값 그대로 — 두 모양의 합, 부호도 그대로: y 가 아래로 느는 화면에서 위에 얹힌 몸은
//               + 면 −x 쪽으로 실려 감).
//
// 타일맵 충돌(축 7, PH4):
//   TileMapCollider2D  같은 노드의 TileMap 부품(렌더러가 있으면 그 편집용 칸, 없으면 애셋)의 층 하나(layer — 층 이름, 비면 첫 층)를
//                      모양으로 짓습니다. 다른 모양처럼 조상 RigidBody2D 에 붙거나 자기 정적 몸이고, 모양 공통 칸은 종류 표가 빌 때의
//                      SOLID 재질입니다(oneWay 는 쓰지 않음 — 한 방향 칸은 ONE_WAY 종류로). 칸의 지역 사각형은 TileMap 격자 그대로
//                      (origin + (x, y) × cellSize)이고 노드의 변환을 거칩니다.
//   TileCollisionKind2D 종류 표의 한 줄(종류마다 부품 하나, 아무 노드에나): collider(@ 로 TileMapCollider2D 노드)·kind(타일셋 충돌
//                      종류 1~255)·shape·points·모양 공통 칸. 표가 비면 종류 1 이상이 모두 SOLID 입니다. 표가 있으면 표에 없는 종류는
//                      막지 않습니다. 같은 collider 에 같은 kind 가 둘이면 먼저 놓인 것을 쓰고 알립니다. collider 는 참조라 장의 준비
//                      훅에서 읽고, 비어 있으면 알린 뒤 그 줄을 쓰지 않습니다(마무리 훅은 참조 풀기 전이라 칸 오류로 셀 수 없음).
//     SOLID            이웃 SOLID 칸과 이어 바깥 윤곽선 체인(한 면, 닫힌 고리 — 이음새 없음, 구멍은 안쪽 고리)으로 짓습니다.
//                      category·mask·sensorEvents 가 같은 종류끼리 한 덩어리로 잇고, 재질(friction·restitution·tangentSpeed)·
//                      contactEvents·hitEvents 는 조각마다 그 칸 종류의 것입니다. 곧게 이어진 같은 종류 변은 한 조각으로 합칩니다.
//                      sensor 인 SOLID 종류는 칸마다 상자(센서는 체인이 못 됨).
//     POLYGON          칸마다 다각형 — points 는 칸 안 비율(0~1, 3~8 개, 볼록 껍질), 칸의 뒤집기(D → X → Y, 그리기와 같은 차례)를
//                      따릅니다. 경사를 윤곽에 합치지 않습니다(남은 것). oneWay 도 받습니다.
//     ONE_WAY          가로로 이어진 같은 종류 칸의 윗변을 선분 하나로, oneWay(기본 (0, −1) — 위에서만 막음).
//   다시 짓기          층을 통째로 이음새 없이 짓습니다(축 7-3 나). 층의 editCount·고른 층·격자·종류 표·TileMap 칸 출처가 바뀌면
//                      다음 스텝 앞에서 한 번 다시 짓습니다. 타일셋 충돌 표를 고친 것은 감지하지 않습니다(층에 setTileSet 을 다시).
//   이벤트·질의        node 는 TileMapCollider2D 노드입니다. passThrough(몸, 타일 노드)는 그 층의 oneWay 조각 모두와의 짝입니다.
//
// 이벤트(축 8): 스텝마다 Box2D 이벤트를 우리 꼴(PhysicsEvent2D)로 옮겨 쌓습니다. 차례는 Box2D 의 것(결정적) — 접촉 시작 → 끝 → hit →
//   센서 시작 → 끝. 두 보기 — stepEvents(마지막 스텝 몫, 같은 주기 로직이 물리 뒤 우선순위에서 읽음)와 tickEvents(이번 tick 의
//   모든 스텝 누적, 프레임 작업이 읽음 — PRIORITY_PHYSICS2D_TICK 에서 비움). 모양을 지우면 그 모양을 가리키는 이벤트의 valid 칸이 꺼집니다.
//
// 수명: 레코드 풀은 맥락과 부품이 함께 쥡니다. 맥락을 먼저 없애면 월드가 사라지고 부품은 빈 핸들이 됩니다.

#include <cstdint>

#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_shared_ptr.h"
#include "../core/yr_script_tag.h"
#include "../core/yr_stage.h"
#include "../core/yr_ticket_vector.h"
#include "../core/yr_time.h"
#include "../core/yr_transform.h"
#include "../core/yr_unique_ptr.h"
#include "../scene/yr_scene.h"

namespace yr {

    class PhysicsWorld2D;
    class SpritePipeline;

    /// RigidBody2D 의 종류(Box2D b2BodyType 과 같은 차례).
    enum class RigidBody2DType : uint8_t { STATIC, KINEMATIC, DYNAMIC };

    /// 모양 종류.
    enum class Collider2DKind : uint8_t { CIRCLE, CAPSULE, BOX, POLYGON, CHAIN, TILEMAP };

    /// 타일 충돌 종류의 모양(TileCollisionKind2D::shape).
    enum class TileCollision2DShape : uint8_t { SOLID, POLYGON, ONE_WAY };

    /// 모양 공통 칸(축 3-2·6·8).
    struct Collider2DMaterial {
        float friction = 0.6f;
        float restitution = 0.0f;
        /// px² 당.
        float density = 1.0f;
        bool sensor = false;
        uint32_t category = 1;
        uint32_t mask = 0xFFFFFFFFu;
        bool contactEvents = true;
        bool hitEvents = false;
        /// 센서가 이 모양을 감지하려면 켜져 있어야 합니다(센서 모양 자신도 켜야 이벤트가 남).
        bool sensorEvents = true;
        /// 한 방향 통과 지역 법선(0 = 끔, 길이는 쓰지 않음). 모양 노드의 변환으로 돌립니다.
        vec2 oneWay{ 0, 0 };
        /// 표면 속도(px/s, 컨베이어 — 감김 방향).
        float tangentSpeed = 0.0f;
    };

    namespace detail {
        struct PhysicsWorld2DPools;
        struct PhysicsShape2DRec;

        /// 몸 레코드(고정 주소 풀 칸). 부품이 티켓으로 쥡니다.
        struct PhysicsBody2DRec {
            PhysicsWorld2DPools* pools = nullptr;
            Entity node{ nullptr };
            /// 노드의 Transform2D(없으면 nullptr — 원점에 두고 동기화하지 않음).
            Transform2D<>* transform = nullptr;
            RigidBody2DType type = RigidBody2DType::DYNAMIC;
            vec2 linearVelocity{ 0, 0 };
            float angularVelocity = 0.0f;
            float linearDamping = 0.0f;
            float angularDamping = 0.0f;
            float gravityScale = 1.0f;
            bool fixedRotation = false;
            bool bullet = false;
            bool allowSleep = true;
            bool awake = true;
            /// 만들기를 기다림(놓기 훅이 켬).
            bool pending = false;
            /// b2BodyId(0 = 없음).
            uint64_t id = 0;
            /// 마지막으로 맞춘 자세(정적·키네마틱이 Transform2D 바뀜을 볼 때).
            vec2 position{ 0, 0 };
            complex rotation;
            /// 붙은 모양(만든 것).
            Array<PhysicsShape2DRec*> shapes;
            /// 이번 스텝의 이동 어림(스텝 앞 속력 × dt, px — oneWay 의 침투 허용에 씀).
            float stepTravel = 0.0f;

            PhysicsBody2DRec() = default;
            ~PhysicsBody2DRec();
            PhysicsBody2DRec(const PhysicsBody2DRec&) = delete;
            PhysicsBody2DRec& operator=(const PhysicsBody2DRec&) = delete;
        };

        /// 모양 레코드.
        struct PhysicsShape2DRec {
            PhysicsWorld2DPools* pools = nullptr;
            Entity node{ nullptr };
            Transform2D<>* transform = nullptr;
            Collider2DKind kind = Collider2DKind::CIRCLE;
            Collider2DMaterial material;
            /// 원 center, 캡슐 center1·center2, 상자 center·size.
            vec2 a{ 0, 0 };
            vec2 b{ 0, 0 };
            float radius = 0.0f;
            /// 상자 각(라디안).
            float angle = 0.0f;
            bool loop = false;
            /// 다각형·체인 점(지역).
            Array<vec2> points;
            bool pending = false;
            /// 붙은 몸(조상 RigidBody2D). nullptr 이면 ownBody 가 이 모양만의 정적 몸.
            PhysicsBody2DRec* body = nullptr;
            uint64_t ownBody = 0;
            /// b2ShapeId(체인이면 b2ChainId), 0 = 없음.
            uint64_t id = 0;
            /// 만들 때의 몸 틀 견준 변환(열 둘 + 이동, 2×3). 스케일 바뀜 감지.
            float rel[6] = { 1, 0, 0, 1, 0, 0 };
            /// oneWay 의 월드 단위 법선(스텝 앞에 계산, 사전 풀이 콜백이 읽음). oneWay 가 0 이면 0.
            vec2 oneWayWorld{ 0, 0 };
            /// oneWay 모양이 지난 스텝 끝에 닿아 있던 상대 모양(Box2D 모양 id 날값 — 사전 풀이가 읽기만 함).
            Array<uint64_t> touching;

            /// TILEMAP 본 레코드(id 는 지었으면 1): 고른 층 이름, 지은 때의 출처, 조각(재질 무리마다 레코드 하나 — Box2D 모양의
            /// userData 가 조각을 가리킴. 조각은 pools 가 비어 스스로 지우지 않고 본 레코드가 지움).
            String layerName;
            const void* builtMap = nullptr;
            uint32_t builtLayer = ~0u;
            uint64_t builtEdits = 0;
            uint32_t builtKinds = 0;
            vec2 builtCell{ 0, 0 };
            vec2 builtOrigin{ 0, 0 };
            Array<UniquePtr<PhysicsShape2DRec>> pieces;
            /// TILEMAP 조각: Box2D 체인 id 들과 모양 id 들.
            Array<uint64_t> chains;
            Array<uint64_t> parts;

            PhysicsShape2DRec() = default;
            ~PhysicsShape2DRec();
            PhysicsShape2DRec(const PhysicsShape2DRec&) = delete;
            PhysicsShape2DRec& operator=(const PhysicsShape2DRec&) = delete;
        };
    }

    /// 이벤트 종류.
    enum class PhysicsEvent2DKind : uint8_t {
        /// 두 모양이 닿기 시작(point·normal 은 첫 접점·A→B 법선, strength 는 접점 법선 충격량 합).
        CONTACT_BEGIN,
        /// 떨어짐(point·normal·strength 없음).
        CONTACT_END,
        /// 문턱 속도를 넘는 부딪힘(hitEvents 를 켠 모양, strength 는 다가온 속도 px/s).
        HIT,
        /// 센서(A)에 모양(B)이 들어옴(점·법선 없음).
        SENSOR_BEGIN,
        /// 나감.
        SENSOR_END,
    };

    /// 이벤트 하나(축 8-1). node 는 모양 부품이 붙은 노드, body 는 그 모양이 붙은 몸의 노드(이 모양만의 정적 몸이면 빈 핸들).
    struct PhysicsEvent2D {
        PhysicsEvent2DKind kind = PhysicsEvent2DKind::CONTACT_BEGIN;
        /// 모양이 아직 있는지(지운 모양이면 false — node·body 도 빈 핸들).
        bool validA = false;
        bool validB = false;
        Entity nodeA{ nullptr };
        Entity nodeB{ nullptr };
        Entity bodyA{ nullptr };
        Entity bodyB{ nullptr };
        /// b2ShapeId(yr_physics_world2d_box2d.h 의 shapeIdOf 로 풂).
        uint64_t shapeA = 0;
        uint64_t shapeB = 0;
        vec2 point{ 0, 0 };
        vec2 normal{ 0, 0 };
        float strength = 0.0f;
        /// 맥락의 스텝 번호(1 부터).
        uint64_t step = 0;
    };

    /// 질의 걸러내기(Box2D b2QueryFilter 의 아래 32 비트).
    struct PhysicsQueryFilter2D {
        uint32_t category = 1;
        uint32_t mask = 0xFFFFFFFFu;
    };

    /// 질의 결과 하나.
    struct PhysicsHit2D {
        Entity node{ nullptr };
        Entity body{ nullptr };
        uint64_t shape = 0;
        /// 레이·모양 던지기의 맞은 점·법선·비율(0~1). 겹침은 0.
        vec2 point{ 0, 0 };
        vec2 normal{ 0, 0 };
        float fraction = 0.0f;
    };

    /// RigidBody2D 부품.
    struct RigidBody2D {
        RigidBody2DType type = RigidBody2DType::DYNAMIC;
        vec2 linearVelocity{ 0, 0 };
        float angularVelocity = 0.0f;
        float linearDamping = 0.0f;
        float angularDamping = 0.0f;
        float gravityScale = 1.0f;
        bool fixedRotation = false;
        bool bullet = false;
        bool allowSleep = true;
        bool awake = true;
        detail::PhysicsBody2DRec* rec = nullptr;
        /// 풀(티켓보다 늦게 소멸).
        SharedPtr<detail::PhysicsWorld2DPools> pools;
        UniqueTicket ticket;

        /// b2BodyId(아직 만들지 않았거나 월드가 없으면 0). yr_physics_world2d_box2d.h 의 bodyIdOf 로 풂.
        uint64_t handle() const noexcept { return rec ? rec->id : 0; }
    };

    /// 모양 부품 공통 꼴.
    struct Collider2DBase {
        Collider2DMaterial material;
        detail::PhysicsShape2DRec* rec = nullptr;
        SharedPtr<detail::PhysicsWorld2DPools> pools;
        UniqueTicket ticket;

        /// b2ShapeId(ChainCollider2D 는 b2ChainId). 아직 만들지 않았으면 0.
        uint64_t handle() const noexcept { return rec ? rec->id : 0; }
    };

    struct CircleCollider2D : Collider2DBase {
        vec2 center{ 0, 0 };
        float radius = 16.0f;
    };
    struct CapsuleCollider2D : Collider2DBase {
        vec2 center1{ 0, -8 };
        vec2 center2{ 0, 8 };
        float radius = 8.0f;
    };
    struct BoxCollider2D : Collider2DBase {
        vec2 size{ 32, 32 };
        vec2 center{ 0, 0 };
        float angle = 0.0f;
        float radius = 0.0f;
    };
    struct PolygonCollider2D : Collider2DBase {
        Array<vec2> points;
        float radius = 0.0f;
    };
    struct ChainCollider2D : Collider2DBase {
        Array<vec2> points;
        bool loop = false;
    };
    /// 타일맵 층 충돌(PH4). 모양 공통 칸은 종류 표가 빌 때의 SOLID 재질.
    struct TileMapCollider2D : Collider2DBase {
        /// 층 이름(비면 첫 층).
        String layer;
        /// 모양이 여럿이라 Box2D id 하나가 없음(늘 0). 지은 모양은 shapeCount.
        uint64_t handle() const noexcept { return 0; }
        /// 지은 Box2D 체인·모양 수(체인 하나는 하나로 셈). 아직 안 지었으면 0.
        uint32_t shapeCount() const noexcept;
    };

    namespace detail {
        /// TileCollisionKind2D 레코드(놓은 칸 값). 놓거나 지우면 풀의 tileKindsVersion 을 올려 타일 충돌을 다시 짓게 합니다.
        struct PhysicsTileKind2DRec {
            PhysicsWorld2DPools* pools = nullptr;
            Entity collider{ nullptr };
            uint8_t kind = 0;
            TileCollision2DShape shape = TileCollision2DShape::SOLID;
            Array<vec2> points;
            Collider2DMaterial material;
            bool placed = false;

            PhysicsTileKind2DRec() = default;
            ~PhysicsTileKind2DRec();
            PhysicsTileKind2DRec(const PhysicsTileKind2DRec&) = delete;
            PhysicsTileKind2DRec& operator=(const PhysicsTileKind2DRec&) = delete;
        };
    }

    /// 타일 충돌 종류 표의 한 줄(PH4).
    struct TileCollisionKind2D {
        /// TileMapCollider2D 가 붙은 노드.
        Entity collider{ nullptr };
        /// 타일셋 충돌 종류(1~255).
        uint32_t kind = 1;
        TileCollision2DShape shape = TileCollision2DShape::SOLID;
        /// POLYGON: 칸 안 비율 점(0~1, 3~8 개).
        Array<vec2> points;
        Collider2DMaterial material;
        detail::PhysicsTileKind2DRec* rec = nullptr;
        SharedPtr<detail::PhysicsWorld2DPools> pools;
        UniqueTicket ticket;
    };

    namespace detail {
        /// 맥락의 레코드 풀과 이벤트 목록. 맥락·부품이 함께 쥡니다.
        struct PhysicsWorld2DPools {
            TicketVector<PhysicsBody2DRec> bodies;
            TicketVector<PhysicsShape2DRec> shapes;
            /// 몸의 Transform2D(TransformNode 주소) → 몸.
            HashMap<const void*, PhysicsBody2DRec*> bodyByTransform;
            /// 만들기를 기다리는 것(놓인 차례).
            Array<PhysicsBody2DRec*> pendingBodies;
            Array<PhysicsShape2DRec*> pendingShapes;
            /// b2WorldId(0 = 월드 없음 — 맥락이 사라짐).
            uint32_t world = 0;
            Array<PhysicsEvent2D> stepEvents;
            Array<PhysicsEvent2D> tickEvents;
            /// passThrough 로 접촉을 끈 짝(몸, 발판 모양). 사전 풀이 콜백이 읽고 스텝 끝에 떨어진 것을 풂.
            struct PassPair {
                PhysicsBody2DRec* body = nullptr;
                PhysicsShape2DRec* platform = nullptr;
            };
            Array<PassPair> passPairs;
            /// 타일 충돌 종류 표(TileCollisionKind2D)와 그 판(놓기·지우기마다 올라감).
            TicketVector<PhysicsTileKind2DRec> tileKinds;
            uint32_t tileKindsVersion = 0;

            /// 그 노드의 모양을 가리키는 이벤트를 무효로(모양을 지울 때 — 노드 하나에 모양 하나).
            void invalidateEvents(const Entity& node);
            /// 그 몸 또는 그 모양이 든 통과 짝을 뺌(nullptr 은 맞추지 않음).
            void dropPassPairs(const PhysicsBody2DRec* body, const PhysicsShape2DRec* shape);
        };
    }

    class PhysicsWorld2D {
    public:
        /// 부품의 Manager 인자(getComponent 에 같은 인자로 씀).
        static constexpr uint32_t PERIOD = NEVER;
        /// 기본 스텝 주기(60Hz).
        static constexpr Duration DEFAULT_PERIOD = Duration::us(16'667);

        /// 디버그 그리기 고르기(비트).
        enum DebugDrawFlags : uint32_t {
            DRAW_SHAPES = 1u << 0,
            DRAW_CONTACTS = 1u << 1,
            DRAW_BOUNDS = 1u << 2,
            DRAW_JOINTS = 1u << 3,
            DRAW_MASS = 1u << 4,
        };

        /// 진단용 수치.
        struct Stats {
            uint32_t bodies = 0;
            uint32_t shapes = 0;
            uint32_t pending = 0;
            uint64_t steps = 0;
            /// 만들기에 실패한 모양 수(놓기 훅이 걸러내지 못한 것 — 볼록 껍질이 안 나옴 등).
            uint32_t failures = 0;
            /// passThrough 로 끈 짝 수.
            uint32_t passPairs = 0;
        };

        /// 월드를 만들고(첫 월드면 길이 단위를 잠금) 스텝 작업을 등록합니다. 동시에 살아 있는 월드는 16 개까지(B2_MAX_WORLDS,
        /// cmake/YrExternals.cmake) — 넘으면 경고를 남기고 handle() 이 0 인 빈 맥락이 됩니다(부품은 받되 몸·모양을 만들지 않고 스텝·질의는 아무것도 하지 않음).
        PhysicsWorld2D();
        ~PhysicsWorld2D();
        PhysicsWorld2D(const PhysicsWorld2D&) = delete;
        PhysicsWorld2D& operator=(const PhysicsWorld2D&) = delete;

        /// RigidBody2D·CircleCollider2D·CapsuleCollider2D·BoxCollider2D·PolygonCollider2D·ChainCollider2D·TileMapCollider2D·
        /// TileCollisionKind2D 를 등록표에 넣습니다.
        /// 등록표가 편집 표식(툴)이면 스텝 작업을 멈춥니다(setRunning(false)). 이름이 이미 있으면 그 부품만 알리고 넘어가며 false.
        bool registerParts(StageRegistry& registry);

        // ---- 월드 값
        void setGravity(const vec2& g);
        vec2 gravity() const noexcept { return gravity_; }
        /// 스텝 주기(기준 틱 1µs 의 배수로 내림). 0 이하면 false. 다음 스텝부터.
        bool setStepPeriod(Duration period);
        Duration stepPeriod() const noexcept { return period_; }
        /// 서브스텝(1 이상, 기본 4).
        bool setSubsteps(int count);
        int substeps() const noexcept { return substeps_; }
        /// hit 이벤트 문턱 속도(px/s, 0 이상). 기본 Box2D 값(1 m/s × 픽셀/미터).
        bool setHitEventThreshold(float speed);
        /// 스텝 작업을 돌릴지(기본 켬, 편집 표식이면 끔). 끄면 step() 을 직접 부를 때만 나아갑니다.
        void setRunning(bool on) noexcept { running_ = on; }
        bool running() const noexcept { return running_; }

        /// 한 스텝 나아갑니다(쌓인 몸·모양 만들기 → 정적·키네마틱 맞춤 → Box2D 스텝 → 동적 쓰기 → 이벤트 → 디버그 그리기).
        /// 스텝 작업이 부르는 것과 같습니다(시험·스텝 수동).
        void step();
        /// 쌓인 몸·모양을 지금 만듭니다(질의 앞에서도 부름).
        void flush();

        // ---- 질의(축 2) — 앞에서 flush 를 부름
        /// from → to 레이의 가장 가까운 맞음. 없으면 false.
        bool rayCast(const vec2& from, const vec2& to, PhysicsHit2D* out, const PhysicsQueryFilter2D& filter = {});
        /// from → to 레이의 모든 맞음(비율 차례, 같으면 모양 id 차례). out 을 비우고 채움. 찾은 수.
        uint32_t rayCastAll(const vec2& from, const vec2& to, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter = {});
        /// 모양(점 1~8 개 + 반지름 — 점 하나면 원, 둘이면 캡슐, 셋 이상이면 볼록 껍질)과 겹치는 모양들(모양 id 차례). out 을 비우고 채움.
        /// 점 수가 맞지 않거나 유한하지 않으면 알리고 0.
        uint32_t overlap(const vec2* points, uint32_t count, float radius, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter = {});
        uint32_t overlapCircle(const vec2& center, float radius, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter = {}) {
            return overlap(&center, 1, radius, out, filter);
        }
        /// 사각(min·max)과 경계 상자가 겹치는 모양들(넓은 단계 — 모양 자체는 안 겹칠 수 있음, 모양 id 차례). 찾은 수.
        uint32_t overlapBounds(const vec2& min, const vec2& max, Array<PhysicsHit2D>* out, const PhysicsQueryFilter2D& filter = {});
        /// 모양(overlap 과 같은 꼴)을 translation 만큼 던져 가장 먼저 맞는 것. 없으면 false.
        bool shapeCast(const vec2* points, uint32_t count, float radius, const vec2& translation, PhysicsHit2D* out,
                       const PhysicsQueryFilter2D& filter = {});

        // ---- 발판(축 6-3)
        /// body 노드의 RigidBody2D 의 모든 모양과 platform 노드의 oneWay 모양 사이 접촉을, 둘의 AABB 가 떨어질 때까지 끕니다
        /// (다음 스텝부터). 몸·모양이 없거나 아직 만들지 못했거나 발판이 oneWay 가 아니면 알리고 false. 이미 끈 짝이면 true.
        bool passThrough(const Entity& body, const Entity& platform);

        // ---- 이벤트(축 8-2)
        /// 마지막 스텝 몫.
        const Array<PhysicsEvent2D>& stepEvents() const noexcept { return pools_->stepEvents; }
        /// 이번 tick 누적(PRIORITY_PHYSICS2D_TICK 프레임 작업이 비움).
        const Array<PhysicsEvent2D>& tickEvents() const noexcept { return pools_->tickEvents; }
        /// tick 누적을 지금 비웁니다(프레임 작업 없이 step() 을 직접 부르는 시험).
        void clearTickEvents() noexcept { pools_->tickEvents.clear(); }

        // ---- 디버그 그리기(축 10-1)
        /// b2DebugDraw → 2D 도형(원·캡슐 SdfShape, 다각형 Polygon, 선 Polyline)을 scene 에 맨 위 우선순위로 그립니다. 스텝마다(또는
        /// debugDrawNow) 다시 짓습니다. flags 0 이나 scene·pipeline nullptr 이면 끕니다. 머티리얼 생성이 실패하면 false(꺼짐).
        /// 파이프라인·씬은 맥락이 끄거나 사라질 때까지 살아 있어야 합니다.
        bool setDebugDraw(Scene2D<>* scene, const SpritePipeline* pipeline, uint32_t flags);
        uint32_t debugDrawFlags() const noexcept { return drawFlags_; }
        /// 지금 월드로 디버그 그리기를 다시 짓습니다(스텝을 돌리지 않는 툴 보기). 꺼져 있으면 아무것도 하지 않습니다.
        void debugDrawNow();

        /// b2WorldId(yr_physics_world2d_box2d.h 의 worldIdOf 로 풂).
        uint32_t handle() const noexcept { return pools_->world; }
        Stats stats() const;

        /// Box2D 길이 단위(픽셀/미터)를 정합니다. 프로세스 전역 값이라 첫 월드를 만들기 전에만 받고(true),
        /// 그 뒤나 0 이하·유한하지 않은 값은 경고를 남기고 무시합니다(false). 부르지 않으면 32.
        /// 프로세스 전역(모든 월드·다른 장)이라 바깥 꼬리표 — 「모드」 해석 단위에서는 보이지 않음(spec-51 JR4).
        YR_SCRIPT_OUTSIDE static bool setPixelsPerMeter(float pixelsPerMeter);
        /// 정해 둔(첫 월드 뒤에는 쓰이고 있는) 길이 단위.
        static float pixelsPerMeter();

        struct Impl;

    private:
        /// 첫 월드를 만들 때 한 번: 길이 단위를 Box2D 에 넘기고 그 뒤 바꾸지 못하게 잠급니다.
        static void applyLengthUnits();
        /// 모양 하나를 Box2D 에 만듭니다(몸 틀은 붙은 몸 또는 자기 정적 몸). 실패하면 알리고 false.
        bool buildShape(detail::PhysicsShape2DRec& s);
        /// TILEMAP 모양의 조각들을 짓습니다(buildShape 가 몸 틀을 정한 뒤 부름).
        bool buildTiles(detail::PhysicsShape2DRec& s, uint64_t body, const float rel[6], bool mirrored);

        SharedPtr<detail::PhysicsWorld2DPools> pools_;
        vec2 gravity_{ 0, 0 };
        Duration period_ = DEFAULT_PERIOD;
        int substeps_ = 4;
        bool running_ = true;
        uint64_t steps_ = 0;
        uint32_t failures_ = 0;
        uint32_t drawFlags_ = 0;
        UniquePtr<Impl> impl_;
    };
}

// 물리 부품의 Manager 고르기(yr_stage_scene2d.h 끝과 같은 꼴): NEVER·0·MarkCompact 로 붙으므로 인자 없는 getComponent 도 같은 저장소로.
namespace yr::detail {
    template<> struct ManagerFor<RigidBody2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<RigidBody2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<CircleCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<CircleCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<CapsuleCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<CapsuleCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<BoxCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<BoxCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<PolygonCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<PolygonCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<ChainCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<ChainCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<TileMapCollider2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<TileMapCollider2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<TileCollisionKind2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<TileCollisionKind2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
}

#endif
