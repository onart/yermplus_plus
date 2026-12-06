#ifndef YR_SHAPE2D_H_
#define YR_SHAPE2D_H_

// 2D 빌트인 도형(spec-31 OS1a): 해석적 SDF 사각 인스턴스로 그리는 둥근 사각형(사각형·원·캡슐 포함)·타원. 채움·테두리·가장자리 AA.
// 스프라이트(yr_sprite.h)와 같은 종류(SpritePipeline::pass())·같은 세트 규약·같은 좌표를 씁니다. 그래서 스프라이트·글자와
// 항목의 정렬 우선순위로 섞여 그려집니다. 셰이더 모듈은 SpritePipeline 이 함께 듭니다(src/shaders/sprite/sdf_shape.*).
//
//   두 층  아래층: ShapeBatch(기하) + ShapeMaterial(머티리얼). SpriteBatch 처럼 엔티티 없이 쓰고 RenderItem2D 에 apply 합니다.
//          윗단: ShapeRenderer — 항목과 묶음을 함께 든 빌트인 컴포넌트. 엔티티 없이도 쓰고, 컴포넌트로는
//          Manager<ShapeRenderer, NEVER, 0, Reap::MarkOnly>(항목이 주소로 씬에 등록되므로 옮기지 않는 정책만). 주기 갱신은 없습니다.
//   흐름   정점 버퍼 없이(널 메시 TRIANGLE_STRIP 정점 넷) 도형 하나가 인스턴스 하나, 묶음 하나가 그리기 한 번입니다. 한 묶음에
//          종류를 섞을 수 있습니다(조각 셰이더가 종류로 가름). 묶음 안의 순서는 넣은 순서입니다. 묶음 합치기는 윗단 몫입니다.
//   모양   지역 틀(center 에 놓고 angle 만큼 돌린 틀)에서 반 크기 halfSize 의 모양입니다.
//          ROUND_RECT: 반 크기 사각형의 모서리를 cornerRadius 로 깎음(0 = 사각형, min(halfSize) = 양 끝이 반원 — 원·캡슐).
//          ELLIPSE:    반지름 halfSize 의 타원. 거리는 근사(f / |∇f|, f = |p / halfSize| − 1)라 경계에서는 맞고 경계에서 멀수록
//                      어긋납니다(이심률이 크고 테두리가 두꺼울수록 테두리 안쪽 선이 고르지 않음). 원은 ROUND_RECT 로 그리십시오(정확).
//   테두리 모양 경계에서 안쪽으로 strokeWidth(지역 단위, 항목 Transform 의 스케일을 따름)만큼이 테두리 색, 그 안이 채움 색입니다.
//          strokeWidth 0 이면 채움만, 채움 알파 0 이면 테두리만입니다. 바깥 경계는 테두리가 있든 없든 같습니다.
//   AA     거리를 화면 픽셀 폭으로 나눈 값으로 경계 ±0.5 픽셀을 부드럽게 넘깁니다(바깥·안쪽 경계 모두). 픽셀 폭은 거리 미분
//          (dFdx·dFdy)이 아니라 거리의 모양 틀 기울기를 모양 틀 → 카메라 공간(논리 픽셀)의 선형 사상으로 옮겨 해석적으로 셉니다
//          — 미분의 꼴(거침·고움)이 백엔드마다 달라 가장자리가 움직이던 것을 없앰. 비균일 스케일·전단에도 맞습니다.
//          인스턴스 사각형은 AA 가 잘리지 않게 지역 틀에서 논리 픽셀 하나만큼 넓혀 그립니다. 항목 경계(bounds)는 넓히지 않은 모양입니다.
//   블렌드 미리 곱한 알파(AlphaBlend::pma). 색은 곱하지 않은 RGBA8 로 받고 셰이더가 곱합니다. 결과 = 머티리얼 색 × 도형 색 × 덮임.
//   스레드 전부 tick 스레드에서.
//
// 폴리라인(spec-31 OS1b, Polyline·PolylineBatch·PolylineMaterial·PolylineRenderer, src/shaders/sprite/polyline.*):
//   흐름   구간 하나가 인스턴스 하나이고 인스턴스가 점 넷(앞·시작·끝·뒤)을 듭니다(CPU 는 점을 베껴 올리기만 함). 정점 셰이더가 점을
//          카메라 공간(논리 픽셀)으로 옮겨 구간 사각형을 펼치고, 조각 셰이더가 거리로 덮임을 셉니다(AA 는 픽셀 하나, 미분 없음).
//          점 넷은 Catmull-Rom 구간의 제어점 넷과 같은 꼴이라 스플라인 세분이 막히지 않습니다(트레일은 범위 밖).
//   이음   이음점의 픽셀은 두 구간 중 하나에만 속합니다. 두 구간이 이음점의 이등분선 위 꼭짓점 둘을 같은 식·같은 입력으로 셈해
//          비트로 같은 변을 나누므로 래스터 규칙이 겹침·틈 없이 가릅니다. 그래서 반투명에서도 이음이 두 번 칠해지지 않습니다.
//          MITER(miterLimit 을 넘으면 BEVEL), ROUND, BEVEL. 끝은 BUTT·ROUND·SQUARE. 닫힌 폴리라인은 끝이 없고 모든 점이 이음입니다.
//          한계: 폭에 견줘 아주 짧은 구간이 급히 꺾이면(안쪽 이음 길이가 구간보다 김) 안쪽이 어긋날 수 있습니다. 되꺾임(180°)은 둥근 이음으로.
//   폭     지역 단위(항목 Transform 의 확대를 따름 — 비균일이면 넓이 배율의 제곱근) 또는 화면 픽셀(pixelWidth, 확대해도 그대로).
// 다각형(OS1b, Polygon·PolygonBatch·PolygonMaterial·PolygonRenderer, src/shaders/sprite/polygon.*):
//   채움   CPU 가 삼각화합니다(볼록이면 부채꼴, 아니면 귀 자르기, 단순 다각형 — 자기 교차 없음). 모양이 바뀔 때만 update 하십시오.
//          가장자리에 AA 프린지(띠)를 더해 정점 셰이더가 화면 픽셀 반씩 안팎으로 밀고 알파를 1 → 0 으로 넘깁니다(확대와 무관하게 1 픽셀).
//          미는 방향은 비균일 확대·전단이면 근사입니다. 테두리는 Polyline(closed)로 그리십시오.
//
//   SpritePipeline pipe;  pipe.create();
//   ShapeMaterial mat;    mat.create(pipe);
//   SdfShape s[2] = { SdfShape::circle(vec2(50, 50), 20, 0xFF0000FFu), SdfShape::capsule(vec2(0, 0), vec2(80, 30), 6, 0xFFFFFFFFu) };
//   ShapeRenderer r;      r.setShapes(s, 2);  r.item.setMaterial(&mat);  scene.add(&r.item);
//   view.addTarget(&node, 0, &pipe.pass(), 1);

