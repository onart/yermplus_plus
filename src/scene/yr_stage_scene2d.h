#ifndef YR_STAGE_SCENE2D_H_
#define YR_STAGE_SCENE2D_H_

// 초기화의 장의 2D 빌트인 부품(spec-53 J2D, 축 2·3·5): Transform2D, 그리기 부품 여덟(J2D-2)과 Camera2D, 2D 머티리얼 칸·(머티리얼, 대상) 짝 캐시,
// 패스·효과(J2D-4) — 가위·마스크 칸, Mask2D·Light2D·Lighting2D, 커스텀 머티리얼 형식.
//
//   Scene2D<> scene;
//   SpritePipeline pipe;  pipe.create();                // 파이프라인은 윗단이 만들고 듦(보기의 addTarget(&pipe.pass()) 에도 씀)
//   StageScene2DContext ctx2d(&scene, &pipe);           // 놓을 2D 씬·파이프라인은 윗단이 정함. 풀·머티리얼 짝 캐시를 듦
//   ctx2d.registerParts(parts);                         // 2D 빌트인 부품을 등록표에 넣음
//   StageSceneContext ctx3d(&scene3d);                  // 3D 와 섞으려면 같은 등록표에 3D 맥락도(부품 이름이 다름)
//   ctx3d.registerParts<LitMaterial>(parts);
//   assets.addLoader<Material2DAsset>();                // .yrmat2d(yr_material2d_asset.h)
//   level.load(assets, "stages/level1.yrstage", parts);
//
// 참조 컴포넌트(3D StageSceneContext 와 같은 꼴, yr_stage_scene.h 머리말): 실제 객체(Transform2D<>)는 맥락의 고정 주소 풀(TicketVector)에
// 있고, 노드 엔티티에는 그 칸을 가리키는 컴포넌트(period NEVER)만 붙습니다.
//
// 부품(파일의 type)과 칸:
//   Transform2D  position(vec2)·rotation(라디안, float)·scale(vec2). 노드 부모에 Transform2D 가 있으면 그 자식으로 잇습니다(칸 값은 지역).
//                부모에 Transform2D 가 없으면(3D Transform 만 있거나 아무것도 없음) 뿌리입니다 — 같은 차원 부모에만 잇습니다(축 2).
//                3D Transform 도 부모에 3D Transform 이 없으면 뿌리라, 2D 밑 3D·3D 밑 2D 는 둘 다 뿌리입니다.
//                rotation 은 놓을 때 준 값을 기억해 write 가 그대로 씁니다(7 처럼 한 바퀴 넘는 값도). 코드가 회전을 바꿨으면 atan2 로 읽습니다.
//                그리기 순서 칸은 두지 않습니다(그리기 부품의 sortPriority·sortBias).
// Transform2D 칸 값은 객체의 setter 를 거칩니다. 유한하지 않은 값은 그 칸만 버리고 칸 오류로 셉니다. write 는 객체의 지금 값을 씁니다.
//
// 그리기 부품(J2D-2): 노드 하나에 인스턴스 하나(스프라이트 하나·도형 하나 …)이고, 항목은 노드의 Transform2D 에 붙습니다(없으면 원점).
//   칸 값은 부품이 들고 마무리 훅이 엔진 객체(맥락 풀의 렌더러·항목)를 만들어 씬에 등록합니다. 그래서 그리기 칸은 모두 놓을 때만 듣는
//   칸입니다(편집 setField 는 노드를 다시 놓음 — reinsertOnEdit). write 는 부품이 든 칸 값(적은 값 그대로)을 씁니다.
//   공통 칸   material(위 머티리얼 칸)·color(0~1 RGBA, RGBA8 로 바꿔 넣음 — 0~1 밖·유한하지 않으면 칸 오류)·sortPriority(int16 범위 밖이면
//             칸 오류)·sortBias·motion(STATIC·DYNAMIC·SEMI, 기본 DYNAMIC — 엔진 항목의 기본).
//             scissor(J2D-4): 가위 사각 x·y·너비·높이(화면 논리 픽셀, 카메라와 무관 — RenderItem2DBase::setScissorRect). 정수가 아니거나
//             너비·높이가 음수면 칸 오류, 넷 다 0 이면 없음(그 밖의 넓이 0 은 늘 그리지 않음).
//             mask(J2D-4): Mask2D 부품을 든 노드(@열쇠). 노드 참조가 풀릴 때 그 노드의 지금 전역 행렬로 마스크를 만들어 이 부품만의 머티리얼
//             (owner 몫 — 짝 캐시를 나누지 않음, SpriteAnim·TileMap 은 렌더러 머티리얼, Text 는 페이지마다)에 겁니다. Mask2D 가 없거나
//             LIT·커스텀 머티리얼이면 칸 오류(엔진 제약). Mask2D 칸을 고쳐도 이미 건 부품은 그 부품을 다시 놓을 때 반영됩니다.
//   그라디언트(Shape·Polyline·Polygon) gradient(NONE·LINEAR·RADIAL·ANGULAR)·gradientSpread(PAD·REPEAT·REFLECT)·gradientFrom·gradientTo
//             (Gradient2D::a·b)·gradientOffsets[]·gradientColors[](같은 길이 1~8, 색은 0~1 RGBA). NONE 이 아니면 그 노드만의 머티리얼(owner)에
//             띠를 넣습니다. 맞지 않으면 칸 오류. LIT 머티리얼과 함께 쓰지 못합니다(엔진 제약, 칸 오류).
//   Sprite    sheet(SpriteSheet)+sprite(이름, 비면 0 번) 또는 texture(Texture)+uv. size(0 이면 시트 스프라이트·uv 영역의 텍스처 픽셀, 아무것도
//             없으면 1×1)·pivot(texture 일 때만 — sheet 면 시트의 원점)·flipX·flipY. 머티리얼 대상은 시트·텍스처의 텍스처.
//   SpriteAnim animation(SpriteAnimation)·clip(이름, 비면 0 번)·autoplay(기본 켬, 끄면 첫 컷에 멈춤)·speed. 렌더러가 시트마다 머티리얼을
//             만들고 머티리얼 애셋의 값(mode·color·height·specular·filter)만 옮깁니다(노드끼리 나누지 않음). 매 프레임 진행(period 0).
//   NineSlice sheet+sprite(시트의 9-slice 여백) 또는 texture+uv+innerUv+border. size(0 이면 시트 스프라이트 픽셀 크기)·pivot(texture
//             일 때만)·borderScale(시트 여백 배율).
//   Shape     shape(ROUND_RECT·ELLIPSE)·size(기본 1×1)·pivot(기본 0.5 0.5 — 가운데)·cornerRadius·strokeWidth·strokeColor(0~1 RGBA). 채움은 color.
//   Polyline  points(vec2 배열, 지역)·width·pixelWidth·join(MITER·ROUND·BEVEL)·cap(BUTT·ROUND·SQUARE)·miterLimit·closed. 점은 2 개 이상.
//   Polygon   points(3 개 이상, 단순 다각형).
//   Text      font(Font)·text·size(1 em 픽셀)·strike(BITMAP·SDF)·box(상자 너비·높이, 0 = 제한 없음)·align(LEFT·CENTER·RIGHT)·
//             valign(TOP·MIDDLE·BOTTOM)·lineSpacing·letterSpacing·wrap·overflow(NONE·CLIP·ELLIPSIS — SHRINK 는 최소 크기 칸이 없어 뺌).
//             배치 결과의 (글꼴, 페이지)마다 항목 하나와 그 짝의 머티리얼 몫.
//   TileMap   map(TileMap — 타일셋·텍스처는 그 의존). 렌더러가 층마다 머티리얼을 만들고 머티리얼 애셋 값만 옮깁니다(color 는 애셋 색 × color).
//             sortPriority 는 층 우선순위에 더합니다(int16 을 넘으면 칸 오류). 매 프레임 진행(period 0, 애니 타일).
//   파이프라인 없음(시험·GPU 없는 툴)이면 SpriteAnim·TileMap 은 렌더러를 만들지 않고, 나머지는 머티리얼 없는 항목(그리지 않음)을 놓습니다.
//   편집 표식(툴)이면 그릴 애셋·점이 비어 그릴 수 없는 부품도 오류 없이 붙고 씬에 등록하지 않습니다(3D RenderItem 과 같음 — 편집 중간 상태).
//
// Camera2D(J2D-2): CameraRig2D(yr_camera_rig2d.h)를 듭니다. viewSize·zoom·follow(@노드 — 그 노드의 Transform2D 를 따라감, 비면 자기 노드의
//   Transform2D, 그것도 없으면 원점)·offset·deadZone(데드존 반 크기와 비킴, 화면 픽셀)·halfLife(초)·bounds(min x·y, max x·y — 넷 다 0 이면
//   없음)·pixelSnap. 놓은 뒤(참조 풀기 뒤 준비 훅) 대상으로 바로 옮기고(snap), 매 프레임 진행합니다(period 0, follow 를 바꾸면 다음 프레임에
//   반영). 보기에 거는 것은 윗단이 applyTo(view) 로 합니다(3D Camera 와 같음).
//
// Mask2D(J2D-4): texture(Texture)·size(0 이면 텍스처 픽셀)·pivot·channel(RED·ALPHA, 기본 ALPHA)·invert. 사각은 이 노드의 Transform2D 지역
//   (−pivot × size)–((1 − pivot) × size) → uv (0, 0)–(1, 1)(yr_mask2d.h). 그 자체는 그리지 않습니다.
// Light2D(J2D-4): 풀의 SceneLight2D<> 를 노드 Transform2D 에 붙여 씬에 등록(yr_light2d.h 머리말 "광원"). kind(DIRECTIONAL·POINT·SPOT,
//   기본 POINT)·color(선형 RGB)·intensity·range·height·innerAngle·outerAngle·elevation(라디안, 인스펙터는 도)·castShadow·sourceRadius.
//   값은 엔진 setter 가 보고 맞지 않으면 칸 오류.
// Lighting2D(J2D-4): ambient(선형 RGB)·shadow(NONE·REFERENCE·HORIZON)·heightMargin(기본 0.125). 조명 패스(G 버퍼 노드·Lighting2D)는
//   윗단이 만들고 이 값을 applyTo(lighting, view) 로 겁니다(Camera2D 와 같음 — 장에 하나, 여럿이면 윗단이 첫 것).
//
// 머티리얼 칸(축 5, 그리기 부품이 materialField 로 씀): 값은 .yrmat2d 애셋 경로(Material2DAsset) 또는 빌트인 "yr:<종류>-<모드>"
// (관리자에 주문하지 않음), 비면 그 부품 종류의 기본("<종류>-blended"). 부품의 마무리 훅이 acquireMaterial 로 (머티리얼, 대상) 짝의
// 실제 머티리얼을 받습니다. 맥락은 짝마다 하나만 만들어 그 짝을 쓰는 부품들이 나눠 쥐고(Material2DRef), 마지막 몫이 놓이면 풉니다.
//   대상       Material2DTarget: 텍스처(sprite·nineslice·tile, 같은 텍스처 = 같은 Texture 객체 주소 — 애셋 관리자가 주는 것)·글꼴과 페이지(text)·
//              없음(도형 셋). owner 를 주면 그 owner 만의 인스턴스입니다(노드마다 상태를 머티리얼에 두는 것 — 타일 격자·그라디언트, J2D-2).
//   파이프라인 nullptr 이면(시험·GPU 없는 툴) 실제 머티리얼을 만들지 않고 짝 칸만 나눕니다(Material2DRef::get 이 nullptr — 그리지 않음).
//   실패       종류가 부품과 다르거나(sprite 부품에 shape 머티리얼), text 인데 글꼴이 없거나, 머티리얼 생성이 실패하면 false(부품의 칸 오류).
//              생성 실패는 캐시에 남기지 않습니다(디바이스가 생긴 뒤 다시 놓으면 됨).
//   빛 텍스처  LIT 애셋의 normalTexture·heightTexture·specularTexture(J2D-4)는 setLightTextures 로 넣습니다(색 텍스처와 uv 를 같이 씀).
//   커스텀     애셋의 custom 칸(J2D-4)은 registerParts<M> 일 때 칸이 M 형식으로 더 받아(StageFieldDesc::assetMore) 그 머티리얼을 그대로
//              항목에 겁니다(짝 캐시·그리는 대상 텍스처 없음). Sprite·NineSlice·Shape·Polyline·Polygon 만 — SpriteAnim·TileMap·Text 와
//              그라디언트·mask 는 칸 오류. registerParts(형식 없음)이면 custom 칸 애셋은 칸 오류.
//
// 수명: 풀·캐시는 맥락과 참조 컴포넌트·몫이 함께 쥡니다(공유). 장을 내리고 바로 맥락을 없애도 됩니다. 스레드: tick 전용.

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"

