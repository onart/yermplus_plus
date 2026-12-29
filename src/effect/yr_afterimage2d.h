#ifndef YR_AFTERIMAGE2D_H_
#define YR_AFTERIMAGE2D_H_

// 2D 잔상(spec-68 FX1e): 대상의 그때 모습을 찍어 남깁니다. 이미터의 파티클 하나가 잔상 하나입니다.
//
//   뿌리기   간격(rate·perDistance)·수명·최대 개수·색과 크기 변화·녹음은 이미터의 것을 그대로 씁니다(WORLD 이미터만). 파티클의 크기는
//            찍은 모습에 곱하는 배율(1 = 그대로), 회전은 찍은 각에 더하는 값입니다(재생기의 자세는 모습에 이미 들어 있으므로 뺍니다).
//   찍기     매 프레임: player.setPosition(대상의 자리) → player.update(dt) → setLook(지금 모습) → update(player, 이미터).
//            지난 update 뒤에 태어난 파티클이 그 모습을 가져갑니다. 모습을 정하지 않은 동안 태어난 것은 끝까지 그리지 않습니다.
//   수명     텍스처의 핸들을 쥐므로 대상·시트가 먼저 없어져도 남은 잔상은 끝까지 보입니다. 대상이 사라지면 player.stop().
//   순서     늦게 찍은 것이 위. 텍스처가 바뀌는 곳마다 그리기를 나눕니다(시트 둘을 번갈아 쓰면 그리기도 그만큼). 나눈 항목끼리는 경계를 같게
//            두고 정렬 보정을 조금씩 달리해 찍은 순서를 지킵니다. 대상보다 뒤에 두려면 sortPriority 를 대상보다 작게.
//   색       모습의 색 × 파티클 색. surface.silhouette 이면 텍스처의 색 대신 파티클 색 하나로 칠합니다(모습의 색에서는 알파만).
//
// tick 스레드 전용. 빌드 옵션 YERM_EFFECT 를 끄면 없습니다.

#include "../core/yr_array.h"
#include "../core/yr_unique_ptr.h"
#include "../scene/yr_scene.h"
#include "../scene/yr_sprite.h"
#include "yr_effect.h"
#include "yr_effect_draw2d.h"

#include <cmath>

namespace yr {
    class SpriteAnimRenderer;

    /// 대상의 한순간 모습.
    struct AfterimageLook2D {
        /// 빈 핸들이면 흰 네모.
        Texture texture;
        /// 빈 핸들이면 텍스처의 기본 샘플러.
        Sampler sampler;
        /// 크기(음수면 뒤집힘)·기준점·각(월드)·uv·색. position 은 보지 않습니다(자리는 파티클의 것).
        Sprite sprite;

        /// 렌더러의 지금 컷·색과 항목의 월드 회전·크기 배율(뒤집힘 포함)로 채웁니다. 샘플러는 그대로 둡니다. 보이는 컷이 없거나 배율이
        /// 0 이면 false(그대로). SpriteAnimGroup 에 든 렌더러는 항목에 Transform 이 없으므로 회전·배율을 따로 넣으십시오.
        bool capture(const SpriteAnimRenderer& renderer);
    };

    /// 파티클이 태어날 때의 모습 번호를 기억하는 표. 그래픽스와 무관합니다.
    class AfterimageTrack {
    public:
        static constexpr uint32_t NONE = ~0u;
        struct Entry {
            uint32_t ordinal = 0, birth = 0;
            /// 태어날 때의 current(없었으면 NONE).
            uint32_t look = NONE;
            /// 그때 재생기의 각.
            float pose = 0.0f;
        };

