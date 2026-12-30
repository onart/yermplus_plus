#ifndef YR_EFFECT_H_
#define YR_EFFECT_H_

// 이펙트 본체(spec-68 FX1a): 파티클을 뿌리고 모듈 목록으로 움직이는 CPU 시뮬레이션. 그래픽스를 모릅니다(그리기는 아래 열을 읽기만 함).
//
// 정의(Effect): EffectBuilder 로 만드는 읽기 전용 배열입니다. 이미터 여럿이고, 이미터마다 뿌리는 규칙·태어날 때 값·모듈 목록이 있습니다.
//   여러 재생기가 나눠 씁니다(재생기가 쓰는 동안 살아 있어야 함 — 감지하지 않음).
// 재생기(EffectPlayer): setEffect 때 최대 개수만큼 한 번 할당하고, update 는 할당도 로그도 하지 않습니다(신호 목록이 잡아 둔 것보다 길어질
//   때만 늘림). tick 스레드 전용.
//
//   시간    ns 정수, 속도는 16.16 고정소수. 이미터의 시계는 1 µs 단위로도 읽어 파티클의 태어난 때·수명(u32 µs)과 견줍니다. 나이를 더해 가지
//           않으므로 프레임을 어떻게 쪼개도 같은 때에 죽습니다. 긴 dt 는 STEP_NS 이하로 나눠 돌리고(최대 MAX_STEPS 번, 넘으면 걸음이
//           길어짐), 한 update 는 MAX_UPDATE_NS 까지만 셉니다.
//   뿌리기  초당(rate, 0.001 개 단위 정수로 이월)·움직인 거리당(perDistance)·정한 때에 한 번에(burst). 뿌린 때와 자리는 프레임 안에서 나누고
//           그만큼 나이를 먹입니다. 첫 초당 파티클은 1/rate 초 뒤입니다. 시각 0 의 burst 는 play 뒤 첫 update 에서(update(0) 도 됨).
//           구간은 (이전, 지금] 이라 끝(duration)과 딱 맞는 것도 냅니다. loop 면 끝과 다음 처음이 같은 순간입니다.
//   개수    차 있으면 뿌리지 않고 dropped 로 셉니다. emitted 는 못 뿌린 것까지 센 수라 최대 개수·프레임 나눔과 무관합니다(초당·burst).
//   무작위  (시드, 이미터 번호, 태어난 순번, 쓰임 번호)에서 바로 뽑습니다. 다른 파티클·최대 개수에 기대지 않습니다.
//   결정성  같은 시드·같은 자리 열·같은 dt 열이면 같은 빌드·같은 기계에서 비트까지 같습니다.
//   신호    정의에 적은 때(play 뒤 이펙트의 시간)가 되면 번호를 냅니다. 콜백은 없고 그 update 에 난 것을 signals() 가 시각 순으로 줍니다
//           (다음 update·play 까지). 구간은 (이전, 지금] 이고 시각 0 은 play 뒤 첫 update 에서(update(0) 도 됨) — 프레임을 어떻게 쪼개도
//           빠지거나 겹치지 않습니다. loop 이미터가 있으면 그 가운데 가장 긴 duration 마다 되풀이하고(끝과 다음 처음이 같은 순간),
//           없으면 한 번입니다. stop·clear 뒤에는 나지 않습니다. 한 update 에 MAX_HITS 를 넘으면 뒤의 것은 lostSignals() 로 셉니다.
//   바뀐 정의  재생기가 쓰는 정의에 다른 것을 옮겨 담으면(애셋 다시 읽기) 다음 update 가 알아채고 다시 할당한 뒤, 재생 중이었으면 같은
//           시드로 처음부터 재생합니다(자리·속도·멈춤은 그대로, 뿌리기를 그친 뒤였으면 끝난 것으로).
//   순서    파티클은 늘 태어난 순서로 놓입니다(죽은 칸은 순서를 지키며 뺌).
//   한 걸음 죽은 것 빼기 → 크기·색을 태어날 때 값으로 → 모듈(적은 순서) → 자리·회전 옮기기 → 부딪힘 모듈(적은 순서).
//   좌표    1 단위 = 픽셀, y 아래, 각은 라디안(0 = +x, 양의 각은 x 축이 y 축 쪽으로 — 화면에서 시계 방향). 자리는 vec3 이고, flat(2D, 기본)이면
//           모듈이 z 를 보지도 바꾸지도 않습니다(z 는 그리기의 정렬 기준).
//   공간    WORLD(기본)는 뿌린 자리에 남고, LOCAL 은 이미터 좌표로 셉니다(그리는 쪽이 이미터 자세를 곱함).
//   띠      EffectEmission::strip 인 이미터는 태어난 순서로 이어 그릴 때 쓸 열(EffectColumn::PATH ~ STRIP)을 더 갖습니다. 거리(PATH)는 태어난
//           자리들을 차례로 이은 길이라 앞의 점이 사라져도, 프레임을 어떻게 쪼개도(뿌린 자리가 같으면) 그대로입니다. warp 와 play 는 띠를 끊습니다.
//           edged(칼자국)면 점마다 이미터 좌표의 선분 edgeA ~ edgeB 를 태어난 때의 자세로 옮겨 적습니다(파티클의 자리는 그 가운데). 이때만
//           이미터의 회전도 지난 자세에서 이 자세까지 고르게 돈 것으로 셉니다(짧은 쪽으로 — 한 update 에 반 바퀴를 넘으면 반대로 읽힘).
//   하위 이미터(FX2d)  부모 파티클의 태어남·죽음·부딪힘에서 정한 개수를, 또는 부모가 움직인 거리당 하나씩 다른 이미터(자식)가 뿌립니다.
//           자식은 목록에서 부모보다 뒤이고 스스로는 뿌리지 않습니다(duration·loop·prewarm 은 안 봄). 때와 자리는 걸음 안에서 나눕니다 — 죽음은
//           수명이 다한 바로 그때·그 자리. 부모의 자리에 shape 의 자리를 더하고, 태어날 때 값의 곡선은 부모의 나이 / 수명으로 읽습니다.
//           속도는 부모의 지금 속도 × inheritVelocity 를 더하고, 색은 부모가 태어날 때의 색을 inheritColor 만큼 곱합니다.
//           죽음은 부딪혀 사라진 것도 셉니다(clear 는 안 셈). 부딪힘은 면 쪽 속력이 minSpeed 이상일 때만(바닥에 놓인 것이 걸음마다 내지 않게).
//           stop 뒤에도 살아 있는 부모는 끝까지 냅니다. 부모가 LOCAL 이고 자식이 WORLD 면 월드에서 잰 자리·거리입니다(반대는 안 됨).
//           한 걸음에 자식 최대 개수 + SUB_QUEUE 번, 부모 하나가 거리로 MAX_TRAIL 개를 넘으면 넘는 것은 dropped 로 셉니다.
//           꼬리: DISTANCE 의 자식이 띠 이미터면 부모마다 띠 하나이고, 부모가 태어난 자리에도 점을 놓습니다. 띠는 DISTANCE 로만 됩니다.
//   타임라인(FX2e)  follow(타임라인 재생기, 번호, 시드)가 지난 갱신에 난 것을 읽어 켜고 끕니다. 부르는 순서는 타임라인 갱신 → follow →
//           이 재생기의 update 이고, 타임라인을 갱신할 때마다 한 번입니다(두 번 부르면 두 번 재생).
//           그 번호의 사건이 났거나 클립에 들어갔으면 처음부터 재생합니다(여럿이면 마지막 것 하나). 클립으로 켠 것은 그 번호의 클립이 하나도
//           안에 없으면 stop 합니다(소리 없는 seek 로 나갔거나 타임라인을 바꾼 때도) — 사건이나 play 로 켠 것은 두고 봅니다.
//           하위 타임라인의 것도 봅니다. 소리 없는 seek 로 클립 안에 들어간 것은 켜지 않습니다. 거꾸로 돌아도 똑같이 켜고 끕니다(이펙트는
//           늘 앞으로). 켜진 때는 프레임 단위라 이펙트는 그 프레임의 처음부터 셉니다. 한 갱신에 통째로 지나간 클립은 아무것도 뿌리지
//           않으니 한 번 터지는 것은 사건으로 거십시오. 멈춤·속도는 따라가지 않습니다.
//   모듈 틀 점·방향을 갖는 모듈은 EMITTER(이미터를 따라감) 또는 WORLD 틀로 적습니다. 틀은 걸음 끝의 자세입니다.
//
// 바이트 배치(FX4 의 컴퓨트가 같은 것을 읽을 약속 — 포인터 없음):
//   EffectModule 64 바이트: kind u32, flags u32, curveA u32, curveB u32, p[12] float. 칸 뜻은 EffectModuleKind 에 적었습니다.
//     flags  비트 0~1 값의 꼴(EffectValueKind), FLAG_WORLD, FLAG_INSIDE, FLAG_KILL.
//     수명 값 모듈: p[0~3] 상수 또는 범위 아래, p[4~7] 범위 위. 곡선이면 curveA(·curveB) 가 Effect::curves() 의 자리.
//   곡선 표 하나는 성분 네 개 × CURVE_SAMPLES 개(성분별로 이어 놓음). 표본 i 의 자리는 i / (CURVE_SAMPLES − 1), 사이는 선형입니다.
//     표보다 촘촘한 꺾임은 뭉개집니다.