#include "yr_camera_rig2d.h"
#include "yr_gradient2d.h"
#include "yr_light2d.h"
#include "yr_mask2d.h"
#include "yr_material.h"
#include "yr_material2d_asset.h"
#include "yr_nine_slice.h"
#include "yr_scene.h"
#include "yr_shape2d.h"
#include "yr_sprite_anim.h"
#include "yr_tile_map.h"
#include "../core/yr_stage.h"
#include "../core/yr_ticket_vector.h"
#include "../font/yr_glyph_run.h"

namespace yr {

    class StageScene2DContext;

    namespace detail {
        /// (머티리얼, 대상) 짝 열쇠.
        struct StageMaterial2DKey {
            const Material2DAsset* asset = nullptr;
            const Texture* texture = nullptr;
            const Font* font = nullptr;
            const void* owner = nullptr;
            uint32_t page = 0;
            bool operator==(const StageMaterial2DKey& o) const noexcept {
                return asset == o.asset && texture == o.texture && font == o.font && owner == o.owner && page == o.page;
            }
        };
        struct StageMaterial2DKeyHash {
            size_t operator()(const StageMaterial2DKey& k) const noexcept;
        };
        /// 짝 하나: 실제 머티리얼(파이프라인이 없으면 nullptr)과 몫 수.
        struct StageMaterial2DEntry {
            UniquePtr<Material> material;
            uint32_t refs = 0;
            StageMaterial2DKey key;
        };
        /// Sprite 부품의 풀 칸.
        struct StageSpriteSlot {
            RenderItem2D<> item;
            SpriteBatch batch;
        };
        /// Text 부품의 (글꼴, 페이지) 하나.
        struct StageTextRun {
            RenderItem2D<> item;
            GlyphRun run;
            /// 전역 페이지 번호(마스크가 owner 몫을 다시 받을 때).
            uint16_t page = 0;
        };
        /// Text 부품의 풀 칸(페이지마다 하나, 주소가 그대로이게 UniquePtr).
        struct StageTextSlot {
            Array<UniquePtr<StageTextRun>> runs;
        };
        /// 맥락의 고정 주소 풀과 짝 캐시. 맥락·참조 컴포넌트·몫이 함께 쥡니다.
        struct StageScene2DPools {
            TicketVector<Transform2D<>> transforms;
            TicketVector<StageSpriteSlot> sprites;
            TicketVector<SpriteAnimRenderer> anims;
            TicketVector<NineSliceRenderer> nineSlices;
            TicketVector<ShapeRenderer> shapes;
            TicketVector<PolylineRenderer> polylines;
            TicketVector<PolygonRenderer> polygons;
            TicketVector<StageTextSlot> texts;
            TicketVector<TileMapRenderer> tileMaps;
            TicketVector<CameraRig2D> cameras;
            TicketVector<SceneLight2D<>> lights;
            HashMap<StageMaterial2DKey, UniquePtr<StageMaterial2DEntry>, StageMaterial2DKeyHash> materials;
            /// 맥락(맥락이 살아 있는 동안만 — 소멸자가 비움). 노드 참조 칸(mask)의 setter 가 몫을 다시 받을 때 씁니다.
            StageScene2DContext* context = nullptr;
        };
    }

