#ifndef YR_GLYPH_RUN_H_
#define YR_GLYPH_RUN_H_

// 2D 빌트인의 글자 쪽(spec-10 H5): 글자 머티리얼(GlyphMaterial)과 글자 줄 항목(GlyphRun). 종류·셰이더·흐름은 scene/yr_sprite.h 머리말과
// 같습니다(SpritePipeline 의 종류 하나, 널 메시 정점 넷 + 인스턴스, 그리기 한 번).
//
//   페이지  아틀라스 페이지는 따로 된 텍스처라 그리기 한 번에 (글꼴, 페이지) 하나입니다. 배치(TextLayout) 결과가 여러 페이지에 걸치면
//           윗단이 (글꼴, 페이지)마다 GlyphMaterial·GlyphRun·항목을 하나씩 둡니다. 쓰인 쌍은 layout.quads() 의 font·page 로 압니다.
//           엔진은 알아서 나누거나 합치지 않습니다.
//   비트맵  구운 크기 그대로(Q7) 그리는 것이 전제입니다. 정점 셰이더가 사각형의 왼쪽 위를 패스의 논리 픽셀 격자로 옮겨(스냅, setSnap
//           으로 끔) 항목·카메라가 소수 자리에 있어도 픽셀 중심이 텍셀 중심에 맞으므로, 페이지의 기본 샘플러(LINEAR)로 읽어도 텍셀
//           값이 그대로 나옵니다. 스냅을 끄면 소수 자리에서 이웃 텍셀과 섞여 흐려집니다. 항목을 돌리거나 키우면 스냅은 왼쪽 위만 맞추고
//           크기는 그대로라 흐려집니다(그럴 때는 SDF).
//   SDF     페이지의 기본 샘플러(LINEAR, 밉)로 읽고 굽기의 경계 값(FontStrike::sdfOnEdge)에서 화면 픽셀 한 폭으로 넘깁니다(fwidth).
//           확대·축소 모두 경계가 1 픽셀 폭입니다. 스냅은 기본으로 끕니다.
//   색      글자마다 RGBA8 × 머티리얼 색. 곱하지 않은 알파로 블렌드합니다(AlphaBlend::normal).
//   스레드  전부 tick 스레드에서.
//
//   GlyphMaterial mat;  mat.create(spritePipeline, font, page);
//   GlyphRun run;       run.update(layout, fontIndex, page);  run.apply(&item);   // update 할 때마다 apply 도
//   item.setMaterial(&mat);  scene.add(&item);

#include "yr_font.h"
#include "yr_text_layout.h"
#include "../scene/yr_sprite.h"

#include <cstdint>
#include "../core/yr_array.h"

namespace yr {

    /// 글자 머티리얼: 글꼴 페이지 하나 × 색(세트 2 의 정적 UBO) × 글자마다의 색. 모드(비트맵·SDF)는 그 페이지의 굽기가 정합니다.
    class GlyphMaterial : public Material {
    public:
        GlyphMaterial() = default;
        ~GlyphMaterial() = default;

        /// font 의 page(전역 페이지 번호, GlyphQuad::page)를 그리는 조리법을 주고 색 UBO·세트 2 를 만듭니다. pipeline 은 만든 것이어야
        /// 합니다. 다시 부르면 페이지를 바꾸고 색은 그대로이며, 스냅은 새 모드의 기본으로 돌아갑니다. 페이지 텍스처 핸들만 쥐므로 글꼴은
        /// 놓아도 됩니다. 범위 밖 페이지·페이지가 속한 굽기 없음은 알린 뒤 false, 생성 실패는 false(DEVICE_LOST 는 조용히, 그 밖에는
        /// 디버그에서 알림). false 면 이전 상태 그대로입니다.
        bool create(const SpritePipeline& pipeline, const Font& font, uint32_t page);
        bool isCreated() const noexcept { return static_cast<bool>(paramBuffer); }
        FontStrikeMode getMode() const noexcept { return mode; }

