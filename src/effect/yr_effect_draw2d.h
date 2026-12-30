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
//   흐름     (spec-68 FX1d) 머티리얼을 만들 때 EffectSurface2D 로 정합니다. 방향 텍스처는 rg 에 적고, 바이트 128 이 0, 1·255 가 −1·+1
//            입니다(x 오른쪽, y 아래, sRGB 가 아닌 포맷). 1 은 컷 크기 × 세기만큼. 민 자리는 컷 안으로 자릅니다.
//            FLIPBOOK  컷 진행의 소수 부분으로 지금 컷과 다음 컷을 섞고, 움직임 텍스처(색 텍스처와 같은 배치, 이 컷의 텍셀이 다음 컷까지
//                      가는 방향 — 그림 공간이라 뒤집힌 컷은 같이 뒤집힘)만큼 둘을 밀어 맞춥니다. 텍스처가 없으면 섞기만.
//            MAP       그림을 흐름 방향(사각형 공간)으로 계속 밉니다. 되풀이 시간은 EffectDraw2D::flowPeriodNs 로, 파티클의 나이에서
//                      셉니다(처음에는 밀리지 않은 그림). 텍스처가 없으면 내장 잡음, 파티클마다 다른 자리.
//   무늬     (spec-68 FX2b) EffectSurface2D::scroll. 텍스처(컷)는 모양 마스크가 되고, 그 안을 되풀이 무늬가 흐릅니다. 무늬가 둘이면 서로 곱합니다
//            (속도를 달리하면 되풀이가 눈에 안 띔). 무늬의 되풀이 크기와 속도는 px 라 파티클의 크기가 달라도 결의 굵기가 같습니다.
//            사각형은 가운데에서 재고 파티클과 함께 돌며 파티클의 나이로 흐릅니다. 띠는 (간 거리, 가운데 줄에서 잰 거리)로 재고 재생
//            시각으로 흐릅니다(+x 가 머리 쪽). 색 띠(colors)를 주면 무늬 × 마스크의 밝기로 색을 고릅니다. distort 는 제자리에 있는 내장
//            잡음으로 무늬를 일그러뜨립니다. 흐름(flow)과 함께 쓰지 못합니다. 그리는 법에도 같은 속도를 줍니다(scrollRate).
//   녹음     파티클의 녹는 정도(EffectColumn::DISSOLVE)가 0 이면 그대로, 1 이면 다 사라짐. 잡음(r)이 작은 곳부터 사라지고 그 앞을
//            테두리 색이 지나갑니다. 텍스처가 없으면 내장 잡음(값이 고르게 퍼져 있어 정도만큼의 넓이가 사라짐), 파티클마다 다른 자리.
//
// tick 스레드 전용. 빌드 옵션 YERM_EFFECT(코드 정의 YR_EFFECT, 기본 ON)를 끄면 이 모듈이 통째로 빠집니다.

#include "../core/yr_device_lost.h"
#include "../core/yr_shared_ptr.h"
#include "../scene/yr_material.h"
#include "../scene/yr_scene.h"

#include <cmath>

namespace yr {
    class EffectPlayer;
    class SpritePipeline;
    class SpriteSheet;
    namespace detail {
        /// 이펙트 머티리얼이 나눠 쥐는 것. 잡음은 엔진이 되살리지 않는 크기라, 디바이스를 되살리면(spec-62) 스스로 다시 채웁니다 — 그것을 든
        /// 세트가 함께 살아납니다. 애셋 관리자와 같은 차례라 앱의 알림보다 먼저입니다.
        struct EffectShaders2D final : DeviceListener {
            EffectShaders2D();
            void onDeviceRestored() override;
            /// 잡음을 만들거나, 잃은 것이면 제자리에 다시 채움.
            bool fillNoise();
            ShaderModule vertex;
            /// 띠의 것(처음 쓰는 머티리얼이 만듦).
            ShaderModule stripVertex;
            /// EffectFlow 번호(무늬는 3) × 2 + 녹음. 처음 쓰는 머티리얼이 만듭니다.
            ShaderModule fragments[8];
            Texture white;
            /// 내장 잡음(64×64, 이음매 없음, 채널마다 다른 무늬).
            Texture noise;
        };
    }