    /// (머티리얼, 대상) 짝 인스턴스의 몫. 이동만 합니다. 마지막 몫이 놓이면 짝의 머티리얼이 풀립니다(그 머티리얼을 가리키는 항목을
    /// 먼저 씬에서 빼야 합니다 — 그리기 부품은 항목을 몫보다 먼저 놓도록 선언 차례를 둡니다).
    class Material2DRef {
    public:
        Material2DRef() = default;
        ~Material2DRef() { reset(); }
        Material2DRef(Material2DRef&& o) noexcept : pools(std::move(o.pools)), entry(o.entry) { o.entry = nullptr; }
        Material2DRef& operator=(Material2DRef&& o) noexcept;
        Material2DRef(const Material2DRef&) = delete;
        Material2DRef& operator=(const Material2DRef&) = delete;

        /// 실제 머티리얼. 몫이 없거나 파이프라인 없이 만든 짝이면 nullptr.
        Material* get() const noexcept { return entry ? entry->material.get() : nullptr; }
        /// 몫이 있는지(실제 머티리얼이 없어도 짝이 있으면 true).
        explicit operator bool() const noexcept { return entry != nullptr; }
        /// 몫을 놓습니다.
        void reset();

    private:
        friend class StageScene2DContext;
        SharedPtr<detail::StageScene2DPools> pools;
        detail::StageMaterial2DEntry* entry = nullptr;
    };

