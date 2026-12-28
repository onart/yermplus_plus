#ifndef YR_SPRITE_H_
#define YR_SPRITE_H_

// 2D 빌트인: 스프라이트(텍스처 × 색)와 글자(font/yr_glyph_run.h 의 GlyphMaterial·GlyphRun)를 그리는 2D 패스 구성입니다(spec-10 H5).
// SDF 도형·폴리라인·다각형(scene/yr_shape2d.h, spec-31 OS1a·OS1b)·9-slice(scene/yr_nine_slice.h, OS1d)·타일맵(scene/yr_tile_map.h, OS2a)도 같은 종류·같은 SpritePipeline 을 씁니다.
// Scene2D·View2D 의 공개 API 위에 있고, 사용자 정의 패스와 같은 길(ScenePass·Material·RenderItem2D)을 탑니다.
// 세트 규약은 2D 씬과 같고(1 보기 SceneViewData2D / 2 머티리얼 / 3 물체 SceneInstanceData2D) 세트 0 은 쓰지 않습니다.
//
//   종류    SpritePipeline 이 BACK_TO_FRONT 종류 하나를 등록합니다. 2D 는 깊이 없이 그리는 순서가 겹침을 정하므로 불투명·블렌드가
//           같은 종류에 그립니다(불투명은 블렌드만 끔). 층은 항목의 정렬 우선순위(setSortPriority, 작을수록 먼저 = 아래)로 나눕니다.
//           노드에 addTarget(node, key, &pipeline.pass(), 1) 처럼 줍니다. 깊이 타깃은 쓰지 않습니다(있어도 시험·쓰기 없음).
//           빛 받는 머티리얼(SpriteMode::LIT·도형 setLit, spec-32 HLa)은 pass() 대신 gbuffer() 종류(BACK_TO_FRONT, 여유 띠 종류)에 G 버퍼
//           칸 셋을 씁니다 — 잇기·칸 꼴은 scene/yr_light2d.h. 마스크·그라디언트와는 함께 쓰지 않습니다(LIT 판 없음).
//   흐름    정점 버퍼가 없습니다(널 메시, TRIANGLE_STRIP 정점 넷 — 셰이더가 gl_VertexIndex 로 귀퉁이를 만듦). 사각형 하나가 인스턴스
//           하나이고, 묶음(SpriteBatch·GlyphRun)이 갱신 가능 인스턴스 메시를 들고 그리기 한 번에 그립니다. 묶음을 합치는 것은 윗단 몫입니다
//           (엔진은 항목을 알아서 합치지 않음). 뒷면을 버리지 않습니다(뒤집은 크기·Transform 도 그림).
//   좌표    2D 씬과 같습니다(y 아래, 1 단위 = 패스의 논리 픽셀). 사각형은 항목의 지역 좌표이고 항목의 Transform 을 따릅니다.
//   셰이더  src/shaders/sprite/(굽기는 src/CMakeLists.txt 의 yr_sprite_shaders).
//   수명    SpritePipeline 은 머티리얼을 만드는 동안만 있으면 됩니다(머티리얼이 셰이더·텍스처·샘플러 핸들을 쥠). 종류 번호는 전역이고
//           풀리지 않으므로(ScenePass), SpritePipeline 을 여럿 만들면 종류도 그만큼 등록됩니다.
//   스레드  전부 tick 스레드에서.
//
//   SpritePipeline pipe;  pipe.create();
//   SpriteMaterial mat;   mat.create(pipe, SpriteMode::BLENDED);  mat.setTexture(&tex);
//   SpriteBatch batch;    batch.update(sprites, n);  batch.apply(&item);   // update 할 때마다 apply 도
//   item.setMaterial(&mat);  scene.add(&item);
//   view.addTarget(&node, 0, &pipe.pass(), 1);

#include "yr_material.h"
#include "yr_mask2d.h"
#include "../core/yr_shared_ptr.h"
#include "../math/yr_math.h"

#include <cstdint>
#include "../core/yr_array.h"

namespace yr {
    class SpriteMaterial;
    class GlyphMaterial;
    class ShapeMaterial;
    class PolylineMaterial;
    class PolygonMaterial;
    class NineSliceMaterial;
    class TileMaterial;

