#ifndef YR_EFFECT_DRAW2D_H_
#define YR_EFFECT_DRAW2D_H_

// 이펙트의 2D 그리기(spec-68 FX1b): 재생기의 파티클을 2D 씬의 항목으로 그립니다.
//
//   쓰는 법  머티리얼을 만들고(SpritePipeline — 그 pass() 종류로 그려 스프라이트와 함께 정렬됨), 매 프레임 재생기를 update 한 뒤
//            이미터마다 EffectBatch2D::update → apply(항목). 항목은 DYNAMIC 이어야 합니다(경계가 프레임마다 바뀜).
//   좌표     파티클의 자리가 그대로 항목의 지역 좌표입니다. LOCAL 이미터는 묶음이 재생기의 자세를 곱해 두므로, 어느 공간이든 항목
//            Transform 은 단위로 두면 재생기의 좌표가 월드입니다.
//   블렌드   미리 곱한 알파 하나(AlphaBlend::pma)로 보통과 더하기를 섞습니다. 파티클의 더하기 정도(EffectColumn::ADDITIVE)가 0 이면
//            보통 알파 블렌드, 1 이면 바탕을 가리지 않고 색 × 알파를 더함, 사이는 사이입니다. 한 묶음 안에서 파티클마다 달라도 됩니다.
//   색       인스턴스에 8비트로 싣습니다(0~1 로 자름).
//   컷       EffectDraw2D 의 시트에서 firstSprite 부터 spriteCount 개. 파티클의 컷 진행(EffectColumn::FRAME)의 정수 부분이 그 안의
//            번호이고, 범위를 넘으면 끝 컷입니다. 크기는 파티클의 크기 그대로입니다(컷의 픽셀 크기를 보지 않음).
//   늘이기   stretch(초) > 0 이면 속도 방향으로 눕혀(그림의 +x 가 속도 쪽, 파티클의 회전은 안 봄) 너비에 속력 × stretch 를 더합니다.
//            속도가 0 이면 파티클의 회전대로 그립니다.
//
// tick 스레드 전용. 빌드 옵션 YERM_EFFECT(코드 정의 YR_EFFECT, 기본 ON)를 끄면 이 모듈이 통째로 빠집니다.

#include "../core/yr_shared_ptr.h"
#include "../scene/yr_material.h"
#include "../scene/yr_scene.h"

namespace yr {
    class EffectPlayer;
    class SpritePipeline;
    class SpriteSheet;
    namespace detail {
        /// 이펙트 머티리얼이 나눠 쥐는 것.
        struct EffectShaders2D {
            ShaderModule vertex, fragment;
            Texture white;
        };
    }

    /// 이펙트 머티리얼: 텍스처 × 색(세트 2 의 UBO) × 파티클 색.
    class EffectMaterial2D : public Material {
    public:
        EffectMaterial2D() = default;
        ~EffectMaterial2D() = default;

        /// pipeline(만든 것이어야 함)의 종류로 조리법·색 버퍼·세트를 만듭니다. 이미 만들었으면 아무것도 하지 않고 true.
        /// 실패하면 만들지 않은 상태 그대로 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        bool create(const SpritePipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(buffer); }

        /// 색(곱하지 않은 알파). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 텍스처와 샘플러(핸들 복사). texture 가 nullptr 이면 흰 텍스처, sampler 가 nullptr 이면 텍스처의 기본 샘플러.
        /// premultiplied 는 텍스처의 색이 미리 곱한 알파인지. 만들기 전이면 기억만 합니다. 실패하면 이전 세트 그대로 false(기억은 바뀜).
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr, bool premultiplied = false);

    private:
        bool makeSet(ShaderResourceSet* out) const;
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 params{ 0, 0, 0, 0 };
        };
        /// 셰이더 모듈과 흰 텍스처(살아 있는 이펙트 머티리얼이 나눠 쥠).
        SharedPtr<detail::EffectShaders2D, true> shared;
        Texture texture;
        Sampler sampler;
        UniformBuffer buffer;
        Block block;
    };

    /// 한 묶음 안에서 그리는 순서(뒤에 그린 것이 위).
    enum class EffectSort : uint32_t {
        /// 정하지 않음(더하기만 쓰는 것처럼 순서가 상관없을 때).
        NONE,
        /// 태어난 순(새 파티클이 위).
        BIRTH,
        /// 뒤 → 앞: z 가 작은 것부터(항목의 sortPriority 와 같은 방향), 같으면 태어난 순.
        BACK_TO_FRONT,
    };

    /// 그리는 법(머리말).
    struct EffectDraw2D {
        /// 컷의 시트. nullptr 이면 텍스처 전체가 컷 하나.
        const SpriteSheet* sheet = nullptr;
        uint32_t firstSprite = 0;
        uint32_t spriteCount = 1;
        /// 그림의 기준점(크기에 대한 비율). 파티클의 자리이고 회전의 중심.
        vec2 pivot{ 0.5f, 0.5f };
        EffectSort sort = EffectSort::NONE;
        /// 속도 방향 늘이기(초).
        float stretch = 0.0f;
    };

    /// 이미터 하나의 파티클을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨).
    class EffectBatch2D {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 effect2d.vert 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 48;

        EffectBatch2D() = default;
        ~EffectBatch2D() = default;
        EffectBatch2D(EffectBatch2D&&) noexcept = default;
        EffectBatch2D& operator=(EffectBatch2D&&) noexcept = default;
        EffectBatch2D(const EffectBatch2D&) = delete;
        EffectBatch2D& operator=(const EffectBatch2D&) = delete;

        /// 재생기의 이미터 하나로 내용을 통째로 바꿉니다. 메시는 처음에 이미터의 최대 개수만큼 만들고 그 안에서는 갱신만 합니다.
        /// 없는 이미터·시트 밖의 컷·묶이지 않은 시트·유한하지 않은 값은 알린 뒤 false, 메시 생성·갱신 실패도 false(DEVICE_LOST 는 조용히).
        /// false 면 이전 내용 그대로입니다.
        bool update(const EffectPlayer& player, uint32_t emitter, const EffectDraw2D& draw = EffectDraw2D());
        /// 항목에 기하와 지역 AABB 를 줍니다. update 할 때마다 다시 부르십시오. 파티클이 아직 없어도 update 뒤면
        /// 경계가 있어(bounds) 항목을 씬에 넣을 수 있습니다.
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        /// 파티클 전부를 감싼 AABB. 파티클이 없으면 재생기 자리의 점, update 전이면 빈 AABB.
        const AABB2D& bounds() const noexcept { return localBounds; }

    private:
        struct Key {
            float z;
            uint32_t index;
        };
        Mesh instances;
        Array<uint8_t> staging;
        Array<Key> order;
        AABB2D localBounds;
        uint32_t instanceCount = 0;
        uint32_t instanceCapacity = 0;
    };
}

#endif // YR_EFFECT_DRAW2D_H_