    /// 짝의 그리는 대상(axis 5 의 "대상").
    struct Material2DTarget {
        /// sprite·nineslice·tile 의 텍스처(nullptr 이면 흰 텍스처).
        const Texture* texture = nullptr;
        /// text 의 글꼴과 전역 페이지 번호.
        const Font* font = nullptr;
        uint32_t page = 0;
        /// 주면 이 owner 만의 인스턴스(노드마다 머티리얼 상태를 두는 부품).
        const void* owner = nullptr;
    };

    /// 그리기 부품의 머티리얼 칸 값(materialField 가 채움).
    struct StageMaterial2D {
        /// 칸의 애셋. 칸이 비면 nullptr(acquireMaterial 이 종류 기본을 씀).
        const Material2DAsset* asset = nullptr;
        /// 애셋 경로로 받은 것이면 살려 둠(빌트인은 비어 있음).
        AssetRef<Material2DAsset> ref;
        /// 짝 인스턴스의 몫(마무리 훅이 채움).
        Material2DRef instance;
        /// 커스텀 머티리얼(애셋의 custom 칸 — registerParts<M> 의 형식, 칸이 받아 살려 둠). 있으면 instance 대신 씁니다.
        SharedPtr<StageAssetHold> customHold;
        Material* custom = nullptr;

        /// 항목에 걸 머티리얼(커스텀 → 짝 인스턴스).
        Material* get() const noexcept { return custom ? custom : instance.get(); }
    };

    /// Transform2D 부품. 풀의 Transform2D<> 를 가리킵니다.
    struct StageTransform2D {
        Transform2D<>* transform = nullptr;
        /// 놓을 때(또는 칸으로) 준 회전 각(라디안). 객체의 회전이 이 각의 회전 그대로면 write 가 이 값을 씁니다.
        float angle = 0.0f;
        /// 풀(티켓보다 늦게 소멸).
        SharedPtr<detail::StageScene2DPools> pools;
        /// 풀 칸의 소유자(마지막에 선언 — 먼저 소멸해 객체를 놓음).
        UniqueTicket ticket;
    };

    /// 그리기 부품의 공통 칸(머티리얼 칸 밖).
    struct StageDraw2D {
        /// 0~1 RGBA(적은 값 그대로, 놓을 때 RGBA8 로).
        vec4 color{ 1, 1, 1, 1 };
        /// int16 범위여야 함(TileMap 은 층 우선순위에 더함).
        int32_t sortPriority = 0;
        float sortBias = 0.0f;
        SceneMotion motion = SceneMotion::DYNAMIC;
        /// 가위 사각 x·y·너비·높이(화면 논리 픽셀, 정수 — J2D-4). 넷 다 0 이면 없음.
        vec4 scissor{ 0, 0, 0, 0 };
        /// 마스크를 든 노드(Mask2D 부품, J2D-4). 비면 없음. 칸 값이 풀릴 때(setter) 그 마스크를 이 부품만의 머티리얼에 겁니다.
        Entity mask{ nullptr };
        /// 놓을 때 쓴 그리는 대상 텍스처(마스크가 이 부품만의 몫을 다시 받을 때).
        const Texture* texture = nullptr;