    namespace detail {
        /// 2D 빌트인 셰이더 모듈의 번호(src/shaders/sprite/, SpriteShaders::get 의 표와 같은 차례). LIT 판(spec-32 HLa)은 맨 뒤.
        enum class SpriteShader : uint8_t {
            SPRITE_VERT, SPRITE_FRAG, GLYPH_VERT, GLYPH_SNAP_VERT, GLYPH_BITMAP_FRAG, GLYPH_SDF_FRAG, SDF_SHAPE_VERT, SDF_SHAPE_FRAG,
            POLYLINE_VERT, POLYLINE_FRAG, POLYGON_VERT, POLYGON_FRAG, NINE_SLICE_VERT, TILE_VERT, TILE_FRAG, SDF_SHAPE_GRADIENT_VERT,
            SDF_SHAPE_GRADIENT_FRAG, POLYLINE_GRADIENT_VERT, POLYLINE_GRADIENT_FRAG, POLYGON_GRADIENT_VERT, POLYGON_GRADIENT_FRAG,
            SDF_SHAPE_MASK_VERT, SDF_SHAPE_MASK_FRAG, SDF_SHAPE_GRADIENT_MASK_VERT, SDF_SHAPE_GRADIENT_MASK_FRAG, POLYLINE_MASK_VERT,
            POLYLINE_MASK_FRAG, POLYLINE_GRADIENT_MASK_VERT, POLYLINE_GRADIENT_MASK_FRAG, POLYGON_MASK_VERT, POLYGON_MASK_FRAG,
            POLYGON_GRADIENT_MASK_VERT, POLYGON_GRADIENT_MASK_FRAG, SPRITE_MASK_VERT, SPRITE_MASK_FRAG, NINE_SLICE_MASK_VERT, TILE_MASK_VERT,
            TILE_MASK_FRAG, GLYPH_MASK_VERT, GLYPH_SNAP_MASK_VERT, GLYPH_BITMAP_MASK_FRAG, GLYPH_SDF_MASK_FRAG,
            SPRITE_PMA_FRAG, SPRITE_PMA_MASK_FRAG, TILE_PMA_FRAG, TILE_PMA_MASK_FRAG,
            SPRITE_LIT_VERT, SPRITE_LIT_FRAG, NINE_SLICE_LIT_VERT, TILE_LIT_VERT, TILE_LIT_FRAG, SDF_SHAPE_LIT_FRAG, POLYLINE_LIT_FRAG,
            POLYGON_LIT_FRAG,
            COUNT,
        };
        /// 2D 빌트인의 셰이더 모듈. SpritePipeline 과 그것으로 만든 머티리얼이 나눠 쥡니다(spec-61: 쓰지 않는 판은 만들지 않음). tick 스레드 전용.
        class SpriteShaders {
        public:
            /// 처음 부를 때 만듭니다. 만들지 못하면 빈 핸들(다음에 부르면 다시 해 봄)이고, 그것으로 만드는 세트·파이프라인이 실패합니다.
            const ShaderModule& get(SpriteShader id);
        private:
            ShaderModule modules[uint32_t(SpriteShader::COUNT)];
        };
    }

    /// 2D 빌트인의 종류 하나와 셰이더 모듈(스프라이트·글자·SDF 도형·폴리라인·다각형 — scene/yr_shape2d.h, 9-slice — scene/yr_nine_slice.h, 타일맵 — scene/yr_tile_map.h), 텍스처 없는 스프라이트가 쓰는 흰 1×1 텍스처.
    class SpritePipeline {
    public:
        SpritePipeline() = default;
        ~SpritePipeline() = default;
        SpritePipeline(const SpritePipeline&) = delete;
        SpritePipeline& operator=(const SpritePipeline&) = delete;

        /// 종류를 등록하고(처음 한 번) 흰 텍스처를 만듭니다. 셰이더 모듈은 머티리얼이 그 판을 처음 쓸 때 만듭니다(그때 못 만들면 머티리얼 쪽이 실패). 이미 만들었으면 아무것도 하지 않고 true.
        /// 실패하면 만든 것을 버리고 false 이고 다시 부를 수 있습니다(종류는 다시 등록하지 않음). 디바이스가 없거나 잃었으면(DEVICE_LOST)
        /// 조용히, 그 밖에는 디버그에서 알립니다.
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(white); }

        /// 2D 빌트인이 그리는 종류(BACK_TO_FRONT). addTarget 에 &pass(), 1 로.
        const ScenePass& pass() const noexcept { return kind; }
        /// LIT 머티리얼이 G 버퍼를 쓰는 종류(BACK_TO_FRONT, 여유 띠 종류 — scene/yr_light2d.h 머리말 "잇기"). G 버퍼 노드에 &gbuffer(), 1 로.
        const ScenePass& gbuffer() const noexcept { return gbufferKind; }

