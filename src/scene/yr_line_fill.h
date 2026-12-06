#ifndef YR_LINE_FILL_H_
#define YR_LINE_FILL_H_

// 선 입력 조화 채우기(SI 후속 SI-H): 값을 가진 선(폴리라인)을 디리클레 경계로 두고, 빈 픽셀을 라플라스 방정식(Δu = 0)의 해로 채웁니다.
// 점 시드는 쓰지 않습니다(점 하나는 조화 해에서 로그 침이 됨 — 점 시드는 SeedFill 의 NORMALIZED_CONV pull-push).
// 프레임 사이 선의 짝 맞추기는 부르는 쪽 몫이고, 이 모듈은 한 프레임의 선만 받습니다.
//
//   좌표   픽셀 (x, y) 의 중심은 (x + 0.5, y + 0.5). 꼭짓점은 이 연속 좌표의 float.
//   이산화 Shortley–Weller(경계가 격자 사이를 지나는 디리클레): 이웃 픽셀 중심을 잇는 변(가로 변 (x, y)–(x+1, y), 세로 변 (x, y)–(x, y+1))이
//          선에 잘리면 그 변의 결합을 끊고, 양쪽 픽셀이 저마다 가장 가까운 잘린 자리의 선 값을 거리 θ(픽셀 간격 단위, 0 ~ 1)에 둔 경계로 씁니다.
//          선형 장을 정확히 재현하고(경계가 밀리지 않음), 선을 가로지르는 결합이 없어 닫힌 윤곽의 안이 바깥과 갈립니다.
//   찍기   (lineFillRasterize) 변마다 양쪽(가로 변 왼쪽·오른쪽, 세로 변 위·아래)의 가장 가까운 잘림: 거리 θ, 세기 β, 값(선분 양 끝 꼭짓점 값 사이 선형).
//          θ 가 같으면 먼저 온 선분(선 차례, 선 안 선분 차례). 잘림이 없으면 θ = LineFillCuts::NONE.
//          세기 β: 닫힌 선은 1. 열린 선은 잘린 자리에서 가까운 끝까지 선을 따라 잰 길이 s 로 β = min(1, s / endTaper)(endTaper = 0 이면 1) —
//          끝이 변을 넘는 순간 결합이 갑자기 끊기지 않게(시간 연속) 끝 endTaper px 안에서 서서히 자릅니다.
//          선분이 변과 겹쳐 놓이면(평행) 그 변은 자르지 않고, 직각 방향 변들이 θ = 0 으로 잡습니다.
//   식     변 e = (p, q) 의 남은 결합 c_e = 1 − max(β_p, β_q)(잘림 없으면 1). 픽셀 p 마다(그림 안 변만 — 가장자리는 노이만):
//              Σ_e c_e·(u_p − u_q) + Σ_e (β_p / max(θ_p, θ_min))·(u_p − v_p) = 0,   θ_min = 1e-4
//          대칭 양의 정부호이고 M-행렬이라 결과는 늘 잘림 값의 최소·최대 사이(최대 원리). 잘림 세기가 모두 0 이면(선이 그림에 안 닿음)
//          모든 픽셀 = defaultValue.
//   정답   (lineFillReference) 위 식을 채널마다 야코비 전처리 켤레 기울기(double)로 상대 잔차 ‖r‖ / ‖b‖ ≤ 1e-10 까지 풉니다.
//          멀티그리드(GPU, SI-H2)와 독립인 풀이라 GPU 검증의 기준입니다. 큰 판은 느립니다(시험·도구용).
//
// 이 헤더와 yr_line_fill.cpp 는 그래픽스를 넣지 않습니다(CPU 만 쓰는 쪽 — 단위 시험·도구).

#include <cstdint>

namespace yr {
    struct LineFillVertex {
        static constexpr uint32_t MAX_CHANNELS = 4;

        float x = 0.0f;
        float y = 0.0f;
        /// 앞 LineFillInput::channels 개를 씁니다.
        float value[MAX_CHANNELS] = { 0.0f, 0.0f, 0.0f, 0.0f };
    };

    /// 꼭짓점 vertices[first .. first + count) 를 차례로 잇는 폴리라인. closed 면 끝 → 처음 선분을 더합니다.
    struct LineFillLine {
        uint32_t first = 0;
        uint32_t count = 0;
        bool closed = false;
    };