        /// 0~1 RGBA → RGBA8(R 이 가장 낮은 바이트, 반올림). 유한하지 않거나 0~1 밖이면 false.
        static bool toRgba8(const vec4& c, uint32_t* out);
        /// 칸 값 검사(색·sortPriority int16·sortBias 유한·motion 범위·scissor 정수·너비 높이 0 이상)와 색의 RGBA8. 맞지 않으면 알리고 false.
        bool check(uint32_t* rgba) const;
        /// 가위 칸이 있는지(넷 다 0 이 아님).
        bool hasScissor() const noexcept { return scissor.x != 0.0f || scissor.y != 0.0f || scissor.z != 0.0f || scissor.w != 0.0f; }
        /// 항목에 정렬·움직임·가위를 넣습니다(등록 전). check 를 통과한 값이어야 합니다.
        bool applyTo(RenderItem2DBase& item) const;
    };

    /// Mask2D 부품(J2D-4): 알파 마스크 하나. 그리기 부품의 mask 칸이 이 노드를 가리키면 그 부품만의 머티리얼에 겁니다.
    /// 마스크 사각은 이 노드의 Transform2D 지역 공간(없으면 월드)의 (−pivot × size)–((1 − pivot) × size)이고, 사상은 가리키는 칸이 풀릴 때
    /// 그 전역 행렬로 고정합니다(움직이는 마스크는 코드로).
    struct StageMask2D {
        AssetRef<Texture> texture;
        /// 0 이면 텍스처 픽셀 크기.
        vec2 size{ 0, 0 };
        vec2 pivot{ 0, 0 };
        MaskChannel channel = MaskChannel::ALPHA;
        bool invert = false;
        /// 마스크를 읽는 필터(J2D-6). LINEAR 는 텍스처 기본 샘플러, NEAREST 는 맥락의 NEAREST 샘플러.
        Filter filter = Filter::LINEAR;
        /// 이 노드의 Transform2D(마무리 훅이 잡음, 없으면 nullptr).
        Transform2D<>* self = nullptr;

        /// 지금 전역 행렬로 마스크를 만듭니다(filter 가 NEAREST 면 샘플러 nearest). 텍스처가 없거나 크기가 0 이거나 행렬을 뒤집을 수
        /// 없으면 false.
        bool build(Mask2D* out, const Sampler* nearest = nullptr) const;
    };

    /// Light2D 부품(J2D-4): 풀의 SceneLight2D<> 하나를 노드의 Transform2D 에 붙여 씬에 등록합니다(없으면 원점에서 +X).
    struct StageLight2D {
        LightType type = LightType::POINT;
        /// 선형 RGB.
        vec3 color{ 1, 1, 1 };
        float intensity = 1.0f;
        float range = 256.0f;
        float height = 64.0f;
        /// 라디안(인스펙터는 도).
        float innerAngle = 0.0f;
        float outerAngle = 0.785398163f;
        float elevation = 0.785398163f;
        bool castShadow = true;
        float sourceRadius = 0.0f;
        SceneLight2D<>* light = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// Lighting2D 부품(J2D-4): 2D 조명 패스의 설정(장에 하나 — 여럿이면 윗단이 첫 것을 씀). 풀 객체가 없고 윗단이 applyTo 로 겁니다
    /// (Camera2D 와 같음).
    struct StageLighting2D {
        /// 선형 RGB 환경광.
        vec3 ambient{ 0, 0, 0 };
        Shadow2DMode shadow = Shadow2DMode::NONE;
        /// View2D::setHeightMargin.
        float heightMargin = 0.125f;

        /// 환경광·그림자 모드를 lighting 에, 여유 띠를 view 에 넣습니다. 값이 맞지 않으면(엔진이 알림) false.
        bool applyTo(Lighting2D& lighting, View2D& view) const;
    };

    /// 그라디언트 칸(Shape·Polyline·Polygon).
    struct StageGradient2D {
        enum class Kind : uint8_t { NONE, LINEAR, RADIAL, ANGULAR };
        Kind kind = Kind::NONE;
        GradientSpread spread = GradientSpread::PAD;
        vec2 from{ 0, 0 };
        vec2 to{ 1, 0 };
        Array<float> offsets;
        /// 0~1 RGBA.
        Array<vec4> colors;

        /// 칸 값을 엔진 띠로. NONE 이면 *on = false 로 true. 길이가 다르거나 1~8 밖·색이 0~1 밖·띠가 맞지 않으면(Gradient2D::isValid)
        /// 알리고 false.
        bool build(Gradient2D* out, bool* on) const;
    };

