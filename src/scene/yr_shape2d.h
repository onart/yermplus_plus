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
//   SpritePipeline pipe;  pipe.create();
//   ShapeMaterial mat;    mat.create(pipe);
//   SdfShape s[2] = { SdfShape::circle(vec2(50, 50), 20, 0xFF0000FFu), SdfShape::capsule(vec2(0, 0), vec2(80, 30), 6, 0xFFFFFFFFu) };
//   ShapeRenderer r;      r.setShapes(s, 2);  r.item.setMaterial(&mat);  scene.add(&r.item);
//   view.addTarget(&node, 0, &pipe.pass(), 1);

#include "yr_sprite.h"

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
        const vec4& getColor() const noexcept { return color; }

    private:
        UniformBuffer colorBuffer;
        vec4 color{ 1, 1, 1, 1 };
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
}

#endif // YR_SHAPE2D_H_