#include <cstdint>

#include "../core/yr_array.h"
#include "../math/yr_math.h"
#include "../math/yr_random.h"

namespace yr {

    class TimelinePlayer;

    /// 값의 꼴.
    enum class EffectValueKind : uint32_t {
        CONSTANT,
        /// 두 값 사이 무작위(파티클마다 하나 — 성분이 여럿이면 같은 비율).
        RANGE,
        /// 곡선.
        CURVE,
        /// 두 곡선 사이 무작위.
        CURVES,
    };

    /// 곡선의 키. t 는 0~1, 늘어나는 순서. 한 성분 값은 네 칸에 같은 수를 넣습니다.
    struct EffectKey {
        float t = 0.0f;
        float value[4] = {};

        EffectKey() = default;
        EffectKey(float t, float v) : t(t), value{ v, v, v, v } {}
        EffectKey(float t, const vec4& v) : t(t), value{ v.x, v.y, v.z, v.w } {}
    };

    /// 만들 때 적는 값 하나. 곡선의 가로축은 수명 값 모듈에서는 나이 / 수명, 태어날 때 값에서는 이미터 한 바퀴 안의 자리입니다.
    struct EffectValue {
        EffectValueKind kind = EffectValueKind::CONSTANT;
        float low[4] = {};
        float high[4] = {};
        Array<EffectKey> first;
        Array<EffectKey> second;