#include "yr_sprite.h"
#include "yr_gradient2d.h"

#include <cstdint>

namespace yr {

    /// SdfShape 의 모양 종류.
    enum class SdfShapeKind : uint8_t {
        /// 둥근 사각형(cornerRadius 0 = 사각형, min(halfSize) = 원·캡슐).
        ROUND_RECT,
        /// 타원(근사 거리, 머리말 "모양").
        ELLIPSE,
    };

    /// SDF 도형 하나(항목의 지역 좌표). 귀퉁이 c(−1~1) 의 점 = center + R(angle) × (c × halfSize).
    struct SdfShape {
        /// 가운데.
        vec2 center{ 0, 0 };
        /// 반 너비·반 높이(0 이상).
        vec2 halfSize{ 0.5f, 0.5f };
        /// 회전(라디안). y 가 아래라 양의 값은 화면에서 시계 방향입니다(Sprite 와 같음).
        float angle = 0.0f;
        /// ROUND_RECT 의 모서리 반지름(0 ~ min(halfSize), 밖이면 그 안으로 자름). ELLIPSE 는 보지 않습니다.
        float cornerRadius = 0.0f;
        /// 테두리 두께(지역 단위, 0 이상). 0 이면 테두리 없음.
        float strokeWidth = 0.0f;
        /// 채움 색 RGBA8(R 이 가장 낮은 바이트, 0xAABBGGRR, 곱하지 않은 알파).
        uint32_t fillColor = 0xFFFFFFFFu;
        /// 테두리 색(fillColor 와 같은 꼴).
        uint32_t strokeColor = 0xFF000000u;
        SdfShapeKind kind = SdfShapeKind::ROUND_RECT;