    /// uv 를 미는 법(머리말 "흐름").
    enum class EffectFlow : uint32_t {
        NONE,
        FLIPBOOK,
        MAP,
    };

    /// 마스크 안을 흐르는 무늬(머리말 "무늬").
    struct EffectScroll2D {
        static constexpr uint32_t MAX_PATTERNS = 2, MAX_COLORS = 8;
        struct Pattern {
            /// 되풀이할 텍스처(핸들을 복사). nullptr 이면 내장 잡음.
            const Texture* texture = nullptr;
            /// 되풀이 크기(px, 0 보다 큼)와 속도(px/s).
            vec2 tile{ 64, 64 };
            vec2 speed{ 0, 0 };
        };
        Pattern patterns[MAX_PATTERNS];
        /// 0 이면 쓰지 않음.
        uint32_t patternCount = 0;
        /// 일그러뜨리는 정도(되풀이 크기의 비율).
        float distort = 0.0f;
        /// 밝기 → 색(곱하지 않은 알파). stops 는 0~1 에서 커지는 순. 0 개면 무늬의 색 그대로, 쓰면 둘 이상.
        vec4 colors[MAX_COLORS];
        float stops[MAX_COLORS] = {};
        uint32_t colorCount = 0;

        /// 초마다 흐르는 되풀이 수(무늬마다 xy). EffectDraw2D::scrollRate·EffectStripDraw2D::scrollRate 에 줄 값.
        vec4 rate() const {
            const vec4 r(patterns[0].speed.x / patterns[0].tile.x, patterns[0].speed.y / patterns[0].tile.y,
                         patterns[1].speed.x / patterns[1].tile.x, patterns[1].speed.y / patterns[1].tile.y);
            return patternCount > 1 ? r : vec4(r.x, r.y, 0, 0);
        }
        /// ns 동안 흐른 만큼 [0, 1).
        static vec4 offset(const vec4& rate, uint64_t ns) {
            const double t = double(ns) * 1e-9;
            const double r[4] = { rate.x * t, rate.y * t, rate.z * t, rate.w * t };
            return vec4(float(r[0] - std::floor(r[0])), float(r[1] - std::floor(r[1])), float(r[2] - std::floor(r[2])), float(r[3] - std::floor(r[3])));
        }
    };

    /// 이펙트 머티리얼의 겉(셰이더 판과 그 칸). 텍스처는 핸들을 복사합니다.
    struct EffectSurface2D {
        EffectFlow flow = EffectFlow::NONE;
        /// FLIPBOOK 의 움직임, MAP 의 흐름. nullptr 이면 머리말대로.
        const Texture* flowTexture = nullptr;
        /// 컷 크기에 대한 비율.
        float flowStrength = 0.0f;
        /// MAP: 사각형 안에서 흐름 텍스처가 되풀이되는 수.
        float flowScale = 1.0f;
        bool dissolve = false;
        const Texture* dissolveTexture = nullptr;
        /// 사각형 안에서 잡음이 되풀이되는 수.
        float dissolveScale = 1.0f;
        /// 사라지는 경계의 부드러운 폭과 테두리의 폭(잡음 값으로 잼, 0 이상).
        float dissolveSoftness = 0.1f;
        float dissolveEdge = 0.0f;
        /// 테두리 색(파티클 색을 곱하지 않음, 알파는 섞는 정도).
        vec4 dissolveEdgeColor{ 1, 1, 1, 1 };
        /// 텍스처의 색을 버리고 알파만 씀(파티클 색 하나로 칠한 실루엣).
        bool silhouette = false;
        /// 띠를 그리는 머티리얼(EffectStripBatch2D, yr_effect_strip2d.h). flow 와 함께 쓰지 못합니다.
        bool strip = false;
        /// 띠의 구간 하나의 바이트 수(셰이더 effect2d_strip.vert 의 입력과 같은 꼴).
        static constexpr uint32_t STRIP_STRIDE = 96;
        EffectScroll2D scroll;
    };