        EffectValue() = default;
        /// 네 성분에 같은 수.
        EffectValue(float v);
        EffectValue(const vec4& v);
        static EffectValue range(float a, float b);
        static EffectValue range(const vec4& a, const vec4& b);
        static EffectValue curve(const EffectKey* keys, uint32_t n);
        static EffectValue curves(const EffectKey* a, uint32_t na, const EffectKey* b, uint32_t nb);
    };

    enum class EffectSpace : uint32_t { WORLD, LOCAL };

    /// 뿌리는 자리. 아래 이름은 EffectEmitterDesc 의 칸입니다.
    enum class EffectShape : uint32_t {
        /// center.
        POINT,
        /// center 둘레의 innerRadius ~ radius(넓이에 고르게).
        CIRCLE,
        /// center ± half.
        BOX,
        /// center ~ end.
        LINE,
        /// center 에서 angle ± spread / 2 쪽으로 innerRadius ~ radius 떨어진 곳. 방향은 늘 그쪽입니다.
        CONE,
    };

    enum class EffectModuleKind : uint32_t {
        /// p[0~2] 가속도(px/s²).
        FORCE,
        /// p[0] 1 초당 감쇠 k(속도 × e^(−k·dt)).
        DRAG,
        /// p[0] 속도 상한(px/s).
        SPEED_LIMIT,
        /// p[0~2] 점, p[3] 가속도(음수면 밂), p[4] 반지름(0 이면 끝없음, 있으면 가장자리로 갈수록 0).
        ATTRACT,
        /// p[0~2] 중심, p[3~5] 축, p[6] 돌리는 가속도, p[7] 반지름(ATTRACT 와 같음).
        VORTEX,
        /// p[0~2] 축마다의 가속도, p[3] 덩어리 크기(px), p[4] 1 초에 바뀌는 덩어리 수.
        NOISE_WIND,
        /// p[0~2] 점, p[3~5] 법선, p[6] 튐, p[7] 마찰, p[8] 파티클 반지름.
        COLLIDE_PLANE,
        /// p[0~2] 중심, p[3] 반지름, p[6~8] 위와 같음. FLAG_INSIDE 면 원 안에 가둠.
        COLLIDE_CIRCLE,
        /// p[0~2] 중심, p[3~5] 반 크기, p[6~8] 위와 같음, p[9] 각.
        COLLIDE_BOX,
        /// 값 × 태어날 때 크기.
        SIZE_OVER_LIFE,
        /// 값 × 태어날 때 색.
        COLOR_OVER_LIFE,
        /// 값 = 도는 속도(라디안/s), 회전에 더함.
        ROTATION_OVER_LIFE,
        /// 값 = 컷 진행(컷 번호, 소수는 다음 컷으로 가는 비율).
        FRAME_OVER_LIFE,
        /// 값 = 녹는 정도(0~1).
        DISSOLVE_OVER_LIFE,
    };

    /// 모듈의 점·방향을 적는 틀.
    enum class EffectFrame : uint32_t { EMITTER, WORLD };

    /// 모듈 하나(머리말 "바이트 배치").
    struct EffectModule {
        static constexpr uint32_t VALUE_MASK = 3u;
        static constexpr uint32_t FLAG_WORLD = 1u << 8;
        static constexpr uint32_t FLAG_INSIDE = 1u << 9;
        static constexpr uint32_t FLAG_KILL = 1u << 10;

        EffectModuleKind kind = EffectModuleKind::FORCE;
        uint32_t flags = 0;
        uint32_t curveA = 0, curveB = 0;
        float p[12] = {};
    };
    static_assert(sizeof(EffectModule) == 64, "EffectModule 은 64 바이트");

    /// 구운 값(태어날 때 값). 칸 뜻은 수명 값 모듈과 같습니다.
    struct EffectValueData {
        EffectValueKind kind = EffectValueKind::CONSTANT;
        uint32_t curveA = 0, curveB = 0;
        uint32_t reserved = 0;
        float low[4] = {};
        float high[4] = {};
    };

    /// 하위 이미터를 부르는 일(머리말 "하위 이미터").
    enum class EffectSubEvent : uint32_t { BIRTH, DEATH, COLLIDE, DISTANCE };

    /// 하위 이미터 규칙 하나.
    struct EffectSubEmitter {
        EffectSubEvent on = EffectSubEvent::DEATH;
        /// 자식 이미터의 번호.
        uint32_t emitter = 0;
        /// 한 번에 뿌리는 수(DISTANCE 는 안 봄).
        uint32_t count = 1;
        /// DISTANCE: 부모가 움직인 1 px 당 개수.
        float perDistance = 0.0f;
        float inheritVelocity = 0.0f;
        /// 0 ~ 1.
        float inheritColor = 0.0f;
        /// COLLIDE: px/s.
        float minSpeed = 50.0f;
    };

    /// 정한 때에 한 번에 뿌림.
    struct EffectBurst {
        uint64_t timeNs = 0;
        uint32_t count = 0;
    };

    /// 이펙트가 내는 신호(머리말 "신호"). id 는 이름의 timelineId(scene/yr_timeline.h) 등 앱이 정한 번호.
    struct EffectSignal {
        /// 바퀴 안의 때.
        uint64_t timeNs = 0;
        uint32_t id = 0;
    };