        /// 살아 있는 파티클과 짝을 맞춥니다: 죽은 것은 빼고 새 것에는 current 를 줍니다. 끝나면 entries()[i] 가 파티클 i 의 것입니다.
        void update(const EffectPlayer& player, uint32_t emitter, uint32_t current) {
            if (player.time() < time) { list.clear(); }   // 처음부터 다시 재생함
            time = player.time();
            const EffectParticles& p = player.particles(emitter);
            const float pose = std::atan2(player.axisX().y, player.axisX().x);
            // 둘 다 태어난 순서라 한 번 훑어 짝을 찾습니다.
            next.clear();
            size_t j = 0;
            for (uint32_t i = 0; i < p.count(); ++i) {
                const uint32_t ordinal = p.ordinal()[i], birth = p.birth()[i];
                while (j < list.size() && int32_t(list[j].ordinal - ordinal) < 0) { ++j; }
                const bool known = j < list.size() && list[j].ordinal == ordinal && list[j].birth == birth;
                next.pushBack(known ? list[j] : Entry{ ordinal, birth, current, pose });
            }
            list.swap(next);
        }
        void clear() { list.clear(); time = 0; }
        const Array<Entry>& entries() const noexcept { return list; }

    private:
        Array<Entry> list, next;
        uint64_t time = 0;
    };

    /// 잔상 그리기의 고정된 칸.
    struct AfterimageDraw2D {
        /// flow 는 쓰지 못합니다.
        EffectSurface2D surface;
        /// 머티리얼 색.
        vec4 color{ 1, 1, 1, 1 };
        int16_t sortPriority = 0;
        float sortBias = 0.0f;
        /// 넓이가 0 이면 없음.
        ScissorRect2D scissor;
    };

    /// 이미터 하나의 잔상(머리말). 항목은 스스로 씬에 넣습니다. 복사·이동하지 않습니다.
    class Afterimage2D {
    public:
        Afterimage2D() = default;
        ~Afterimage2D() = default;
        Afterimage2D(const Afterimage2D&) = delete;
        Afterimage2D& operator=(const Afterimage2D&) = delete;

        /// 한 번만. pipeline(만든 것)과 scene 은 이것보다 오래 살아야 합니다. 인자가 맞지 않으면 알린 뒤 false.
        bool create(const SpritePipeline& pipeline, Scene2D<>& scene, const AfterimageDraw2D& draw = AfterimageDraw2D());

        /// 지금부터 태어나는 잔상의 모습. 처음 보는 텍스처·샘플러면 머티리얼을 만들고 이것이 사라질 때까지 들고 있습니다.
        /// 유한하지 않은 값은 알린 뒤 false, 머티리얼을 만들지 못해도 false(이전 모습 그대로).
        bool setLook(const AfterimageLook2D& look);
        /// 지금부터 태어나는 것은 그리지 않습니다.
        void clearLook() noexcept { current = AfterimageTrack::NONE; }

        /// 재생기의 이미터 하나로 내용을 바꿉니다. 없는 이미터·LOCAL 이미터·유한하지 않은 값은 알린 뒤 false, 메시 생성·갱신 실패도 false
        /// (DEVICE_LOST 는 조용히). false 면 이전 그림 그대로입니다.
        bool update(const EffectPlayer& player, uint32_t emitter);

        uint32_t count() const noexcept { return instanceCount; }
        /// 지난 update 의 그리기 수.
        uint32_t drawCount() const noexcept { return draws; }
        /// 잔상 전부를 감싼 AABB(없으면 빈 AABB).
        const AABB2D& bounds() const noexcept { return localBounds; }

    private:
        struct Shade {
            Texture texture;
            Sampler sampler;
            EffectMaterial2D material;
        };
        struct Look {
            Sprite sprite;
            uint32_t shade = 0;
        };
        struct Run {
            uint32_t shade = 0, first = 0, count = 0;
        };
        const SpritePipeline* pipeline = nullptr;
        Scene2D<>* scene = nullptr;
        AfterimageDraw2D draw;
        Array<UniquePtr<Shade>> shades;
        /// 쓰는 잔상이 없어진 칸은 다시 씁니다.
        Array<Look> looks;
        Array<uint8_t> used;
        AfterimageTrack track;
        uint32_t current = AfterimageTrack::NONE;
        Mesh instances;
        Array<uint8_t> staging;
        Array<Run> runs;
        AABB2D localBounds;
        uint32_t instanceCapacity = 0, instanceCount = 0, draws = 0;
        /// 머티리얼보다 먼저 사라지게 마지막에.
        Array<UniquePtr<RenderItem2D<>>> items;
    };
}

#endif // YR_AFTERIMAGE2D_H_
