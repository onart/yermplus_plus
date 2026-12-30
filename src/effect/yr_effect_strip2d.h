#ifndef YR_EFFECT_STRIP2D_H_
#define YR_EFFECT_STRIP2D_H_

// 이펙트의 띠(spec-68 FX2a): 띠 이미터(EffectEmission::strip)의 파티클을 태어난 순서로 이어 2D 씬의 항목 하나로 그립니다.
//
//   쓰는 법  EffectSurface2D::strip 을 켠 EffectMaterial2D 를 항목에 물리고, 매 프레임 재생기를 update 한 뒤 update → apply.
//   리본     파티클을 잇습니다. 폭은 파티클 크기의 세로(SIZE_Y), 색·더하기·녹는 정도는 점마다의 것을 사이에서 섞습니다. 회전은 안 봅니다.
//   트레일   trail 이면 띠의 머리를 이미터의 지금 자리(와 자세)까지 잇습니다. 머리의 폭·색은 마지막 파티클의 것이고, 뿌리기를 그치면
//            (stop·반복 없는 이미터의 끝) 떨어집니다. 보통 WORLD 공간에 거리당 뿌리기(perDistance), 속도 0 으로 씁니다.
//   꼬리     하위 이미터(DISTANCE)의 띠는 부모 파티클마다 따로 잇습니다. trail 이면 머리를 부모의 지금 자리까지 잇고, 부모가 죽으면 떨어집니다.
//   칼자국   EffectEmission::edged 면 점마다 적힌 두 끝을 폭으로 씁니다. 크기의 세로는 배율(1 이면 그대로). 제자리에서 휘두르면 움직인 거리가
//            없으므로 초당(rate) 뿌리기로 씁니다.
//   빔       (spec-68 FX2c) beam 이면 파티클 하나가 띠 하나로, 파티클의 자리에서 끝까지 곧게 잇습니다. 띠 이미터가 아니어도 됩니다. 끝은
//            EffectPlayer::setTarget 의 자리, 준 적이 없으면 end(이미터 좌표 — 지금의 자세를 따름). 시작이 이미터를 따라가려면 LOCAL 공간을
//            씁니다(WORLD 면 태어난 자리에 남음). 계속 켜진 레이저는 수명 = 한 바퀴인 loop, 번개 여러 가닥은 파티클 여럿.
//            jitter(px)가 있으면 사이를 points 개의 점으로 나눠 옆으로 흔듭니다: 두 끝은 그대로, 가운데로 갈수록 크게 jitter 까지. 모양은
//            (시드, 순번, 몇 번째)에서 바로 나와 늘 같고, jitterNs 마다 새로 뽑습니다(파티클의 나이로 셈, 0 이면 그대로).
//            widthJitter(0~1)는 점마다 굵기를 (1 − widthJitter)배까지 가늘게 합니다(두 끝도, 같은 때에 새로 뽑음). jitter 없이도 됩니다.
//            그림의 왼쪽이 시작입니다. tile·무늬는 시작에서 곧게 잰 거리로 세므로 흔들려도 미끄러지지 않습니다. trail 은 보지 않습니다.
//   매끈함   smooth 가 2 이상이면 점 사이를 지나는 곡선(간격을 재는 에르미트 — 점이 고르지 않아도 출렁이지 않음)으로 그만큼 나눕니다.
//   그림     컷 하나. 왼쪽이 꼬리(먼저 태어난 쪽), 오른쪽이 머리이고 오른쪽으로 갈 때 위가 위입니다. 칼자국은 edgeB 가 위.
//            tile(px)이 0 이면 띠 하나에 한 번 늘이고, 있으면 그 길이마다 되풀이합니다. 되풀이는 태어난 자리의 길이(EffectColumn::PATH)로
//            세어 꼬리가 사라져도 미끄러지지 않습니다. 컷 경계에서 구간을 나누므로 시트의 컷도 됩니다. 되풀이가 MAX_TILES 를 넘는 띠는
//            한 번 늘여 그립니다.
//   녹음     컷 하나(되풀이 한 칸)에 잡음이 dissolveScale 번 되풀이됩니다. 정수여야 칸 사이가 이어집니다.
//   무늬     EffectSurface2D::scroll 의 무늬는 태어난 자리의 길이에 붙어, 띠가 자라거나 꼬리가 사라져도 미끄러지지 않습니다. tile 과 상관없습니다.
//   이음     이웃한 구간이 변 하나를 비트까지 나눠 가져 이음이 두 번 칠해지거나 벌어지지 않습니다. 이음의 길이는 폭의 MITER 배까지입니다.
//            폭보다 급하게 도는 안쪽과 스스로 가로지르는 띠는 겹쳐 칠해집니다.
//
// 띠끼리(EffectColumn::STRIP — play·warp 가 끊음)는 잇지 않고, 자리가 같은 이웃 점은 하나로 칩니다. 점이 둘 미만이면 그리지 않습니다.
// tick 스레드 전용. 빌드 옵션 YERM_EFFECT 를 끄면 없습니다.

