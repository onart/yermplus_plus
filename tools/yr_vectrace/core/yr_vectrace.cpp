#include "yr_vectrace.h"

#include "yr_log.h"
#include "yr_string.h"
#include "yr_time.h"

#include <cmath>
#include <cstring>

namespace {
    /// SVG 경로 글을 쌓는 것. 수는 소수 둘째 자리에서 반올림한 정수(×100)로 바꿔 직접 씁니다 —
    /// printf 의 로캘·반올림에 매이지 않아 같은 결과는 같은 바이트이고, 끝의 0 과 점은 뺍니다.
    struct SvgOut {
        yr::String* s;

        void num(float v) {
            long long q = std::llround(double(v) * 100.0);
            char buf[32];
            int n = 0;
            if(q < 0) { buf[n++] = '-'; q = -q; }
            char digits[24];
            int d = 0;
            long long whole = q / 100;
            do { digits[d++] = char('0' + whole % 10); whole /= 10; } while(whole != 0);
            while(d > 0) { buf[n++] = digits[--d]; }
            const int frac = int(q % 100);
            if(frac != 0) {
                buf[n++] = '.';
                buf[n++] = char('0' + frac / 10);
                if(frac % 10 != 0) { buf[n++] = char('0' + frac % 10); }
            }
            s->append(buf, size_t(n));
        }

        /// 명령 글자 뒤에 점 하나("L1 2"), 같은 명령의 다음 점이면 cmd 를 0 으로(" 1 2").
        void point(char cmd, yr::TracePoint p) {
            if(cmd != 0) { s->append(&cmd, 1); }
            else { s->append(" ", 1); }
            num(p.x);
            s->append(" ", 1);
            num(p.y);
        }
    };
}

namespace yr {
    void VectorTracer::reset() noexcept {
        stage_ = Stage::IDLE;
        lumaDone_ = false;
        maskDone_ = false;
        walkDone_ = false;
        rgba_ = nullptr;
        width_ = 0;
        height_ = 0;
        out_ = nullptr;
        row_ = 0;
        walkIndex_ = 0;
    }

    bool VectorTracer::trace(const uint8_t* rgba, uint32_t width, uint32_t height, const TraceParams& params, TraceResult* out) {
        reset();
        if(!begin(rgba, width, height, params, out)) { return false; }
        while(!done()) {
            if(!step(UINT32_MAX)) { return false; }
        }
        return true;
    }

    bool VectorTracer::begin(const uint8_t* rgba, uint32_t width, uint32_t height, const TraceParams& params, TraceResult* out) {
        out->width = width;
        out->height = height;
        out->threshold = 0;
        out->contours.clear();
        if(rgba == nullptr || width == 0 || height == 0) {
            LOGWITH("빈 비트맵:", width, 'x', height);
            reset();
            return false;
        }
        // 꼭짓점 좌표를 int32 로, 꼭짓점 수(×방향 비트)를 size_t 로 다룹니다. 2^14 = 16384 변, 2^28 픽셀까지.
        if(width > 16384 || height > 16384 || uint64_t(width) * height > (uint64_t(1) << 28)) {
            LOGWITH("비트맵이 너무 큼:", width, 'x', height);
            reset();
            return false;
        }
        const bool keepLuma = stage_ != Stage::IDLE && rgba == rgba_ && width == width_ && height == height_ && params.invert == lumaInvert_;
        rgba_ = rgba;
        width_ = width;
        height_ = height;
        params_ = params;
        out_ = out;
        if(!keepLuma) {
            // 밝기부터. lum_ 테두리 한 칸은 배경 쪽 끝값, mask_ 테두리는 늘 0(가르기는 안쪽만 씀).
            lumaDone_ = false;
            maskDone_ = false;
            walkDone_ = false;
            lumaInvert_ = params.invert;
            stage_ = Stage::LUMA;
            row_ = 0;
            std::memset(histogram_, 0, sizeof(histogram_));
            const size_t stride = size_t(width) + 2;
            mask_.clear();
            mask_.resize(stride * (size_t(height) + 2), uint8_t(0));
            lum_.clear();
            lum_.resize(stride * (size_t(height) + 2), uint8_t(params.invert ? 0 : 255));
            return true;
        }
        if(!lumaDone_) { return true; }   // 밝기 단계를 멈춘 줄에서 잇습니다.
        int32_t threshold = params.threshold >= 0 ? params.threshold : otsu_;
        if(threshold > 256) { threshold = 256; }
        out->threshold = threshold;
        if(threshold != maskThreshold_) {
            maskDone_ = false;
            walkDone_ = false;
            maskThreshold_ = threshold;
            stage_ = Stage::MASK;
            row_ = 0;
        }
        else if(walkDone_) {
            stage_ = Stage::FIT;
            walkIndex_ = 0;
        }
        // 그 밖(가르기·걷기가 안 끝남)은 멈춘 자리에서 잇습니다.
        return true;
    }