        /// 색(글자 색에 곱함). 기본 (1, 1, 1, 1). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return params.color; }
        /// 정수 픽셀 스냅(머리말 "비트맵"). 기본은 비트맵 켬·SDF 끔. 조리법을 바꿉니다(그 종류의 파이프라인 캐시를 버림).
        /// 만들기 전에는 false(아무것도 안 함).
        bool setSnap(bool on);
        bool getSnap() const noexcept { return snap; }
        /// 알파 마스크(scene/yr_mask2d.h)를 켜거나 끕니다(SpriteMaterial::setMask 와 같음, glyph*_mask 셰이더 변형). 마스크 판은 페이지와 마스크가
        /// SamplerCreationOptions{} 의 샘플러(LINEAR — 페이지 기본과 같음) 하나를 나눕니다(m->sampler 는 보지 않음). 만들기 전이면 기억했다가 create 때 반영합니다.
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }

    private:
        bool makeSet(const UniformBuffer& ub, const Texture& page, const ShaderModule& frag, const ShaderModule& maskFrag, ShaderResourceSet* out) const;
        bool applyPass(bool snapOn);
        struct alignas(16) Params {
            vec4 color{ 1, 1, 1, 1 };
            vec4 values{ 0, 0, 0, 0 };   // x: SDF 경계 값
            vec4 mask[detail::MASK_VECTORS] = {};
        };
        Params params;
        ScenePass kind;
        ShaderModule vertexShader;       // 스냅 없음
        ShaderModule snapVertexShader;
        ShaderModule fragmentShader;     // 모드의 것(세트 2 레이아웃의 출처)
        ShaderModule maskVertexShader;
        ShaderModule maskSnapVertexShader;
        ShaderModule maskFragmentShader;
        Texture pageTexture;             // 세트가 가리키는 것(샘플러는 페이지의 기본)
        Sampler defaultSampler;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        UniformBuffer paramBuffer;
        FontStrikeMode mode = FontStrikeMode::BITMAP;
        bool snap = true;
        bool maskOn = false;
    };

    /// 글자 줄 항목의 기하: 배치 결과에서 (글꼴, 페이지) 하나의 사각형을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다.
    /// 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class GlyphRun {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 glyph_main.glsl 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 40;

        GlyphRun() = default;
        ~GlyphRun() = default;
        GlyphRun(GlyphRun&&) noexcept = default;
        GlyphRun& operator=(GlyphRun&&) noexcept = default;
        GlyphRun(const GlyphRun&) = delete;
        GlyphRun& operator=(const GlyphRun&) = delete;

        /// 처음 용량(글자 수). 지금보다 크면 메시를 새로 만들어 둡니다(내용은 비움). 실패하면 false(그대로 둠).
        bool reserve(uint32_t count);
        /// layout.quads() 중 font·page 가 같은 것만 골라 내용을 통째로 바꿉니다(사각형은 배치 상자 기준 좌표 그대로 = 항목의 지역 좌표).
        /// colors 가 있으면 quads() 와 같은 길이의 글자마다 RGBA8(R 이 가장 낮은 바이트)이고 없으면 모두 color 입니다.
        /// 갱신 규칙은 SpriteBatch::update 와 같습니다(용량 안이면 Mesh::update, 넘치면 두 배로 새로, 지역 경계 다시 셈, 고른 것이 없으면 비움).
        /// 실패하면 false 이고 이전 내용 그대로입니다.
        bool update(const TextLayout& layout, uint16_t font, uint16_t page, const uint32_t* colors = nullptr, uint32_t color = 0xFFFFFFFFu);
        /// SpriteBatch::apply 와 같습니다(update 할 때마다 다시 부름, 비었으면 경계는 그대로).
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        /// 고른 사각형 전부를 감싼 지역 AABB(비었으면 빈 AABB).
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

#endif // YR_GLYPH_RUN_H_