    /// Sprite 부품. 칸 값과 풀 칸(항목·묶음)을 듭니다. 아래 그리기 부품 모두 같은 꼴이고, 선언 차례는 몫(material) → 풀 → 티켓
    /// (티켓이 먼저 소멸해 항목이 씬에서 빠진 뒤 머티리얼 몫이 놓임)입니다.
    struct StageSprite2D {
        StageMaterial2D material;
        StageDraw2D draw;
        AssetRef<SpriteSheet> sheet;
        String sprite;
        AssetRef<Texture> texture;
        vec4 uv{ 0, 0, 1, 1 };
        vec2 size{ 0, 0 };
        vec2 pivot{ 0, 0 };
        /// 회전(라디안, 인스펙터는 도 — J2D-6). 스프라이트 자체의 각(Sprite::angle)이라 Transform2D 회전과 따로입니다.
        float angle = 0.0f;
        bool flipX = false;
        bool flipY = false;
        detail::StageSpriteSlot* slot = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// SpriteAnim 부품(매 프레임 렌더러 진행).
    struct StageSpriteAnim2D {
        StageMaterial2D material;
        StageDraw2D draw;
        AssetRef<SpriteAnimation> animation;
        String clip;
        bool autoplay = true;
        float speed = 1.0f;
        SpriteAnimRenderer* renderer = nullptr;
        /// 렌더러를 만들어 씬에 올렸는지(파이프라인·애니메이션이 있을 때만).
        bool live = false;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;

        void update(size_t dtNs, const Entity&) { if (live) { renderer->tick(uint64_t(dtNs)); } }
    };

    /// NineSlice 부품.
    struct StageNineSlice2D {
        StageMaterial2D material;
        StageDraw2D draw;
        AssetRef<SpriteSheet> sheet;
        String sprite;
        AssetRef<Texture> texture;
        vec4 uv{ 0, 0, 1, 1 };
        vec4 innerUv{ 0, 0, 1, 1 };
        /// 왼·위·오른·아래(지역 단위).
        vec4 border{ 0, 0, 0, 0 };
        vec2 size{ 0, 0 };
        vec2 pivot{ 0, 0 };
        float borderScale = 1.0f;
        /// 회전(라디안, 인스펙터는 도 — J2D-6, NineSlice::angle).
        float angle = 0.0f;
        NineSliceRenderer* renderer = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// Shape 부품(SDF 도형 하나).
    struct StageShape2D {
        StageMaterial2D material;
        StageDraw2D draw;
        StageGradient2D gradient;
        SdfShapeKind shape = SdfShapeKind::ROUND_RECT;
        vec2 size{ 1, 1 };
        vec2 pivot{ 0.5f, 0.5f };
        /// 도형 가운데를 더 옮김(지역 단위 — J2D-6): SdfShape::center = (0.5 − pivot) × size + center.
        vec2 center{ 0, 0 };
        /// 회전(라디안, 인스펙터는 도 — J2D-6, SdfShape::angle). 도형 가운데를 중심으로 돌고, 그라디언트 좌표는 돌지 않습니다.
        float angle = 0.0f;
        float cornerRadius = 0.0f;
        float strokeWidth = 0.0f;
        vec4 strokeColor{ 0, 0, 0, 1 };
        ShapeRenderer* renderer = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// Polyline 부품(선 하나).
    struct StagePolyline2D {
        StageMaterial2D material;
        StageDraw2D draw;
        StageGradient2D gradient;
        Array<vec2> points;
        float width = 1.0f;
        bool pixelWidth = false;
        LineJoin join = LineJoin::MITER;
        LineCap cap = LineCap::BUTT;
        float miterLimit = 4.0f;
        bool closed = false;
        PolylineRenderer* renderer = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// Polygon 부품(채운 다각형 하나).
    struct StagePolygon2D {
        StageMaterial2D material;
        StageDraw2D draw;
        StageGradient2D gradient;
        Array<vec2> points;
        PolygonRenderer* renderer = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// Text 부품. 페이지마다 머티리얼 몫(pages, runs 와 같은 차례)을 듭니다.
    struct StageText2D {
        StageMaterial2D material;
        StageDraw2D draw;
        AssetRef<Font> font;
        String text;
        float size = 16.0f;
        FontStrikeMode strike = FontStrikeMode::BITMAP;
        vec2 box{ 0, 0 };
        TextHorizontalAlign align = TextHorizontalAlign::LEFT;
        TextVerticalAlign valign = TextVerticalAlign::TOP;
        float lineSpacing = 1.0f;
        float letterSpacing = 0.0f;
        bool wrap = true;
        TextOverflow overflow = TextOverflow::NONE;
        Array<Material2DRef> pages;
        detail::StageTextSlot* slot = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;
    };

    /// TileMap 부품(매 프레임 렌더러 진행).
    struct StageTileMap2D {
        StageMaterial2D material;
        StageDraw2D draw;
        AssetRef<TileMap> map;
        /// 애니 타일을 매 프레임 진행할지(J2D-6). false 면 시간 0 의 컷에 멈춥니다.
        bool animate = true;
        TileMapRenderer* renderer = nullptr;
        bool live = false;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;

        void update(size_t dtNs, const Entity&) { if (live && animate) { renderer->tick(uint64_t(dtNs)); } }
    };

