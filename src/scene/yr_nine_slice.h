#ifndef YR_NINE_SLICE_H_
#define YR_NINE_SLICE_H_

// 2D 빌트인 9-slice(spec-31 OS1d): 텍스처 사각형을 여백(왼·위·오른·아래)으로 아홉 조각으로 나눠, 귀퉁이는 그대로 두고 가장자리·가운데만
// 늘려 그립니다. 스프라이트(yr_sprite.h)와 같은 종류(SpritePipeline::pass())·세트 규약·좌표를 쓰므로 스프라이트·도형과 항목의 정렬
// 우선순위로 섞여 그려집니다. 셰이더 모듈은 SpritePipeline 이 함께 듭니다(정점 src/shaders/sprite/nine_slice.vert, 조각은 스프라이트 것).
//
//   두 층  아래층: NineSliceBatch(기하) + NineSliceMaterial(텍스처 × 색 머티리얼). 엔티티 없이 쓰고 RenderItem2D 에 apply 합니다.
//          윗단: NineSliceRenderer — 항목과 묶음을 함께 든 빌트인 컴포넌트. 컴포넌트로는 Manager<NineSliceRenderer, NEVER, 0, Reap::MarkOnly>.
//   흐름   9-slice 하나가 인스턴스 하나입니다. 널 메시 정점 54(TRIANGLE_LIST, 조각 아홉 × 삼각형 둘)를 정점 셰이더가 정점 번호로
//          4×4 격자점에 놓습니다. 격자점마다 같은 식·같은 입력이라 이웃 조각이 비트로 같은 변을 나눠 이음에 틈·겹침이 없습니다.
//   크기   size(지역 단위)가 그린 사각형이고 여백 border 도 지역 단위입니다(귀퉁이는 지역 단위로 고정). 항목 Transform 의 확대는 귀퉁이까지
//          통째로 키웁니다. size 가 한 축의 여백 합보다 작으면 그 축의 여백을 같은 비율로 줄입니다(UI 의 9-slice 와 같음, 정점 셰이더).
//          늘림만 합니다(가장자리·가운데의 반복은 없음).
//   uv     uv 는 바깥 사각형, innerUv 는 안쪽(여백을 뺀) 사각형의 그린 왼쪽 위·오른쪽 아래 텍스처 좌표입니다. 거꾸로면 뒤집혀 그려집니다.
//          시트 스프라이트에서는 SpriteSheet::nineSlice 가 채웁니다(시트 JSON 의 "slice" 칸, yr_sprite_sheet.h).
//   샘플링 바깥 사각형 밖으로 묶지 않습니다(스프라이트와 같음). LINEAR 로 늘리면 가장자리가 이웃 텍셀을 섞으니 아틀라스에 틈을 두십시오.
//   블렌드 SpriteMaterial 과 같습니다(SOLID·BLENDED, 곱하지 않은 알파).
//   스레드 전부 tick 스레드에서.
//
//   SpritePipeline pipe;     pipe.create();
//   NineSliceMaterial mat;   mat.create(pipe, SpriteMode::BLENDED);  mat.setTexture(sheet->texture());
//   NineSlice s = sheet->nineSlice(sheet->find("panel"), vec2(200, 80));
//   NineSliceRenderer r;     r.setSlices(&s, 1);  r.item.setMaterial(&mat);  scene.add(&r.item);
//   view.addTarget(&node, 0, &pipe.pass(), 1);

#include "yr_sprite.h"

#include <cstdint>

namespace yr {

