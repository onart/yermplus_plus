#ifndef YR_VECTRACE_H_
#define YR_VECTRACE_H_
// 벡터 트레이스 핵심(spec-43 VT): 비트맵 → 채움 윤곽(직선·베지어) → SVG / 다시 래스터.
// 엔진 src 밖(tools/yr_vectrace/core)에 있지만 플랫폼 독립 코드라 android 앱(2단)도 이 폴더를 그대로 가져다 짓습니다.
// 엔진 core 의 Array·String·yr_log 만 씁니다. 예외·std::function·std::optional·<algorithm> 을 쓰지 않습니다.
//
// 흐름: RGBA8 → 밝기(알파는 흰 바탕에 얹음) → 문턱(자동이면 Otsu) → 전경(어두운 쪽) 픽셀 모서리를 따라 윤곽 추적
//      → 작은 얼룩·구멍 버리기 → 계단 다각형 → 표본점(계단 줄 가운데점 + 긴 줄 사이 모서리, 회색 가장자리로 픽셀 아래 자리까지 옮김)
//      → 모서리 판정·자리 바로잡기(양쪽 변 직선의 교점)
//      → 다듬기(모서리 고정) → 모서리 사이마다 곧으면 LINE, 아니면 3차 베지어 맞춤(Schneider 꼴, 100° 넘게 돌면 나눔) → 필요하면 2차로 나눔.
// 윤곽 방향: 화면 좌표(y 아래)에서 바깥 윤곽은 시계 방향(부호 면적 +), 구멍은 반시계(−). SVG 는 fill-rule nonzero 로 씁니다.
// 대각으로만 닿는 전경 두 픽셀은 이어진 것으로 봅니다(전경 8-연결) — 선화의 대각 획이 끊기지 않게.

#include <cstdint>

#include "yr_array.h"

namespace yr {
    class String;

    /// 윤곽 구간의 꼴. LINE 은 end 만, QUAD 는 c1·end, CUBIC 은 c1·c2·end 를 씁니다.
    enum class SegmentKind : uint8_t { LINE, QUAD, CUBIC };

    /// 따기 매개변수. 음수인 세부 값은 smooth(매끄러움 0~1)에서 정합니다.
    struct TraceParams {
        /// 매끄러움 0(원본에 붙음) ~ 1(많이 다듬음). 세부 값이 음수일 때 이것에서 정합니다.
        float smooth = 0.5f;
        /// 문턱 밝기 0~255(이보다 어두우면 전경). 음수면 Otsu 로 자동.
        int32_t threshold = -1;
        /// 이 면적(픽셀²)보다 작은 얼룩·구멍은 버립니다. 음수면 smooth² × 64.
        int32_t minArea = -1;
        /// true 면 밝은 쪽을 전경으로.
        bool invert = false;
        /// 곡선 맞춤 허용 오차(픽셀, 표본점과 곡선의 거리). 음수면 0.2 + 0.6 × smooth.
        float fitTolerance = -1;
        /// 모서리 문턱 각(도, 꺾이는 각). 이보다 크게 꺾이는 곳은 모서리로 남깁니다. 음수면 30 + 50 × smooth.
        float cornerAngle = -1;
        /// 맞춤 전 경로 다듬기 횟수(표본점 이웃 평균). 음수면 round(4 × smooth).
        int32_t smoothPasses = -1;
        /// 출력 곡선 꼴: CUBIC(3차 베지어) / QUAD(2차 — TrueType 에 바로 넣을 수 있음) / LINE(맞춤 없이 원 픽셀 계단 다각형).
        /// CUBIC·QUAD 에서도 곧은 구간은 LINE 으로 냅니다.
        SegmentKind curve = SegmentKind::CUBIC;
    };

    struct TracePoint {
        float x = 0;
        float y = 0;
    };

    /// 윤곽 구간 하나(시작점은 앞 구간의 end, 첫 구간은 윤곽의 start).
    struct TraceSegment {
        SegmentKind kind = SegmentKind::LINE;
        TracePoint c1;
        TracePoint c2;
        TracePoint end;
    };

    /// 닫힌 윤곽 하나. 마지막 구간의 end 는 start 와 같습니다.
    struct TraceContour {
        TracePoint start;
        Array<TraceSegment> segments;
        /// 원래 픽셀 다각형의 부호 면적(바깥 +, 구멍 −).
        double area = 0;
        bool hole = false;
    };

