#ifndef YR_STAGE_EFFECT2D_H_
#define YR_STAGE_EFFECT2D_H_

// 장 부품 Effect2D(spec-68 FX1c): 노드 하나가 이펙트 애셋(yr_effect_asset.h) 하나를 재생하고 이미터마다 항목 하나로 그립니다.
//
//   { "key": "fire", "parts": [ { "type": "Transform2D", "position": [100, 60] }, { "type": "Effect2D", "effect": "fx/flame.yreffect" } ] }
//
//   칸       effect(애셋) color sortPriority sortBias scissor(뜻은 StageDraw2D — sortPriority 는 이미터의 priority 에 더함)
//            autoplay(기본 true) seed(기본 0 = 놓인 순서대로 다른 시드)
//   자세     매 프레임 노드의 Transform2D(없으면 원점)의 전역 자리와 회전을 재생기에 줍니다. 크기 배율·전단은 듣지 않습니다.
//   코드로   node.getComponent<StageEffect2D>()->player() 로 play·stop·신호 읽기(signals() 는 지난 갱신의 것이니 프레임마다 한 번).
//   화면 밖  애셋의 offscreen 이 pause 이고 맥락의 setVisibleArea 를 주었으면, 파티클과 노드의 자리가 모두 그 밖인 동안 멈춥니다.
//            멈춘 시간은 세지 않으므로 다시 보이면 멈춘 데서 이어 갑니다. 신호도 그동안 나지 않습니다.
//   잔상     draw 가 afterimage 인 이미터는 setLook 으로 준 모습을 찍습니다. 모습이 바뀔 때마다(보통 매 프레임, 이 부품의 갱신보다 먼저) 부르고,
//            대상이 사라지면 player().stop(). 준 적이 없으면 아무것도 그리지 않습니다.
//   다시 읽기  애셋의 내용이 바뀌면(AssetManager::reload) 다음 갱신이 그리기를 다시 만들고 재생 중이던 것은 처음부터 재생합니다.
//
//   StageScene2DContext context(&scene, &pipe);
//   StageEffect2DContext effects(context);
//   context.registerParts(registry); effects.registerParts(registry);
//   assets.addLoader<EffectAsset>(); assets.addLoader<SpriteSheet>(); assets.addLoader<Texture>();
//
// tick 스레드 전용. 빌드 옵션 YERM_EFFECT 를 끄면 없습니다(장의 Effect2D 는 UNKNOWN_PART, 애셋은 NOT_BUILT 로 거절됨).

#include "../core/yr_shared_ptr.h"
#include "../core/yr_ticket_vector.h"
#include "../core/yr_unique_ptr.h"
#include "../scene/yr_stage_scene2d.h"
#include "yr_afterimage2d.h"
#include "yr_effect.h"
#include "yr_effect_asset.h"
#include "yr_effect_strip2d.h"

namespace yr {

    class StageEffect2DContext;

    namespace detail {
        /// 노드 하나의 재생기와 그리기(주소가 움직이지 않게 풀에 둠).
        struct StageEffect2DSlot {
            /// 항목이 머티리얼·묶음보다 먼저 사라지게 마지막에.
            struct Emitter {
                EffectMaterial2D material;
                EffectBatch2D batch;
                /// 띠 이미터면 batch 대신.
                UniquePtr<EffectStripBatch2D> strip;
                RenderItem2D<> item;
                /// 잔상 이미터면 이것이 그림(위의 것은 쓰지 않음).
                UniquePtr<Afterimage2D> afterimage;
            };
            EffectPlayer player;
            Array<UniquePtr<Emitter>> emitters;
            /// 그리기를 만들 때 본 정의(Effect::stamp).
            uint64_t stamp = 0;
            /// 지난 setLook 의 것(그리기를 다시 만들 때 다시 줌).
            AfterimageLook2D look;
            bool hasLook = false;
        };
        struct StageEffect2DPools {
            TicketVector<StageEffect2DSlot> slots;
            AABB2D visible;
            /// 맥락이 살아 있는 동안만.
            StageEffect2DContext* context = nullptr;
        };
    }

    /// Effect2D 부품(매 프레임 재생).
    struct StageEffect2D {
        AssetRef<EffectAsset> effect;
        /// 공통 칸 가운데 color·sortPriority·sortBias·scissor 만 씁니다.
        StageDraw2D draw;
        bool autoplay = true;
        int32_t seed = 0;
        /// 놓을 때 정한 시드(seed 가 0 이면 놓인 순서에서).
        uint64_t playSeed = 0;
        detail::StageEffect2DSlot* slot = nullptr;
        bool live = false;
        SharedPtr<detail::StageEffect2DPools> pools;
        UniqueTicket ticket;

        EffectPlayer& player() const { return slot->player; }
        /// 처음부터 재생합니다(playSeed 로).
        bool play() const { return slot->player.play(playSeed); }
        /// 잔상 이미터가 지금부터 찍을 모습(머리말). 하나라도 받지 못하면 false.
        bool setLook(const AfterimageLook2D& look) const;
        void update(size_t dtNs, const Entity& e);

    private:
        friend class StageEffect2DContext;
        /// 애셋의 지금 내용으로 이미터마다의 머티리얼·항목을 만들어 씬에 넣습니다. 실패하면 그리는 것 없이 false.
        bool build();
        /// 파티클을 항목에 싣습니다.
        bool refresh();
        /// 노드의 자세를 재생기에.
        void pose(const Entity& e);
    };

    /// Effect2D 부품을 등록하는 맥락. scene2d 의 씬·파이프라인을 씁니다. 복사·이동하지 않습니다.
    class StageEffect2DContext {
    public:
        /// scene2d 는 이 맥락보다 오래 살아야 합니다.
        explicit StageEffect2DContext(StageScene2DContext& scene2d);
        ~StageEffect2DContext();
        StageEffect2DContext(const StageEffect2DContext&) = delete;
        StageEffect2DContext& operator=(const StageEffect2DContext&) = delete;

        /// Effect2D 를 registry 에 넣습니다. 이름이 이미 있으면 알리고 false.
        bool registerParts(StageRegistry& registry);
        /// 보이는 영역(월드, View2D::cullingRect 등)을 줍니다. 빈 AABB(기본)면 화면 밖에서 멈추지 않습니다.
        void setVisibleArea(const AABB2D& area) { pools->visible = area; }

        StageScene2DContext& scene2D() const noexcept { return scene2d; }

    private:
        StageScene2DContext& scene2d;
        uint64_t placed = 0;
        SharedPtr<detail::StageEffect2DPools> pools;
    };
}

#endif // YR_STAGE_EFFECT2D_H_