    /// 9-slice 하나(항목의 지역 좌표). 사각형 c(0~1) 의 점 = position + R(angle) × ((c − pivot) × size).
    struct NineSlice {
        /// 기준점의 자리.
        vec2 position{ 0, 0 };
        /// 너비·높이(0 이상). 뒤집기는 uv 로 합니다.
        vec2 size{ 1, 1 };
        /// 기준점(size 에 대한 비율, (0, 0) = 왼쪽 위). 회전의 중심입니다.
        vec2 pivot{ 0, 0 };
        /// 회전(라디안). y 가 아래라 양의 값은 화면에서 시계 방향입니다(Sprite 와 같음).
        float angle = 0.0f;
        /// 바깥 사각형의 텍스처 좌표 (u0, v0, u1, v1): 그린 왼쪽 위·오른쪽 아래.
        vec4 uv{ 0, 0, 1, 1 };
        /// 안쪽 사각형(여백을 뺀 것)의 텍스처 좌표: 그린 왼쪽 위·오른쪽 아래.
        vec4 innerUv{ 0, 0, 1, 1 };
        /// 그린 쪽의 여백(왼, 위, 오른, 아래), 지역 단위, 0 이상.
        vec4 border{ 0, 0, 0, 0 };
        /// 색 RGBA8(R 이 가장 낮은 바이트, 0xAABBGGRR). 머티리얼 색과 텍스처에 곱합니다.
        uint32_t color = 0xFFFFFFFFu;
    };

    /// 9-slice 머티리얼: SpriteMaterial 과 같은 텍스처 × 색(세트 2 같은 꼴), 정점 셰이더만 9-slice 것입니다.
    class NineSliceMaterial : public Material {
    public:
        NineSliceMaterial() = default;
        ~NineSliceMaterial() = default;

        /// SpriteMaterial::create 와 같습니다.
        bool create(const SpritePipeline& pipeline, SpriteMode mode);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }
        SpriteMode getMode() const noexcept { return mode; }

        /// SpriteMaterial::setColor 와 같습니다.
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// SpriteMaterial::setTexture 와 같습니다.
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr);
        /// SpriteMaterial::setMask 와 같습니다(정점 nine_slice_mask.vert, 조각 sprite_mask.frag).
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
        Texture white;
        Sampler defaultSampler;
        ShaderModule vertex, fragment, maskVertex, maskFragment, litVertex, litFragment;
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

    /// 9-slice 묶음: 여럿을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class NineSliceBatch {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 nine_slice.vert 의 입력과 같은 꼴: float 20 + RGBA8).
        static constexpr uint32_t INSTANCE_STRIDE = 84;
        /// 인스턴스 하나의 정점 수(조각 아홉 × 삼각형 둘 × 셋).
        static constexpr uint32_t VERTICES = 54;

        NineSliceBatch() = default;
        ~NineSliceBatch() = default;
        NineSliceBatch(NineSliceBatch&&) noexcept = default;
        NineSliceBatch& operator=(NineSliceBatch&&) noexcept = default;
        NineSliceBatch(const NineSliceBatch&) = delete;
        NineSliceBatch& operator=(const NineSliceBatch&) = delete;

        /// SpriteBatch::reserve 와 같습니다.
        bool reserve(uint32_t count);
        /// 내용을 통째로 바꿉니다. 용량·실패·경계 규칙은 SpriteBatch::update 와 같습니다. 유한하지 않은 값·음수 크기·음수 여백은
        /// 알린 뒤 false 이고 이전 내용 그대로입니다.
        bool update(const NineSlice* slices, uint32_t count);
        /// SpriteBatch::apply 와 같습니다(update 할 때마다 다시 부르십시오).
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        /// 전부를 감싼 지역 AABB(비었으면 빈 AABB).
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

    /// 9-slice 컴포넌트(윗단): 항목과 묶음을 함께 듭니다. 머티리얼·씬 등록·Transform 붙이기는 item 에 직접 합니다(ShapeRenderer 와 같음).
    /// 컴포넌트로는 Manager<NineSliceRenderer, NEVER, 0, Reap::MarkOnly> 입니다. 복사·이동하지 않습니다.
    class NineSliceRenderer {
    public:
        /// 그릴 항목. setSlices 가 기하·경계를 줍니다.
        RenderItem2D<> item;

        NineSliceRenderer() = default;
        ~NineSliceRenderer() = default;
        NineSliceRenderer(const NineSliceRenderer&) = delete;
        NineSliceRenderer& operator=(const NineSliceRenderer&) = delete;

        /// 통째로 바꾸고 항목에 반영합니다(NineSliceBatch::update + apply). 실패하면 이전 내용·항목 그대로 false.
        bool setSlices(const NineSlice* slices, uint32_t count);
        const NineSliceBatch& batch() const noexcept { return slices; }

    private:
        NineSliceBatch slices;
    };
}

#endif // YR_NINE_SLICE_H_