    /// Camera2D 부품(매 프레임 리그 진행).
    struct StageCamera2D {
        vec2 viewSize{ 640, 360 };
        float zoom = 1.0f;
        /// 따라갈 노드(비면 자기 노드의 Transform2D).
        Entity follow{ nullptr };
        vec2 offset{ 0, 0 };
        vec2 deadZone{ 0, 0 };
        float halfLife = 0.0f;
        /// min x·y, max x·y. 넷 다 0 이면 없음.
        vec4 bounds{ 0, 0, 0, 0 };
        bool pixelSnap = false;
        CameraRig2D* rig = nullptr;
        /// 리그가 지금 따라가는 follow 값(바뀌면 update 가 다시 잇습니다)과 자기 노드의 Transform2D(없으면 nullptr).
        Entity followed{ nullptr };
        Transform2D<>* self = nullptr;
        SharedPtr<detail::StageScene2DPools> pools;
        UniqueTicket ticket;

        /// view.camera 를 리그의 Transform 에 붙입니다. 리그가 없으면 false.
        bool applyTo(View2D& view) const;
        /// follow 가 바뀌었으면 다시 잇고 리그를 진행합니다.
        void update(size_t dtNs, const Entity&);
        /// follow(없으면 자기 노드)를 리그에 잇습니다(대상 노드에 Transform2D 가 없으면 알리고 원점).
        void bindFollow();
    };

    /// 2D 빌트인 부품의 놓기 맥락. 2D 씬 하나·파이프라인과 고정 주소 풀·머티리얼 짝 캐시를 듭니다. 복사·이동하지 않습니다.
    class StageScene2DContext {
    public:
        /// Manager 인자(getComponent 에 같은 인자로 씀).
        static constexpr uint32_t PERIOD = NEVER;

        /// 놓을 2D 씬(nullptr 이면 씬에 등록하지 않음 — 시험·툴)과 머티리얼을 만들 파이프라인(만든 것, nullptr 이면 머티리얼을 만들지 않음).
        /// 파이프라인은 맥락과 그 짝 인스턴스보다 오래 살아야 합니다.
        StageScene2DContext(Scene2D<>* scene, const SpritePipeline* pipeline);
        ~StageScene2DContext();
        StageScene2DContext(const StageScene2DContext&) = delete;
        StageScene2DContext& operator=(const StageScene2DContext&) = delete;

        /// 2D 빌트인 부품을 registry 에 넣습니다(Transform2D·Sprite·SpriteAnim·NineSlice·Shape·Polyline·Polygon·Text·TileMap·Camera2D·
        /// Mask2D·Light2D·Lighting2D). 이때 registry 의 편집 표식을 기억합니다.
        /// 이름이 이미 있으면 그 부품만 알리고 넘어가며 false.
        bool registerParts(StageRegistry& registry) { return registerCommon(registry, CustomFormat()); }
        /// 위와 같고, 머티리얼 애셋의 custom 칸(yr_material2d_asset.h 머리말 "커스텀")을 M 형식으로 받습니다(Material 을 이은 것,
        /// 관리자에 그 로더가 있어야 함 — 첫 후보 DataMaterial). 커스텀 머티리얼은 Sprite·NineSlice·Shape·Polyline·Polygon 에서만 씁니다.
        template<class M> bool registerParts(StageRegistry& registry);

        /// 그리기 부품 P 의 멤버 M 을 머티리얼 칸으로 쓰는 기술(애셋 경로 Material2DAsset·빌트인 "yr:…"·빈 칸). 놓을 때만 듣는 칸이라
        /// 편집 setField 는 노드를 다시 놓습니다(애셋 칸이 원래 그러함). 커스텀 받기는 registerParts 가 채웁니다.
        template<class P, StageMaterial2D P::*M> static StageFieldDesc materialField(const char* name = "material");

        /// slot 의 머티리얼(비면 kind 의 기본)과 target 짝의 인스턴스 몫을 slot.instance 에 넣습니다(있던 몫은 놓음).
        /// 머티리얼 종류가 kind 가 아니거나, text 인데 글꼴이 없거나, 머티리얼 생성이 실패하면 false(slot.instance 는 빔).
        /// 커스텀 머티리얼이면 몫 없이 true(slot.get() 이 커스텀).
        bool acquireMaterial(Material2DKind kind, StageMaterial2D& slot, const Material2DTarget& target);
        /// mask 를 slot 의 머티리얼에 겁니다(J2D-4). 몫이 target.owner 의 것이 아니면 owner 몫으로 다시 받은 뒤 겁니다(그라디언트처럼
        /// 이미 owner 몫이면 그대로). 커스텀·LIT 머티리얼이거나 다시 받기·setMask 가 실패하면 알리고 false. 파이프라인이 없으면 몫만 받음.
        bool maskMaterial(Material2DKind kind, StageMaterial2D& slot, const Material2DTarget& target, const Mask2D& mask);

        Scene2D<>* scene() const noexcept { return scene_; }
        const SpritePipeline* pipeline() const noexcept { return pipeline_; }
        /// registerParts 때 등록표가 편집 표식(툴)이었는지.
        bool editing() const noexcept { return editing_; }
        /// 머티리얼 filter NEAREST·Mask2D filter NEAREST 가 쓰는 샘플러(없으면 nullptr).
        const Sampler* nearestSampler() const noexcept { return nearest_ ? &nearest_ : nullptr; }