    /// 부딪힘 모듈이 나눠 쓰는 값.
    struct EffectBounce {
        /// 법선 속도가 되돌아오는 비율(0~1).
        float bounce = 0.3f;
        /// 부딪힐 때 줄어드는 접선 속도 비율(0~1).
        float friction = 0.1f;
        /// 파티클 반지름(px).
        float radius = 0.0f;
        /// 부딪히면 사라짐.
        bool kill = false;
        EffectFrame frame = EffectFrame::EMITTER;
    };

    /// 이미터의 뿌리는 규칙(정의와 적는 꼴이 나눠 씀).
    struct EffectEmission {
        /// 앱이 찾는 번호(이름 해시 등). 엔진은 보지 않습니다.
        uint32_t id = 0;
        uint32_t maxParticles = 64;
        EffectSpace space = EffectSpace::WORLD;
        /// 2D(머리말 "좌표").
        bool flat = true;
        bool loop = false;
        uint64_t durationNs = 1000000000ull;
        /// 처음 시작할 때 미리 돌려 두는 시간.
        uint64_t prewarmNs = 0;
        /// 초당 개수(0.001 단위로 반올림).
        float rate = 0.0f;
        /// 움직인 1 px 당 개수.
        float perDistance = 0.0f;
        EffectShape shape = EffectShape::POINT;
        vec3 center;
        vec3 half;
        vec3 end;
        float radius = 0.0f, innerRadius = 0.0f;
        float angle = 0.0f, spread = 0.0f;
        /// 방향을 자리의 바깥쪽으로(CIRCLE). 끄면 direction 값. CONE 은 늘 바깥쪽.
        bool outward = false;
        /// 띠(머리말 "띠"). edged 면 켜진 것으로 봅니다.
        bool strip = false;
        /// 칼자국: 점마다 두 끝을 적음. shape 의 자리에 더합니다.
        bool edged = false;
        vec3 edgeA, edgeB;
    };

    /// 적는 꼴의 이미터.
    struct EffectEmitterDesc : EffectEmission {
        /// 초.
        EffectValue life{ 1.0f };
        /// 라디안(xy 평면).
        EffectValue direction{ 0.0f };
        /// px/s.
        EffectValue speed{ 0.0f };
        /// 너비·높이(px).
        EffectValue size{ 16.0f };
        EffectValue rotation{ 0.0f };
        /// 라디안/s.
        EffectValue spin{ 0.0f };
        EffectValue color{ 1.0f };
        /// 더하기 정도(0 보통 ~ 1 더하기).
        EffectValue additive{ 0.0f };
        /// 사용자 칸.
        EffectValue user{ 0.0f };
    };

    /// 정의 안의 이미터.
    struct EffectEmitter : EffectEmission {
        /// 초당 0.001 개 단위.
        uint64_t rateMilli = 0;
        EffectValueData life, direction, speed, size, rotation, spin, color, additive, user;
        /// Effect::modules()·bursts() 의 [first, first + count).
        uint32_t firstModule = 0, moduleCount = 0;
        uint32_t firstBurst = 0, burstCount = 0;
        /// Effect::subEmitters() 의 것.
        uint32_t firstSub = 0, subCount = 0;
        /// 다른 이미터의 하위 이미터.
        bool child = false;
    };

    /// 이펙트 정의(머리말).
    class Effect {
    public:
        static constexpr uint32_t CURVE_SAMPLES = 64;
        static constexpr uint32_t CURVE_STRIDE = CURVE_SAMPLES * 4;

        Effect() = default;
        Effect(Effect&&) noexcept = default;
        Effect& operator=(Effect&&) noexcept = default;
        Effect(const Effect&) = delete;
        Effect& operator=(const Effect&) = delete;

        const Array<EffectEmitter>& emitters() const noexcept { return emitters_; }
        const Array<EffectModule>& modules() const noexcept { return modules_; }
        /// 이미터 안에서 시각 순(같은 시각은 넣은 순서).
        const Array<EffectBurst>& bursts() const noexcept { return bursts_; }
        const Array<EffectSubEmitter>& subEmitters() const noexcept { return subs_; }
        const Array<float>& curves() const noexcept { return curves_; }
        /// 시각 순(같은 시각은 넣은 순서).
        const Array<EffectSignal>& signals() const noexcept { return signals_; }
        /// 신호가 되풀이하는 길이(ns). 0 이면 한 번.
        uint64_t signalPeriod() const noexcept { return signalPeriod_; }
        /// build 마다 다른 번호(옮기면 내용과 함께 옮겨 감). 빈 정의는 0. 정의가 다른 것으로 바뀌었는지 볼 때 씁니다.
        uint64_t stamp() const noexcept { return stamp_; }

    private:
        friend class EffectBuilder;
        Array<EffectEmitter> emitters_;
        Array<EffectModule> modules_;
        Array<EffectBurst> bursts_;
        Array<EffectSubEmitter> subs_;
        Array<float> curves_;
        Array<EffectSignal> signals_;
        uint64_t signalPeriod_ = 0;
        uint64_t stamp_ = 0;
    };