    /// 따기 결과. 좌표는 원본 픽셀 단위(왼쪽 위 모서리 0,0).
    struct TraceResult {
        uint32_t width = 0;
        uint32_t height = 0;
        /// 실제로 쓴 문턱(자동이면 Otsu 가 고른 값).
        int32_t threshold = 0;
        Array<TraceContour> contours;

        /// SVG 문서를 out 에 씁니다(덮어씀). viewBox 는 원본 픽셀, 좌표는 소수 둘째 자리까지, 같은 결과는 같은 바이트.
        void writeSvg(String* out) const;

        /// 윤곽을 outWidth × outHeight 비트맵으로 다시 그립니다(원본 크기에서 가로·세로 따로 늘림). coverage 는 픽셀마다 덮인 면적
        /// 0~255(정확 면적 — 곡선은 출력 픽셀 0.01 안으로 꺾은선으로 펴고 그 다각형의 면적을 셈, 위 행부터, 덮어씀).
        /// 크기가 0 이거나 너무 크면 false.
        bool rasterize(uint32_t outWidth, uint32_t outHeight, Array<uint8_t>* coverage) const;

        /// 윤곽을 꺾은선 다각형으로 폅니다(원본 픽셀 단위, 미리보기·삼각화용). tolerance 는 현이 곡선에서 떨어지는 최대 깊이(픽셀, 0 보다 큼).
        /// points 에 윤곽마다 꼭짓점을 이어 붙이고(닫는 점 — start 와 같은 끝 — 은 넣지 않음), contourEnds 에 윤곽마다 끝 다음 첨자를 둡니다
        /// (윤곽 i 는 [i == 0 ? 0 : contourEnds[i − 1], contourEnds[i])). 둘 다 덮어씀. 윤곽 방향·순서는 contours 와 같습니다.
        void flatten(float tolerance, Array<TracePoint>* points, Array<uint32_t>* contourEnds) const;
        /// 윤곽 [first, first + count) 만 폅니다(contours 끝에서 잘림, 나머지는 위와 같고 contourEnds 는 이 범위 안 차례 — 나눠 따는 동안 새로 맞춘
        /// 윤곽만 펼 때, spec-43 VT2 미리보기).
        void flatten(float tolerance, uint32_t first, uint32_t count, Array<TracePoint>* points, Array<uint32_t>* contourEnds) const;
    };

    /// 비트맵을 윤곽으로 땁니다. 안쪽 작업 버퍼를 다음 호출에 다시 씁니다(매개변수를 바꿔 가며 다시 딸 때 할당을 줄임).
    ///
    /// 한 번에(trace) 또는 나눠서(begin → step … → done) 땁니다. 나눠 따기는 단계 밝기 → 가르기 → 윤곽 걷기 → 맞춤 차례이고
    /// 일 한 단위는 줄 몇 개(밝기·가르기)·줄 하나(걷기)·윤곽 하나(맞춤)입니다. 두 길의 결과는 같은 바이트입니다.
    class VectorTracer {
    public:
        /// rgba 는 width × height × 4 바이트(행 패딩 없음, 위 행부터). 크기가 0 이거나 너무 크면 false. 남긴 단계를 쓰지 않습니다(reset 뒤 끝까지).
        bool trace(const uint8_t* rgba, uint32_t width, uint32_t height, const TraceParams& params, TraceResult* out);

        /// 나눠 따기를 시작합니다(하던 것은 버림). out 은 지우고 맞춘 윤곽을 차례로 덧붙이며, done 이 될 때까지 rgba·out 을 그대로 두어야 합니다.
        /// 앞서 같은 rgba 포인터·크기로 begin 했으면 바뀌지 않은 단계를 다시 씁니다 — 뒤집기가 바뀌면 밝기부터, 문턱(자동이면 Otsu 값)이
        /// 바뀌면 가르기부터, 나머지(매끄러움·최소 면적·맞춤·모서리·다듬기·곡선 꼴)만 바뀌면 맞춤부터. 안 끝난 단계는 멈춘 자리에서 잇습니다.
        /// 그림 내용만 바꿨으면(같은 포인터) 먼저 reset. 크기가 0 이거나 너무 크면 false(done 이 됨).
        bool begin(const uint8_t* rgba, uint32_t width, uint32_t height, const TraceParams& params, TraceResult* out);
        /// 일을 budgetMicros 마이크로초만큼(단위 사이에서 시간을 봄, 0 이면 한 단위만) 합니다. 실패(윤곽이 닫히지 않음 등 — 알림)면 false 이고 done 이 됨.
        bool step(uint32_t budgetMicros);
        /// 끝났는지(성공·실패 모두, begin 전에도 true).
        bool done() const noexcept { return stage_ == Stage::DONE || stage_ == Stage::IDLE; }
        /// 남긴 단계를 모두 버립니다(다음 begin 은 밝기부터).
        void reset() noexcept;