        /// 사각형(가운데·반 크기).
        static SdfShape rect(const vec2& center, const vec2& halfSize, uint32_t fill);
        /// 둥근 사각형.
        static SdfShape roundRect(const vec2& center, const vec2& halfSize, float cornerRadius, uint32_t fill);
        /// 원(ROUND_RECT, 정확한 거리).
        static SdfShape circle(const vec2& center, float radius, uint32_t fill);
        /// 타원(반지름 radii).
        static SdfShape ellipse(const vec2& center, const vec2& radii, uint32_t fill);
        /// 캡슐(선분 a–b 를 반지름 radius 로 감싼 것, ROUND_RECT). a == b 면 원입니다.
        static SdfShape capsule(const vec2& a, const vec2& b, float radius, uint32_t fill);
    };

    /// 도형 머티리얼: 도형 색 × 머티리얼 색(세트 2 의 정적 UBO). 항목에 Material 로 그대로 줍니다. 블렌드는 미리 곱한 알파 하나입니다.
    class ShapeMaterial : public Material {
    public:
        ShapeMaterial() = default;
        ~ShapeMaterial() = default;

        /// pipeline(만든 것이어야 함)으로 조리법을 주고 색 UBO·세트 2 를 만듭니다. 이미 만들었으면 아무것도 하지 않고 true.
        /// 실패하면 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        bool create(const SpritePipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }

        /// 색(도형 색에 곱함, 곱하지 않은 알파). 기본 (1, 1, 1, 1). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 그라디언트 띠(yr_gradient2d.h)를 켜거나(g, 복사) 끕니다(nullptr). 켜고 끌 때 파이프라인 변형(*_gradient 셰이더)을 바꾸고, 띠만
        /// 바뀌면 블록만 올립니다. 맞지 않는 g 는 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setGradient(const Gradient2D* g);
        const Gradient2D* getGradient() const noexcept { return gradientOn ? &gradient : nullptr; }
        /// 알파 마스크(yr_mask2d.h)를 켜거나(m — 텍스처·샘플러 핸들을 복사) 끕니다(nullptr). 결과(미리 곱한 색 전체)에 곱합니다. 그라디언트와
        /// 함께면 둘 다 켜진 변형(*_gradient_mask)입니다. 맞지 않는 m 은 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }
        /// 빛 받음(spec-32 HLa, scene/yr_light2d.h): 켜면 pass() 대신 SpritePipeline::gbuffer() 종류에 G 버퍼 칸 셋을 씁니다(덮임 0.5 미만은
        /// 버림, 법선은 조명 패스가 높이 기울기로 유도). 그라디언트·마스크와 함께 쓰지 않습니다(켜져 있으면 알린 뒤 false). 기본 끔.
        bool setLit(bool on);
        bool isLit() const noexcept { return litOn; }
        /// LIT 높이(바닥 높이, 월드 단위). 유한하지 않으면 알린 뒤 false. 기본 0.
        bool setHeight(float base);
        /// LIT 스페큘러: 거칠기·세기(수직 반사율 F0, 0~1). 범위 밖이면 알린 뒤 false. 기본 0.5·0.04.
        bool setSpecular(float roughness, float intensity);