    /// 정의를 쌓아 build 로 Effect 를 만듭니다. 처음 난 잘못을 기억했다가 build 가 돌려줍니다(그 뒤 넣는 것은 무시).
    class EffectBuilder {
    public:
        enum class Result : uint32_t {
            OK,
            /// 이미터가 없거나 MAX_EMITTERS 를 넘음.
            EMITTERS,
            /// 없는 이미터에 넣음.
            NO_EMITTER,
            /// 최대 개수가 1 ~ MAX_PARTICLES 밖.
            MAX_COUNT,
            /// duration 이 1 ms ~ 1 시간 밖이거나 prewarm 이 1 분을 넘음.
            DURATION,
            /// 초당·거리당 개수가 음수·유한 아님·너무 큼.
            RATE,
            /// burst 시각이 duration 밖이거나 개수가 0.
            BURST,
            /// 자리 모양을 모르거나 값이 유한하지 않음·반지름이 음수·안쪽 반지름이 더 큼·칼자국의 두 끝이 같음.
            SHAPE,
            /// 값이 유한하지 않거나 꼴을 모름.
            VALUE,
            /// 곡선 키가 없거나, t 가 0~1 밖이거나 늘어나지 않음.
            CURVE,
            /// 수명이 0 이하이거나 MAX_LIFE_SECONDS 를 넘음.
            LIFE,
            /// 모듈 값이 맞지 않음(유한 아님, 음수인 감쇠·상한·반지름, 크기 0 인 법선·축·덩어리, 0~1 밖의 튐·마찰).
            MODULE,
            /// 공간·틀을 모름.
            SPACE,
            /// 신호가 MAX_SIGNALS 를 넘거나, 시각이 1 시간 또는 되풀이하는 길이(머리말 "신호")를 넘음.
            SIGNAL,
            /// 하위 이미터: 없거나 부모보다 앞인 자식, 스스로 뿌리는 자식, LOCAL 자식의 WORLD 부모, 칼자국이거나 DISTANCE 가 아닌 띠 자식,
            /// 범위를 벗어난 개수·거리당 개수·비율·속력.
            SUB_EMITTER,
        };
        static constexpr uint32_t MAX_SIGNALS = 256;
        static constexpr uint32_t MAX_EMITTERS = 64;
        static constexpr uint32_t MAX_PARTICLES = 1u << 20;
        static constexpr float MAX_RATE = 100000.0f;
        static constexpr float MAX_PER_DISTANCE = 100.0f;
        static constexpr float MAX_LIFE_SECONDS = 600.0f;

        /// 이미터를 더하고 번호를 돌려줍니다.
        uint32_t emitter(const EffectEmitterDesc& desc);
        void burst(uint32_t emitter, uint64_t timeNs, uint32_t count);
        /// parent 의 파티클이 규칙대로 자식을 뿌립니다. 두 이미터를 모두 더한 뒤에 부릅니다. 같은 자식을 여럿이 써도 됩니다.
        void subEmitter(uint32_t parent, const EffectSubEmitter& rule);
        /// 이펙트 전체의 신호.
        void signal(uint64_t timeNs, uint32_t id);

        // ---- 모듈(넣은 순서로 돎, 칸 뜻은 EffectModuleKind) ----
        /// 일정한 힘·중력. 기본 틀이 WORLD 라 이미터가 돌아도 아래는 아래입니다.
        void force(uint32_t emitter, const vec3& acceleration, EffectFrame frame = EffectFrame::WORLD);
        void drag(uint32_t emitter, float amount);
        void speedLimit(uint32_t emitter, float speed);
        void attract(uint32_t emitter, const vec3& point, float strength, float radius = 0.0f, EffectFrame frame = EffectFrame::EMITTER);
        void vortex(uint32_t emitter, const vec3& center, float strength, float radius = 0.0f, const vec3& axis = vec3(0, 0, 1),
                    EffectFrame frame = EffectFrame::EMITTER);
        /// 자리(시뮬레이션 좌표)와 시간에 따라 부드럽게 바뀌는 힘.
        void noiseWind(uint32_t emitter, const vec3& strength, float scale, float speed = 1.0f);
        void collidePlane(uint32_t emitter, const vec3& point, const vec3& normal, const EffectBounce& bounce = EffectBounce());
        void collideCircle(uint32_t emitter, const vec3& center, float radius, bool inside = false, const EffectBounce& bounce = EffectBounce());
        void collideBox(uint32_t emitter, const vec3& center, const vec3& half, float angle = 0.0f, const EffectBounce& bounce = EffectBounce());
        void sizeOverLife(uint32_t emitter, const EffectValue& scale);
        void colorOverLife(uint32_t emitter, const EffectValue& color);
        void rotationOverLife(uint32_t emitter, const EffectValue& speed);
        void frameOverLife(uint32_t emitter, const EffectValue& frame);
        void dissolveOverLife(uint32_t emitter, const EffectValue& amount);

        /// 지금까지의 첫 잘못(없으면 OK). 신호와 이미터를 맞대는 것처럼 build 가 보는 것은 아직 모릅니다.
        Result result() const noexcept { return error; }
        /// 만듭니다(한 번만 — 만든 뒤 빌더는 비어 있음). 실패하면 out 은 그대로.
        Result build(Effect* out);

    private:
        struct Pending {
            Array<EffectModule> modules;
            Array<EffectBurst> bursts;
            Array<EffectSubEmitter> subs;
        };
        /// 첫 잘못만 기억합니다.
        void fail(Result r) noexcept { if (error == Result::OK) { error = r; } }
        /// 값을 검사하고 곡선을 구워 out 에. 잘못이면 기억하고 out 은 그대로.
        void bake(const EffectValue& v, EffectValueData* out);
        /// 모듈을 이미터에 붙입니다. 유한하지 않은 칸·없는 이미터는 기억.
        void add(uint32_t emitter, const EffectModule& m);
        /// 수명 값 모듈.
        void addValue(uint32_t emitter, EffectModuleKind kind, const EffectValue& v);
        /// 부딪힘 공통 칸(p[6~8]·flags).
        void addCollision(uint32_t emitter, EffectModule m, const EffectBounce& b);