    private:
        enum class Stage : uint8_t { IDLE, LUMA, MASK, WALK, FIT, DONE };
        Stage stage_ = Stage::IDLE;
        /// 단계마다 끝났는지(남긴 것을 다시 쓸 수 있는지).
        bool lumaDone_ = false;
        bool maskDone_ = false;
        bool walkDone_ = false;
        /// 지금 일의 입력·출력.
        const uint8_t* rgba_ = nullptr;
        uint32_t width_ = 0;
        uint32_t height_ = 0;
        TraceParams params_;
        TraceResult* out_ = nullptr;
        /// 밝기를 만든 뒤집기, 가르기에 쓴 문턱.
        bool lumaInvert_ = false;
        int32_t maskThreshold_ = 0;
        /// 밝기 히스토그램의 Otsu 문턱(자동 문턱일 때 씀).
        int32_t otsu_ = 0;
        /// 밝기·가르기·걷기 단계의 다음 줄, 맞춤 단계의 다음 걸음.
        uint32_t row_ = 0;
        uint32_t walkIndex_ = 0;
        uint32_t histogram_[256] = {};
        /// 걸은 윤곽(모든 윤곽의 꼭짓점 x, y 를 이어 둠)과 윤곽마다 끝 다음 첨자(int32 두 개를 하나로 셈), 부호 면적.
        Array<int32_t> walks_;
        Array<uint32_t> walkEnds_;
        Array<double> walkArea_;

        /// 전경 1·배경 0, (width+2) × (height+2) — 테두리 한 칸은 늘 배경이라 이웃을 볼 때 범위 검사가 없습니다.
        Array<uint8_t> mask_;
        /// 밝기(알파를 흰 바탕에 얹음), mask_ 와 같은 꼴. 테두리는 배경 쪽 끝값(뒤집지 않으면 255, 뒤집으면 0).
        Array<uint8_t> lum_;
        /// 계단 줄마다 픽셀 아래 옮김(법선 쪽, −0.5 ~ 0.5 픽셀).
        Array<double> runOff_;
        /// 꼭짓점마다 이미 지나간 나가는 방향 비트(1 오른쪽·2 아래·4 왼쪽·8 위), (width+1) × (height+1).
        Array<uint8_t> visited_;
        /// 윤곽 하나를 걷는 동안의 꼭짓점(정수 좌표).
        Array<int32_t> walk_;

        // 곡선 맞춤(윤곽 하나) 작업 버퍼.
        /// 맞춤 구간 하나: 표본 first~last, 양 끝 단위 접선(t1 은 앞으로, t2 는 끝에서 뒤로).
        struct FitSpan {
            uint32_t first;
            uint32_t last;
            double t1x, t1y, t2x, t2y;
        };
        /// 표본점(x, y 짝) — 계단 한 줄의 가운데점과 긴 두 줄 사이 계단 모서리. 모서리를 찾아 바로잡고 첫 모서리에서 시작하도록 돌려
        /// rot_ 에(끝에 첫 점을 한 번 더) 둔 뒤 그 자리에서 다듬습니다(tmp_ 는 다듬기 버퍼).
        Array<double> pts_;
        Array<double> tmp_;
        Array<double> rot_;
        /// 표본점마다(pts_ 순서): 꺾이는 각(도), 모서리인지.
        Array<double> angle_;
        Array<uint8_t> corner_;
        /// 모서리 자리를 바로잡으며 버린(모서리를 깎던) 점, 돌린 순서(rot_)의 모서리 표시.
        Array<uint8_t> drop_;
        Array<uint8_t> rotCorner_;
        /// 맞춤 매개변수(구간 안 표본마다 0~1).
        Array<double> u_;
        Array<FitSpan> stack_;
    };
}

#endif