    private:
        friend class SpriteMaterial;
        friend class GlyphMaterial;
        friend class ShapeMaterial;
        friend class PolylineMaterial;
        friend class PolygonMaterial;
        friend class NineSliceMaterial;
        friend class TileMaterial;

        ScenePass kind;
        ScenePass gbufferKind;
        /// 셰이더 모듈(머티리얼이 처음 쓸 때 만들고 나눠 씀).
        SharedPtr<detail::SpriteShaders> shaders;
        Texture white;
        /// 마스크 판 세트에서 한쪽 샘플러만 줄 때 다른 쪽에 쓰는 것(SamplerCreationOptions{}, yr_mask2d.h 머리말 "샘플러").
        Sampler defaultSampler;
    };

    /// SpriteMaterial 의 블렌드.
    enum class SpriteMode : uint8_t {
        /// 블렌드 없음(색·알파를 그대로 씀).
        SOLID,
        /// 보통 알파 블렌드(AlphaBlend::normal, 곱하지 않은 알파).
        BLENDED,
        /// 빛 받음(spec-32 HLa, scene/yr_light2d.h): pass() 대신 gbuffer() 종류에 G 버퍼 칸 셋을 씁니다(알파 0.5 미만은 버림, 블렌드 없음).
        /// 마스크와 함께 쓰지 않습니다(setMask 가 거절). 빌드 옵션 YERM_LIGHT2D(코드 정의 YR_LIGHT2D, 기본 ON)를 끄면 create 가 false.
        LIT,
        /// 텍스처가 미리 곱한 알파(AlphaBlend::pma): 결과 = 텍스처 + 바탕 × (1 − 텍스처 알파). 색보다 알파가 작은 텍셀은 그만큼 더하기가 됩니다.
        /// 머티리얼 색·스프라이트 색은 BLENDED 처럼 곱하지 않은 알파로 받고, 셰이더가 그 알파와 마스크를 텍스처의 색에도 곱합니다.
        PMA,
    };

    /// 스프라이트 머티리얼: 텍스처 × 색(세트 2 의 정적 UBO) × 스프라이트마다의 색. 항목에 Material 로 그대로 줍니다.
    class SpriteMaterial : public Material {
    public:
        SpriteMaterial() = default;
        ~SpriteMaterial() = default;

        /// pipeline(만든 것이어야 함)으로 mode 의 조리법을 주고 색 UBO·세트 2 를 만듭니다. 다시 부르면 모드를 바꾸고 색·텍스처는
        /// 그대로입니다. 실패하면 이전 상태 그대로 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        bool create(const SpritePipeline& pipeline, SpriteMode mode);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }
        SpriteMode getMode() const noexcept { return mode; }

        /// 색(텍스처에 곱함). 기본 (1, 1, 1, 1). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 텍스처와 샘플러. texture 가 nullptr 이면 흰 텍스처, sampler 가 nullptr 이면 텍스처의 기본 샘플러.
        /// 세트 2 를 새로 만듭니다(세트는 불변). 만들기 전이면 기억만 합니다. 세트 생성 실패면 이전 세트 그대로 false(기억은 바뀜).
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr);
        /// 알파 마스크(yr_mask2d.h)를 켜거나(m — 텍스처·샘플러 핸들을 복사) 끕니다(nullptr). 켜고 끌 때 *_mask 셰이더 변형으로 조리법을 바꾸고
        /// 세트 2 를 새로 만듭니다. m->sampler 는 보지 않고 색 쪽 샘플러로 마스크도 읽습니다(yr_mask2d.h "샘플러").
        /// 맞지 않는 m 은 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }
        /// LIT 모드의 빛 입력 텍스처(spec-32 HLa, scene/yr_light2d.h 머리말 "G 버퍼"): 법선(OpenGL 꼴 RGB)·높이(R)·스페큘러(R 거칠기·
        /// G 세기 배율). nullptr 이면 그 칸 없음(법선은 높이 기울기로 유도, 높이는 바닥만, 스페큘러는 setSpecular 값 그대로). 색 쪽 uv·
        /// 샘플러를 같이 씁니다(핸들 복사). 세트를 새로 만들고, 만들기 전이면 기억만 합니다. 세트 실패면 false(기억은 바뀜).
        bool setLightTextures(const Texture* normal, const Texture* height, const Texture* specular);
        /// LIT 높이(월드 단위) = base + 높이 텍스처 R × scale. 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 0·1.
        bool setHeight(float base, float scale = 1.0f);
        /// LIT 스페큘러: 거칠기·세기(수직 반사율 F0, 둘 다 0~1 — 텍스처가 있으면 그 R·G 를 곱함). 범위 밖이면 알린 뒤 false. 기본 0.5·0.04.
        bool setSpecular(float roughness, float intensity);

    private:
        bool makeSet(ShaderResourceSet* out) const;
        bool applyPass();
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 mask[detail::MASK_VECTORS] = {};
            vec4 lit[2] = { { 0, 1, 0, 0 }, { 0.5f, 0.04f, 0, 0 } };   // LIT: (바닥, 배율, 높이 텍스처, 법선 텍스처), (거칠기, 세기, 0, 0)
        };
        Texture white;          // 텍스처가 없을 때 쓰는 것(pipeline 에서 받음)
        Sampler defaultSampler;
        SharedPtr<detail::SpriteShaders> shaders;
        ScenePass kind;
        Texture litTextures[3];   // 법선·높이·스페큘러(LIT, 없으면 빈 핸들)
        Texture texture;
        Sampler sampler;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        UniformBuffer colorBuffer;
        Block block;
        SpriteMode mode = SpriteMode::BLENDED;
        bool maskOn = false;
    };

    /// 스프라이트 하나(항목의 지역 좌표). 귀퉁이 c(0~1) 의 점 = position + R(angle) × ((c − pivot) × size).
    struct Sprite {
        /// 기준점의 자리.
        vec2 position{ 0, 0 };
        /// 너비·높이. 음수면 뒤집어 그립니다.
        vec2 size{ 1, 1 };
        /// 기준점(크기에 대한 비율, (0, 0) = 왼쪽 위, (0.5, 0.5) = 가운데). 회전의 중심입니다.
        vec2 pivot{ 0, 0 };
        /// 회전(라디안). y 가 아래라 양의 값은 화면에서 시계 방향입니다.
        float angle = 0.0f;
        /// 텍스처 좌표 (u0, v0, u1, v1): 왼쪽 위·오른쪽 아래 귀퉁이의 것.
        vec4 uv{ 0, 0, 1, 1 };
        /// 색 RGBA8(R 이 가장 낮은 바이트, 0xAABBGGRR). 머티리얼 색과 텍스처에 곱합니다.
        uint32_t color = 0xFFFFFFFFu;
    };

    /// 스프라이트 묶음: 스프라이트 여럿을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 머티리얼(텍스처)은 항목의 것 하나입니다.
    /// 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class SpriteBatch {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 sprite.vert 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 52;

        SpriteBatch() = default;
        ~SpriteBatch() = default;
        SpriteBatch(SpriteBatch&&) noexcept = default;
        SpriteBatch& operator=(SpriteBatch&&) noexcept = default;
        SpriteBatch(const SpriteBatch&) = delete;
        SpriteBatch& operator=(const SpriteBatch&) = delete;

        /// 처음 용량(스프라이트 수). 지금보다 크면 메시를 새로 만들어 둡니다(내용은 비움). 실패하면 false(그대로 둠).
        bool reserve(uint32_t count);
        /// 내용을 통째로 바꿉니다. 용량 안이면 메시를 갱신하고(Mesh::update), 넘치면 max(count, 용량 × 2) 로 새로 만듭니다(핸들이 바뀜).
        /// 지역 경계도 다시 셉니다. count 0 이면 비웁니다(그리지 않음). 유한하지 않은 값이 있으면 알린 뒤 false, 메시 생성·갱신 실패면
        /// false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림). false 면 이전 내용 그대로입니다.
        bool update(const Sprite* sprites, uint32_t count);
        /// 항목에 기하(널 메시 정점 넷 + 인스턴스)와 지역 AABB 를 줍니다. update 할 때마다 다시 부르십시오(메시 핸들·경계가 바뀔 수 있음).
        /// 비었으면 기하만 주고(인스턴스 0) 경계는 그대로 둡니다. 경계가 바뀌는 묶음의 항목은 DYNAMIC 이어야 바로 반영됩니다(yr_scene.h
        /// "움직임 구분"). nullptr 은 알린 뒤 아무것도 하지 않습니다.
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        /// 스프라이트 전부를 감싼 지역 AABB(비었으면 빈 AABB).
        const AABB2D& bounds() const noexcept { return localBounds; }
        /// 항목에 줄 기하(apply 가 주는 것).
        SceneGeometry geometry() const;

    private:
        Mesh instances;
        Array<uint8_t> staging;
        AABB2D localBounds;
        uint32_t instanceCount = 0;
        uint32_t instanceCapacity = 0;
    };
}

#endif // YR_SPRITE_H_