        /// 진단용 수치(풀에 산 칸, 짝 캐시 수·그중 실제 머티리얼이 있는 것, 생성 실패 수). 내린 장의 칸은 수거 패스 뒤에 빠집니다.
        struct Stats {
            uint32_t transforms = 0;
            uint32_t materials = 0;
            uint32_t materialsCreated = 0;
            uint32_t materialFailures = 0;
        };
        Stats stats();

        /// 머티리얼 칸 값(애셋 경로로 받은 것). 커스텀 칸이 있으면 registerParts<M> 의 형식으로 더 받은 것을 custom 에 듭니다.
        struct MaterialHold final : StageAssetHold {
            AssetRef<Material2DAsset> ref;
            SharedPtr<StageAssetHold> custom;
            Material* customMaterial = nullptr;
            /// 머티리얼 칸의 주문(StageFieldDesc::assetLoad 자리).
            static AssetOrder load(AssetManager& assets, const char* path, StageAssetDone done);
        };

    private:
        /// registerParts<M> 이 주는 커스텀 형식(비면 커스텀 칸을 받지 않음 — 놓을 때 칸 오류).
        struct CustomFormat {
            void (*more)(const StageAssetHold* hold, Array<StageAssetNeed>* out) = nullptr;
            void (*join)(StageAssetHold* hold, size_t index, const StageAssetHold* more) = nullptr;
        };
        bool registerCommon(StageRegistry& registry, const CustomFormat& custom);
        /// 머티리얼 칸의 빌트인 경로 처리(StageFieldDesc::assetLocal).
        static bool materialLocal(void* context, const String& path, UniquePtr<StageAssetHold>* out, AssetLoadResult* result, uint32_t* detail);
        /// 칸 값(hold) → slot. 맞지 않는 hold 면 false.
        static bool materialAssign(StageMaterial2D& slot, const StageAssetHold* hold);

        Scene2D<>* scene_;
        const SpritePipeline* pipeline_;
        /// 머티리얼 애셋 filter NEAREST 의 샘플러(파이프라인이 있으면 만들 때 만듦, 실패하면 빈 것 — 텍스처 기본으로 그림).
        Sampler nearest_;
        bool editing_ = false;
        uint32_t materialFailures = 0;
        SharedPtr<detail::StageScene2DPools> pools;
    };

    template<class M> bool StageScene2DContext::registerParts(StageRegistry& registry) {
        static_assert(std::is_base_of_v<Material, M>, "머티리얼 형식은 Material 을 이어야 합니다");
        CustomFormat f;
        f.more = +[](const StageAssetHold* hold, Array<StageAssetNeed>* out) {
            const MaterialHold& h = *static_cast<const MaterialHold*>(hold);
            if (h.ref && !h.ref->customPath.empty()) { out->pushBack({ typeId<M>(), h.ref->customPath.clone(), &StageAssetOrder<M>::load }); }
        };
        f.join = +[](StageAssetHold* hold, size_t, const StageAssetHold* more) {
            MaterialHold& h = *static_cast<MaterialHold*>(hold);
            SharedPtr<StageAssetRef<M>> c = makeShared<StageAssetRef<M>>();
            c->type = typeId<M>();
            c->ref = static_cast<const StageAssetRef<M>*>(more)->ref;
            h.customMaterial = c->ref.get();
            h.custom = std::move(c);
        };
        return registerCommon(registry, f);
    }

    template<class P, StageMaterial2D P::*M> StageFieldDesc StageScene2DContext::materialField(const char* name) {
        StageFieldDesc d;
        d.name = name;
        d.type = StageFieldType::ASSET;
        d.assetType = typeId<MaterialHold>();
        d.assetLoad = &MaterialHold::load;
        d.assetLocal = &StageScene2DContext::materialLocal;
        d.set = +[](void* part, const void* value) -> bool {
            return materialAssign(static_cast<P*>(part)->*M, *static_cast<const StageAssetHold* const*>(value));
        };
        d.reinsertOnEdit = true;
        return d;
    }
}

// 2D 빌트인 부품의 Manager 고르기(spec-37 JIc 꼴, yr_stage_scene.h 끝): NEVER·0·MarkCompact 로 붙으므로 인자 없는 getComponent 도 같은 저장소로.
namespace yr::detail {
    template<> struct ManagerFor<StageTransform2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageTransform2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageSprite2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageSprite2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageNineSlice2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageNineSlice2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageShape2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageShape2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StagePolyline2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StagePolyline2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StagePolygon2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StagePolygon2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageText2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageText2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageMask2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageMask2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageLight2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageLight2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    template<> struct ManagerFor<StageLighting2D, 0, 0, Reap::MarkCompact, Atomic::No> {
        using type = Manager<StageLighting2D, NEVER, 0, Reap::MarkCompact, Atomic::No>;
    };
    // SpriteAnim·TileMap·Camera2D 는 period 0(매 프레임)으로 붙으므로 기본 인자 그대로입니다.
}

#endif // YR_STAGE_SCENE2D_H_