    private:
        /// 지금 변형(gradientOn·maskOn)의 세트 2·조리법을 줍니다.
        bool usePipeline();
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 grad[detail::GRADIENT_VECTORS] = {};
            vec4 mask[detail::MASK_VECTORS] = {};
            vec4 lit[2] = { { 0, 1, 0, 0 }, { 0.5f, 0.04f, 0, 0 } };   // LIT: (바닥 높이, -, -, -), (거칠기, 세기, 0, 0)
        };
        UniformBuffer colorBuffer;
        Block block;
        Gradient2D gradient;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        bool gradientOn = false;
        bool maskOn = false;
        bool litOn = false;
        ScenePass kind;
        ScenePass litKind;          // SpritePipeline::gbuffer
        ShaderModule litFragment;
        /// 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다).
        ShaderModule vertices[4], fragments[4];
    };

    /// 도형 묶음: 도형 여럿을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class ShapeBatch {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 sdf_shape.vert 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 44;

        ShapeBatch() = default;
        ~ShapeBatch() = default;
        ShapeBatch(ShapeBatch&&) noexcept = default;
        ShapeBatch& operator=(ShapeBatch&&) noexcept = default;
        ShapeBatch(const ShapeBatch&) = delete;
        ShapeBatch& operator=(const ShapeBatch&) = delete;

        /// SpriteBatch::reserve 와 같습니다.
        bool reserve(uint32_t count);
        /// 내용을 통째로 바꿉니다. 용량·실패·경계 규칙은 SpriteBatch::update 와 같습니다. 유한하지 않은 값·음수 반 크기·음수 테두리·
        /// 모르는 종류는 알린 뒤 false 이고 이전 내용 그대로입니다.
        bool update(const SdfShape* shapes, uint32_t count);
        /// SpriteBatch::apply 와 같습니다(update 할 때마다 다시 부르십시오).
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        /// 도형 전부를 감싼 지역 AABB(AA 로 넓힌 폭은 넣지 않음, 비었으면 빈 AABB).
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

    /// 도형 컴포넌트(윗단): 항목과 묶음을 함께 듭니다. 머티리얼·씬 등록·Transform 붙이기는 item 에 직접 합니다
    /// (item.setMaterial, scene.add(&item), item.source.attachTo). 소멸하면 항목이 씬에서 빠집니다(RenderItem2DBase 소멸자).
    /// 컴포넌트로는 Manager<ShapeRenderer, NEVER, 0, Reap::MarkOnly> 입니다(뗄 때 소멸 → 씬에서 빠짐). 복사·이동하지 않습니다.
    class ShapeRenderer {
    public:
        /// 그릴 항목. setShapes 가 기하·경계를 줍니다.
        RenderItem2D<> item;

        ShapeRenderer() = default;
        ~ShapeRenderer() = default;
        ShapeRenderer(const ShapeRenderer&) = delete;
        ShapeRenderer& operator=(const ShapeRenderer&) = delete;

        /// 도형을 통째로 바꾸고 항목에 반영합니다(ShapeBatch::update + apply). 실패하면 이전 내용·항목 그대로 false.
        bool setShapes(const SdfShape* shapes, uint32_t count);
        const ShapeBatch& batch() const noexcept { return shapes; }

    private:
        ShapeBatch shapes;
    };

    /// 폴리라인 이음.
    enum class LineJoin : uint8_t {
        /// 뾰족 이음. 이음 길이 / 폭이 miterLimit 을 넘으면 BEVEL.
        MITER,
        ROUND,
        BEVEL,
    };

    /// 폴리라인 끝(열린 폴리라인의 처음·마지막 점).
    enum class LineCap : uint8_t {
        /// 끝점에서 자름.
        BUTT,
        /// 반 폭 반원.
        ROUND,
        /// 반 폭만큼 늘린 사각.
        SQUARE,
    };

    /// 폴리라인 하나(항목의 지역 좌표). 점은 update 하는 동안만 읽습니다(베껴 둠). 바로 이어진 같은 점은 하나로 칩니다.
    struct Polyline {
        const vec2* points = nullptr;
        uint32_t count = 0;
        /// 폭(pixelWidth 면 화면 논리 픽셀, 아니면 지역 단위). 0 보다 커야 합니다.
        float width = 1.0f;
        /// SVG 의 stroke-miterlimit 과 같음(이음 길이 / 폭의 상한, 1 이상).
        float miterLimit = 4.0f;
        /// 색 RGBA8(0xAABBGGRR, 곱하지 않은 알파).
        uint32_t color = 0xFFFFFFFFu;
        LineJoin join = LineJoin::MITER;
        LineCap cap = LineCap::BUTT;
        /// 마지막 점에서 첫 점으로 이어 닫음(끝 없음).
        bool closed = false;
        /// 폭을 화면 논리 픽셀로(확대해도 굵기 그대로).
        bool pixelWidth = false;
    };

    /// 폴리라인 머티리얼: 폴리라인 색 × 머티리얼 색(세트 2 의 정적 UBO). 블렌드는 미리 곱한 알파. ShapeMaterial 과 같은 꼴입니다.
    class PolylineMaterial : public Material {
    public:
        PolylineMaterial() = default;
        ~PolylineMaterial() = default;

        /// ShapeMaterial::create 와 같습니다.
        bool create(const SpritePipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }
        /// ShapeMaterial::setColor 와 같습니다.
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 그라디언트 띠(yr_gradient2d.h)를 켜거나(g, 복사) 끕니다(nullptr). 켜고 끌 때 파이프라인 변형(*_gradient 셰이더)을 바꾸고, 띠만
        /// 바뀌면 블록만 올립니다. 맞지 않는 g 는 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setGradient(const Gradient2D* g);
        const Gradient2D* getGradient() const noexcept { return gradientOn ? &gradient : nullptr; }
        /// 알파 마스크(yr_mask2d.h)를 켜거나(m — 텍스처·샘플러 핸들을 복사) 끕니다(nullptr). 결과(미리 곱한 색 전체)에 곱합니다. 그라디언트와
        /// 함께면 둘 다 켜진 변형(*_gradient_mask)입니다. 맞지 않는 m 은 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }
        /// 빛 받음(spec-32 HLa, scene/yr_light2d.h): 켜면 pass() 대신 SpritePipeline::gbuffer() 종류에 G 버퍼 칸 셋을 씁니다(덮임 0.5 미만은
        /// 버림, 법선은 조명 패스가 높이 기울기로 유도). 그라디언트·마스크와 함께 쓰지 않습니다(켜져 있으면 알린 뒤 false). 기본 끔.
        bool setLit(bool on);
        bool isLit() const noexcept { return litOn; }
        /// LIT 높이(바닥 높이, 월드 단위). 유한하지 않으면 알린 뒤 false. 기본 0.
        bool setHeight(float base);
        /// LIT 스페큘러: 거칠기·세기(수직 반사율 F0, 0~1). 범위 밖이면 알린 뒤 false. 기본 0.5·0.04.
        bool setSpecular(float roughness, float intensity);

    private:
        /// 지금 변형(gradientOn·maskOn)의 세트 2·조리법을 줍니다.
        bool usePipeline();
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 grad[detail::GRADIENT_VECTORS] = {};
            vec4 mask[detail::MASK_VECTORS] = {};
            vec4 lit[2] = { { 0, 1, 0, 0 }, { 0.5f, 0.04f, 0, 0 } };   // LIT: (바닥 높이, -, -, -), (거칠기, 세기, 0, 0)
        };
        UniformBuffer colorBuffer;
        Block block;
        Gradient2D gradient;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        bool gradientOn = false;
        bool maskOn = false;
        bool litOn = false;
        ScenePass kind;
        ScenePass litKind;          // SpritePipeline::gbuffer
        ShaderModule litFragment;
        /// 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다).
        ShaderModule vertices[4], fragments[4];
    };

    /// 폴리라인 묶음: 폴리라인 여럿의 구간을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다(구간 순서 = 넣은 순서).
    /// 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class PolylineBatch {
    public:
        /// 구간 인스턴스 하나의 바이트 수(셰이더 polyline.vert 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 48;

        PolylineBatch() = default;
        ~PolylineBatch() = default;
        PolylineBatch(PolylineBatch&&) noexcept = default;
        PolylineBatch& operator=(PolylineBatch&&) noexcept = default;
        PolylineBatch(const PolylineBatch&) = delete;
        PolylineBatch& operator=(const PolylineBatch&) = delete;

        /// 구간 수 용량. SpriteBatch::reserve 와 같습니다.
        bool reserve(uint32_t segments);
        /// 내용을 통째로 바꿉니다. 점이 둘 미만(같은 점을 하나로 친 뒤)인 폴리라인은 그리지 않습니다. 용량·실패·경계 규칙은
        /// SpriteBatch::update 와 같고, 유한하지 않은 점·폭 ≤ 0·miterLimit < 1·모르는 이음·끝은 알린 뒤 false(이전 내용 그대로).
        /// 지역 경계는 점의 AABB 를 반 폭 × max(miterLimit, √2) 만큼 넓힌 것입니다(pixelWidth 는 넓히지 않음 — 화면 밖 가장자리 컬링에 주의).
        bool update(const Polyline* lines, uint32_t count);
        /// SpriteBatch::apply 와 같습니다.
        void apply(RenderItem2DBase* item) const;

        /// 구간 수.
        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        const AABB2D& bounds() const noexcept { return localBounds; }
        SceneGeometry geometry() const;

    private:
        Mesh instances;
        Array<uint8_t> staging;
        Array<vec2> points;   // 같은 점을 하나로 친 폴리라인 하나(다시 씀)
        AABB2D localBounds;
        uint32_t instanceCount = 0;
        uint32_t instanceCapacity = 0;
    };

    /// 폴리라인 컴포넌트(윗단). ShapeRenderer 와 같은 꼴입니다.
    class PolylineRenderer {
    public:
        RenderItem2D<> item;

        PolylineRenderer() = default;
        ~PolylineRenderer() = default;
        PolylineRenderer(const PolylineRenderer&) = delete;
        PolylineRenderer& operator=(const PolylineRenderer&) = delete;

        /// PolylineBatch::update + apply. 실패하면 이전 내용·항목 그대로 false.
        bool setLines(const Polyline* lines, uint32_t count);
        const PolylineBatch& batch() const noexcept { return lines; }

    private:
        PolylineBatch lines;
    };

    /// 다각형 하나(항목의 지역 좌표, 단순 다각형 — 자기 교차 없음, 감김 방향은 아무쪽). 점은 update 하는 동안만 읽습니다.
    struct Polygon {
        const vec2* points = nullptr;
        uint32_t count = 0;
        /// 색 RGBA8(0xAABBGGRR, 곱하지 않은 알파).
        uint32_t color = 0xFFFFFFFFu;
        /// 이미 나눈 삼각형(선택): 점 번호(0 ~ count − 1) 셋씩 triangleCount 개. 주면 update 가 삼각화와 같은 점 합치기를 건너뜁니다 —
        /// 이웃한 같은 점·처음과 같은 끝 점이 없어야 하고(있으면 알린 뒤 false), 삼각형 감김은 아무쪽. 프레임마다 나눠 삼각화해 두고
        /// update 를 가볍게 할 때(spec-43 VT2 미리보기). nullptr 이면 update 가 나눕니다.
        const uint32_t* triangles = nullptr;
        uint32_t triangleCount = 0;
    };

    /// 다각형 머티리얼. ShapeMaterial 과 같은 꼴입니다.
    class PolygonMaterial : public Material {
    public:
        PolygonMaterial() = default;
        ~PolygonMaterial() = default;

        /// ShapeMaterial::create 와 같습니다.
        bool create(const SpritePipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }
        /// ShapeMaterial::setColor 와 같습니다.
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 그라디언트 띠(yr_gradient2d.h)를 켜거나(g, 복사) 끕니다(nullptr). 켜고 끌 때 파이프라인 변형(*_gradient 셰이더)을 바꾸고, 띠만
        /// 바뀌면 블록만 올립니다. 맞지 않는 g 는 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setGradient(const Gradient2D* g);
        const Gradient2D* getGradient() const noexcept { return gradientOn ? &gradient : nullptr; }
        /// 알파 마스크(yr_mask2d.h)를 켜거나(m — 텍스처·샘플러 핸들을 복사) 끕니다(nullptr). 결과(미리 곱한 색 전체)에 곱합니다. 그라디언트와
        /// 함께면 둘 다 켜진 변형(*_gradient_mask)입니다. 맞지 않는 m 은 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }
        /// 빛 받음(spec-32 HLa, scene/yr_light2d.h): 켜면 pass() 대신 SpritePipeline::gbuffer() 종류에 G 버퍼 칸 셋을 씁니다(덮임 0.5 미만은
        /// 버림, 법선은 조명 패스가 높이 기울기로 유도). 그라디언트·마스크와 함께 쓰지 않습니다(켜져 있으면 알린 뒤 false). 기본 끔.
        bool setLit(bool on);
        bool isLit() const noexcept { return litOn; }
        /// LIT 높이(바닥 높이, 월드 단위). 유한하지 않으면 알린 뒤 false. 기본 0.
        bool setHeight(float base);
        /// LIT 스페큘러: 거칠기·세기(수직 반사율 F0, 0~1). 범위 밖이면 알린 뒤 false. 기본 0.5·0.04.
        bool setSpecular(float roughness, float intensity);

    private:
        /// 지금 변형(gradientOn·maskOn)의 세트 2·조리법을 줍니다.
        bool usePipeline();
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 grad[detail::GRADIENT_VECTORS] = {};
            vec4 mask[detail::MASK_VECTORS] = {};
            vec4 lit[2] = { { 0, 1, 0, 0 }, { 0.5f, 0.04f, 0, 0 } };   // LIT: (바닥 높이, -, -, -), (거칠기, 세기, 0, 0)
        };
        UniformBuffer colorBuffer;
        Block block;
        Gradient2D gradient;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        bool gradientOn = false;
        bool maskOn = false;
        bool litOn = false;
        ScenePass kind;
        ScenePass litKind;          // SpritePipeline::gbuffer
        ShaderModule litFragment;
        /// 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다).
        ShaderModule vertices[4], fragments[4];
    };

    /// 다각형 묶음: 다각형 여럿을 삼각화해 정점·인덱스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨).
    class PolygonBatch {
    public:
        /// 정점 하나의 바이트 수(셰이더 polygon.vert 의 입력과 같은 꼴).
        static constexpr uint32_t VERTEX_STRIDE = 24;

        PolygonBatch() = default;
        ~PolygonBatch() = default;
        PolygonBatch(PolygonBatch&&) noexcept = default;
        PolygonBatch& operator=(PolygonBatch&&) noexcept = default;
        PolygonBatch(const PolygonBatch&) = delete;
        PolygonBatch& operator=(const PolygonBatch&) = delete;

        /// 내용을 통째로 바꿉니다(삼각화). 점이 셋 미만이거나 넓이가 0 인 다각형은 그리지 않습니다. 메시 용량은 정점·인덱스 각각
        /// 넘치면 두 배로 새로 만듭니다. 유한하지 않은 점·삼각화 실패(자기 교차 등)는 알린 뒤 false(이전 내용 그대로).
        bool update(const Polygon* polygons, uint32_t count);
        /// SpriteBatch::apply 와 같습니다.
        void apply(RenderItem2DBase* item) const;

        uint32_t vertexCount() const noexcept { return verticesUsed; }
        uint32_t indexCount() const noexcept { return indicesUsed; }
        /// 점의 AABB(프린지의 반 픽셀은 넣지 않음).
        const AABB2D& bounds() const noexcept { return localBounds; }
        SceneGeometry geometry() const;

    private:
        Mesh mesh;
        Array<uint8_t> vertexStaging;
        Array<uint32_t> indexStaging;
        Array<uint32_t> work;
        Array<vec2> points;   // 같은 점을 하나로 친 다각형 하나(다시 씀)
        AABB2D localBounds;
        uint32_t verticesUsed = 0;
        uint32_t indicesUsed = 0;
        uint32_t vertexCapacity = 0;
        uint32_t indexCapacity = 0;
    };

    /// 다각형 컴포넌트(윗단). ShapeRenderer 와 같은 꼴입니다.
    class PolygonRenderer {
    public:
        RenderItem2D<> item;

        PolygonRenderer() = default;
        ~PolygonRenderer() = default;
        PolygonRenderer(const PolygonRenderer&) = delete;
        PolygonRenderer& operator=(const PolygonRenderer&) = delete;

        /// PolygonBatch::update + apply. 실패하면 이전 내용·항목 그대로 false.
        bool setPolygons(const Polygon* polygons, uint32_t count);
        const PolygonBatch& batch() const noexcept { return polygons; }

    private:
        PolygonBatch polygons;
    };

    namespace detail {
        /// 단순 다각형 points[0..count) 를 삼각형으로 나눕니다(볼록이면 0 번 꼭짓점 부채꼴, 아니면 귀 자르기 O(n²)). 감김 방향은
        /// 아무쪽이고, 나온 삼각형은 입력과 같은 감김입니다. out 에 꼭짓점 번호 셋씩(base 를 더해) 덧붙입니다(지우지 않음).
        /// work 는 작업 칸(다시 써서 할당을 줄임). 일직선 점은 귀가 되지 않고 남은 끝에 넓이 0 삼각형으로 나갈 수 있습니다.
        /// count < 3 이면 아무것도 붙이지 않고 true. 귀를 못 찾으면(자기 교차·유한하지 않은 점) 붙이던 것을 되돌리고 false.
        bool triangulatePolygon(const vec2* points, uint32_t count, uint32_t base, Array<uint32_t>& out, Array<uint32_t>& work);
    }
}

#endif // YR_SHAPE2D_H_