        Result error = Result::OK;
        Effect effect;
        Array<Pending> pending;
    };

    /// 파티클의 float 열.
    enum class EffectColumn : uint32_t {
        POSITION_X, POSITION_Y, POSITION_Z,
        VELOCITY_X, VELOCITY_Y, VELOCITY_Z,
        SIZE_X, SIZE_Y,
        ROTATION, SPIN,
        COLOR_R, COLOR_G, COLOR_B, COLOR_A,
        /// 컷 진행(번호 + 다음 컷으로 가는 비율).
        FRAME,
        ADDITIVE,
        DISSOLVE,
        USER_0, USER_1, USER_2, USER_3,
        /// 태어날 때 크기·색.
        BIRTH_SIZE_X, BIRTH_SIZE_Y, BIRTH_COLOR_R, BIRTH_COLOR_G, BIRTH_COLOR_B, BIRTH_COLOR_A,
        /// 늘 있는 열의 수.
        COUNT,
        // ---- 띠 이미터만(EffectEmission::strip) ----
        /// 첫 파티클부터 여기까지 태어난 자리를 이은 길이(px).
        PATH = COUNT,
        /// 칼자국: 자리에서 edgeB 쪽 끝까지(반대쪽 끝은 그 반대).
        EDGE_X, EDGE_Y, EDGE_Z,
        /// 몇 번째 띠인지(1 부터, 정수). 같은 것끼리만 잇습니다.
        STRIP,
        STRIP_COUNT,
    };

    /// 이미터 하나의 파티클(열마다 배열, 태어난 순서). 다음 update·play·clear·setEffect 까지만 유효합니다.
    class EffectParticles {
    public:
        uint32_t count() const noexcept { return count_; }
        uint32_t capacity() const noexcept { return capacity_; }
        /// 띠의 열은 띠 이미터에만 있습니다(hasStrip).
        const float* column(EffectColumn c) const noexcept { return floats_.data() + size_t(c) * capacity_; }
        bool hasStrip() const noexcept { return subColumn_ > uint32_t(EffectColumn::COUNT); }
        /// 태어난 때(이미터 시계 µs, u32 로 감김).
        const uint32_t* birth() const noexcept { return ints_.data(); }
        /// 수명(µs).
        const uint32_t* life() const noexcept { return ints_.data() + capacity_; }
        /// 태어난 순번(0 부터).
        const uint32_t* ordinal() const noexcept { return ints_.data() + size_t(capacity_) * 2; }

    private:
        friend class EffectPlayer;
        Array<float> floats_;
        Array<uint32_t> ints_;
        uint32_t count_ = 0, capacity_ = 0;
        uint32_t columns_ = uint32_t(EffectColumn::COUNT);
        /// DISTANCE 규칙마다의 열(EffectPlayer::Trail)이 시작하는 곳.
        uint32_t subColumn_ = uint32_t(EffectColumn::COUNT);
    };

    /// 하위 이미터의 띠가 이어질 부모의 지금 자리(EffectPlayer::heads).
    struct EffectStripHead {
        /// 자식 이미터의 좌표.
        vec3 position;
        /// EffectColumn::STRIP 의 값.
        float strip = 0.0f;
        float path = 0.0f;
    };

    /// 이펙트 재생기(머리말). 복사하지 않습니다(옮기기는 됨).
    class EffectPlayer {
    public:
        static constexpr int32_t SPEED_ONE = 1 << 16;
        /// 한 걸음의 길이 상한.
        static constexpr uint64_t STEP_NS = 50000000ull;
        static constexpr uint32_t MAX_STEPS = 200;
        /// 한 update 가 세는 시간의 상한(1 시간).
        static constexpr uint64_t MAX_UPDATE_NS = 3600000000000ull;
        /// 한 update 의 signals() 상한.
        static constexpr uint32_t MAX_HITS = 4096;
        /// 하위 이미터의 한 걸음 상한(머리말).
        static constexpr uint32_t SUB_QUEUE = 1024, MAX_TRAIL = 4096;

        EffectPlayer() = default;
        EffectPlayer(EffectPlayer&&) noexcept = default;
        EffectPlayer& operator=(EffectPlayer&&) noexcept = default;
        EffectPlayer(const EffectPlayer&) = delete;
        EffectPlayer& operator=(const EffectPlayer&) = delete;

        /// 정의를 물리고 최대 개수만큼 할당합니다(멈춤 상태, play 로 시작). nullptr 이면 비웁니다.
        void setEffect(const Effect* effect);
        const Effect* effect() const noexcept { return def; }

        /// 처음부터 재생합니다. 살아 있던 파티클은 지웁니다. 정의가 없으면 false.
        bool play(uint64_t seed);
        /// 뿌리기를 그칩니다. 살아 있는 것은 끝까지 돕니다.
        void stop() noexcept;
        /// 뿌리기를 그치고 파티클도 지웁니다.
        void clear() noexcept;
        /// 타임라인의 지난 갱신에서 id(timelineId)의 사건·클립을 따라 play·stop 합니다(머리말 "타임라인"). 이번에 재생했으면 true.
        bool follow(const TimelinePlayer& timeline, uint32_t id, uint64_t seed);
        void pause() noexcept { paused = true; }
        void resume() noexcept { paused = false; }
        bool isPaused() const noexcept { return paused; }
        /// 재생 속도(16.16, 0 이상). 음수는 알린 뒤 무시.
        void setSpeed(int32_t speed);
        int32_t speed() const noexcept { return speedFixed; }