    bool VectorTracer::step(uint32_t budgetMicros) {
        if(done()) { return true; }
        const TimePoint startTime = TimePoint::now();
        uint32_t units = 0;
        // 단위 사이에서: 한 단위라도 했고 예산이 다 됐으면(0 이면 한 단위로 끝) 멈춥니다.
        const auto spent = [&]() {
            if(units == 0) { return false; }
            if(budgetMicros == 0) { return true; }
            return (TimePoint::now() - startTime).nanoseconds() >= int64_t(budgetMicros) * 1000;
        };
        const uint8_t* rgba = rgba_;
        const uint32_t width = width_;
        const uint32_t height = height_;
        const TraceParams& params = params_;
        TraceResult* out = out_;
        const size_t pixelCount = size_t(width) * height;
        const size_t stride = size_t(width) + 2;
        // 밝기·가르기는 이만큼의 줄이 한 단위.
        const uint32_t rowsPerUnit = 16;

        // ---------------------------------------------------------------- 밝기·문턱
        // 밝기 = (299 R + 587 G + 114 B) / 1000, 알파는 흰 바탕에 얹음. lum_ 에 두고(테두리 한 칸은 배경 쪽 끝값) 문턱을 정한 뒤 mask_ 를 0/1 로.
        // lum_ 은 윤곽 표본을 픽셀 아래 자리까지 옮길 때 다시 씁니다(아래 「표본점」).
        if(stage_ == Stage::LUMA) {
            uint32_t* histogram = histogram_;
            while(row_ < height) {
                if(spent()) { return true; }
                ++units;
                const uint32_t rowEnd = height - row_ > rowsPerUnit ? row_ + rowsPerUnit : height;
                for(uint32_t y = row_; y < rowEnd; ++y) {
                    const uint8_t* src = rgba + size_t(y) * width * 4;
                    uint8_t* dst = lum_.data() + (size_t(y) + 1) * stride + 1;
                    for(uint32_t x = 0; x < width; ++x) {
                        const uint32_t lum = (299u * src[0] + 587u * src[1] + 114u * src[2] + 500u) / 1000u;
                        const uint32_t a = src[3];
                        const uint32_t onWhite = (lum * a + 255u * (255u - a) + 127u) / 255u;
                        dst[x] = uint8_t(onWhite);
                        ++histogram[onWhite];
                        src += 4;
                    }
                }
                row_ = rowEnd;
            }
            int32_t threshold = 128;
            {
                // Otsu: 두 무리(어두운 쪽 < t ≤ 밝은 쪽)의 무리 사이 분산이 가장 큰 t. 같은 값이 이어지면(가운데가 빈 히스토그램 —
                // 흑백 두 값만 있는 그림 등) 그 평지의 가운데를 고릅니다(끝을 고르면 안티에일리어싱 가장자리가 한쪽으로 쏠림).
                double sumAll = 0;
                for(int i = 0; i < 256; ++i) { sumAll += double(i) * histogram[i]; }
                double sumDark = 0;
                double countDark = 0;
                double best = -1;
                int32_t bestLast = 128;
                threshold = 128;
                for(int t = 1; t < 256; ++t) {
                    countDark += histogram[t - 1];
                    sumDark += double(t - 1) * histogram[t - 1];
                    const double countLight = double(pixelCount) - countDark;
                    if(countDark == 0 || countLight == 0) { continue; }
                    const double meanDark = sumDark / countDark;
                    const double meanLight = (sumAll - sumDark) / countLight;
                    const double between = countDark * countLight * (meanDark - meanLight) * (meanDark - meanLight);
                    if(between > best) {
                        best = between;
                        threshold = t;
                        bestLast = t;
                    }
                    else if(between == best) { bestLast = t; }
                }
                threshold = (threshold + bestLast + 1) / 2;
            }
            otsu_ = threshold;
            threshold = params.threshold >= 0 ? params.threshold : otsu_;
            if(threshold > 256) { threshold = 256; }
            out->threshold = threshold;
            maskThreshold_ = threshold;
            lumaDone_ = true;
            stage_ = Stage::MASK;
            row_ = 0;
        }

        const uint32_t cut = uint32_t(maskThreshold_);
        if(stage_ == Stage::MASK) {
            const uint8_t fgDark = params.invert ? 0 : 1;
            while(row_ < height) {
                if(spent()) { return true; }
                ++units;
                const uint32_t rowEnd = height - row_ > rowsPerUnit ? row_ + rowsPerUnit : height;
                for(uint32_t y = row_; y < rowEnd; ++y) {
                    const uint8_t* src = lum_.data() + (size_t(y) + 1) * stride + 1;
                    uint8_t* row = mask_.data() + (size_t(y) + 1) * stride + 1;
                    for(uint32_t x = 0; x < width; ++x) {
                        row[x] = src[x] < cut ? fgDark : uint8_t(1 - fgDark);
                    }
                }
                row_ = rowEnd;
            }
            maskDone_ = true;
            visited_.clear();
            visited_.resize((size_t(width) + 1) * (size_t(height) + 1), uint8_t(0));
            walks_.clear();
            walkEnds_.clear();
            walkArea_.clear();
            stage_ = Stage::WALK;
            row_ = 0;
        }

        // 세부 값: 음수면 매끄러움에서.
        const double s = params.smooth < 0 ? 0.0 : (params.smooth > 1 ? 1.0 : double(params.smooth));
        const double minArea = params.minArea >= 0 ? double(params.minArea) : s * s * 64.0;
        const double fitTol = params.fitTolerance >= 0 ? double(params.fitTolerance) : 0.2 + 0.6 * s;
        const double cornerDeg = params.cornerAngle >= 0 ? double(params.cornerAngle) : 30.0 + 50.0 * s;
        const int32_t passes = params.smoothPasses >= 0 ? params.smoothPasses : int32_t(s * 4.0 + 0.5);
        // 곧은 구간 판정(모서리 사이 표본이 현에서 이만큼 안이면 LINE)과 3차 → 2차 나누기 허용 오차.
        // 문턱으로 자른 곧은 가장자리의 계단 가운데점은 이상적인 선에서 ±0.5 픽셀 안팎 흔들리므로 0.75 아래로는 곧은 변을 못 알아봅니다.
        const double lineTol = fitTol > 0.75 ? fitTol : 0.75;
        const double quadTol = fitTol * 0.25 < 0.05 ? 0.05 : fitTol * 0.25;
        // 접선·꺾임 각을 볼 때 앞뒤로 보는 호 길이(픽셀). 계단 가운데점의 들쭉날쭉을 넘을 만큼.
        const double window = 2.0;
        // 이 길이 이상인 두 계단 줄 사이의 모서리는 진짜 모서리 후보로 남깁니다(짧은 줄은 비스듬한 선의 계단).
        const int32_t keepRun = 3;
        // 다듬기 전 꺾은선을 나누는 최대 간격(픽셀).
        const double resampleStep = 1.0;
        // 곡선 가운데(나눈 점·모서리 없는 고리의 첫 점)의 접선은 앞뒤 대칭인 두 점으로 잽니다 — 원에서는 창이 커도 치우침이 없고
        // 표본의 들쭉날쭉(±0.2~0.3 픽셀)이 만드는 각 오차는 창에 반비례.
        const double tangentWindow = 4.0;

        // ---------------------------------------------------------------- 윤곽 추적
        // 꼭짓점 (vx, vy) 둘레 픽셀: NW (vx-1, vy-1)·NE (vx, vy-1)·SW (vx-1, vy)·SE (vx, vy). mask_ 에서는 각각 +1 씩 밀린 자리.
        // 방향 0 오른쪽·1 아래·2 왼쪽·3 위(시계 방향 순). 늘 전경을 오른쪽에 두고 걷습니다.
        // 앞 왼쪽(AL)·앞 오른쪽(AR) 픽셀: 오른쪽 NE·SE, 아래 SE·SW, 왼쪽 SW·NW, 위 NW·NE.
        //   AL 배경·AR 전경 → 곧장, 둘 다 배경 → 오른쪽으로 꺾음, 둘 다 전경 → 왼쪽으로, AL 전경·AR 배경(대각) → 왼쪽(전경 8-연결).
        // 모든 닫힌 윤곽에는 오른쪽으로 가는 변(= 위가 배경인 전경 픽셀의 윗변)이 있으므로 그것만 훑어 시작점을 찾습니다.
        // 걷기 단계는 윤곽을 꼭짓점째 walks_ 에 남기고(줄 하나가 한 단위), 맞춤 단계가 그것을 차례로 맞춥니다(윤곽 하나가 한 단위) —
        // 맞춤에만 쓰는 매개변수가 바뀌면 걷기를 다시 하지 않습니다.
        const size_t vstride = size_t(width) + 1;
        const int32_t dxs[4] = { 1, 0, -1, 0 };
        const int32_t dys[4] = { 0, 1, 0, -1 };
        const uint8_t* mk = mask_.data();
        const size_t edgeLimit = pixelCount * 4 + 4;

        if(stage_ == Stage::WALK) {
            while(row_ < height) {
                if(spent()) { return true; }
                ++units;
                const uint32_t sy = row_++;
                for(uint32_t sx = 0; sx < width; ++sx) {
                    const size_t mi = (size_t(sy) + 1) * stride + sx + 1;
                    if(mk[mi] == 0 || mk[mi - stride] != 0) { continue; }
                    if((visited_[size_t(sy) * vstride + sx] & 1u) != 0) { continue; }

                    walk_.clear();
                    int32_t vx = int32_t(sx);
                    int32_t vy = int32_t(sy);
                    int dir = 0;
                    size_t steps = 0;
                    for(;;) {
                        visited_[size_t(vy) * vstride + size_t(vx)] |= uint8_t(1u << dir);
                        vx += dxs[dir];
                        vy += dys[dir];
                        const size_t c = (size_t(vy) + 1) * stride + size_t(vx) + 1;   // SE 의 mask_ 자리
                        const uint8_t nw = mk[c - stride - 1];
                        const uint8_t ne = mk[c - stride];
                        const uint8_t sw = mk[c - 1];
                        const uint8_t se = mk[c];
                        uint8_t al = 0;
                        uint8_t ar = 0;
                        if(dir == 0) { al = ne; ar = se; }
                        else if(dir == 1) { al = se; ar = sw; }
                        else if(dir == 2) { al = sw; ar = nw; }
                        else if(dir == 3) { al = nw; ar = ne; }
                        int next = dir;
                        if(al == 0 && ar == 0) { next = (dir + 1) & 3; }
                        else if(al != 0) { next = (dir + 3) & 3; }
                        if(next != dir) {
                            walk_.pushBack(vx);
                            walk_.pushBack(vy);
                        }
                        dir = next;
                        if(vx == int32_t(sx) && vy == int32_t(sy) && dir == 0) { break; }
                        if(++steps > edgeLimit) {
                            YR_DEBUG_ALERT("윤곽이 닫히지 않음:", sx, sy);
                            reset();
                            return false;
                        }
                    }

                    // 부호 면적(신발끈, 정수라 정확). 바깥 +, 구멍 −.
                    const size_t corners = walk_.size() / 2;
                    int64_t twiceArea = 0;
                    for(size_t i = 0; i < corners; ++i) {
                        const size_t j = i + 1 == corners ? 0 : i + 1;
                        twiceArea += int64_t(walk_[i * 2]) * walk_[j * 2 + 1] - int64_t(walk_[j * 2]) * walk_[i * 2 + 1];
                    }
                    const double area = double(twiceArea) * 0.5;
                    walkArea_.pushBack(area);
                    for(size_t i = 0; i < corners * 2; ++i) { walks_.pushBack(walk_[i]); }
                    walkEnds_.pushBack(uint32_t(walks_.size() / 2));
                }
            }
            walkDone_ = true;
            stage_ = Stage::FIT;
            walkIndex_ = 0;
        }

        if(stage_ == Stage::FIT) {
            const uint32_t walkCount = uint32_t(walkEnds_.size());
            while(walkIndex_ < walkCount) {
                if(spent()) { return true; }
                ++units;
                const uint32_t wi = walkIndex_++;
                const uint32_t w0 = wi == 0 ? 0 : walkEnds_[wi - 1];
                const int32_t* wv = walks_.data() + size_t(w0) * 2;
                const size_t corners = walkEnds_[wi] - w0;
                const double area = walkArea_[wi];
                if((area < 0 ? -area : area) < minArea) { continue; }

                TraceContour& contour = out->contours.emplaceBack();
                contour.area = area;
                contour.hole = area < 0;
                if(params.curve == SegmentKind::LINE) {
                    contour.start.x = float(wv[0]);
                    contour.start.y = float(wv[1]);
                    contour.segments.reserve(corners);
                    for(size_t i = 1; i <= corners; ++i) {
                        const size_t k = i == corners ? 0 : i;
                        TraceSegment& seg = contour.segments.emplaceBack();
                        seg.kind = SegmentKind::LINE;
                        seg.end.x = float(wv[k * 2]);
                        seg.end.y = float(wv[k * 2 + 1]);
                    }
                    continue;
                }

                // ---------------------------------------------------- 표본점
                // 계단 줄(모서리 i → i+1)마다 가운데점 하나. 비스듬한 경계의 계단은 가운데점이 실제 경계에 놓입니다.
                // 앞뒤 줄이 모두 keepRun 이상인 계단 모서리는 그 점도 넣습니다(축에 맞은 직각 모서리가 가운데점 사이에서 깎이지 않게).
                // 픽셀 아래 자리: 계단 줄의 단위 변마다 양쪽 픽셀(배경 B·전경 F)의 밝기를 직선으로 이어 문턱 경계(cut − 0.5 — 전경 ≤ cut − 1,
                // 배경 ≥ cut)를 지나는 자리를 찾고, 그 자리와 픽셀 경계의 차(−0.5 ~ 0.5)를 줄마다 평균해 줄을 법선 쪽으로 옮깁니다.
                // 안티에일리어싱·스캔 회색 가장자리에서 문턱 자르기의 ±0.5 픽셀 오차를 걷어 냄. 두 값(0·255)만 있는 그림은 옮김이 0.
                // 줄 i 의 방향 u, 오른쪽 법선 n = (−uy, ux) 가 전경 쪽. 변의 시작 꼭짓점 V 에서 F = floor(V + (u + n) / 2), B = floor(V + (u − n) / 2).
                runOff_.resize(corners);
                const double level = double(cut) - 0.5;
                const uint8_t* lum = lum_.data();
                for(size_t i = 0; i < corners; ++i) {
                    const size_t in = i + 1 == corners ? 0 : i + 1;
                    const int32_t x0 = wv[i * 2];
                    const int32_t y0 = wv[i * 2 + 1];
                    const int32_t ddx = wv[in * 2] - x0;
                    const int32_t ddy = wv[in * 2 + 1] - y0;
                    const int32_t ux = ddx > 0 ? 1 : (ddx < 0 ? -1 : 0);
                    const int32_t uy = ddy > 0 ? 1 : (ddy < 0 ? -1 : 0);
                    const int32_t len = (ddx < 0 ? -ddx : ddx) + (ddy < 0 ? -ddy : ddy);
                    const int32_t nx = -uy;
                    const int32_t ny = ux;
                    const int32_t fOffX = ux + nx < 0 ? -1 : 0;
                    const int32_t fOffY = uy + ny < 0 ? -1 : 0;
                    const int32_t bOffX = ux - nx < 0 ? -1 : 0;
                    const int32_t bOffY = uy - ny < 0 ? -1 : 0;
                    double sum = 0;
                    for(int32_t k = 0; k < len; ++k) {
                        const int32_t edgeX = x0 + ux * k;
                        const int32_t edgeY = y0 + uy * k;
                        const double lf = lum[size_t(edgeY + fOffY + 1) * stride + size_t(edgeX + fOffX + 1)];
                        const double lb = lum[size_t(edgeY + bOffY + 1) * stride + size_t(edgeX + bOffX + 1)];
                        double f = lb != lf ? (lb - level) / (lb - lf) : 0.5;
                        f = f < 0 ? 0 : (f > 1 ? 1 : f);
                        sum += f - 0.5;
                    }
                    runOff_[i] = len > 0 ? sum / double(len) : 0.0;
                }
                pts_.clear();
                for(size_t i = 0; i < corners; ++i) {
                    const size_t ip = i == 0 ? corners - 1 : i - 1;
                    const size_t in = i + 1 == corners ? 0 : i + 1;
                    const int32_t x = wv[i * 2];
                    const int32_t y = wv[i * 2 + 1];
                    const int32_t prevDx = x - wv[ip * 2];
                    const int32_t prevDy = y - wv[ip * 2 + 1];
                    const int32_t nextDx = wv[in * 2] - x;
                    const int32_t nextDy = wv[in * 2 + 1] - y;
                    const int32_t absPrev = (prevDx < 0 ? -prevDx : prevDx) + (prevDy < 0 ? -prevDy : prevDy);
                    const int32_t absNext = (nextDx < 0 ? -nextDx : nextDx) + (nextDy < 0 ? -nextDy : nextDy);
                    // 법선(단위): 앞 줄 (−uy, ux), 이 줄 (−uy, ux).
                    const double pnx = -double(prevDy) / double(absPrev);
                    const double pny = double(prevDx) / double(absPrev);
                    const double cnx = -double(nextDy) / double(absNext);
                    const double cny = double(nextDx) / double(absNext);
                    // 긴 줄 A 가 짧은 줄 B 와 만나는 꼭짓점도, B 건너편의 같은 축 줄 C 가 B 보다 길지 않고(계단이 A 축에서 45° 넘게 꺾여 나감)
                    // A 가 C 보다 훨씬 길면(≥ 3C + keepRun) 넣습니다 — 곧은 변이 곡선·비탈과 만나는 모서리(D 꼴의 곧은 변 끝, 삼각형 밑변 끝).
                    // 비탈 계단(4·1·3·1…)과 원의 꼭대기(평평한 줄 다음 1·3…)는 C > B 라 해당 없음.
                    const size_t ipp = ip == 0 ? corners - 1 : ip - 1;
                    const size_t inn = in + 1 == corners ? 0 : in + 1;
                    const int32_t beforeDx = wv[ip * 2] - wv[ipp * 2];
                    const int32_t beforeDy = wv[ip * 2 + 1] - wv[ipp * 2 + 1];
                    const int32_t afterDx = wv[inn * 2] - wv[in * 2];
                    const int32_t afterDy = wv[inn * 2 + 1] - wv[in * 2 + 1];
                    const int32_t absBefore = (beforeDx < 0 ? -beforeDx : beforeDx) + (beforeDy < 0 ? -beforeDy : beforeDy);
                    const int32_t absAfter = (afterDx < 0 ? -afterDx : afterDx) + (afterDy < 0 ? -afterDy : afterDy);
                    const bool longShort = absPrev >= keepRun && absNext < keepRun && absAfter <= absNext && absPrev >= 3 * absAfter + keepRun;
                    const bool shortLong = absNext >= keepRun && absPrev < keepRun && absBefore <= absPrev && absNext >= 3 * absBefore + keepRun;
                    if((absPrev >= keepRun && absNext >= keepRun) || longShort || shortLong) {
                        pts_.pushBack(double(x) + pnx * runOff_[ip] + cnx * runOff_[i]);
                        pts_.pushBack(double(y) + pny * runOff_[ip] + cny * runOff_[i]);
                    }
                    pts_.pushBack((double(x) + wv[in * 2]) * 0.5 + cnx * runOff_[i]);
                    pts_.pushBack((double(y) + wv[in * 2 + 1]) * 0.5 + cny * runOff_[i]);
                }
                const size_t n = pts_.size() / 2;

                // ---------------------------------------------------- 모서리
                // 점마다 앞뒤로 호 길이 window 이상 떨어진 점(반 바퀴까지)을 보고 꺾이는 각을 잽니다.
                angle_.resize(n);
                tmp_.resize(n);   // 가까운 각(봉우리 자리 고르기용, 다듬기 전까지 빌려 씀)
                for(size_t i = 0; i < n; ++i) {
                    const double px = pts_[i * 2];
                    const double py = pts_[i * 2 + 1];
                    size_t b = i;
                    double run = 0;
                    for(size_t step = 0; step < n / 2 && run < window; ++step) {
                        const size_t nb = b == 0 ? n - 1 : b - 1;
                        const double ddx = pts_[b * 2] - pts_[nb * 2];
                        const double ddy = pts_[b * 2 + 1] - pts_[nb * 2 + 1];
                        run += std::sqrt(ddx * ddx + ddy * ddy);
                        b = nb;
                    }
                    size_t f = i;
                    run = 0;
                    for(size_t step = 0; step < n / 2 && run < window; ++step) {
                        const size_t nf = f + 1 == n ? 0 : f + 1;
                        const double ddx = pts_[nf * 2] - pts_[f * 2];
                        const double ddy = pts_[nf * 2 + 1] - pts_[f * 2 + 1];
                        run += std::sqrt(ddx * ddx + ddy * ddy);
                        f = nf;
                    }
                    const double ax = px - pts_[b * 2];
                    const double ay = py - pts_[b * 2 + 1];
                    const double cx = pts_[f * 2] - px;
                    const double cy = pts_[f * 2 + 1] - py;
                    const double turn = std::atan2(ax * cy - ay * cx, ax * cx + ay * cy);
                    double deg = (turn < 0 ? -turn : turn) * (180.0 / 3.14159265358979323846);
                    tmp_[i] = deg;

                    // 먼 각: 꼭짓점 둘레(window 안)를 건너뛰고 앞뒤 window ~ 3 × window 의 두 현이 이루는 각에서, 그 바깥
                    // 3 × window ~ 5 × window 현과 견준 변의 휨을 뺀 것. 두 값 래스터가 모서리 끝을 1 픽셀 안팎 깎아도 곧은 변 모서리는
                    // 제 각이 나오고, 원은(휨이 고르니) 0. 변이 짧아 옆 모서리가 끼면 휨이 커져 작아지므로 위의 각이 남습니다.
                    size_t far[2][3] = { { b, b, b }, { f, f, f } };   // [뒤·앞][window · 3 × window · 5 × window 자리]
                    bool farOk = true;
                    for(int side = 0; side < 2 && farOk; ++side) {
                        size_t j = far[side][0];
                        double arc = 0;
                        for(int lv = 1; lv < 3 && farOk; ++lv) {
                            const double goal = (2.0 * lv) * window;   // 처음 window 에서 2 × window, 4 × window 더
                            size_t step = 0;
                            while(arc < goal && step < n / 2) {
                                const size_t nj = side == 0 ? (j == 0 ? n - 1 : j - 1) : (j + 1 == n ? 0 : j + 1);
                                const double ddx = pts_[nj * 2] - pts_[j * 2];
                                const double ddy = pts_[nj * 2 + 1] - pts_[j * 2 + 1];
                                arc += std::sqrt(ddx * ddx + ddy * ddy);
                                j = nj;
                                ++step;
                            }
                            if(arc < goal || j == i) { farOk = false; }
                            far[side][lv] = j;
                        }
                    }
                    if(farOk) {
                        // 현: 뒤 바깥(B3 → B2), 뒤 안(B2 → B1), 앞 안(F1 → F2), 앞 바깥(F2 → F3).
                        double chx[4];
                        double chy[4];
                        const size_t from[4] = { far[0][2], far[0][1], far[1][0], far[1][1] };
                        const size_t to[4] = { far[0][1], far[0][0], far[1][1], far[1][2] };
                        for(int k = 0; k < 4; ++k) {
                            chx[k] = pts_[to[k] * 2] - pts_[from[k] * 2];
                            chy[k] = pts_[to[k] * 2 + 1] - pts_[from[k] * 2 + 1];
                        }
                        const double farTurn = std::atan2(chx[1] * chy[2] - chy[1] * chx[2], chx[1] * chx[2] + chy[1] * chy[2]);
                        const double bendB = std::atan2(chx[0] * chy[1] - chy[0] * chx[1], chx[0] * chx[1] + chy[0] * chy[1]);
                        const double bendF = std::atan2(chx[2] * chy[3] - chy[2] * chx[3], chx[2] * chx[3] + chy[2] * chy[3]);
                        // 크기로 뺌: 곧은 변 위 점의 바깥 현이 옆 모서리를 넘으면 휨만 크고 먼 각은 0 이라 0 아래 → 0.
                        const double rest = (farTurn < 0 ? -farTurn : farTurn) - (bendB < 0 ? -bendB : bendB) - (bendF < 0 ? -bendF : bendF);
                        const double farDeg = rest > 0 ? rest * (180.0 / 3.14159265358979323846) : 0.0;
                        // 꼭짓점 자체도 꺾여 있을 때만(가까운 각 ≥ 0.4 × 먼 각) — 모서리 옆 몇 픽셀의 점(한쪽 현이 모서리를 넘음)은 가까운 각이 거의 0.
                        if(deg >= 0.4 * farDeg) { deg = farDeg > deg ? farDeg : deg; }
                    }
                    angle_[i] = deg;
                }
                // 모서리: 각이 cornerDeg 보다 크고 앞뒤 두 점보다 클 때(같으면 앞의 것만) — 한 모서리가 이웃 점 여럿으로 번지지 않게.
                corner_.resize(n);
                size_t firstCorner = n;
                for(size_t i = 0; i < n; ++i) {
                    corner_[i] = 0;
                    if(angle_[i] <= cornerDeg) { continue; }
                    // 견주는 이웃은 거리 2 × window 안의 모서리 후보(먼 각이 꼭짓점 둘레 그만큼 높게 퍼짐). 견주는 값은 가까운 각 —
                    // 먼 각은 한쪽 변이 원호면 꼭짓점에서 멀어질수록 커져 자리를 밀어내므로, 자리는 가장 날카로운 점으로.
                    const double reachSq = 4.0 * window * window;
                    bool peak = true;
                    for(size_t k = 1; k < n / 2 + 1 && peak; ++k) {
                        const size_t jb = (i + n - k) % n;
                        const double bx = pts_[jb * 2] - pts_[i * 2];
                        const double by = pts_[jb * 2 + 1] - pts_[i * 2 + 1];
                        if(bx * bx + by * by >= reachSq) { break; }
                        if(angle_[jb] > cornerDeg && tmp_[jb] >= tmp_[i]) { peak = false; }
                    }
                    for(size_t k = 1; k < n / 2 + 1 && peak; ++k) {
                        const size_t jf = (i + k) % n;
                        const double fx = pts_[jf * 2] - pts_[i * 2];
                        const double fy = pts_[jf * 2 + 1] - pts_[i * 2 + 1];
                        if(fx * fx + fy * fy >= reachSq) { break; }
                        if(angle_[jf] > cornerDeg && tmp_[jf] > tmp_[i]) { peak = false; }
                    }
                    if(!peak) { continue; }
                    corner_[i] = 1;
                    if(firstCorner == n) { firstCorner = i; }
                }

                // ---------------------------------------------------- 모서리 자리 바로잡기
                // 계단 가운데점은 모서리를 안쪽으로 깎습니다(비스듬한 직각 모서리는 1 픽셀 안팎). 모서리 양쪽 변에서 호 길이 window ~ 4 × window
                // 사이 점들로 직선을 맞추고(주축) 두 직선의 교점으로 모서리를 옮긴 뒤, window 안의 깎인 점들은 버립니다.
                // 두 직선이 20° 안으로 나란하거나 교점이 3 픽셀 넘게 멀면 그대로 둡니다.
                drop_.resize(n);
                for(size_t i = 0; i < n; ++i) { drop_[i] = 0; }
                for(size_t i = 0; i < n; ++i) {
                    if(corner_[i] == 0) { continue; }
                    double mx[2] = { 0, 0 };
                    double my[2] = { 0, 0 };
                    double dirX[2] = { 0, 0 };
                    double dirY[2] = { 0, 0 };
                    bool sideOk[2] = { false, false };
                    for(int side = 0; side < 2; ++side) {
                        double sumX = 0, sumY = 0, sumXX = 0, sumYY = 0, sumXY = 0;
                        int cnt = 0;
                        size_t j = i;
                        double run = 0;
                        for(size_t step = 0; step < n / 2; ++step) {
                            const size_t nj = side == 0 ? (j == 0 ? n - 1 : j - 1) : (j + 1 == n ? 0 : j + 1);
                            const double ddx = pts_[nj * 2] - pts_[j * 2];
                            const double ddy = pts_[nj * 2 + 1] - pts_[j * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            j = nj;
                            if(corner_[j] != 0 || run > 4.0 * window) { break; }
                            if(run < window) { continue; }
                            const double x = pts_[j * 2];
                            const double y = pts_[j * 2 + 1];
                            sumX += x; sumY += y; sumXX += x * x; sumYY += y * y; sumXY += x * y;
                            ++cnt;
                        }
                        if(cnt < 2) { continue; }
                        mx[side] = sumX / cnt;
                        my[side] = sumY / cnt;
                        const double cxx = sumXX / cnt - mx[side] * mx[side];
                        const double cyy = sumYY / cnt - my[side] * my[side];
                        const double cxy = sumXY / cnt - mx[side] * my[side];
                        const double theta = 0.5 * std::atan2(2.0 * cxy, cxx - cyy);
                        dirX[side] = std::cos(theta);
                        dirY[side] = std::sin(theta);
                        sideOk[side] = true;
                    }
                    if(!sideOk[0] || !sideOk[1]) { continue; }
                    const double det = dirX[0] * dirY[1] - dirY[0] * dirX[1];
                    if((det < 0 ? -det : det) < 0.342) { continue; }   // sin 20°
                    const double t = ((mx[1] - mx[0]) * dirY[1] - (my[1] - my[0]) * dirX[1]) / det;
                    const double ix = mx[0] + dirX[0] * t;
                    const double iy = my[0] + dirY[0] * t;
                    const double ox = ix - pts_[i * 2];
                    const double oy = iy - pts_[i * 2 + 1];
                    if(ox * ox + oy * oy > 9.0) { continue; }
                    pts_[i * 2] = ix;
                    pts_[i * 2 + 1] = iy;
                    for(int side = 0; side < 2; ++side) {
                        size_t j = i;
                        double run = 0;
                        for(size_t step = 0; step < n / 2; ++step) {
                            const size_t nj = side == 0 ? (j == 0 ? n - 1 : j - 1) : (j + 1 == n ? 0 : j + 1);
                            const double ddx = pts_[nj * 2] - pts_[j * 2];
                            const double ddy = pts_[nj * 2 + 1] - pts_[j * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            j = nj;
                            if(corner_[j] != 0 || run >= window) { break; }
                            drop_[j] = 1;
                        }
                    }
                }

                // ---------------------------------------------------- 첫 모서리에서 시작하도록 돌림(버린 점은 빼고)
                // rot_ 은 m 점 + 끝에 첫 점을 한 번 더, rotCorner_ 는 그 모서리 표시. 버리고 셋보다 적게 남는 아주 작은 윤곽은 버리지 않음.
                const size_t origin = firstCorner == n ? 0 : firstCorner;
                size_t kept = 0;
                for(size_t k = 0; k < n; ++k) { kept += drop_[k] == 0 ? 1 : 0; }
                const bool useDrop = kept >= 3;
                rot_.clear();
                rotCorner_.clear();
                for(size_t k = 0; k < n; ++k) {
                    const size_t src = (origin + k) % n;
                    if(useDrop && drop_[src] != 0) { continue; }
                    rot_.pushBack(pts_[src * 2]);
                    rot_.pushBack(pts_[src * 2 + 1]);
                    rotCorner_.pushBack(corner_[src]);
                }
                rot_.pushBack(rot_[0]);
                rot_.pushBack(rot_[1]);
                rotCorner_.pushBack(rotCorner_[0]);

                // ---------------------------------------------------- 다듬기 전 촘촘히(다듬을 때만)
                // 이웃 평균은 볼록한 곳을 점 간격² × 곡률 / 4 만큼 안으로 당깁니다. 표본은 계단 줄마다 하나라 긴 줄 자리(두 값 원의
                // 꼭대기·옆구리 — 줄 길이 ≈ 2√r)만 성기고 그 자리만 납작해지므로, 꺾은선의 각 변을 resampleStep 이하 간격으로 나눠 고르게 둡니다.
                if(passes > 0) {
                    tmp_.clear();
                    drop_.clear();
                    const size_t m0 = rotCorner_.size() - 1;
                    for(size_t i = 0; i < m0; ++i) {
                        const double ax = rot_[i * 2];
                        const double ay = rot_[i * 2 + 1];
                        const double ex = rot_[(i + 1) * 2] - ax;
                        const double ey = rot_[(i + 1) * 2 + 1] - ay;
                        tmp_.pushBack(ax);
                        tmp_.pushBack(ay);
                        drop_.pushBack(rotCorner_[i]);
                        const double len = std::sqrt(ex * ex + ey * ey);
                        const size_t pieces = size_t(std::ceil(len / resampleStep));
                        for(size_t k = 1; k < pieces; ++k) {
                            const double t = double(k) / double(pieces);
                            tmp_.pushBack(ax + ex * t);
                            tmp_.pushBack(ay + ey * t);
                            drop_.pushBack(0);
                        }
                    }
                    tmp_.pushBack(tmp_[0]);
                    tmp_.pushBack(tmp_[1]);
                    drop_.pushBack(drop_[0]);
                    rot_.resize(tmp_.size());
                    for(size_t i = 0; i < tmp_.size(); ++i) { rot_[i] = tmp_[i]; }
                    rotCorner_.resize(drop_.size());
                    for(size_t i = 0; i < drop_.size(); ++i) { rotCorner_[i] = drop_[i]; }
                }
                const size_t m = rotCorner_.size() - 1;

                // ---------------------------------------------------- 다듬기
                // 모서리가 아닌 점을 (앞 + 2 × 자신 + 뒤) / 4 로, passes 번(닫힌 고리). 모서리를 찾고 바로잡은 뒤에 하므로
                // 모서리는 고정되고 모서리 둘레의 깎임이 이웃으로 번지지 않습니다.
                tmp_.resize(m * 2);
                for(int32_t pass = 0; pass < passes; ++pass) {
                    for(size_t i = 0; i < m; ++i) {
                        const size_t ip = i == 0 ? m - 1 : i - 1;
                        const size_t in = i + 1 == m ? 0 : i + 1;
                        if(rotCorner_[i] != 0) {
                            tmp_[i * 2] = rot_[i * 2];
                            tmp_[i * 2 + 1] = rot_[i * 2 + 1];
                            continue;
                        }
                        tmp_[i * 2] = (rot_[ip * 2] + 2.0 * rot_[i * 2] + rot_[in * 2]) * 0.25;
                        tmp_[i * 2 + 1] = (rot_[ip * 2 + 1] + 2.0 * rot_[i * 2 + 1] + rot_[in * 2 + 1]) * 0.25;
                    }
                    for(size_t i = 0; i < m * 2; ++i) { rot_[i] = tmp_[i]; }
                }
                rot_[m * 2] = rot_[0];
                rot_[m * 2 + 1] = rot_[1];
                const double* p = rot_.data();
                contour.start.x = float(p[0]);
                contour.start.y = float(p[1]);

                // ---------------------------------------------------- 모서리 사이 구간마다 맞춤
                size_t a = 0;
                while(a < m) {
                    size_t b = a + 1;
                    while(b < m && rotCorner_[b] == 0) { ++b; }
                    // 구간 [a, b] (b == m 이면 끝 = 첫 점).

                    // 곧으면 LINE 하나(모서리가 있을 때만 — 모서리 없는 닫힌 곡선은 늘 맞춤).
                    if(firstCorner != n) {
                        const double ax = p[a * 2];
                        const double ay = p[a * 2 + 1];
                        const double chx = p[b * 2] - ax;
                        const double chy = p[b * 2 + 1] - ay;
                        const double len = std::sqrt(chx * chx + chy * chy);
                        bool straight = len > 0;
                        for(size_t k = a + 1; k < b && straight; ++k) {
                            const double d = ((p[k * 2] - ax) * chy - (p[k * 2 + 1] - ay) * chx) / len;
                            if(d > lineTol || d < -lineTol) { straight = false; }
                        }
                        if(straight) {
                            TraceSegment& seg = contour.segments.emplaceBack();
                            seg.kind = SegmentKind::LINE;
                            seg.end.x = float(p[b * 2]);
                            seg.end.y = float(p[b * 2 + 1]);
                            a = b;
                            continue;
                        }
                    }

                    // 끝 접선: 모서리에서는 구간 안쪽으로 호 길이 window 만큼 간 점 쪽(한쪽만 봄),
                    // 모서리 없는 닫힌 곡선은 첫 점(= 끝 점)의 가운데 접선을 양 끝이 나눠 가져 이음매가 매끄럽게.
                    double t1x = 0;
                    double t1y = 0;
                    double t2x = 0;
                    double t2y = 0;
                    if(firstCorner != n) {
                        size_t j = a;
                        double run = 0;
                        while(j < b && run < window) {
                            const double ddx = p[(j + 1) * 2] - p[j * 2];
                            const double ddy = p[(j + 1) * 2 + 1] - p[j * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            ++j;
                        }
                        t1x = p[j * 2] - p[a * 2];
                        t1y = p[j * 2 + 1] - p[a * 2 + 1];
                        j = b;
                        run = 0;
                        while(j > a && run < window) {
                            const double ddx = p[j * 2] - p[(j - 1) * 2];
                            const double ddy = p[j * 2 + 1] - p[(j - 1) * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            --j;
                        }
                        t2x = p[j * 2] - p[b * 2];
                        t2y = p[j * 2 + 1] - p[b * 2 + 1];
                    }
                    else {
                        size_t f = 0;
                        double run = 0;
                        while(f < m / 2 && run < tangentWindow) {
                            const double ddx = p[(f + 1) * 2] - p[f * 2];
                            const double ddy = p[(f + 1) * 2 + 1] - p[f * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            ++f;
                        }
                        size_t bk = m;
                        run = 0;
                        while(bk > m / 2 && run < tangentWindow) {
                            const double ddx = p[bk * 2] - p[(bk - 1) * 2];
                            const double ddy = p[bk * 2 + 1] - p[(bk - 1) * 2 + 1];
                            run += std::sqrt(ddx * ddx + ddy * ddy);
                            --bk;
                        }
                        t1x = p[f * 2] - p[bk * 2];
                        t1y = p[f * 2 + 1] - p[bk * 2 + 1];
                        t2x = -t1x;
                        t2y = -t1y;
                    }
                    {
                        const double l1 = std::sqrt(t1x * t1x + t1y * t1y);
                        const double l2 = std::sqrt(t2x * t2x + t2y * t2y);
                        if(l1 > 0) { t1x /= l1; t1y /= l1; }
                        if(l2 > 0) { t2x /= l2; t2y /= l2; }
                    }

                    // Schneider 꼴 맞춤(최소제곱 + 뉴턴 다시 매개화, 넘으면 오차 가장 큰 점에서 나눔). 재귀 대신 쌓기(왼쪽부터 내도록 오른쪽을 먼저 넣음).
                    stack_.clear();
                    stack_.pushBack(FitSpan{ uint32_t(a), uint32_t(b), t1x, t1y, t2x, t2y });
                    while(!stack_.empty()) {
                        const FitSpan span = stack_.back();
                        stack_.resize(stack_.size() - 1);
                        const size_t first = span.first;
                        const size_t last = span.last;
                        const size_t count = last - first + 1;
                        const double x0 = p[first * 2];
                        const double y0 = p[first * 2 + 1];
                        const double x3 = p[last * 2];
                        const double y3 = p[last * 2 + 1];
                        const double chordX = x3 - x0;
                        const double chordY = y3 - y0;
                        const double chord = std::sqrt(chordX * chordX + chordY * chordY);
                        double c1x = x0 + span.t1x * chord / 3.0;
                        double c1y = y0 + span.t1y * chord / 3.0;
                        double c2x = x3 + span.t2x * chord / 3.0;
                        double c2y = y3 + span.t2y * chord / 3.0;
                        bool fitted = count == 2;
                        size_t split = first + (count - 1) / 2;
                        // 한 곡선이 100° 넘게 돌면(부호 있는 꺾임의 합 — 표본의 들쭉날쭉은 서로 지움) 맞춰 보지 않고 가운데에서 나눔.
                        // 반원을 3차 하나로 맞추면 허용 오차 안이어도 눈에 찌그러져 보이고, 모서리 없는 닫힌 곡선은 양 끝 접선이 같아 끝 접선으로는 못 가림.
                        bool tooCurved = false;
                        if(count >= 3) {
                            double net = 0;
                            for(size_t k = first + 1; k < last; ++k) {
                                const double ux = p[k * 2] - p[(k - 1) * 2];
                                const double uy = p[k * 2 + 1] - p[(k - 1) * 2 + 1];
                                const double wx = p[(k + 1) * 2] - p[k * 2];
                                const double wy = p[(k + 1) * 2 + 1] - p[k * 2 + 1];
                                net += std::atan2(ux * wy - uy * wx, ux * wx + uy * wy);
                            }
                            tooCurved = (net < 0 ? -net : net) > 100.0 * (3.14159265358979323846 / 180.0);
                        }
                        if(!fitted && !tooCurved) {
                            // 현 길이 매개화.
                            u_.resize(count);
                            u_[0] = 0;
                            for(size_t k = 1; k < count; ++k) {
                                const double ddx = p[(first + k) * 2] - p[(first + k - 1) * 2];
                                const double ddy = p[(first + k) * 2 + 1] - p[(first + k - 1) * 2 + 1];
                                u_[k] = u_[k - 1] + std::sqrt(ddx * ddx + ddy * ddy);
                            }
                            const double total = u_[count - 1];
                            for(size_t k = 1; k < count; ++k) { u_[k] = total > 0 ? u_[k] / total : double(k) / double(count - 1); }

                            const double tolSq = fitTol * fitTol;
                            for(int iter = 0; iter < 5; ++iter) {
                                // 최소제곱으로 두 접선 길이(alphaL, alphaR).
                                double m00 = 0;
                                double m01 = 0;
                                double m11 = 0;
                                double r0 = 0;
                                double r1 = 0;
                                for(size_t k = 0; k < count; ++k) {
                                    const double u = u_[k];
                                    const double mu = 1.0 - u;
                                    const double b0 = mu * mu * mu;
                                    const double b1 = 3.0 * u * mu * mu;
                                    const double b2 = 3.0 * u * u * mu;
                                    const double b3 = u * u * u;
                                    const double a1x = span.t1x * b1;
                                    const double a1y = span.t1y * b1;
                                    const double a2x = span.t2x * b2;
                                    const double a2y = span.t2y * b2;
                                    m00 += a1x * a1x + a1y * a1y;
                                    m01 += a1x * a2x + a1y * a2y;
                                    m11 += a2x * a2x + a2y * a2y;
                                    const double ex = p[(first + k) * 2] - (x0 * (b0 + b1) + x3 * (b2 + b3));
                                    const double ey = p[(first + k) * 2 + 1] - (y0 * (b0 + b1) + y3 * (b2 + b3));
                                    r0 += a1x * ex + a1y * ey;
                                    r1 += a2x * ex + a2y * ey;
                                }
                                const double det = m00 * m11 - m01 * m01;
                                double alphaL = det != 0 ? (r0 * m11 - r1 * m01) / det : 0;
                                double alphaR = det != 0 ? (m00 * r1 - m01 * r0) / det : 0;
                                // 접선 길이가 0 이하이거나 두 조절점의 현 위 투영 합이 현보다 길면(곡선이 앞뒤로 접힘 — 곧은 점들에 맞추면
                                // 최소제곱이 한쪽을 현의 수십 배로 늘이기도 함) 현의 1/3 로 두고 오차로 나눌지를 정합니다.
                                const double eps = 1e-6 * chord;
                                const double reach = (span.t1x * chordX + span.t1y * chordY) * alphaL - (span.t2x * chordX + span.t2y * chordY) * alphaR;
                                if(alphaL < eps || alphaR < eps || reach > chord * chord) {
                                    alphaL = chord / 3.0;
                                    alphaR = chord / 3.0;
                                }
                                c1x = x0 + span.t1x * alphaL;
                                c1y = y0 + span.t1y * alphaL;
                                c2x = x3 + span.t2x * alphaR;
                                c2y = y3 + span.t2y * alphaR;

                                // 가장 큰 오차(거리²)와 그 점.
                                double maxErr = 0;
                                for(size_t k = 1; k + 1 < count; ++k) {
                                    const double u = u_[k];
                                    const double mu = 1.0 - u;
                                    const double qx = x0 * mu * mu * mu + 3.0 * c1x * u * mu * mu + 3.0 * c2x * u * u * mu + x3 * u * u * u;
                                    const double qy = y0 * mu * mu * mu + 3.0 * c1y * u * mu * mu + 3.0 * c2y * u * u * mu + y3 * u * u * u;
                                    const double ex = qx - p[(first + k) * 2];
                                    const double ey = qy - p[(first + k) * 2 + 1];
                                    const double e = ex * ex + ey * ey;
                                    if(e > maxErr) {
                                        maxErr = e;
                                        split = first + k;
                                    }
                                }
                                if(maxErr < tolSq) {
                                    fitted = true;
                                    break;
                                }
                                if(maxErr > tolSq * 16.0) { break; }   // 너무 멀면 다시 매개화로는 안 됨 — 나눔

                                // 뉴턴 한 걸음씩 u 를 곡선 위 가장 가까운 자리로.
                                for(size_t k = 1; k + 1 < count; ++k) {
                                    const double u = u_[k];
                                    const double mu = 1.0 - u;
                                    const double qx = x0 * mu * mu * mu + 3.0 * c1x * u * mu * mu + 3.0 * c2x * u * u * mu + x3 * u * u * u;
                                    const double qy = y0 * mu * mu * mu + 3.0 * c1y * u * mu * mu + 3.0 * c2y * u * u * mu + y3 * u * u * u;
                                    const double d1x = 3.0 * ((c1x - x0) * mu * mu + 2.0 * (c2x - c1x) * u * mu + (x3 - c2x) * u * u);
                                    const double d1y = 3.0 * ((c1y - y0) * mu * mu + 2.0 * (c2y - c1y) * u * mu + (y3 - c2y) * u * u);
                                    const double d2x = 6.0 * ((c2x - 2.0 * c1x + x0) * mu + (x3 - 2.0 * c2x + c1x) * u);
                                    const double d2y = 6.0 * ((c2y - 2.0 * c1y + y0) * mu + (y3 - 2.0 * c2y + c1y) * u);
                                    const double ex = qx - p[(first + k) * 2];
                                    const double ey = qy - p[(first + k) * 2 + 1];
                                    const double num = ex * d1x + ey * d1y;
                                    const double den = d1x * d1x + d1y * d1y + ex * d2x + ey * d2y;
                                    if(den == 0) { continue; }
                                    double nu = u - num / den;
                                    nu = nu < 0 ? 0 : (nu > 1 ? 1 : nu);
                                    u_[k] = nu;
                                }
                            }
                        }
                        if(!fitted) {
                            // 나눔: 나눈 점의 가운데 접선(뒤 이웃 − 앞 이웃)을 왼쪽 끝 접선으로, 반대를 오른쪽 시작 접선으로.
                            // 이웃은 구간 안에서 호 길이 window 만큼 떨어진 점(바로 옆 점은 계단 가운데점의 들쭉날쭉이 그대로 실림).
                            if(split <= first || split >= last) { split = first + (count - 1) / 2; }
                            size_t jb = split;
                            size_t jf = split;
                            double runB = 0;
                            double runF = 0;
                            while(jb > first && runB < tangentWindow) {
                                const double ddx = p[jb * 2] - p[(jb - 1) * 2];
                                const double ddy = p[jb * 2 + 1] - p[(jb - 1) * 2 + 1];
                                runB += std::sqrt(ddx * ddx + ddy * ddy);
                                --jb;
                            }
                            while(jf < last && runF < tangentWindow) {
                                const double ddx = p[(jf + 1) * 2] - p[jf * 2];
                                const double ddy = p[(jf + 1) * 2 + 1] - p[jf * 2 + 1];
                                runF += std::sqrt(ddx * ddx + ddy * ddy);
                                ++jf;
                            }
                            double tcx = p[jb * 2] - p[jf * 2];
                            double tcy = p[jb * 2 + 1] - p[jf * 2 + 1];
                            const double lc = std::sqrt(tcx * tcx + tcy * tcy);
                            if(lc > 0) { tcx /= lc; tcy /= lc; }
                            stack_.pushBack(FitSpan{ uint32_t(split), uint32_t(last), -tcx, -tcy, span.t2x, span.t2y });
                            stack_.pushBack(FitSpan{ uint32_t(first), uint32_t(split), span.t1x, span.t1y, tcx, tcy });
                            continue;
                        }

                        // 내기: CUBIC 은 그대로, QUAD 는 3차를 k 조각으로 나눠 조각마다 2차 하나.
                        // 조각 하나의 2차 근사 오차 ≤ √3/36 × |P3 − 3P2 + 3P1 − P0| / k³ 이라 k = ⌈∛(그 값 / quadTol)⌉.
                        if(params.curve == SegmentKind::CUBIC) {
                            TraceSegment& seg = contour.segments.emplaceBack();
                            seg.kind = SegmentKind::CUBIC;
                            seg.c1.x = float(c1x);
                            seg.c1.y = float(c1y);
                            seg.c2.x = float(c2x);
                            seg.c2.y = float(c2y);
                            seg.end.x = float(x3);
                            seg.end.y = float(y3);
                        }
                        else if(params.curve == SegmentKind::QUAD) {
                            const double dx3 = x3 - 3.0 * c2x + 3.0 * c1x - x0;
                            const double dy3 = y3 - 3.0 * c2y + 3.0 * c1y - y0;
                            const double bound = 0.048112522432468815 * std::sqrt(dx3 * dx3 + dy3 * dy3);
                            int pieces = 1;
                            if(bound > quadTol) { pieces = int(std::ceil(std::cbrt(bound / quadTol))); }
                            if(pieces > 64) { pieces = 64; }
                            double q0x = x0, q0y = y0, q1x = c1x, q1y = c1y, q2x = c2x, q2y = c2y, q3x = x3, q3y = y3;
                            for(int piece = 0; piece < pieces; ++piece) {
                                // 남은 3차를 t = 1 / (남은 조각 수) 에서 둘로(de Casteljau): 왼쪽 l0~l3, 오른쪽이 다음 남은 것.
                                const double t = 1.0 / double(pieces - piece);
                                double l1x = q1x, l1y = q1y, l2x = q2x, l2y = q2y, l3x = q3x, l3y = q3y;
                                if(piece + 1 < pieces) {
                                    const double abx = q0x + (q1x - q0x) * t, aby = q0y + (q1y - q0y) * t;
                                    const double bcx = q1x + (q2x - q1x) * t, bcy = q1y + (q2y - q1y) * t;
                                    const double cdx = q2x + (q3x - q2x) * t, cdy = q2y + (q3y - q2y) * t;
                                    const double abcx = abx + (bcx - abx) * t, abcy = aby + (bcy - aby) * t;
                                    const double bcdx = bcx + (cdx - bcx) * t, bcdy = bcy + (cdy - bcy) * t;
                                    const double mx = abcx + (bcdx - abcx) * t, my = abcy + (bcdy - abcy) * t;
                                    l1x = abx; l1y = aby; l2x = abcx; l2y = abcy; l3x = mx; l3y = my;
                                    q1x = bcdx; q1y = bcdy; q2x = cdx; q2y = cdy;
                                }
                                // 조절점: 조각 양 끝 접선의 교점(이음매에서 접선이 이어짐 — 가운데 근사 (3(P1+P2) − (P0+P3)) / 4 는
                                // 끝 접선을 조금씩 틀어 조각 사이가 꺾임). 접선이 나란하거나 교점이 뒤쪽·멀리 있으면(변곡) 가운데 근사.
                                double qcx = (3.0 * (l1x + l2x) - (q0x + l3x)) * 0.25;
                                double qcy = (3.0 * (l1y + l2y) - (q0y + l3y)) * 0.25;
                                {
                                    double d0x = l1x - q0x, d0y = l1y - q0y;
                                    if(d0x == 0 && d0y == 0) { d0x = l2x - q0x; d0y = l2y - q0y; }
                                    double d1x = l3x - l2x, d1y = l3y - l2y;
                                    if(d1x == 0 && d1y == 0) { d1x = l3x - l1x; d1y = l3y - l1y; }
                                    const double ex = l3x - q0x, ey = l3y - q0y;
                                    const double det = d0x * d1y - d0y * d1x;
                                    const double scale = std::sqrt((d0x * d0x + d0y * d0y) * (d1x * d1x + d1y * d1y));
                                    if(scale > 0 && (det < 0 ? -det : det) > scale * 1e-6) {
                                        const double sa = (ex * d1y - ey * d1x) / det;
                                        const double sb = (d0x * ey - d0y * ex) / det;
                                        const double ix = q0x + d0x * sa, iy = q0y + d0y * sa;
                                        const double gx = ix - qcx, gy = iy - qcy;
                                        if(sa > 0 && sb > 0 && gx * gx + gy * gy <= (ex * ex + ey * ey) * 0.25) {
                                            qcx = ix;
                                            qcy = iy;
                                        }
                                    }
                                }
                                TraceSegment& seg = contour.segments.emplaceBack();
                                seg.kind = SegmentKind::QUAD;
                                seg.c1.x = float(qcx);
                                seg.c1.y = float(qcy);
                                seg.end.x = float(l3x);
                                seg.end.y = float(l3y);
                                q0x = l3x;
                                q0y = l3y;
                            }
                        }
                        else {
                            YR_DEBUG_ALERT("모르는 곡선 꼴:", int(params.curve));
                            reset();
                            return false;
                        }
                    }
                    a = b;
                }
            }
            stage_ = Stage::DONE;
        }
        return true;
    }

    void TraceResult::writeSvg(String* out) const {
        out->clear();
        *out += "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"";
        *out += String::number(width).view();
        *out += "\" height=\"";
        *out += String::number(height).view();
        *out += "\" viewBox=\"0 0 ";
        *out += String::number(width).view();
        *out += " ";
        *out += String::number(height).view();
        *out += "\">\n<path fill=\"#000\" fill-rule=\"nonzero\" d=\"";
        SvgOut svg{ out };
        for(size_t ci = 0; ci < contours.size(); ++ci) {
            const TraceContour& contour = contours[ci];
            if(ci != 0) { *out += "\n"; }
            svg.point('M', contour.start);
            const size_t n = contour.segments.size();
            SegmentKind prev = SegmentKind::LINE;
            for(size_t i = 0; i < n; ++i) {
                const TraceSegment& seg = contour.segments[i];
                // 닫는 직선은 Z 가 그립니다.
                if(i + 1 == n && seg.kind == SegmentKind::LINE) { break; }
                const bool again = i != 0 && seg.kind == prev;
                if(seg.kind == SegmentKind::LINE) {
                    svg.point(again ? char(0) : 'L', seg.end);
                }
                else if(seg.kind == SegmentKind::QUAD) {
                    svg.point(again ? char(0) : 'Q', seg.c1);
                    svg.point(char(0), seg.end);
                }
                else if(seg.kind == SegmentKind::CUBIC) {
                    svg.point(again ? char(0) : 'C', seg.c1);
                    svg.point(char(0), seg.c2);
                    svg.point(char(0), seg.end);
                }
                else {
                    YR_DEBUG_ALERT("모르는 구간 꼴:", int(seg.kind));
                    continue;
                }
                prev = seg.kind;
            }
            *out += "Z";
        }
        *out += "\"/>\n</svg>\n";
    }

    void TraceResult::flatten(float tolerance, Array<TracePoint>* points, Array<uint32_t>* contourEnds) const {
        flatten(tolerance, 0, uint32_t(contours.size()), points, contourEnds);
    }

    void TraceResult::flatten(float tolerance, uint32_t first, uint32_t count, Array<TracePoint>* points, Array<uint32_t>* contourEnds) const {
        points->clear();
        contourEnds->clear();
        const double flatTol = tolerance > 1e-4f ? double(tolerance) : 1e-4;
        const size_t begin = first < contours.size() ? first : contours.size();
        const size_t end = contours.size() - begin > count ? begin + count : contours.size();
        for(size_t ci = begin; ci < end; ++ci) {
            const TraceContour& contour = contours[ci];
            double px = double(contour.start.x);
            double py = double(contour.start.y);
            points->emplaceBack(contour.start);
            const size_t n = contour.segments.size();
            for(size_t si = 0; si < n; ++si) {
                const TraceSegment& seg = contour.segments[si];
                const double x0 = px;
                const double y0 = py;
                const double x1 = double(seg.c1.x);
                const double y1 = double(seg.c1.y);
                const double x2 = double(seg.c2.x);
                const double y2 = double(seg.c2.y);
                const double x3 = double(seg.end.x);
                const double y3 = double(seg.end.y);
                // 펴는 조각 수는 rasterize 와 같은 꼴: 꺾은선 오차 ≤ max|B''| / (8 k²).
                int steps = 1;
                if(seg.kind == SegmentKind::QUAD) {
                    const double ddx = x0 - 2.0 * x1 + x3;
                    const double ddy = y0 - 2.0 * y1 + y3;
                    steps = int(std::ceil(std::sqrt(std::sqrt(ddx * ddx + ddy * ddy) * 0.25 / flatTol)));
                }
                else if(seg.kind == SegmentKind::CUBIC) {
                    const double ax = x0 - 2.0 * x1 + x2;
                    const double ay = y0 - 2.0 * y1 + y2;
                    const double bx = x1 - 2.0 * x2 + x3;
                    const double by = y1 - 2.0 * y2 + y3;
                    const double da = ax * ax + ay * ay;
                    const double db = bx * bx + by * by;
                    steps = int(std::ceil(std::sqrt(std::sqrt(da > db ? da : db) * 0.75 / flatTol)));
                }
                else if(seg.kind != SegmentKind::LINE) {
                    YR_DEBUG_ALERT("모르는 구간 꼴:", int(seg.kind));
                    steps = 1;
                }
                if(steps < 1) { steps = 1; }
                if(steps > 1024) { steps = 1024; }
                for(int step = 1; step <= steps; ++step) {
                    TracePoint q = seg.end;
                    if(step < steps) {
                        const double t = double(step) / double(steps);
                        const double mt = 1.0 - t;
                        if(seg.kind == SegmentKind::QUAD) {
                            q.x = float(mt * mt * x0 + 2.0 * mt * t * x1 + t * t * x3);
                            q.y = float(mt * mt * y0 + 2.0 * mt * t * y1 + t * t * y3);
                        }
                        else if(seg.kind == SegmentKind::CUBIC) {
                            q.x = float(mt * mt * mt * x0 + 3.0 * mt * mt * t * x1 + 3.0 * mt * t * t * x2 + t * t * t * x3);
                            q.y = float(mt * mt * mt * y0 + 3.0 * mt * mt * t * y1 + 3.0 * mt * t * t * y2 + t * t * t * y3);
                        }
                    }
                    // 마지막 구간의 끝은 start 와 같아 넣지 않습니다.
                    if(!(si + 1 == n && step == steps)) { points->emplaceBack(q); }
                }
                px = x3;
                py = y3;
            }
            contourEnds->emplaceBack(uint32_t(points->size()));
        }
    }

    bool TraceResult::rasterize(uint32_t outWidth, uint32_t outHeight, Array<uint8_t>* coverage) const {
        coverage->clear();
        if(outWidth == 0 || outHeight == 0 || width == 0 || height == 0) {
            LOGWITH("빈 래스터 크기:", outWidth, 'x', outHeight);
            return false;
        }
        if(outWidth > 32768 || outHeight > 32768 || uint64_t(outWidth) * outHeight > (uint64_t(1) << 28)) {
            LOGWITH("래스터가 너무 큼:", outWidth, 'x', outHeight);
            return false;
        }
        // 누적 면적 래스터(글꼴 래스터라이저 꼴): 선분마다 지나는 행에서 픽셀별 덮인 면적의 "변화량"을 부호(아래로 +, 위로 −)와 함께 더하고,
        // 행마다 왼쪽부터 누적하면 그 픽셀의 덮인 면적이 됩니다. 윤곽이 서로 겹치지 않고 구멍이 반대 방향이라 |누적| 이 곧 nonzero 채움 면적.
        // 행 폭은 outWidth + 2(오른쪽 끝 x = outWidth 의 변화량이 들어갈 자리), x 는 [0, outWidth] 로 자름 — 왼쪽 밖은 0 칸에 몰리고
        // 오른쪽 밖은 보이지 않는 칸에 들어가 누적 결과가 같습니다.
        const size_t rowStride = size_t(outWidth) + 2;
        Array<float> acc;
        acc.resize(rowStride * outHeight, 0.0f);
        const double sx = double(outWidth) / double(width);
        const double sy = double(outHeight) / double(height);
        const double flatTol = 0.01;   // 출력 픽셀(현이 곡선 안쪽으로 깎는 깊이 — 가장자리 픽셀 덮임 오차 ≤ 약 2.5/255)
        const double xMax = double(outWidth);
        float* a = acc.data();

        for(size_t ci = 0; ci < contours.size(); ++ci) {
            const TraceContour& contour = contours[ci];
            double px = double(contour.start.x) * sx;
            double py = double(contour.start.y) * sy;
            for(size_t si = 0; si < contour.segments.size(); ++si) {
                const TraceSegment& seg = contour.segments[si];
                const double x0 = px;
                const double y0 = py;
                const double x1 = double(seg.c1.x) * sx;
                const double y1 = double(seg.c1.y) * sy;
                const double x2 = double(seg.c2.x) * sx;
                const double y2 = double(seg.c2.y) * sy;
                const double x3 = double(seg.end.x) * sx;
                const double y3 = double(seg.end.y) * sy;
                // 펴는 조각 수: 꺾은선 오차 ≤ max|B''| / (8 k²). 3차 |B''| ≤ 6 max|Pi − 2Pi+1 + Pi+2|, 2차 |B''| = 2 |P0 − 2P1 + P2|.
                int steps = 1;
                if(seg.kind == SegmentKind::QUAD) {
                    const double ddx = x0 - 2.0 * x1 + x3;
                    const double ddy = y0 - 2.0 * y1 + y3;
                    steps = int(std::ceil(std::sqrt(std::sqrt(ddx * ddx + ddy * ddy) * 0.25 / flatTol)));
                }
                else if(seg.kind == SegmentKind::CUBIC) {
                    const double ax = x0 - 2.0 * x1 + x2;
                    const double ay = y0 - 2.0 * y1 + y2;
                    const double bx = x1 - 2.0 * x2 + x3;
                    const double by = y1 - 2.0 * y2 + y3;
                    const double da = ax * ax + ay * ay;
                    const double db = bx * bx + by * by;
                    steps = int(std::ceil(std::sqrt(std::sqrt(da > db ? da : db) * 0.75 / flatTol)));
                }
                else if(seg.kind != SegmentKind::LINE) {
                    YR_DEBUG_ALERT("모르는 구간 꼴:", int(seg.kind));
                    return false;
                }
                if(steps < 1) { steps = 1; }
                if(steps > 1024) { steps = 1024; }

                for(int step = 1; step <= steps; ++step) {
                    double qx = x3;
                    double qy = y3;
                    if(step < steps) {
                        const double t = double(step) / double(steps);
                        const double mt = 1.0 - t;
                        if(seg.kind == SegmentKind::QUAD) {
                            qx = mt * mt * x0 + 2.0 * mt * t * x1 + t * t * x3;
                            qy = mt * mt * y0 + 2.0 * mt * t * y1 + t * t * y3;
                        }
                        else if(seg.kind == SegmentKind::CUBIC) {
                            qx = mt * mt * mt * x0 + 3.0 * mt * mt * t * x1 + 3.0 * mt * t * t * x2 + t * t * t * x3;
                            qy = mt * mt * mt * y0 + 3.0 * mt * mt * t * y1 + 3.0 * mt * t * t * y2 + t * t * t * y3;
                        }
                    }

                    // ---------------------------------------- 선분 (px, py) → (qx, qy) 을 누적 칸에
                    if(py != qy) {
                        const double dir = py < qy ? 1.0 : -1.0;
                        double ax = py < qy ? px : qx;
                        double ay = py < qy ? py : qy;
                        double bx = py < qy ? qx : px;
                        double by = py < qy ? qy : py;
                        ax = ax < 0 ? 0 : (ax > xMax ? xMax : ax);
                        bx = bx < 0 ? 0 : (bx > xMax ? xMax : bx);
                        const double dxdy = (bx - ax) / (by - ay);
                        double x = ax;
                        int64_t row = int64_t(std::floor(ay));
                        if(row < 0) {
                            x -= ay * dxdy;
                            row = 0;
                        }
                        const int64_t rowEnd = int64_t(std::ceil(by)) < int64_t(outHeight) ? int64_t(std::ceil(by)) : int64_t(outHeight);
                        for(; row < rowEnd; ++row) {
                            float* line = a + size_t(row) * rowStride;
                            const double top = double(row) > ay ? double(row) : ay;
                            const double bottom = double(row + 1) < by ? double(row + 1) : by;
                            const double dy = bottom - top;
                            const double xnext = x + dxdy * dy;
                            const double d = dy * dir;
                            const double xl = x < xnext ? x : xnext;
                            const double xr = x < xnext ? xnext : x;
                            const double xlFloor = std::floor(xl);
                            const int64_t xli = int64_t(xlFloor);
                            const int64_t xri = int64_t(std::ceil(xr));
                            if(xri <= xli + 1) {
                                // 한 칸 안: 그 칸에 (1 − 가운데 x 의 칸 안 자리), 오른쪽 칸에 나머지.
                                const double xm = 0.5 * (x + xnext) - xlFloor;
                                line[xli] += float(d - d * xm);
                                line[xli + 1] += float(d * xm);
                            }
                            else {
                                // 여러 칸에 걸침: 왼쪽 끝 칸은 삼각형, 가운데 칸은 기울기만큼 고르게, 오른쪽 끝 칸은 삼각형.
                                const double inv = 1.0 / (xr - xl);
                                const double xlf = xl - xlFloor;
                                const double a0 = 0.5 * inv * (1.0 - xlf) * (1.0 - xlf);
                                const double xrf = xr - double(xri) + 1.0;
                                const double am = 0.5 * inv * xrf * xrf;
                                line[xli] += float(d * a0);
                                if(xri == xli + 2) {
                                    line[xli + 1] += float(d * (1.0 - a0 - am));
                                }
                                else {
                                    const double a1 = inv * (1.5 - xlf);
                                    line[xli + 1] += float(d * (a1 - a0));
                                    for(int64_t xi = xli + 2; xi < xri - 1; ++xi) { line[xi] += float(d * inv); }
                                    const double a2 = a1 + double(xri - xli - 3) * inv;
                                    line[xri - 1] += float(d * (1.0 - a2 - am));
                                }
                                line[xri] += float(d * am);
                            }
                            x = xnext;
                        }
                    }
                    px = qx;
                    py = qy;
                }
            }
        }

        coverage->resize(size_t(outWidth) * outHeight);
        uint8_t* dst = coverage->data();
        for(uint32_t y = 0; y < outHeight; ++y) {
            const float* line = a + size_t(y) * rowStride;
            float sum = 0;
            for(uint32_t x = 0; x < outWidth; ++x) {
                sum += line[x];
                float v = sum < 0 ? -sum : sum;
                v = v > 1.0f ? 1.0f : v;
                dst[size_t(y) * outWidth + x] = uint8_t(v * 255.0f + 0.5f);
            }
        }
        return true;
    }
}