    struct LineFillInput {
        uint32_t width = 0;
        uint32_t height = 0;
        /// 값 채널 수(1 ~ LineFillVertex::MAX_CHANNELS).
        uint32_t channels = 1;
        const LineFillVertex* vertices = nullptr;
        uint32_t vertexCount = 0;
        const LineFillLine* lines = nullptr;
        uint32_t lineCount = 0;
    };

    /// GPU 멀티그리드(LineFill, yr_line_fill_gpu.h)의 첫 추정.
    enum class LineFillStart : uint32_t {
        /// 가장 거친 수준부터 풀어 올림(FMG — 그 프레임의 선만으로 정해짐).
        COARSE,
        /// 앞 프레임 결과에서 이어감(선이 조금씩 움직일 때 — 크기가 바뀐 첫 프레임·첫 프레임은 COARSE).
        PREVIOUS,
    };

    struct LineFillParams {
        /// 열린 선 끝에서 잘림 세기를 0 → 1 로 올리는 길이(픽셀, ≥ 0). 머리말 「찍기」.
        float endTaper = 2.0f;
        /// 선이 그림에 하나도 안 닿을 때 채울 값(앞 channels 개).
        float defaultValue[LineFillVertex::MAX_CHANNELS] = { 0.0f, 0.0f, 0.0f, 0.0f };
        /// GPU 만(CPU 정답은 무시): V 사이클 횟수(0 ~ 64, 임시 기본 4 — SI-H3 측정으로 정함).
        uint32_t cycles = 4;
        /// GPU 만: 수준 0(원본 크기)에서 내려갈 때·올라올 때 레드블랙 가우스–자이델 횟수(1 ~ 16). SI-H3 측정(1024², 장면 셋)에서 2 로 늘려도
        /// 오차가 그대로라 기본 1. 거친 수준은 LineFill::COARSE_SMOOTH_STEPS.
        uint32_t smoothSteps = 1;
        /// GPU 만: 첫 추정.
        LineFillStart start = LineFillStart::COARSE;
    };

    /// 찍기 결과(머리말 「찍기」). 배열 번호 k: 0 = 가로 변의 왼쪽 픽셀 쪽, 1 = 가로 변의 오른쪽 픽셀 쪽, 2 = 세로 변의 위 픽셀 쪽,
    /// 3 = 세로 변의 아래 픽셀 쪽. 가로 변 (x, y)–(x+1, y) 의 번호는 y·(width − 1) + x(개수 (width − 1)·height), 세로 변 (x, y)–(x, y+1) 은
    /// y·width + x(개수 width·(height − 1)). distance·strength 는 변마다 하나, value 는 변마다 channels 개(붙여서).
    /// 개수가 0 인 쪽(한 변 1)은 널이어도 됩니다.
    struct LineFillCuts {
        /// 잘림 없음의 distance.
        static constexpr float NONE = 2.0f;

        float* distance[4] = { nullptr, nullptr, nullptr, nullptr };
        float* strength[4] = { nullptr, nullptr, nullptr, nullptr };
        float* value[4] = { nullptr, nullptr, nullptr, nullptr };
    };

    /// 찍기. 입력이 맞지 않으면(크기 0·한 변 65535 초과, 채널 범위, 널, 선의 꼭짓점 범위 밖, 좌표·값이 유한하지 않음, endTaper 가 음수·유한하지
    /// 않음, 개수가 있는 출력이 널) 알린 뒤 false 이고 출력을 건드리지 않습니다.
    bool lineFillRasterize(const LineFillInput& in, const LineFillParams& params, const LineFillCuts& cuts) noexcept;

    /// CPU 정답(머리말 「정답」). out 은 width·height·channels 개(픽셀마다 channels 개 붙여서). 입력이 맞지 않으면 알린 뒤 false 이고 out 을
    /// 건드리지 않습니다. 반복 상한 안에 수렴하지 못해도 알린 뒤 false 입니다.
    bool lineFillReference(const LineFillInput& in, const LineFillParams& params, float* out) noexcept;
}

#endif // YR_LINE_FILL_H_