        /// 이미터의 자리·회전. 다음 update 는 지난 자리에서 이 자리까지 곧게 움직인 것으로 셉니다(처음 update 는 이 자리에서 시작).
        /// 유한하지 않은 값은 알린 뒤 무시.
        void setPosition(const vec3& p);
        const vec3& position() const noexcept { return target; }
        void setRotation(const quat& q);
        /// xy 평면의 회전(라디안).
        void setAngle(float radians);
        /// 지나온 길 없이 옮깁니다(거리당 뿌리기·사이 자리 나누기 없음).
        void warp(const vec3& p);
        /// 빔이 닿을 자리(그리는 좌표, yr_effect_strip2d.h "빔"). 주면 그리는 법에 적힌 끝 대신 쓰고, play·stop 뒤에도 남습니다.
        /// 유한하지 않은 값은 알린 뒤 무시.
        void setTarget(const vec3& p);
        void clearTarget() noexcept { aimed = false; }
        bool hasTarget() const noexcept { return aimed; }
        const vec3& targetPosition() const noexcept { return aim; }
        /// 이미터 회전의 세 축(월드 방향). LOCAL 파티클의 월드 자리 = position() + axisX()·x + axisY()·y + axisZ()·z.
        const vec3& axisX() const noexcept { return rotation.x; }
        const vec3& axisY() const noexcept { return rotation.y; }
        const vec3& axisZ() const noexcept { return rotation.z; }

        /// dt(ns)만큼 진행합니다. 재생 중이 아니거나 멈춤이면 아무것도 하지 않습니다(그동안 움직인 길은 버림).
        void update(uint64_t dtNs);

        /// 지난 update 에 난 신호(머리말 "신호").
        const Array<EffectSignal>& signals() const noexcept { return hits; }
        /// play 뒤 MAX_HITS 를 넘어 싣지 못한 신호 수.
        uint64_t lostSignals() const noexcept { return lost; }

        /// play 뒤 뿌리기와 신호가 모두 끝나고 살아 있는 파티클이 없음.
        bool finished() const noexcept { return done; }
        bool isPlaying() const noexcept { return playing; }
        /// play 뒤 지난 시간(ns, 속도를 곱한 것. 미리 돌려 둔 시간은 빼고).
        uint64_t time() const noexcept { return timeNs; }
        uint32_t emitterCount() const noexcept { return uint32_t(states.size()); }
        /// 이미터 i 의 파티클. i < emitterCount().
        const EffectParticles& particles(uint32_t i) const { return states[i].particles; }
        /// 이미터 i 의 시계(µs, u32 로 감김). 나이 = clock − birth.
        uint32_t clock(uint32_t i) const { return uint32_t(states[i].clockNs / 1000); }
        /// 이미터 i 의 파티클(EffectParticles::ordinal)마다의 난수. 그리기가 하위 스트림(split)을 뽑아 씁니다 — 그대로 쓰면 태어날 때의 값과 겹칩니다.
        Rng particleRandom(uint32_t i, uint32_t ordinal) const { return states[i].random.split(ordinal); }
        /// play 뒤 뿌린 수(못 뿌린 것 포함).
        uint64_t emitted(uint32_t i) const { return states[i].emitted; }
        /// 그 가운데 자리가 없어 못 뿌린 수.
        uint64_t dropped(uint32_t i) const { return states[i].dropped; }
        /// 이미터 i 의 띠가 이미터의 지금 자리까지 이어지는지: 아직 뿌리는 중이고 마지막 파티클 뒤로 warp 하지 않음(띠 이미터만).
        bool attached(uint32_t i) const { return states[i].active && !states[i].torn; }
        /// 하위 이미터 i 의 띠마다 살아 있는 부모의 자리(띠 번호 순이 아닐 수 있음). 하위 이미터가 아니면 비웁니다.
        void heads(uint32_t i, Array<EffectStripHead>* out) const;
        /// 살아 있는 파티클 수의 합.
        uint32_t aliveCount() const noexcept;