#include "yr_effect.h"
#include "yr_effect_draw2d.h"

namespace yr {

    /// 띠를 그리는 법(머리말).
    struct EffectStripDraw2D {
        static constexpr uint32_t MAX_SMOOTH = 16;
        /// 컷의 시트. nullptr 이면 텍스처 전체.
        const SpriteSheet* sheet = nullptr;
        uint32_t sprite = 0;
        bool trail = false;
        /// 점 사이를 나누는 수(1 ~ MAX_SMOOTH).
        uint32_t smooth = 4;
        /// 되풀이 길이(px). 0 이면 띠 하나에 한 번.
        float tile = 0.0f;
        /// 무늬를 쓰는 머티리얼이면 그 속도(EffectScroll2D::rate).
        vec4 scrollRate{ 0, 0, 0, 0 };
        /// 빔(머리말).
        static constexpr uint32_t MAX_POINTS = 256;
        bool beam = false;
        vec3 end;
        /// 흔들 때의 점의 수(두 끝도 셈, 2 ~ MAX_POINTS).
        uint32_t points = 16;
        float jitter = 0.0f, widthJitter = 0.0f;
        uint64_t jitterNs = 50000000ull;
    };

    /// 이미터 하나의 띠를 인스턴스 메시 하나로 들고 그리기 한 번에 그립니다. 복사하지 않습니다(옮기기는 됨).
    class EffectStripBatch2D {
    public:
        static constexpr uint32_t INSTANCE_STRIDE = EffectSurface2D::STRIP_STRIDE;
        /// 띠 하나의 되풀이 상한.
        static constexpr uint32_t MAX_TILES = 1024;
        /// 이음 길이의 상한(폭의 배).
        static constexpr float MITER = 2.0f;

        EffectStripBatch2D() = default;
        ~EffectStripBatch2D() = default;
        EffectStripBatch2D(EffectStripBatch2D&&) noexcept = default;
        EffectStripBatch2D& operator=(EffectStripBatch2D&&) noexcept = default;
        EffectStripBatch2D(const EffectStripBatch2D&) = delete;
        EffectStripBatch2D& operator=(const EffectStripBatch2D&) = delete;

        /// 재생기의 이미터 하나로 내용을 통째로 바꿉니다. 메시는 처음에 (최대 개수 × smooth, 흔드는 빔은 × 점 사이의 수)만큼 만들고, 되풀이로 더 필요하면 키웁니다.
        /// 없는 이미터·띠가 아닌 이미터(빔은 아무 이미터나)·시트 밖의 컷·맞지 않는 값은 알린 뒤 false, 메시 생성·갱신 실패도 false(DEVICE_LOST 는 조용히).
        /// false 면 이전 내용 그대로입니다.
        bool update(const EffectPlayer& player, uint32_t emitter, const EffectStripDraw2D& draw = EffectStripDraw2D());
        /// EffectBatch2D::apply 와 같습니다.
        void apply(RenderItem2DBase* item) const;

        /// 구간 수.
        uint32_t count() const noexcept { return instanceCount; }
        /// EffectBatch2D::bounds 와 같습니다.
        const AABB2D& bounds() const noexcept { return localBounds; }

    private:
        /// 띠 위의 점 하나(그릴 때의 값).
        struct Point {
            vec2 position;
            /// 칼자국: 자리에서 위 끝까지. 리본은 이음을 셈한 뒤 채움.
            vec2 half;
            float width;
            float path;
            /// 색 넷, 더하기, 녹는 정도.
            float value[6];
        };
        /// points(띠 하나)를 나눠 staging 뒤에 붙입니다. random 은 띠의 무작위 바이트, scroll 은 무늬가 흐른 만큼 넷.
        void append(const EffectStripDraw2D& draw, const vec4& cell, bool edged, uint8_t random, const uint16_t* scroll);

        Mesh instances;
        Array<uint8_t> staging;
        Array<Point> points, curve;
        Array<uint64_t> order;              // 하위 이미터의 띠: (띠 번호, 칸) 순
        Array<EffectStripHead> heads;
        AABB2D localBounds, building;
        uint32_t instanceCount = 0;
        uint32_t instanceCapacity = 0;
    };
}

#endif // YR_EFFECT_STRIP2D_H_