    /// 이펙트 머티리얼: 텍스처 × 색(세트 2 의 UBO) × 파티클 색.
    class EffectMaterial2D : public Material {
    public:
        EffectMaterial2D() = default;
        ~EffectMaterial2D() = default;

        /// pipeline(만든 것이어야 함)의 종류로 조리법·색 버퍼·세트를 만듭니다. 이미 만들었으면 아무것도 하지 않고 true.
        /// 실패하면 만들지 않은 상태 그대로 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림). surface 는 만든 뒤 바꾸지 못합니다.
        bool create(const SpritePipeline& pipeline, const EffectSurface2D& surface = EffectSurface2D());
        bool isCreated() const noexcept { return static_cast<bool>(buffer); }

        /// 색(곱하지 않은 알파). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return block.color; }
        /// 텍스처와 샘플러(핸들 복사). texture 가 nullptr 이면 흰 텍스처, sampler 가 nullptr 이면 텍스처의 기본 샘플러
        /// (흐름·무늬·녹음을 쓰는 머티리얼은 선형·CLAMP_TO_EDGE).
        /// premultiplied 는 텍스처의 색이 미리 곱한 알파인지. 만들기 전이면 기억만 합니다. 실패하면 이전 세트 그대로 false(기억은 바뀜).
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr, bool premultiplied = false);

    private:
        bool makeSet(ShaderResourceSet* out) const;
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 params{ 0, 0, 0, 0 };
            vec4 dissolve{ 1, 0.1f, 0, 0 };
            vec4 edgeColor{ 1, 1, 1, 0 };
            // 여기부터는 무늬를 쓰는 판만(버퍼도 그때만 이만큼).
            vec4 scrollTile{ 0, 0, 0, 0 };
            vec4 scrollMix{ 0, 0, 0, 0 };
            vec4 gradient[EffectScroll2D::MAX_COLORS];
            vec4 stops[EffectScroll2D::MAX_COLORS / 4];
        };
        static constexpr uint32_t PLAIN_BLOCK = 64;
        /// 셰이더 모듈과 흰 텍스처(살아 있는 이펙트 머티리얼이 나눠 쥠).
        SharedPtr<detail::EffectShaders2D, true> shared;
        Texture texture;
        Sampler sampler;
        /// 겉의 것(만든 뒤).
        Texture flowTexture, dissolveTexture, patternTextures[EffectScroll2D::MAX_PATTERNS];
        Sampler linear, repeat;
        EffectFlow flow = EffectFlow::NONE;
        bool dissolves = false, silhouette = false;
        /// 무늬의 수(0 이면 안 씀).
        uint32_t patterns = 0;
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
        /// EffectFlow::MAP 이 한 번 되풀이하는 시간. 그 머티리얼로 그릴 때만 넣고(다음 컷의 자리에 위상을 실음), 0 이면 흐르지 않습니다.
        uint64_t flowPeriodNs = 0;
        /// 무늬를 쓰는 머티리얼로 그릴 때만 켭니다(다음 컷의 자리에 흐른 만큼을 실음). 속도는 EffectScroll2D::rate().
        bool scroll = false;
        vec4 scrollRate{ 0, 0, 0, 0 };
    };

    /// 이미터 하나의 파티클을 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨).
    class EffectBatch2D {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 effect2d.vert 의 입력과 같은 꼴).
        static constexpr uint32_t INSTANCE_STRIDE = 64;
        /// 나이(µs) → 흐름의 위상 [0, 1). 정수로 나눈 나머지라 오래된 파티클도 정밀합니다.
        static float flowPhase(uint32_t ageUs, uint64_t periodNs) {
            const uint64_t period = periodNs < 1000 ? 1 : periodNs / 1000;
            return float(double(ageUs % period) / double(period));
        }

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