    private:
        /// 좌표 틀: 원점과 세 축.
        struct Basis {
            vec3 origin, x{ 1, 0, 0 }, y{ 0, 1, 0 }, z{ 0, 0, 1 };
            vec3 direction(const vec3& v) const { return x * v.x + y * v.y + z * v.z; }
            vec3 point(const vec3& v) const { return origin + direction(v); }
        };
        /// DISTANCE 규칙 하나가 부모 파티클마다 갖는 열: 지난 자리(자식의 좌표), 거리의 나머지, 띠 번호, 간 거리.
        enum Trail : uint32_t { LAST_X, LAST_Y, LAST_Z, CARRY, TRAIL_STRIP, TRAIL_PATH, TRAIL_COUNT };
        /// 하위 이미터가 이번 걸음에 뿌릴 것.
        struct SubSpawn {
            uint64_t ago = 0;               // 걸음 끝에서 거꾸로 잰 때(ns)
            uint32_t order = 0, count = 0;
            vec3 position, velocity;        // 자식의 좌표(velocity 는 물려받는 만큼)
            vec4 color{ 1, 1, 1, 1 };
            float u = 0.0f;                 // 부모의 나이 / 수명
            float strip = 0.0f, path = 0.0f;
            bool operator<(const SubSpawn& o) const { return ago != o.ago ? ago > o.ago : order < o.order; }
        };
        struct State {
            EffectParticles particles;
            Array<uint32_t> survivors;      // 죽은 칸 빼기에 쓰는 번호(최대 개수만큼)
            Rng random;                     // (시드, 이미터)의 스트림
            uint64_t clockNs = 0;
            uint64_t cycleNs = 0;           // 이번 바퀴 안의 때
            uint64_t rateCarry = 0;         // 초당 뿌리기의 나머지(1e12 = 한 개)
            double distanceCarry = 0.0;     // 거리당 뿌리기의 나머지(px)
            uint64_t emitted = 0, dropped = 0;
            bool active = false;            // 뿌리는 중
            bool fresh = false;             // 시각 0 의 burst 를 아직 안 냄
            bool resetSize = false, resetColor = false;
            bool killed = false;            // 이번 걸음에 부딪혀 사라진 것이 있음
            bool torn = true;               // 다음 파티클은 새 띠
            uint32_t strips = 0;            // 지금까지의 띠 수
            double pathLength = 0.0;        // 마지막 파티클의 PATH
            vec3 lastBirth;                 // 마지막 파티클이 태어난 자리
            Array<SubSpawn> queue;          // 부모가 넣고 이 이미터의 걸음이 비움(잡아 둔 만큼만 — 할당하지 않음)
        };

        /// 이미터 i 를 ns 만큼, 자리 from → to.
        void step(uint32_t i, uint64_t ns, const vec3& from, const vec3& to);
        /// 이미터 i 의 파티클 하나를 이번 걸음의 offset(ns)에. from·to·ns 는 step 의 것.
        /// parent 가 있으면 하위 이미터의 것.
        void spawn(uint32_t i, uint64_t offset, uint64_t ns, const vec3& from, const vec3& to, const SubSpawn* parent = nullptr);
        /// 이번 update 가 시작하고 ns 뒤의 자세(지난 자세 → rotation, 원점은 쓰지 않음).
        Basis poseAt(uint64_t ns) const;
        /// 파티클 [first, first + count) 를 dt(초)만큼.
        void simulate(uint32_t i, uint32_t first, uint32_t count, float dt, const vec3& origin);
        /// 신호 시계를 ns 만큼 옮기며 hits 에 싣습니다.
        void stepSignals(uint64_t ns);
        /// 수명이 다한 칸을 순서를 지키며 뺍니다. ns 는 지난 자리에서 흐른 때(죽은 자리를 셈).
        void compact(uint32_t i, uint64_t ns);
        /// 이미터 i 의 좌표 p(걸음 끝에서 ago 전)를 규칙 r 의 자식 좌표로.
        vec3 toChild(uint32_t i, const EffectSubEmitter& r, const vec3& p, uint64_t ago) const;
        /// 이미터 i 의 파티클 k 에 일어난 일을 그 규칙의 자식 줄에 넣습니다. p 는 i 의 좌표, speed 는 부딪힌 속력.
        void notify(uint32_t i, EffectSubEvent on, uint32_t k, const vec3& p, uint64_t ago, float u, float speed = 0.0f);
        /// 파티클 k 가 지난 자리에서 p 까지 span(ns) 동안 온 것을 DISTANCE 규칙마다 셉니다. 끝은 걸음 끝에서 ago 전.
        void track(uint32_t i, uint32_t k, const vec3& p, uint64_t span, uint64_t ago);
        /// 규칙 r 의 자식 줄에. 넘치면 dropped.
        void enqueue(uint32_t i, uint32_t k, const EffectSubEmitter& r, SubSpawn* one);

        const Effect* def = nullptr;
        Array<State> states;
        Basis rotation;                     // 원점은 쓰지 않음
        vec3 previous, target;
        vec3 aim;                           // setTarget 의 것(aimed 일 때)
        bool aimed = false;
        Basis previousRotation;             // 지난 update 끝의 것
        vec3 turnAxis;                      // previousRotation → rotation 의 축과 각(띠의 칼자국만 봄)
        float turnAngle = 0.0f;
        vec3 stepFrom, stepTo;              // 지금 걸음의 from·to·ns(하위 이미터의 자리)
        uint64_t stepNs = 0;
        uint64_t updateNs = 0, stepAt = 0;  // 이번 update 의 길이, 이번 걸음이 시작한 때
        uint64_t timeNs = 0;
        uint64_t speedCarry = 0;
        uint64_t stamp = 0;                 // 할당할 때 본 def 의 것
        uint64_t seed = 0;                  // 지난 play 의 것
        Array<EffectSignal> hits;
        uint64_t signalNs = 0;              // 이번 바퀴 안의 신호 시계
        uint64_t lost = 0;
        uint32_t nextSignal = 0;
        bool signalling = false;            // 낼 신호가 남음
        bool stopped = false;               // play 뒤 stop 을 부름
        bool byClip = false;                // 지난 play 가 follow 의 클립에서
        int32_t speedFixed = SPEED_ONE;
        bool playing = false, paused = false, started = false, done = false;
        bool warped = false;                // 이번 update 에는 회전도 이어 세지 않음
    };
}

#endif // YR_EFFECT_H_
