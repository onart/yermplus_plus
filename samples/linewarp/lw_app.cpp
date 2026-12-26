#include "lw_app.h"
#include "linewarp_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/scene/yr_line_fill_gpu.h"
#include "../../src/scene/yr_line_warp_blend.h"
#include "../../src/scene/yr_line_warp_cover.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_warp_kernel.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"
#include "yr_vectrace.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

// 선 비틀기 앱(SI-H4). 한 Updatee(렌더 트리거 앞)가 입력·UI·획·노드 입력을 맞추고, 화면 노드의 기록(2D 장면 → UI)을 맡습니다.
//
// 보기: 장면의 월드 = 원본 픽셀. 칸 셋을 가로로 — A(0, 0) | B | 결과(사이 그림 상자 = 두 원본 크기의 lerp(t) — 노드는 두 원본의 큰 크기로 고정하고 상자만 잘라 보임). 카메라가 확대·옮김
//   (화면 = 월드 × zoom + offset, 패스 픽셀).
// 편집(spec-47a WK2): A·B 칸의 곡선(원본 픽셀 좌표 폴리라인) · 짝(A 곡선 하나 + B 곡선 하나 + 닻) · 영역(닫힌 경계 짝 + 안쪽 짝 + z) ·
//   현(닫힌 곡선을 두 점 사이 선분으로 둘로 나눈 조각 — 원래 곡선은 숨김). 모드(그리기·짝·닻·현·영역·윤곽)마다 누르고 떼는 뜻이 다름(LwApp::Mode).
// 윤곽(WK3, spec-47a §2-1·§2-4): 키마다 VT(tools/yr_vectrace/core)로 따고(TraceKey, 프레임마다 나눠), 두드린 점을 품는 가장 작은 윤곽들의 합집합 +
//   닫힘의 바깥 윤곽(RegionPicker)을 곡선으로. 곡선마다 연산 사슬(CurveOp: 껍질·매끄럽게·단순화 — CurveShaper)을 raw 에 걸어 points.
//   문턱이 바뀌면 다시 따고 VT 곡선을 누른 점·지문으로 다시 이음. 굽기 때 영역마다 둥지 검사(MVC)로 어긋난 안쪽 짝을 경고.
// 넓이 없음(WK5, 축 7 (d)): 짝 없는 곡선 U 에 반대 키의 곡선 사영 곡선 D(가림 윤곽 C 의 구간 위로 U 점마다 사영 — CurveProjector)를 짝지음.
//   굽힌 선은 U 를 호 길이로 다시 찍어 점마다 대응(닻 없음), 납작한 키 = D 의 키(flat). 도달 범위 밖 U 점은 빨강·경고. 짝은 expect occlusion.
// 섞기(WK4 앱 몫): 덮개 문턱·흐림 슬라이더 = 전역 값, 영역 모드에서 「고른 영역만」이면 그 영역 덮어쓰기(축 10) — 굽힌 커널 blend 로 넘김.
//   엔진(spec-47b MK1)은 아직 문턱·흐림과 flat 비트를 읽지 않음(MK2). 접힘 덮개는 키별(「A 접힘」 빨강·「B 접힘」 초록).
// 굽기(buildFill): 편집 모델 → 굽힌 커널(WarpKernel). 짝마다 닫힌 짝은 B 의 감김을 A 에 맞추고, 닻을 두 곡선에 투영해 닻 사이를 호 길이로
//   같은 수 점으로 다시 찍음(PAIR_STEP 픽셀 안팎, 열린 짝은 양 끝이 닻을 겸함, 닻 차례가 엇갈리면 그 짝 닻은 무시하고 경고). 영역마다 경계(BOUNDARY)·
//   안쪽(INNER) 선, 바깥 커널은 영역에 들지 않은 짝 + 모든 영역 경계(구멍) + 「테두리 고정」이면 BORDER. 미리 보기는 spec-47b MK1 엔진:
//   lineWarpBuild(키 0·1, t)로 펴서 LineFill 이 영역(z 차례)·바깥 단위마다 따로 풀고, LineWarpCover 가 영역 경계 고리로 픽셀마다 영역 비트를 만들고,
//   LineWarpBlend 가 가장 앞 영역의 칸(없으면 바깥 칸, 바깥 커널이 꺼져 있으면 항등)을 씀.
// 커널 파일(.yrwarp, spec-47a): 「커널 저장」은 편집 몫(키·곡선(현 조각은 source.split)·짝(닻)·영역·바깥 커널)과 굽힌 몫을 한 JSON 으로 쓰고
//   (좌표는 1/1000 px 로 반올림), 「커널 열기」는 그 파일이나 kernels.json 프로토([{ a, b, closed }])를 읽어 편집 모델로 되돌립니다.
//   그림은 파일에 넣지 않고 이름·크기·해시만 견줍니다.
// 노드: 화면 노드 ← (키 PRE_KEY) LineWarpBlend ← (0) LineFill·(1) LineWarpCover. 결과 칸 스프라이트가 LineWarpBlend::output 을 읽음.
// 접힘: 입력이 바뀐 다음 프레임에 장(단위 칸 전부)과 덮개를 읽어 와, 픽셀마다 섞기가 고르는 칸에서 lineWarpCountFolds 와 같은 식으로 가려
//   (A 빨강·B 초록·둘 다 노랑) 결과 칸 위에 덮음. 이웃 픽셀도 그 픽셀의 칸에서 읽음(영역 가장자리 덮개 계단은 접힘으로 세지 않음).
//   접힘 픽셀은 4-이웃 덩이로 묶고, 덩이마다 가장 가까운 굽힌 선 점(사이 그림 자리, 격자로 찾음)으로 짝·닻 구간에 귀속(spec-47a §2-5).
//   expect occlusion 짝(넓이 없음)의 덩이는 회색(의도된 것)이고 접힘 수에서 뺌. 상태 줄에 짝별 접힘 수, 결과 칸을 누르면 그 덩이의
//   짝·닻 구간을 세 칸(A·B·결과)에 흰색으로 강조.

namespace yr::lw {

    namespace {
        struct Args {
            int width = 1600, height = 900;
            bool hidden = false;
            uint32_t frames = 0;
            String a, b;
            String kernel;         // --kernel: 시작할 때 열 커널 파일
            float t = -1.0f;
            bool sweep = false;    // --sweep: 프레임마다 t 를 0.01 씩 오감(끌기 흉내) — 재기
            String error;
        };
        Args gArgs;
        int gExit = 0;

        constexpr float CLEAR_GRAY = 0.22f;
        constexpr float PAIR_STEP = 1.5f;          // 짝 획을 다시 찍는 간격(원본 픽셀, 두 획 중 긴 쪽 기준)
        constexpr uint32_t PAIR_MAX_POINTS = 2048;
        constexpr float STROKE_SAMPLE_PX = 2.0f;    // 그리는 동안 점을 더하는 화면 거리
        constexpr float CLOSE_PX = 10.0f;           // 끝이 처음과 이 화면 거리 안이면 닫힌 획
        constexpr float PICK_PX = 10.0f;            // 곡선·닻·현을 고르는 화면 거리
        constexpr float TAP_PX = 6.0f;              // 누른 뒤 이만큼 안 움직이고 떼면 두드림
        constexpr float ANCHOR_PX = 4.0f;           // 닻 네모 반 너비(화면 픽셀)
        constexpr uint32_t COLOR_SELECT = 0xFFFFFFFFu;
        constexpr uint32_t COLOR_TRACE = 0x90C8C8C8u;   // VT 윤곽(윤곽 모드)
        constexpr uint32_t COLOR_RAW = 0x80A0A0A0u;     // 연산 전 곡선
        constexpr uint32_t COLOR_REACH = 0xFF2020FFu;   // 곡선 사영 도달 범위 밖 점
        constexpr float NEST_LIMIT = 0.1f;              // 둥지 어긋남 경고: 바깥 B 경계 상자 대각의 이 비율
        constexpr float BLEND_THRESHOLD_DEFAULT = 0.25f; // 덮개 문턱·흐림의 엔진 기본값(spec-47b 축 4 ②) — 비어 있을 때 슬라이더에 보임
        constexpr float BLEND_BLUR_DEFAULT = 1.5f;
        constexpr int PRE_KEY = -16;                 // 화면 노드의 선행 키(보기 키 0 보다 앞)
        constexpr uint32_t PALETTE[8] = { 0xFF3070FFu, 0xFF40D040u, 0xFFFF9030u, 0xFF20E0F0u, 0xFFF050E0u, 0xFFFFE060u, 0xFF8080FFu, 0xFF60FFC0u };
        constexpr uint32_t COLOR_UNPAIRED = 0xFF909090u;
        constexpr uint32_t COLOR_LIVE = 0xFFFFFFFFu;
        /// 키 수 상한(spec-47a 축 3·WK6 — 키별 자료는 이 크기 배열, 화면 칸 둘은 viewKey 로 키를 가리킴).
        constexpr int MAX_KEYS = 8;
        constexpr const char* KEY_NAMES[MAX_KEYS] = { "A", "B", "C", "D", "E", "F", "G", "H" };     // 키 id(파일 keys[].id·화면)
        constexpr const char* KEY_LETTERS[MAX_KEYS] = { "a", "b", "c", "d", "e", "f", "g", "h" };   // 곡선 id 머리(파일 curves[].id)

        /// 곡선 연산(spec-47a §2-4·축 8): HULL = 볼록 껍질(닫힌 곡선만, 감김은 원래대로), SMOOTH = 호 길이 가우시안(value = σ 픽셀),
        /// SIMPLIFY = 더글러스–포이커(value = ε 픽셀).
        struct CurveOp {
            enum class Kind : uint32_t { HULL, SMOOTH, SIMPLIFY };
            Kind kind = Kind::HULL;
            float value = 0.0f;
        };

        /// 곡선 출처(파일 curves[].source).
        enum class CurveSource : uint32_t {
            HAND,         ///< 손으로 그림·프로토(split 조각도 여기 — splitOf 로 가름)
            VT_PICKS,     ///< VT 윤곽: 누른 점들을 품는 가장 작은 윤곽의 합집합 + 닫힘(close)의 바깥 윤곽
            VT_SUBPATH,   ///< VT 윤곽 하나(subpath 번호, 다시 따면 지문으로 다시 이음)
            DEGENERATE,   ///< 넓이 없음(spec-47a 축 7 곡선 사영): 반대 키 곡선 degenerateOf 의 점마다 이 키의 곡선 alongCurve 구간 위 가장 가까운 점
        };

        /// 곡선(한 키 위 폴리라인, 그 원본의 픽셀 좌표). 지우면 dead, 현으로 나뉘면 hidden(조각 둘이 대신함 — 합치면 다시 보임).
        /// points 는 연산 사슬을 건 결과, raw 는 연산 전 점(비어 있으면 points 가 곧 raw — 연산이 없을 때).
        struct Curve {
            Array<vec2> points;
            Array<vec2> raw;
            Array<CurveOp> ops;
            bool closed = false;
            bool dead = false;
            bool hidden = false;
            int splitOf = -1;      ///< 현으로 나눈 조각이면 원래 곡선 번호(같은 칸)
            int piece = 0;         ///< 조각 0 = 현 첫 점 → 둘째 점 호 + 현, 1 = 나머지 호 + 현
            vec2 chord[2];         ///< 조각이면 현의 두 끝(첫 고름·둘째 고름)
            CurveSource source = CurveSource::HAND;
            Array<vec2> picks;     ///< VT_PICKS: 누른 점
            float close = 9.0f;    ///< VT_PICKS: 닫힘 반경(픽셀)
            int subpath = -1;      ///< VT_SUBPATH: 윤곽 번호(VT 결과 차례)
            float fpArea = 0.0f;   ///< VT 지문: 부호 넓이·경계 상자(x0, y0, x1, y1)
            float fpBox[4] = {};
            int degenerateKey = -1;///< DEGENERATE: U 의 키(키 둘이면 반대 키)
            int degenerateOf = -1; ///< DEGENERATE: U 의 곡선 번호(degenerateKey 안)
            int alongCurve = -1;   ///< DEGENERATE: 이 키의 가림 윤곽 곡선 번호(C)
            vec2 alongRange[2];    ///< DEGENERATE: C 위 구간 양끝(좌표 — C 의 점 차례로 [0] → [1], 읽을 때 C 로 투영)
        };

        /// 짝(n-튜플, spec-47a 축 3): 키마다 곡선 하나(빈 키는 −1) + 닻(넓이 있는 키마다 같은 수, 좌표 — 굽힐 때 곡선 위 가장 가까운 점으로
        /// 투영, 축 6). 산 곡선이 둘 이상이면 산 짝, 모든 키가 차야 굽힘(WK6).
        struct CurvePair {
            static_assert(MAX_KEYS == 8, "curve 처음 값");
            int curve[MAX_KEYS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
            Array<vec2> anchors[MAX_KEYS];
            bool dead = false;
            bool expectOcclusion = false;   ///< 파일 expect "occlusion" — 넓이 없음 짝이면 켬(이 짝 둘레 접힘은 의도된 것)
        };

        /// 영역: 경계 짝(둘 다 닫힘) 하나 + 안쪽 짝 + 그리는 순서 z(작으면 뒤).
        struct Region {
            Array<int> inner;
            int boundary = -1;
            int z = 0;
            bool dead = false;
            WarpKernelBlend blend;   ///< 덮어쓰기(음수 = 전역 값을 씀, spec-47a 축 10)
        };

        /// 폴리라인 호 길이 걷기(굽기·고르기·현 나누기): 누적 길이 표로 호 길이 s 의 점, 점에서 가장 가까운 s. reversed 면 거꾸로 걸음.
        struct ArcWalk {
            const vec2* p = nullptr;
            uint32_t n = 0;
            bool closed = false;
            bool reversed = false;
            Array<float> cum;      ///< cum[i] = 걷는 차례 i 번째 점까지 길이, 닫히면 cum[n] = 전체
            float total = 0.0f;

            void build(const Array<vec2>& pts, bool closedWalk, bool reversedWalk) {
                p = pts.data();
                n = uint32_t(pts.size());
                closed = closedWalk && n >= 3;
                reversed = reversedWalk;
                cum.clear();
                total = 0.0f;
                if (n == 0) { return; }
                cum.pushBack(0.0f);
                const uint32_t segs = n - 1 + (closed ? 1u : 0u);
                for (uint32_t i = 0; i < segs; ++i) {
                    const vec2 a = vertex(i), b = vertex((i + 1) % n);
                    total += std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
                    cum.pushBack(total);
                }
            }

            vec2 vertex(uint32_t i) const { return reversed ? p[n - 1 - i] : p[i]; }

            /// 호 길이 s 의 점(닫히면 s 를 [0, total) 로 감고, 열리면 양 끝으로 붙임).
            vec2 at(float s) const {
                if (n == 0) { return vec2(0, 0); }
                if (n == 1 || total <= 0.0f) { return vertex(0); }
                if (closed) {
                    s = std::fmod(s, total);
                    s = s < 0.0f ? s + total : s;
                }
                else { s = s < 0.0f ? 0.0f : (s > total ? total : s); }
                uint32_t lo = 0, hi = uint32_t(cum.size()) - 1;   // cum[lo] <= s < cum[hi]
                while (hi - lo > 1) {
                    const uint32_t mid = (lo + hi) / 2;
                    if (cum[mid] <= s) { lo = mid; }
                    else { hi = mid; }
                }
                const vec2 a = vertex(lo), b = vertex((lo + 1) % n);
                const float l = cum[lo + 1] - cum[lo];
                const float f = l > 0.0f ? (s - cum[lo]) / l : 0.0f;
                return vec2(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f);
            }

            /// q 에서 가장 가까운 점의 호 길이(dist 에 거리).
            float project(const vec2& q, float* dist) const {
                float best = 3.0e38f, bestS = 0.0f;
                if (n == 1) {
                    best = std::sqrt((q.x - p[0].x) * (q.x - p[0].x) + (q.y - p[0].y) * (q.y - p[0].y));
                }
                for (uint32_t i = 0; i + 1 < cum.size(); ++i) {
                    const vec2 a = vertex(i), b = vertex((i + 1) % n);
                    const float dx = b.x - a.x, dy = b.y - a.y;
                    const float ll = dx * dx + dy * dy;
                    float f = ll > 0.0f ? ((q.x - a.x) * dx + (q.y - a.y) * dy) / ll : 0.0f;
                    f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                    const float px = a.x + dx * f - q.x, py = a.y + dy * f - q.y;
                    const float d = std::sqrt(px * px + py * py);
                    if (d < best) {
                        best = d;
                        bestS = cum[i] + (cum[i + 1] - cum[i]) * f;
                    }
                }
                if (dist) { *dist = best; }
                return bestS;
            }

            /// 부호 있는 넓이(닫힌 곡선, 걷는 차례 — 화면 좌표라 시계 방향이 양수).
            float area() const {
                float a = 0.0f;
                for (uint32_t i = 0; i < n; ++i) {
                    const vec2 u = vertex(i), v = vertex((i + 1) % n);
                    a += u.x * v.y - v.x * u.y;
                }
                return 0.5f * a;
            }
        };

        /// 연산 사슬 걸기(Curve::raw → ops 차례로 → points). 작업 버퍼를 다음 호출에 다시 씁니다.
        struct CurveShaper {
            Array<vec2> a, b, c;
            Array<uint32_t> order;
            Array<uint8_t> keep;
            Array<float> weight;

            static float shoelace(const Array<vec2>& p) {
                float s = 0.0f;
                for (size_t i = 0; i < p.size(); ++i) {
                    const vec2 u = p[i], v = p[(i + 1) % p.size()];
                    s += u.x * v.y - v.x * u.y;
                }
                return 0.5f * s;
            }

            void apply(Curve* cv) {
                if (cv->raw.empty()) { cv->raw.assign(cv->points.data(), cv->points.size()); }
                a.assign(cv->raw.data(), cv->raw.size());
                for (const CurveOp& op : cv->ops) {
                    if (op.kind == CurveOp::Kind::HULL) { hull(cv->closed); }
                    else if (op.kind == CurveOp::Kind::SMOOTH) { smooth(op.value, cv->closed); }
                    else { simplify(op.value, cv->closed); }
                }
                cv->points.assign(a.data(), a.size());
                if (cv->ops.empty()) { cv->raw.clear(); }
            }

            /// 볼록 껍질(단조 사슬). x, y 차례 정렬은 더미 정렬(heap). 결과 감김을 원래 감김에 맞춤.
            void hull(bool closed) {
                const uint32_t n = uint32_t(a.size());
                if (!closed || n < 3) { return; }
                const float sign0 = shoelace(a);
                order.resize(n);
                for (uint32_t i = 0; i < n; ++i) { order[i] = i; }
                const vec2* p = a.data();
                const auto less = [p](uint32_t i, uint32_t j) { return p[i].x < p[j].x || (p[i].x == p[j].x && p[i].y < p[j].y); };
                for (uint32_t end = n; end > 1; --end) {
                    // 힙 만들기는 첫 바퀴에서, 그 뒤로는 뿌리를 끝으로 보내고 다시 내림.
                    if (end == n) {
                        for (uint32_t r = n / 2; r-- > 0;) {
                            uint32_t i = r;
                            for (;;) {
                                uint32_t m = i, l = 2 * i + 1, rr = 2 * i + 2;
                                if (l < n && less(order[m], order[l])) { m = l; }
                                if (rr < n && less(order[m], order[rr])) { m = rr; }
                                if (m == i) { break; }
                                const uint32_t t = order[i]; order[i] = order[m]; order[m] = t;
                                i = m;
                            }
                        }
                    }
                    const uint32_t t = order[0]; order[0] = order[end - 1]; order[end - 1] = t;
                    uint32_t i = 0;
                    const uint32_t lim = end - 1;
                    for (;;) {
                        uint32_t m = i, l = 2 * i + 1, rr = 2 * i + 2;
                        if (l < lim && less(order[m], order[l])) { m = l; }
                        if (rr < lim && less(order[m], order[rr])) { m = rr; }
                        if (m == i) { break; }
                        const uint32_t u = order[i]; order[i] = order[m]; order[m] = u;
                        i = m;
                    }
                }
                b.resize(2 * size_t(n));
                uint32_t k = 0;
                const auto cross = [](const vec2& o, const vec2& u, const vec2& v) { return (u.x - o.x) * (v.y - o.y) - (u.y - o.y) * (v.x - o.x); };
                for (uint32_t i = 0; i < n; ++i) {
                    while (k >= 2 && cross(b[k - 2], b[k - 1], p[order[i]]) <= 0.0f) { --k; }
                    b[k++] = p[order[i]];
                }
                for (uint32_t i = n - 1, t = k + 1; i-- > 0;) {
                    while (k >= t && cross(b[k - 2], b[k - 1], p[order[i]]) <= 0.0f) { --k; }
                    b[k++] = p[order[i]];
                }
                b.resize(k > 1 ? k - 1 : k);
                if (b.size() < 3) { return; }
                if ((shoelace(b) > 0.0f) != (sign0 > 0.0f)) {
                    for (size_t i = 0, j = b.size() - 1; i < j; ++i, --j) {
                        const vec2 t = b[i]; b[i] = b[j]; b[j] = t;
                    }
                }
                a.assign(b.data(), b.size());
            }

            /// 호 길이 가우시안: 간격 max(0.25, σ/2) 로 다시 찍고 ±3σ 이웃 가중 평균. 열린 곡선은 양 끝 고정.
            void smooth(float sigma, bool closed) {
                if (sigma <= 0.0f || a.size() < 2) { return; }
                ArcWalk w;
                w.build(a, closed, false);
                if (w.total <= 0.0f) { return; }
                const float step = sigma * 0.5f > 0.25f ? sigma * 0.5f : 0.25f;
                uint32_t m = uint32_t(w.total / step);
                m = closed ? (m < 3 ? 3 : m) : (m < 1 ? 2 : m + 1);
                const float h = closed ? w.total / float(m) : w.total / float(m - 1);
                b.resize(m);
                for (uint32_t j = 0; j < m; ++j) { b[j] = w.at(float(j) * h); }
                int kmax = int(std::ceil(3.0f * sigma / h));
                kmax = closed && kmax > int(m / 2) ? int(m / 2) : kmax;
                weight.resize(size_t(kmax) + 1);
                for (int k = 0; k <= kmax; ++k) { weight[size_t(k)] = std::exp(-0.5f * (float(k) * h / sigma) * (float(k) * h / sigma)); }
                c.resize(m);
                for (uint32_t j = 0; j < m; ++j) {
                    if (!closed && (j == 0 || j + 1 == m)) {
                        c[j] = b[j];
                        continue;
                    }
                    float sx = 0.0f, sy = 0.0f, sw = 0.0f;
                    for (int k = -kmax; k <= kmax; ++k) {
                        int i = int(j) + k;
                        if (closed) { i = ((i % int(m)) + int(m)) % int(m); }
                        else if (i < 0 || i >= int(m)) { continue; }
                        const float g = weight[size_t(k < 0 ? -k : k)];
                        sx += b[size_t(i)].x * g;
                        sy += b[size_t(i)].y * g;
                        sw += g;
                    }
                    c[j] = vec2(sx / sw, sy / sw);
                }
                a.assign(c.data(), c.size());
            }

            /// 더글러스–포이커. 닫힌 곡선은 0 번과 거기서 가장 먼 점을 고정해 두 토막으로.
            void simplify(float eps, bool closed) {
                const uint32_t n = uint32_t(a.size());
                if (eps <= 0.0f || n < 3) { return; }
                keep.resize(n);
                for (uint32_t i = 0; i < n; ++i) { keep[i] = 0; }
                keep[0] = 1;
                uint32_t far = n - 1;
                if (closed) {
                    float best = -1.0f;
                    for (uint32_t i = 1; i < n; ++i) {
                        const float d = (a[i].x - a[0].x) * (a[i].x - a[0].x) + (a[i].y - a[0].y) * (a[i].y - a[0].y);
                        if (d > best) { best = d; far = i; }
                    }
                }
                keep[far] = 1;
                // 토막 스택(order 에 i, j 짝). 닫힌 곡선의 둘째 토막은 far → n(= 0 번).
                order.clear();
                order.pushBack(0);
                order.pushBack(far);
                if (closed) {
                    order.pushBack(far);
                    order.pushBack(n);
                }
                while (!order.empty()) {
                    const uint32_t j = order.back(); order.popBack();
                    const uint32_t i = order.back(); order.popBack();
                    const vec2 p = a[i % n], q = a[j % n];
                    const float dx = q.x - p.x, dy = q.y - p.y, ll = dx * dx + dy * dy;
                    float best = -1.0f;
                    uint32_t at = i;
                    for (uint32_t k = i + 1; k < j; ++k) {
                        const vec2 r = a[k];
                        float f = ll > 0.0f ? ((r.x - p.x) * dx + (r.y - p.y) * dy) / ll : 0.0f;
                        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                        const float ex = p.x + dx * f - r.x, ey = p.y + dy * f - r.y;
                        const float d = ex * ex + ey * ey;
                        if (d > best) { best = d; at = k; }
                    }
                    if (at != i && best > eps * eps) {
                        keep[at] = 1;
                        order.pushBack(i);
                        order.pushBack(at);
                        order.pushBack(at);
                        order.pushBack(j);
                    }
                }
                b.clear();
                for (uint32_t i = 0; i < n; ++i) {
                    if (keep[i]) { b.pushBack(a[i]); }
                }
                if (b.size() >= (closed ? 3u : 2u)) { a.assign(b.data(), b.size()); }
            }
        };

        /// 키 하나의 VT 따기(spec-47a §2-1, tools/yr_vectrace/core): 나눠 따기(프레임마다 step)와 편 윤곽(고르기·보기용).
        struct TraceKey {
            VectorTracer tracer;
            TraceResult result;
            bool running = false;
            bool valid = false;
            int32_t threshold = -1;        ///< 문턱(−1 = 자동 Otsu — 따고 나면 쓴 값)
            String svgHash;                ///< 따낸 SVG 의 "fnv1a64:…"(파일 vt[].svgHash)
            Array<TracePoint> pts;         ///< 편 윤곽(윤곽 i = [ends[i−1], ends[i]))
            Array<uint32_t> ends;
            Array<float> area;             ///< 윤곽마다 편 다각형의 |넓이|
            Array<float> box;              ///< 윤곽마다 x0, y0, x1, y1

            static constexpr float SMOOTH = 0.5f;
            static constexpr float FLATTEN = 0.25f;

            void start(const uint8_t* rgba, uint32_t width, uint32_t height) {
                TraceParams p;
                p.threshold = threshold;
                p.smooth = SMOOTH;
                valid = false;
                running = tracer.begin(rgba, width, height, p, &result);
            }

            /// 프레임마다 부름. 이번에 끝났으면 true(성공이면 valid).
            bool step(uint32_t budgetMicros) {
                if (!running) { return false; }
                const bool ok = tracer.step(budgetMicros);
                if (!tracer.done()) { return false; }
                running = false;
                if (!ok) { return true; }
                result.flatten(FLATTEN, &pts, &ends);
                area.clear();
                box.clear();
                for (uint32_t i = 0; i < ends.size(); ++i) {
                    const uint32_t first = i == 0 ? 0 : ends[i - 1];
                    float s = 0.0f, x0 = 3e38f, y0 = 3e38f, x1 = -3e38f, y1 = -3e38f;
                    for (uint32_t k = first; k < ends[i]; ++k) {
                        const TracePoint u = pts[k], v = pts[k + 1 < ends[i] ? k + 1 : first];
                        s += u.x * v.y - v.x * u.y;
                        x0 = u.x < x0 ? u.x : x0;
                        y0 = u.y < y0 ? u.y : y0;
                        x1 = u.x > x1 ? u.x : x1;
                        y1 = u.y > y1 ? u.y : y1;
                    }
                    area.pushBack(std::fabs(0.5f * s));
                    box.pushBack(x0);
                    box.pushBack(y0);
                    box.pushBack(x1);
                    box.pushBack(y1);
                }
                threshold = result.threshold;
                String svg;
                result.writeSvg(&svg);
                uint64_t h = 1469598103934665603ull;
                for (size_t i = 0; i < svg.size(); ++i) {
                    h ^= uint64_t(uint8_t(svg.data()[i]));
                    h *= 1099511628211ull;
                }
                char hs[32];
                std::snprintf(hs, sizeof(hs), "fnv1a64:%016llx", static_cast<unsigned long long>(h));
                svgHash = hs;
                valid = true;
                return true;
            }

            /// q 를 품는 가장 작은 윤곽(편 다각형, 짝홀 규칙 — 구멍 윤곽도 그 안을 품음), 없으면 −1.
            int contourAt(const vec2& q) const {
                int best = -1;
                for (uint32_t i = 0; i < ends.size(); ++i) {
                    if (q.x < box[4 * i] || q.y < box[4 * i + 1] || q.x > box[4 * i + 2] || q.y > box[4 * i + 3]) { continue; }
                    if (best >= 0 && area[i] >= area[size_t(best)]) { continue; }
                    const uint32_t first = i == 0 ? 0 : ends[i - 1];
                    bool in = false;
                    for (uint32_t k = first; k < ends[i]; ++k) {
                        const TracePoint u = pts[k], v = pts[k + 1 < ends[i] ? k + 1 : first];
                        if ((u.y > q.y) != (v.y > q.y) && q.x < u.x + (v.x - u.x) * (q.y - u.y) / (v.y - u.y)) { in = !in; }
                    }
                    if (in) { best = int(i); }
                }
                return best;
            }
        };

        /// VT 곡선 다시 만들기(spec-47a §2-1, regs.py region() 꼴): VT_PICKS 는 누른 점마다 그것을 품는 가장 작은 윤곽을 채워 합치고
        /// 닫힘(반경 close — 챔퍼 3-4 거리로 넓히고 좁힘)을 건 덩이를 다시 따서 가장 큰 바깥 윤곽, VT_SUBPATH 는 지문(경계 상자·넓이)이
        /// 가장 가까운 윤곽. 그다음 지문을 새로 적고 연산 사슬을 다시 겁니다.
        struct RegionPicker {
            Array<uint8_t> mask;
            Array<int32_t> dist;
            Array<uint8_t> rgba;
            Array<float> xs;
            Array<int> chosen;
            Array<TracePoint> fp;
            Array<uint32_t> fe;
            Array<vec2> tmp;
            VectorTracer tracer;
            TraceResult result;

            /// 0 ~ w·h 상자 안 거리 변환(챔퍼 3-4). fg 면 0 에서 시작(src[i] == target), 상자 밖은 outside.
            void chamfer(uint32_t w, uint32_t h, uint8_t target, int32_t outside) {
                const int32_t farAway = 1 << 28;
                dist.resize(size_t(w) * h);
                for (size_t i = 0; i < dist.size(); ++i) { dist[i] = mask[i] == target ? 0 : farAway; }
                const auto at = [&](int x, int y) -> int32_t { return (x < 0 || y < 0 || x >= int(w) || y >= int(h)) ? outside : dist[size_t(y) * w + size_t(x)]; };
                for (int y = 0; y < int(h); ++y) for (int x = 0; x < int(w); ++x) {
                    int32_t d = dist[size_t(y) * w + size_t(x)];
                    const int32_t c[4] = { at(x - 1, y) + 3, at(x, y - 1) + 3, at(x - 1, y - 1) + 4, at(x + 1, y - 1) + 4 };
                    for (int k = 0; k < 4; ++k) { d = c[k] < d ? c[k] : d; }
                    dist[size_t(y) * w + size_t(x)] = d;
                }
                for (int y = int(h) - 1; y >= 0; --y) for (int x = int(w) - 1; x >= 0; --x) {
                    int32_t d = dist[size_t(y) * w + size_t(x)];
                    const int32_t c[4] = { at(x + 1, y) + 3, at(x, y + 1) + 3, at(x + 1, y + 1) + 4, at(x - 1, y + 1) + 4 };
                    for (int k = 0; k < 4; ++k) { d = c[k] < d ? c[k] : d; }
                    dist[size_t(y) * w + size_t(x)] = d;
                }
            }

            bool rebuild(const TraceKey& key, uint32_t width, uint32_t height, Curve* cv, CurveShaper* shaper) {
                if (!key.valid) { return false; }
                tmp.clear();
                if (cv->source == CurveSource::VT_SUBPATH) {
                    int best = -1;
                    float bestScore = 3e38f;
                    for (uint32_t i = 0; i < key.ends.size(); ++i) {
                        float s = 0.0f;
                        for (int k = 0; k < 4; ++k) { s += std::fabs(key.box[4 * i + uint32_t(k)] - cv->fpBox[k]); }
                        s += std::sqrt(std::fabs(key.area[i] - std::fabs(cv->fpArea)));
                        if (s < bestScore) { bestScore = s; best = int(i); }
                    }
                    if (best < 0) { return false; }
                    cv->subpath = best;
                    const uint32_t first = best == 0 ? 0 : key.ends[uint32_t(best) - 1];
                    for (uint32_t k = first; k < key.ends[uint32_t(best)]; ++k) { tmp.pushBack(vec2(key.pts[k].x, key.pts[k].y)); }
                }
                else if (cv->source == CurveSource::VT_PICKS) {
                    chosen.clear();
                    float bx0 = 3e38f, by0 = 3e38f, bx1 = -3e38f, by1 = -3e38f;
                    for (const vec2& q : cv->picks) {
                        const int c = key.contourAt(q);
                        if (c < 0) { continue; }
                        chosen.pushBack(c);
                        bx0 = key.box[4 * uint32_t(c)] < bx0 ? key.box[4 * uint32_t(c)] : bx0;
                        by0 = key.box[4 * uint32_t(c) + 1] < by0 ? key.box[4 * uint32_t(c) + 1] : by0;
                        bx1 = key.box[4 * uint32_t(c) + 2] > bx1 ? key.box[4 * uint32_t(c) + 2] : bx1;
                        by1 = key.box[4 * uint32_t(c) + 3] > by1 ? key.box[4 * uint32_t(c) + 3] : by1;
                    }
                    if (chosen.empty()) { return false; }
                    const float margin = (cv->close > 0.0f ? cv->close : 0.0f) + 2.0f;
                    const int x0 = int(std::floor(bx0 - margin)) < 0 ? 0 : int(std::floor(bx0 - margin));
                    const int y0 = int(std::floor(by0 - margin)) < 0 ? 0 : int(std::floor(by0 - margin));
                    const int x1 = int(std::ceil(bx1 + margin)) > int(width) ? int(width) : int(std::ceil(bx1 + margin));
                    const int y1 = int(std::ceil(by1 + margin)) > int(height) ? int(height) : int(std::ceil(by1 + margin));
                    if (x1 - x0 < 2 || y1 - y0 < 2) { return false; }
                    const uint32_t w = uint32_t(x1 - x0), h = uint32_t(y1 - y0);
                    mask.resize(size_t(w) * h);
                    for (size_t i = 0; i < mask.size(); ++i) { mask[i] = 0; }
                    // 고른 윤곽마다 짝홀 주사선 채우기(픽셀 가운데 기준), 합집합.
                    for (int c : chosen) {
                        const uint32_t first = c == 0 ? 0 : key.ends[uint32_t(c) - 1], last = key.ends[uint32_t(c)];
                        for (uint32_t y = 0; y < h; ++y) {
                            const float yc = float(y0) + float(y) + 0.5f;
                            xs.clear();
                            for (uint32_t k = first; k < last; ++k) {
                                const TracePoint u = key.pts[k], v = key.pts[k + 1 < last ? k + 1 : first];
                                if ((u.y > yc) != (v.y > yc)) {
                                    const float x = u.x + (v.x - u.x) * (yc - u.y) / (v.y - u.y);
                                    size_t at = xs.size();
                                    xs.pushBack(x);
                                    while (at > 0 && xs[at - 1] > x) { xs[at] = xs[at - 1]; --at; }
                                    xs[at] = x;
                                }
                            }
                            for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                                int xa = int(std::ceil(xs[k] - 0.5f)) - x0, xb = int(std::ceil(xs[k + 1] - 0.5f)) - x0;
                                xa = xa < 0 ? 0 : xa;
                                xb = xb > int(w) ? int(w) : xb;
                                for (int x = xa; x < xb; ++x) { mask[size_t(y) * w + size_t(x)] = 1; }
                            }
                        }
                    }
                    // 닫힘: 반경 close 로 넓히고(전경까지 거리 ≤ 3r) 좁힘(배경까지 거리 > 3r).
                    if (cv->close > 0.0f) {
                        const int32_t r3 = int32_t(std::lround(3.0f * cv->close));
                        chamfer(w, h, 1, 1 << 28);
                        for (size_t i = 0; i < mask.size(); ++i) { mask[i] = dist[i] <= r3 ? 1 : 0; }
                        chamfer(w, h, 0, 0);
                        for (size_t i = 0; i < mask.size(); ++i) { mask[i] = dist[i] > r3 ? 1 : 0; }
                    }
                    rgba.resize(mask.size() * 4);
                    for (size_t i = 0; i < mask.size(); ++i) {
                        rgba[4 * i] = rgba[4 * i + 1] = rgba[4 * i + 2] = mask[i] ? 0 : 255;
                        rgba[4 * i + 3] = 255;
                    }
                    TraceParams p;
                    p.threshold = 128;
                    p.smooth = TraceKey::SMOOTH;
                    if (!tracer.trace(rgba.data(), w, h, p, &result)) { return false; }
                    int best = -1;
                    for (uint32_t i = 0; i < result.contours.size(); ++i) {
                        if (!result.contours[i].hole && (best < 0 || result.contours[i].area > result.contours[size_t(best)].area)) { best = int(i); }
                    }
                    if (best < 0) { return false; }
                    result.flatten(TraceKey::FLATTEN, uint32_t(best), 1, &fp, &fe);
                    for (const TracePoint& t : fp) { tmp.pushBack(vec2(t.x + float(x0), t.y + float(y0))); }
                }
                else { return false; }
                if (tmp.size() < 3) { return false; }
                // 지문.
                cv->fpArea = CurveShaper::shoelace(tmp);
                cv->fpBox[0] = cv->fpBox[1] = 3e38f;
                cv->fpBox[2] = cv->fpBox[3] = -3e38f;
                for (const vec2& q : tmp) {
                    cv->fpBox[0] = q.x < cv->fpBox[0] ? q.x : cv->fpBox[0];
                    cv->fpBox[1] = q.y < cv->fpBox[1] ? q.y : cv->fpBox[1];
                    cv->fpBox[2] = q.x > cv->fpBox[2] ? q.x : cv->fpBox[2];
                    cv->fpBox[3] = q.y > cv->fpBox[3] ? q.y : cv->fpBox[3];
                }
                cv->closed = true;
                cv->raw.assign(tmp.data(), tmp.size());
                shaper->apply(cv);
                return true;
            }
        };

        /// 곡선 사영(spec-47a 축 7 (d)): C 의 구간 [r0 → r1](C 의 점 차례, 닫힌 C 는 감아 돎) 위로 점을 가장 가까운 점에 사영. 도달 범위 검사 —
        /// 발이 구간 끝에 붙었거나(법선 사영이 아님) 곡률 중심 쪽으로 곡률 반지름 넘게 떨어지면 범위 밖(사이 윤곽이 뒤집힐 수 있음).
        struct CurveProjector {
            Array<vec2> sub;
            ArcWalk walk;

            /// C 와 구간 양끝 좌표로 구간을 만듦. 양끝은 C 로 투영(축 6 과 같은 꼴).
            bool build(const Curve& c, const vec2 range[2]) {
                ArcWalk w;
                w.build(c.points, c.closed, false);
                sub.clear();
                if (w.n == 0) { return false; }
                float s0 = w.project(range[0], nullptr), s1 = w.project(range[1], nullptr);
                if (w.closed) { s1 = s1 < s0 ? s1 + w.total : s1; }
                else if (s1 < s0) {
                    const float t = s0; s0 = s1; s1 = t;
                }
                sub.pushBack(w.at(s0));
                const uint32_t rounds = w.closed ? 2u : 1u;
                for (uint32_t i = 0; i < rounds * w.n; ++i) {
                    const float ci = w.cum[i % w.n] + (i >= w.n ? w.total : 0.0f);
                    if (ci > s0 + 1e-3f && ci < s1 - 1e-3f) { sub.pushBack(w.vertex(i % w.n)); }
                }
                sub.pushBack(w.at(s1));
                walk.build(sub, false, false);
                return true;
            }

            vec2 project(const vec2& q) const { return walk.at(walk.project(q, nullptr)); }

            bool outOfReach(const vec2& q) const {
                float d = 0.0f;
                const float s = walk.project(q, &d);
                if (d < 0.5f) { return false; }
                if (walk.total <= 1e-3f) { return false; }   // C 가 점 하나: 모두 그 점으로 모임(뒤집힘 없음)
                if (s <= 1e-3f || s >= walk.total - 1e-3f) { return true; }
                const float h = d > 2.0f ? d : 2.0f;
                const vec2 p0 = walk.at(s - h), p1 = walk.at(s), p2 = walk.at(s + h);
                const float ax = p1.x - p0.x, ay = p1.y - p0.y, bx = p2.x - p1.x, by = p2.y - p1.y;
                const float cr = ax * by - ay * bx;
                if (std::fabs(cr) < 1e-6f) { return false; }
                const float la = std::sqrt(ax * ax + ay * ay), lb = std::sqrt(bx * bx + by * by);
                const float cx = p2.x - p0.x, cy = p2.y - p0.y;
                const float radius = la * lb * std::sqrt(cx * cx + cy * cy) / (2.0f * std::fabs(cr));
                // q 가 곡률 중심 쪽(꺾이는 쪽)에 있고 반지름 넘게 떨어짐.
                const float side = ax * (q.y - p0.y) - ay * (q.x - p0.x);
                return (side > 0.0f) == (cr > 0.0f) && d >= radius;
            }
        };

        /// 편집 모델(spec-47a): 키 둘의 곡선·짝·영역. 지운 것은 표시만 하고(번호가 그대로라 짝·영역이 가리키는 번호가 안 바뀜), 쓰는 쪽은
        /// curveLive·pairLive 로 거릅니다. 현으로 나눈 원래 곡선은 hidden 이라 그 곡선의 짝은 죽은 셈이고, 합치면 되살아남.
        struct EditModel {
            Array<Curve> curves[MAX_KEYS];   ///< 키마다 곡선(키 번호로 — 화면 칸 번호 아님)
            int keyCount = 2;
            Array<CurvePair> pairs;
            Array<Region> regions;
            WarpKernelBlend blend;        ///< 전역 섞기(파일 맨 위 blend — 음수면 엔진 기본값)
            WarpKernelBlend outerBlend;   ///< 바깥 커널 덮어쓰기(파일 outer.blend — 앱에는 고치는 칸이 없음, 열고 저장만)

            void clear() {
                for (Array<Curve>& cs : curves) { cs.clear(); }
                pairs.clear();
                regions.clear();
                blend = WarpKernelBlend();
                outerBlend = WarpKernelBlend();
            }

            bool curveLive(int k, int c) const {
                return k >= 0 && k < keyCount && c >= 0 && c < int(curves[k].size()) && !curves[k][c].dead && !curves[k][c].hidden;
            }

            /// 짝 i 가 키 k 에 산 곡선을 가짐.
            bool pairHas(int i, int k) const { return curveLive(k, pairs[i].curve[k]); }

            /// 산 짝: 지우지 않았고 산 곡선이 둘 이상.
            bool pairLive(int i) const {
                if (i < 0 || i >= int(pairs.size()) || pairs[i].dead) { return false; }
                int n = 0;
                for (int k = 0; k < keyCount; ++k) { n += pairHas(i, k) ? 1 : 0; }
                return n >= 2;
            }

            /// 모든 키가 찬 산 짝(굽는 짝).
            bool pairComplete(int i) const {
                if (!pairLive(i)) { return false; }
                for (int k = 0; k < keyCount; ++k) {
                    if (!pairHas(i, k)) { return false; }
                }
                return true;
            }

            /// 두 키(화면 칸 둘)에 다 산 곡선이 있는 산 짝 — 편집은 이것만 봄.
            bool pairShown(int i, int ka, int kb) const { return pairLive(i) && pairHas(i, ka) && pairHas(i, kb); }

            /// 산 넓이 있는 곡선이 모두 닫힘(넓이 없음 곡선은 U 를 따름).
            bool pairClosed(int i) const {
                for (int k = 0; k < keyCount; ++k) {
                    if (!pairHas(i, k)) { continue; }
                    const Curve& cv = curves[k][pairs[i].curve[k]];
                    if (cv.source != CurveSource::DEGENERATE && !cv.closed) { return false; }
                }
                return true;
            }

            /// 키 k 의 곡선 c 를 쓰는 산 짝(없으면 −1).
            int pairOf(int k, int c) const {
                for (int i = 0; i < int(pairs.size()); ++i) {
                    if (pairLive(i) && pairs[i].curve[k] == c) { return i; }
                }
                return -1;
            }

            /// 산 영역(경계 짝이 살아 있고 닫힘).
            bool regionLive(int r) const {
                return r >= 0 && r < int(regions.size()) && !regions[r].dead && pairLive(regions[r].boundary) && pairClosed(regions[r].boundary);
            }

            /// 짝 i 를 경계로 쓰는 산 영역(없으면 −1).
            int regionOfBoundary(int i) const {
                for (int r = 0; r < int(regions.size()); ++r) {
                    if (regionLive(r) && regions[r].boundary == i) { return r; }
                }
                return -1;
            }

            /// 키 s 에서 q 에 가장 가까운 산 곡선(tol 안, 없으면 −1). sOut 에 그 곡선 위 호 길이.
            int pick(int s, const vec2& q, float tol, float* sOut) const {
                int best = -1;
                float bestD = tol;
                ArcWalk w;
                for (int c = 0; c < int(curves[s].size()); ++c) {
                    if (!curveLive(s, c)) { continue; }
                    w.build(curves[s][c].points, curves[s][c].closed, false);
                    float d = 0.0f;
                    const float at = w.project(q, &d);
                    if (d <= bestD) {
                        bestD = d;
                        best = c;
                        if (sOut) { *sOut = at; }
                    }
                }
                return best;
            }

            /// 닫힌 곡선 c 를 호 길이 s0·s1 두 점 사이 현으로 나눕니다: 조각 0 = s0 → s1 호(+ 닫는 선분 = 현), 조각 1 = s1 → s0 호. 원래 곡선은 hidden.
            bool split(int s, int c, float s0, float s1) {
                ArcWalk w;
                w.build(curves[s][c].points, true, false);
                if (!w.closed || w.total <= 0.0f) { return false; }
                const float gap = std::fabs(s1 - s0);
                if (gap < 2.0f || w.total - gap < 2.0f) { return false; }
                const vec2 e0 = w.at(s0), e1 = w.at(s1);
                for (int k = 0; k < 2; ++k) {
                    const float from = k == 0 ? s0 : s1;
                    float to = k == 0 ? s1 : s0;
                    to = to < from ? to + w.total : to;
                    Curve piece;
                    piece.closed = true;
                    piece.splitOf = c;
                    piece.piece = k;
                    piece.chord[0] = e0;
                    piece.chord[1] = e1;
                    piece.points.pushBack(w.at(from));
                    // 사이 꼭짓점(두 바퀴 표에서 from < cum < to).
                    for (uint32_t i = 0; i < 2 * w.n; ++i) {
                        const float ci = w.cum[i % w.n] + (i >= w.n ? w.total : 0.0f);
                        if (ci > from + 1e-3f && ci < to - 1e-3f) { piece.points.pushBack(w.vertex(i % w.n)); }
                    }
                    piece.points.pushBack(w.at(to));
                    curves[s].pushBack(static_cast<Curve&&>(piece));
                }
                curves[s][c].hidden = true;
                return true;
            }

            /// 조각 c 와 그 짝 조각을 지우고 원래 곡선을 되살립니다.
            void merge(int s, int c) {
                const int parent = curves[s][c].splitOf;
                if (parent < 0) { return; }
                for (int k = 0; k < int(curves[s].size()); ++k) {
                    if (!curves[s][k].dead && curves[s][k].splitOf == parent) { curves[s][k].dead = true; }
                }
                curves[s][parent].hidden = false;
            }
        };

        class LwApp final : public Updatee, public PassRecorder {
        public:
            LwApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                gApp = this;
                Context::callOnTerminate([this] {
                    release();
                    gApp = nullptr;
                    delete this;
                });
            }

        private:
            static LwApp* gApp;
            // ---- 애셋·UI ----
            UniquePtr<AssetManager> assets;
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list;
            ui::Element* mainPanel = nullptr;
            ui::Element* side = nullptr;
            ui::Element* viewBox = nullptr;
            ui::Text* nameText = nullptr;
            ui::Text* statusText = nullptr;
            ui::Slider* tSlider = nullptr;
            ui::Slider* cyclesSlider = nullptr;
            ui::Check* borderCheck = nullptr;
            ui::Check* strokesCheck = nullptr;
            ui::Check* foldsCheck = nullptr;     // A 접힘(빨강)
            ui::Check* foldsBCheck = nullptr;    // B 접힘(초록)
            ui::Slider* blendThreshold = nullptr;
            ui::Slider* blendBlur = nullptr;
            ui::Check* regionBlendCheck = nullptr;   // 고른 영역만 덮어쓰기
            int blendSyncedRegion = -2;              // 섞기 칸을 맞춘 고른 영역(바뀌면 다시 맞춤)
            Array<uint8_t> foldBits;                 // 픽셀마다 접힘 비트(1 = A, 2 = B) — 체크를 바꾸면 덮개만 다시 칠함
            // ---- 장면 ----
            UniquePtr<PresentGraph> present;
            SpritePipeline pipe;
            Sampler nearest;
            /// 칸 넷: 원본 A·B, 결과, 접힘 덮개. 머티리얼·묶음·항목 하나씩.
            enum Pane : uint32_t { P_A, P_B, P_RESULT, P_FOLDS, P_COUNT };
            SpriteMaterial paneMat[P_COUNT];
            SpriteBatch paneBatch[P_COUNT];
            RenderItem2D<> paneItem[P_COUNT];
            bool paneAdded[P_COUNT] = {};
            PolylineMaterial lineMat;
            PolylineBatch lineBatch;
            RenderItem2D<> lineItem;
            bool lineAdded = false;
            Scene2D<> scene;
            View2D view;
            Transform2D<> cameraT;
            bool viewAdded = false;
            // ---- 원본·획 ----
            struct Image {
                Array<uint8_t> rgba;
                uint32_t width = 0, height = 0;
                Texture texture;
                String name;
                String hash;     // 연 파일 바이트의 "fnv1a64:…"(만든 무늬는 빈 글)
            };
            Image image[MAX_KEYS];                 // 키마다 원본
            int viewKey[2] = { 0, 1 };             // 화면 칸 둘(왼쪽 = 섞기 a, 오른쪽 = 섞기 b)이 보이는 키(WK6 — 서로 다름)
            ui::Dropdown* keyPick[2] = {};         // 키 띠: 왼쪽·오른쪽 칸에 보일 키
            EditModel model;
            Curve live;          // 그리는 중인 곡선(그리기 모드)
            int liveSide = -1;   // 누르고 있는 칸(0 = A, 1 = B — 모든 모드), 아니면 −1
            /// 편집 모드(spec-47a §2): 그리기 = 곡선 긋기(놓으면 반대쪽의 짝 없는 첫 곡선과 짝), 짝 = A 곡선·B 곡선을 차례로 두드려 짝,
            /// 닻 = 닻 끌기(곡선 따라 미끄러짐) 또는 한쪽·반대쪽 두드려 새 닻, 현 = 닫힌 곡선 위 두 점 두드려 둘로 나눔(현 가까이 두드리면 합침),
            /// 영역 = 닫힌 짝 두드려 영역 만들기·고르기, 고른 영역이 있으면 짝 두드려 안쪽 짝 넣고 빼기,
            /// 윤곽 = VT 윤곽 고르기(두드린 점을 품는 가장 작은 윤곽 — 같은 칸을 잇따라 두드리면 합집합 + 닫힘, Alt 는 윤곽 하나), 곡선 가까이 두드리면 고름.
            /// 넓이 없음 = 짝 없는 곡선 U 를 두드려 반대 키에 곡선 사영 짝(가림 윤곽 C 제안), 반대 키의 다른 곡선을 두드리면 C 를 바꿈, C 위 구간 양끝 끌기.
            enum class Mode : uint32_t { DRAW, PAIR, ANCHOR, CHORD, REGION, TRACE, DEGENERATE };
            Mode mode = Mode::DRAW;
            vec2 pressLocal{ 0, 0 };     // 누른 자리(칸 픽셀)
            bool pressMoved = false;     // 누른 뒤 TAP_PX 넘게 움직임(두드림 아님)
            int pendSide = -1, pendCurve = -1, pendPair = -1;   // 짝·닻·현 모드의 첫 두드림
            float pendS = 0.0f;
            vec2 pendPoint{ 0, 0 };
            int selPair = -1, selAnchor = -1;   // 고른 닻(닻 모드)
            bool dragging = false;              // 고른 닻을 끄는 중
            int selRegion = -1;
            bool outerEnabled = true;           // 바깥 커널(파일 outer.enabled — 앱에는 켜고 끄기가 없음)
            float overlayZoom = 0.0f;           // 덮개를 만든 때의 zoom(닻 네모 크기가 화면 픽셀이라 zoom 이 바뀌면 다시 만듦)
            // ---- VT 윤곽(WK3) ----
            TraceKey trace[MAX_KEYS];               // 키마다 VT 따기
            RegionPicker picker;
            CurveShaper shaper;
            ui::Slider* thresholdSlider[2] = {};
            int selCurveSide = -1, selCurve = -1;   // 윤곽 모드에서 고른 곡선(「덩이 → 거시」·「연산 지우기」 대상)
            int pickSide = -1, pickCurve = -1;      // 누른 점을 더하는 중인 VT 곡선(같은 칸을 잇따라 두드리면 합집합)
            bool altDown = false;                   // 누를 때 Alt(윤곽 하나 고르기)
            Array<int> nestBad;                     // 둥지 어긋남(영역, 짝) 쌍 — 「어긋난 안쪽 빼기」
            // ---- 넓이 없음(WK5) ----
            CurveProjector projector;
            int degPair = -1;                       // 고른 넓이 없음 짝
            int degDrag = -1;                       // 끄는 구간 끝(0·1), 아니면 −1
            Array<vec2> reachBad[2];                // 칸마다 도달 범위 밖 U 점(빨강)
            WarpKernel kernel;   // 짝 획을 구운 것(buildFill) — LineFill 입력과 저장 파일의 굽힌 몫이 이것에서 나옴
            // ---- 노드 ----
            LineFill fill;
            LineWarpCover cover;
            LineWarpBlend warp;
            LineWarpBuild built;                          // lineWarpBuild 결과(엔진 입력 — 단위·덮개 영역·바탕 칸)
            Array<LineFillVertex> vertices;               // 덮개 그리기용 사이 그림 선(kernel.lines 차례 — lineColor 와 맞춤)
            Array<LineFillLine> lines;
            uint32_t canvasWidth = 0, canvasHeight = 0;   // 노드 크기 = 두 원본의 큰 너비·높이(t 로 바뀌지 않음 — 버퍼를 다시 만들지 않게)
            uint32_t boxWidth = 0, boxHeight = 0;         // 사이 그림 상자 = 두 원본 크기의 lerp(t) — 결과 칸·접힘은 이 안만
            uint32_t pairCount = 0, regionCount = 0;   // 산 짝·영역 수(굽기 때)
            Array<uint32_t> lineColor;                  // kernel.lines 마다 덮개 색
            Array<int> linePair;                        // kernel.lines 마다 짝 번호(테두리는 −1)
            Array<uint32_t> lineSegFirst;               // kernel.lines 마다 segStart 시작(끝에 하나 더 — 선 수 + 1)
            Array<uint32_t> segStart;                   // 닻 구간마다 시작 점 번호(선 안)
            String bakeWarn;                            // 굽기 경고(닻 차례 엇갈림·둥지 어긋남 등)
            const detail::GfxObject* shownOutput = nullptr;
            bool fillDirty = true, overlayDirty = true;
            // ---- 접힘 ----
            uint32_t runFrames = 0;        // 남은 「채우기·섞기를 돌릴」 프레임 수(입력이 바뀌면 1 — 그 밖에는 앞 결과를 그대로 보임)
            bool foldDue = false;          // 입력이 바뀐 뒤 장 읽기를 아직 요청하지 않음
            uint32_t recordCount = 0;      // 화면 패스를 기록한 횟수(그래프가 돈 횟수)
            uint32_t recordAtBuild = 0;    // 입력을 바꿀 때의 recordCount — 이보다 커야(바꾼 입력으로 한 번 돈 뒤) 장을 읽음
            uint32_t generation = 0;       // 입력이 바뀔 때마다 +1(늦게 온 읽기를 버림)
            uint32_t readGeneration = 0;
            bool readPending = false;
            uint32_t readParts = 0;                       // 남은 읽기(장·덮개)
            bool readFailed = false;
            Array<float> readField;                       // 읽어 온 장(칸 readSlots 개)
            Array<uint32_t> readCover;                    // 읽어 온 덮개 면 0 ~ COVER_READ_PLANES−1(0 영역 비트, 3·4 믿음 cA·cB float 비트)
            static constexpr uint32_t COVER_READ_PLANES = 5;
            uint32_t readSlots = 0;
            int32_t readBase = -1;
            uint32_t foldsA = 0, foldsB = 0;          // 오류 접힘(의도된 것은 뺌)
            uint32_t foldsExpA = 0, foldsExpB = 0;    // 의도된 접힘(expect occlusion 짝 덩이)
            /// 접힘 덩이(4-이웃): 가장 가까운 굽힌 선과 그 선의 점(닻 구간을 정함), 키별 픽셀 수.
            struct FoldBlob {
                int line = -1;
                uint32_t point = 0;
                uint32_t countA = 0, countB = 0;
                bool expected = false;
            };
            Array<FoldBlob> blobs;
            Array<int32_t> blobOf;                    // 픽셀마다 덩이 번호(−1 = 없음)
            Array<uint32_t> pairFoldA, pairFoldB;     // 짝마다 오류 접힘 수(굽기 때 짝 번호)
            int foldPick = -1;                        // 결과 칸에서 누른 덩이
            bool foldsKnown = false;
            Texture foldTexture;
            Array<uint8_t> foldPixels;
            // ---- 보기·입력 ----
            float zoom = 1.0f;
            vec2 offset{ 0, 0 };
            bool fitMode = true;
            ui::Rect lastViewRect{};
            bool panning = false;
            vec2 panLast{ 0, 0 };
            TimePoint lastRightPress{};
            bool rightPressedBefore = false;
            // 터치(웹·android): 첫 손가락 A, 둘째 B. A 가 원본 칸에서 시작하면 획, 아니면 옮기기. B 가 오면 그리던 획을 버리고 벌리기 확대.
            int64_t touchA = -1, touchB = -1;
            vec2 touchLastA{ 0, 0 }, touchLastB{ 0, 0 };
            bool touchDrawing = false;
            TimePoint lastTap{};
            bool tappedBefore = false;
            bool portrait = false, portraitKnown = false;
            int sideHeight = -1;   // 세로 화면에서 조절 판 높이(UI 단위) — 화면 높이·배율이 바뀌면 다시 놓음
            // ---- 진행 ----
            bool ready = false;
            bool failed = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;
            String note;
            // ---- 재기(상태 줄·끝 로그): 프레임 사이 간격·update·buildFill·buildOverlay·접힘 셈(ms) — 합·최대·횟수 ----
            enum Stat : uint32_t { S_INTERVAL, S_UPDATE, S_FILL, S_OVERLAY, S_FOLDS, S_COUNT };
            double statSum[S_COUNT] = {}, statMax[S_COUNT] = {};
            uint32_t statCount[S_COUNT] = {};
            double intervalEma = 0.0, updateEma = 0.0;
            TimePoint lastUpdate{};
            bool hadUpdate = false;
            void addStat(Stat k, double ms) {
                statSum[k] += ms;
                statMax[k] = ms > statMax[k] ? ms : statMax[k];
                ++statCount[k];
            }
            static double msSince(const TimePoint& t0) { return double((TimePoint::now() - t0).nanoseconds()) / 1e6; }

            void fail(const char* what) {
                LOGERROR("[linewarp] setup failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                if (present) {
                    present->setRecorder(nullptr);
                    present->setPredecessor(PRE_KEY, nullptr);
                }
                if (viewAdded && present) { view.removeTarget(present.get()); }
                viewAdded = false;
                present.reset();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(linewarp_yrpack, linewarp_yrpack_size)) {
                    LOGERROR("[linewarp] attachAssetPack reason", unsigned(lastAssetReason()));
                    fail("pack");
                    return false;
                }
                assets = makeUnique<AssetManager>(0u);
                assets->addLoader<Texture>();
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("lw/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) {
                        LOGERROR("[linewarp] ui document result", unsigned(slot.result()), "detail", slot.detail());
                        fail("ui document");
                        return false;
                    }
                    document = slot.ref();
                }
                if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                input.add(&root);
                ui::setDriveEnabled(true);   // 단축키(F2)가 단추를 누름
                mainPanel = root.find("main");
                side = root.find("side");
                viewBox = root.find("view");
                nameText = dynamic_cast<ui::Text*>(root.find("name"));
                statusText = dynamic_cast<ui::Text*>(root.find("status"));
                tSlider = dynamic_cast<ui::Slider*>(root.find("t"));
                cyclesSlider = dynamic_cast<ui::Slider*>(root.find("cycles"));
                borderCheck = dynamic_cast<ui::Check*>(root.find("border"));
                strokesCheck = dynamic_cast<ui::Check*>(root.find("strokes"));
                foldsCheck = dynamic_cast<ui::Check*>(root.find("folds"));
                foldsBCheck = dynamic_cast<ui::Check*>(root.find("folds-b"));
                blendThreshold = dynamic_cast<ui::Slider*>(root.find("blend-threshold"));
                blendBlur = dynamic_cast<ui::Slider*>(root.find("blend-blur"));
                regionBlendCheck = dynamic_cast<ui::Check*>(root.find("region-blend"));
                if (!(mainPanel && side && viewBox && nameText && statusText && tSlider && cyclesSlider && borderCheck && strokesCheck && foldsCheck && foldsBCheck &&
                      blendThreshold && blendBlur && regionBlendCheck)) {
                    fail("ui elements");
                    return false;
                }
                if (gArgs.t >= 0.0f) { tSlider->setValue(gArgs.t); }
                ui::Element::EventHandler refill = [this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { fillDirty = true; }
                    return false;
                };
                tSlider->setEventHandler(refill);
                cyclesSlider->setEventHandler(refill);
                borderCheck->setEventHandler(refill);
                strokesCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { overlayDirty = true; }
                    return false;
                });
                // 키별 접힘 보기: 체크를 바꾸면 남겨 둔 비트로 덮개만 다시 칠함.
                for (ui::Check* fc : { foldsCheck, foldsBCheck }) {
                    fc->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        if (foldsKnown && foldBits.size() == size_t(canvasWidth) * canvasHeight) {
                            const bool showA = foldsCheck->checked(), showB = foldsBCheck->checked();
                            const bool haveC = readCover.size() >= foldBits.size() * COVER_READ_PLANES;
                            for (size_t i = 0; i < foldBits.size(); ++i) {
                                const bool a = showA && (foldBits[i] & 1u), b = showB && (foldBits[i] & 2u);
                                const bool gray = (foldBits[i] & 4u) != 0;
                                uint8_t* px = &foldPixels[i * 4];
                                px[0] = !(a || b) ? 0 : (gray ? 150 : (a ? 255 : 30));
                                px[1] = !(a || b) ? 0 : (gray ? 150 : (b ? 220 : 30));
                                px[2] = !(a || b) ? 0 : (gray ? 150 : 30);
                                px[3] = (a || b) ? 170 : 0;
                                if ((a || b) || !haveC) { continue; }
                                // 축 9: 엔진 덮개의 믿음(면 3 cA·4 cB) — 1 보다 작으면 키 색으로 옅게(알파 ∝ 1 − c).
                                float c[2];
                                std::memcpy(&c[0], &readCover[foldBits.size() * 3 + i], 4);
                                std::memcpy(&c[1], &readCover[foldBits.size() * 4 + i], 4);
                                const float la = showA ? 1.0f - c[0] : 0.0f, lb = showB ? 1.0f - c[1] : 0.0f;
                                const float l = la > lb ? la : lb;
                                if (!(l > 0.02f)) { continue; }
                                px[0] = la > lb ? 255 : 30;
                                px[1] = la > lb ? 30 : 220;
                                px[2] = 30;
                                px[3] = uint8_t(120.0f * (l > 1.0f ? 1.0f : l));
                            }
                            TextureCreationOptions to;
                            to.width = canvasWidth;
                            to.height = canvasHeight;
                            to.format = TextureFormat::RGBA8_UNORM;
                            to.data = foldPixels.data();
                            to.defaultSampler = nearest;
                            foldTexture = Graphics::createTexture(to);
                            if (!foldTexture || !paneMat[P_FOLDS].setTexture(&foldTexture, &nearest)) { LOGERROR("[linewarp] fold texture", canvasWidth, canvasHeight); }
                        }
                        placeFolds();
                        return false;
                    });
                }
                // 덮개 문턱·흐림: 영역 모드에서 고른 영역이 있고 「고른 영역만」이면 그 영역 덮어쓰기, 아니면 전역(spec-47a 축 10).
                for (ui::Slider* bs : { blendThreshold, blendBlur }) {
                    bs->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        WarpKernelBlend* target = &model.blend;
                        if (mode == Mode::REGION && model.regionLive(selRegion) && regionBlendCheck->checked()) { target = &model.regions[size_t(selRegion)].blend; }
                        target->threshold = float(std::lround(blendThreshold->value() * 100.0f)) / 100.0f;
                        target->blur = float(std::lround(blendBlur->value() * 10.0f)) / 10.0f;
                        fillDirty = true;
                        return false;
                    });
                }
                regionBlendCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CHANGE) { return false; }
                    if (mode != Mode::REGION || !model.regionLive(selRegion)) {
                        regionBlendCheck->setChecked(false);
                        note = "영역 모드에서 영역을 먼저 고름";
                        return false;
                    }
                    Region& rg = model.regions[size_t(selRegion)];
                    if (regionBlendCheck->checked()) {
                        // 켬: 지금 슬라이더 값(= 물려받던 값)을 덮어쓰기로 둠.
                        rg.blend.threshold = float(std::lround(blendThreshold->value() * 100.0f)) / 100.0f;
                        rg.blend.blur = float(std::lround(blendBlur->value() * 10.0f)) / 10.0f;
                    }
                    else { rg.blend = WarpKernelBlend(); }
                    blendSyncedRegion = -2;
                    fillDirty = true;
                    return false;
                });
                // 키 띠(WK6): 왼쪽·오른쪽 칸의 키(같은 키를 고르면 두 칸을 바꿈), 키 더하기(그림 열기 → 새 키를 오른쪽에), 마지막 키 빼기.
                const char* const keyIds[2] = { "key-left", "key-right" };
                for (int s = 0; s < 2; ++s) {
                    keyPick[s] = dynamic_cast<ui::Dropdown*>(root.find(keyIds[s]));
                    if (!keyPick[s]) { fail("ui key pick"); return false; }
                    keyPick[s]->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        const int k = int(keyPick[s]->selected());
                        if (k < 0 || k >= model.keyCount || k == viewKey[s]) { return true; }
                        if (k == viewKey[1 - s]) { viewKey[1 - s] = viewKey[s]; }
                        viewKey[s] = k;
                        // 칸에 걸린 고름·두드림은 칸 번호라 키가 바뀌면 버림.
                        pendSide = pendCurve = pendPair = -1;
                        selPair = selAnchor = -1;
                        pickSide = pickCurve = selCurveSide = selCurve = -1;
                        degPair = degDrag = -1;
                        for (Array<vec2>& rb : reachBad) { rb.clear(); }
                        if (mode == Mode::TRACE) {
                            for (int v = 0; v < 2; ++v) {
                                TraceKey& tk = trace[viewKey[v]];
                                const Image& im = image[viewKey[v]];
                                if (!tk.valid && !tk.running && im.width > 0) { tk.start(im.rgba.data(), im.width, im.height); }
                            }
                        }
                        showKeys();
                        return true;
                    });
                }
                root.find("key-add")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    if (model.keyCount >= MAX_KEYS) {
                        note = String("키는 ") + String::number(uint32_t(MAX_KEYS)).view() + " 개까지";
                        return true;
                    }
                    Window::getMainWindow().requestOpenFile("png;jpg;jpeg;bmp;gif;tga;psd", [this](const uint8_t* data, size_t size, const char* name) {
                        if (!data || model.keyCount >= MAX_KEYS) { return; }
                        const int k = model.keyCount;
                        image[k].width = image[k].height = 0;   // 못 읽으면 0 으로 남아 알 수 있게
                        trace[k].tracer.reset();
                        trace[k].running = trace[k].valid = false;
                        trace[k].svgHash = String();
                        loadImage(k, data, size, name);
                        if (image[k].width == 0) {
                            note = String("키 그림을 읽지 못함: ") + name;
                            return;
                        }
                        model.keyCount = k + 1;
                        if (viewKey[0] == k) { viewKey[0] = 0; }
                        viewKey[1] = k;
                        if (viewKey[0] == k) { viewKey[0] = k == 0 ? 1 : 0; }
                        note = String("키 ") + KEY_NAMES[k] + " 더함 — 짝마다 이 키의 곡선을 그리거나 짝 모드로 넣어야 굽힘";
                        showKeys();
                    });
                    return true;
                });
                root.find("key-remove")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    if (model.keyCount <= 2) {
                        note = "키는 둘 이상";
                        return true;
                    }
                    // 마지막 키: 곡선을 버리고 짝 칸을 비움(곡선이 하나만 남은 짝은 지움), 그 키를 U 로 하는 넓이 없음 곡선도 지움.
                    const int k = model.keyCount - 1;
                    for (int j = 0; j < k; ++j) {
                        for (Curve& cv : model.curves[j]) {
                            if (cv.source == CurveSource::DEGENERATE && cv.degenerateKey == k) { cv.dead = true; }
                        }
                    }
                    for (int i = 0; i < int(model.pairs.size()); ++i) {
                        if (model.pairs[size_t(i)].curve[k] >= 0) { leavePair(i, k); }
                    }
                    model.curves[k].clear();
                    model.keyCount = k;
                    trace[k].tracer.reset();
                    trace[k].running = trace[k].valid = false;
                    trace[k].pts.clear();
                    trace[k].ends.clear();
                    trace[k].svgHash = String();
                    for (int s = 0; s < 2; ++s) {
                        if (viewKey[s] == k) { viewKey[s] = -1; }
                    }
                    if (viewKey[0] < 0) { viewKey[0] = viewKey[1] == 0 ? 1 : 0; }
                    if (viewKey[1] < 0) { viewKey[1] = viewKey[0] == k - 1 ? (k >= 2 ? k - 2 : 0) : k - 1; }
                    pendSide = pendCurve = pendPair = -1;
                    selPair = selAnchor = -1;
                    pickSide = pickCurve = selCurveSide = selCurve = -1;
                    degPair = degDrag = -1;
                    note = String("키 ") + KEY_NAMES[k] + " 뺌";
                    showKeys();
                    return true;
                });
                const char* const openIds[2] = { "open-a", "open-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(openIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        Window::getMainWindow().requestOpenFile("png;jpg;jpeg;bmp;gif;tga;psd", [this, s](const uint8_t* data, size_t size, const char* name) {
                            if (!data) { return; }
                            loadImage(viewKey[s], data, size, name);   // 칸 s 가 보이는 키의 그림을 바꿈
                        });
                        return true;
                    });
                }
                const char* const undoIds[2] = { "undo-a", "undo-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(undoIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        // 칸 s 가 보이는 키의 마지막 산 곡선을 뺌(조각이면 현을 지워 합침).
                        const int k = viewKey[s];
                        for (int c = int(model.curves[k].size()) - 1; c >= 0; --c) {
                            if (!model.curveLive(k, c)) { continue; }
                            if (model.curves[k][size_t(c)].splitOf >= 0) { model.merge(k, c); }
                            else { model.curves[k][size_t(c)].dead = true; }
                            break;
                        }
                        pendSide = pendCurve = pendPair = -1;
                        selPair = selAnchor = -1;
                        fillDirty = true;
                        return true;
                    });
                }
                root.find("clear")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    model.clear();
                    blendSyncedRegion = -2;
                    pendSide = pendCurve = pendPair = -1;
                    selPair = selAnchor = selRegion = -1;
                    fillDirty = true;
                    return true;
                });
                const char* const modeIds[7] = { "mode-draw", "mode-pair", "mode-anchor", "mode-chord", "mode-region", "mode-trace", "mode-degenerate" };
                for (uint32_t m = 0; m < 7; ++m) {
                    root.find(modeIds[m])->setEventHandler([this, m](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        mode = Mode(m);
                        pendSide = pendCurve = pendPair = -1;
                        selPair = selAnchor = -1;
                        pickSide = pickCurve = -1;
                        degPair = degDrag = -1;
                        if (mode != Mode::REGION) { selRegion = -1; }
                        if (mode != Mode::TRACE) { selCurveSide = selCurve = -1; }
                        // 윤곽 모드에 처음 들어오면 키마다 따기 시작(프레임마다 나눠 땀).
                        for (int s = 0; mode == Mode::TRACE && s < 2; ++s) {
                            const int k = viewKey[s];
                            if (!trace[k].valid && !trace[k].running && image[k].width > 0) { trace[k].start(image[k].rgba.data(), image[k].width, image[k].height); }
                        }
                        overlayDirty = true;
                        return true;
                    });
                }
                root.find("remove-sel")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    // 고른 닻 → 고른 영역 → 짝·닻·현 모드의 첫 두드림 차례로 뺌.
                    if (selPair >= 0 && selAnchor >= 0 && selAnchor < int(model.pairs[size_t(selPair)].anchors[viewKey[0]].size())) {
                        // 닻은 n-튜플: 모든 키에서 같은 번호를 뺌.
                        for (int k = 0; k < model.keyCount; ++k) {
                            Array<vec2>& an = model.pairs[size_t(selPair)].anchors[k];
                            if (selAnchor < int(an.size())) { an.erase(an.data() + selAnchor); }
                        }
                        selPair = selAnchor = -1;
                        fillDirty = true;
                    }
                    else if (model.regionLive(selRegion)) {
                        model.regions[size_t(selRegion)].dead = true;
                        selRegion = -1;
                        fillDirty = true;
                    }
                    pendSide = pendCurve = pendPair = -1;
                    overlayDirty = true;
                    return true;
                });
                const char* const thresholdIds[2] = { "threshold-a", "threshold-b" };
                for (int s = 0; s < 2; ++s) {
                    thresholdSlider[s] = dynamic_cast<ui::Slider*>(root.find(thresholdIds[s]));
                    if (!thresholdSlider[s]) {
                        fail("ui elements");
                        return false;
                    }
                    thresholdSlider[s]->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        const int32_t v = int32_t(std::lround(thresholdSlider[s]->value()));
                        const int k = viewKey[s];
                        if (v != trace[k].threshold && image[k].width > 0) {
                            trace[k].threshold = v;
                            trace[k].start(image[k].rgba.data(), image[k].width, image[k].height);
                            overlayDirty = true;
                        }
                        return false;
                    });
                }
                const char* const opIds[2] = { "ops-macro", "ops-clear" };
                for (int k = 0; k < 2; ++k) {
                    root.find(opIds[k])->setEventHandler([this, k](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        if (selCurveSide < 0 || !model.curveLive(viewKey[selCurveSide], selCurve)) {
                            note = "윤곽 모드에서 곡선을 먼저 고름";
                            return true;
                        }
                        Curve& cv = model.curves[viewKey[selCurveSide]][size_t(selCurve)];
                        if (cv.raw.empty()) { cv.raw.assign(cv.points.data(), cv.points.size()); }
                        cv.ops.clear();
                        if (k == 0) {
                            // 덩이 → 거시: hull + smooth 1.5(spec-47a §2-4).
                            CurveOp hull;
                            hull.kind = CurveOp::Kind::HULL;
                            CurveOp smooth;
                            smooth.kind = CurveOp::Kind::SMOOTH;
                            smooth.value = 1.5f;
                            if (cv.closed) { cv.ops.pushBack(hull); }
                            cv.ops.pushBack(smooth);
                        }
                        shaper.apply(&cv);
                        fillDirty = true;
                        return true;
                    });
                }
                root.find("nest-drop")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    for (size_t i = 0; i + 1 < nestBad.size(); i += 2) {
                        Region& rg = model.regions[size_t(nestBad[i])];
                        for (size_t k = 0; k < rg.inner.size(); ++k) {
                            if (rg.inner[k] == nestBad[i + 1]) {
                                rg.inner.erase(rg.inner.data() + k);
                                break;
                            }
                        }
                    }
                    nestBad.clear();
                    fillDirty = true;
                    return true;
                });
                const char* const zIds[2] = { "region-back", "region-front" };
                for (int d = 0; d < 2; ++d) {
                    root.find(zIds[d])->setEventHandler([this, d](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        if (model.regionLive(selRegion)) {
                            model.regions[size_t(selRegion)].z += d == 0 ? -1 : 1;
                            fillDirty = true;
                        }
                        return true;
                    });
                }
                root.find("open-kernel")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    Window::getMainWindow().requestOpenFile("yrwarp;json", [this](const uint8_t* data, size_t size, const char* name) {
                        if (!data) { return; }
                        openKernel(data, size, name);
                    });
                    return true;
                });
                root.find("save-kernel")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    saveKernel();
                    return true;
                });

                // 2D 장면: 칸 스프라이트 넷(원본 둘·결과·접힘 덮개) 위에 획.
                if (!pipe.create()) { fail("sprite pipeline"); return false; }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!nearest) { fail("sampler"); return false; }
                for (uint32_t p = 0; p < P_COUNT; ++p) {
                    if (!paneMat[p].create(pipe, SpriteMode::BLENDED)) { fail("pane material"); return false; }
                    paneItem[p].setMaterial(&paneMat[p]);
                    paneItem[p].setSortPriority(p == P_FOLDS ? 1 : 0);
                }
                if (!lineMat.create(pipe)) { fail("line material"); return false; }
                lineItem.setMaterial(&lineMat);
                lineItem.setSortPriority(2);
                view.camera.attachTo(&cameraT);
                if (!view.addScene(&scene)) { fail("view scene"); return false; }
                if (!fill.create()) { fail("LineFill (COMPUTE·STORAGE_BUFFER)"); return false; }
                if (!cover.create()) { fail("LineWarpCover (COMPUTE·STORAGE_BUFFER)"); return false; }
                if (!warp.create()) { fail("LineWarpBlend"); return false; }
                cover.setPredecessor(0, &fill);   // 덮개가 장을 읽어 믿음 cA·cB 를 셈(spec-47b MK2)
                warp.setPredecessor(0, &fill);
                warp.setPredecessor(1, &cover);

                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");
                RenderPassCreationOptions po;
                po.color[0].clear[0] = po.color[0].clear[1] = po.color[0].clear[2] = CLEAR_GRAY;
                po.color[0].clear[3] = 1.0f;
                present->setPassOptions(po);
                if (!view.addTarget(present.get(), 0, &pipe.pass(), 1)) { fail("view target"); return false; }
                viewAdded = true;
                // 섞기(← 채우기) 노드는 입력이 바뀐 프레임에만 화면 노드의 선행으로 걸음(update 의 runFrames).
                present->setRecorder(this);
                LOGWITH("[linewarp] ready backend", backendName());
                return true;
            }

            // ---------------------------------------------------------------- 원본

            /// 만든 무늬(파일 없이 시작, 키 s): 0 = 바둑판 + 빨간 원, 그 밖 = 다른 크기 바둑판 + 초록 사각.
            void makeDefault(int s) {
                Image& im = image[s];
                im.width = s == 0 ? 256 : 224;
                im.height = s == 0 ? 256 : 288;
                im.rgba = Array<uint8_t>(size_t(im.width) * im.height * 4);
                for (uint32_t y = 0; y < im.height; ++y) for (uint32_t x = 0; x < im.width; ++x) {
                    uint8_t* p = &im.rgba[(size_t(y) * im.width + x) * 4];
                    const bool check = (((x / 16) + (y / 16)) & 1u) != 0;
                    if (s == 0) {
                        const float dx = float(x) - 128.0f, dy = float(y) - 120.0f;
                        const bool disc = dx * dx + dy * dy < 60.0f * 60.0f;
                        p[0] = disc ? 230 : (check ? 220 : 60);
                        p[1] = disc ? 40 : (check ? 220 : 60);
                        p[2] = disc ? 40 : (check ? 220 : 90);
                    }
                    else {
                        const bool box = x > 50 && x < 170 && y > 100 && y < 200;
                        p[0] = box ? 40 : (check ? 240 : 40);
                        p[1] = box ? 200 : (check ? 210 : 60);
                        p[2] = box ? 60 : (check ? 60 : 160);
                    }
                    p[3] = 255;
                }
                im.name = String("무늬 ") + KEY_NAMES[s];
                im.hash = String();
                uploadImage(s);
            }

            void loadImage(int s, const uint8_t* data, size_t size, const char* name) {
                int w = 0, h = 0, comp = 0;
                stbi_uc* px = size <= size_t(0x7FFFFFFF) ? stbi_load_from_memory(data, int(size), &w, &h, &comp, 4) : nullptr;
                if (!px) {
                    LOGERROR("[linewarp] cannot decode", name, "bytes", uint64_t(size));
                    note = String("그림을 읽지 못함: ") + name;
                    return;
                }
                if (w > 4096 || h > 4096) {
                    stbi_image_free(px);
                    note = "그림이 너무 큼(4096 넘음)";
                    return;
                }
                Image& im = image[s];
                im.width = uint32_t(w);
                im.height = uint32_t(h);
                im.rgba.resize(size_t(w) * size_t(h) * 4);
                std::memcpy(im.rgba.data(), px, im.rgba.size());
                stbi_image_free(px);
                im.name = name && *name ? name : KEY_NAMES[s];
                {
                    uint64_t h = 1469598103934665603ull;   // FNV-1a 64(커널 파일 keys[].hash — 같은 그림인지 견줌)
                    for (size_t i = 0; i < size; ++i) {
                        h ^= uint64_t(data[i]);
                        h *= 1099511628211ull;
                    }
                    char hs[32];
                    std::snprintf(hs, sizeof(hs), "fnv1a64:%016llx", static_cast<unsigned long long>(h));
                    im.hash = hs;
                }
                note = String();
                uploadImage(s);
                LOGWITH("[linewarp] opened key", KEY_NAMES[s], im.name, im.width, im.height);
            }

            void uploadImage(int s) {
                Image& im = image[s];
                // 따기는 그림 포인터·크기에 묶임: 버리고, 윤곽 모드면 다시 땀(바탕 그림이 바뀌면 VT 곡선은 다 따고 나서 다시 이음).
                trace[s].tracer.reset();
                trace[s].running = trace[s].valid = false;
                trace[s].pts.clear();
                trace[s].ends.clear();
                if (mode == Mode::TRACE) { trace[s].start(im.rgba.data(), im.width, im.height); }
                TextureCreationOptions to;
                to.width = im.width;
                to.height = im.height;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = im.rgba.data();
                to.defaultSampler = nearest;
                im.texture = Graphics::createTexture(to);
                if (!im.texture) { LOGERROR("[linewarp] source texture", im.width, im.height, "reason", unsigned(Graphics::lastReason())); }
                showKeys();
            }

            /// 칸 둘에 보이는 키(viewKey)의 그림을 걸고 이름 줄·키 고르기 칸·문턱 칸을 맞춥니다(키를 바꾸거나 그림을 바꾼 뒤).
            void showKeys() {
                for (int s = 0; s < 2; ++s) {
                    const Image& im = image[viewKey[s]];
                    if (im.texture && !paneMat[s].setTexture(&im.texture, &nearest)) { LOGERROR("[linewarp] pane texture", s); }
                    if (thresholdSlider[s]) { thresholdSlider[s]->setValue(float(trace[viewKey[s]].threshold)); }
                }
                fillDirty = true;
                fitMode = true;
                overlayDirty = true;
                String names;
                for (int s = 0; s < 2; ++s) {
                    const Image& im = image[viewKey[s]];
                    names += String(s == 0 ? "왼쪽 " : "\n오른쪽 ") + KEY_NAMES[viewKey[s]] + ": " + im.name.view() + "  " + String::number(im.width).view() + "x" +
                             String::number(im.height).view();
                }
                names += String("\n키 ") + String::number(uint32_t(model.keyCount)).view() + " 개";
                nameText->setText(names.view());
                for (int s = 0; s < 2; ++s) {
                    if (!keyPick[s]) { continue; }
                    Array<String> opts;
                    for (int k = 0; k < model.keyCount; ++k) { opts.pushBack(String(KEY_NAMES[k]) + " " + image[k].name.view()); }
                    keyPick[s]->setOptions(opts);
                    keyPick[s]->setSelected(uint32_t(viewKey[s]));
                }
            }

            /// 칸의 월드 원점(A·B·결과).
            vec2 paneOrigin(uint32_t p) const {
                const float gap = gapWorld();
                if (p == P_A) { return vec2(0, 0); }
                const float w0 = float(image[viewKey[0]].width), w1 = float(image[viewKey[1]].width);
                if (p == P_B) { return vec2(w0 + gap, 0); }
                return vec2(w0 + gap + w1 + gap, 0);
            }

            float gapWorld() const {
                const uint32_t m = image[viewKey[0]].width > image[viewKey[1]].width ? image[viewKey[0]].width : image[viewKey[1]].width;
                const float g = 0.06f * float(m);
                return g < 8.0f ? 8.0f : g;
            }

            /// 칸 스프라이트. 결과·접힘 칸은 캔버스의 왼쪽 위 상자(w × h)만 잘라 보임(uv).
            void placeSprite(uint32_t p, uint32_t w, uint32_t h, bool draw) {
                Sprite s;
                s.position = paneOrigin(p == P_FOLDS ? uint32_t(P_RESULT) : p);
                s.size = vec2(float(w), float(h));
                if ((p == P_RESULT || p == P_FOLDS) && canvasWidth > 0 && canvasHeight > 0) {
                    s.uv = vec4(0, 0, float(w) / float(canvasWidth), float(h) / float(canvasHeight));
                }
                if (!paneBatch[p].update(&s, draw ? 1u : 0u)) { LOGERROR("[linewarp] pane sprite", p); return; }
                paneBatch[p].apply(&paneItem[p]);
                if (draw && !paneAdded[p]) {
                    paneAdded[p] = scene.add(&paneItem[p]);
                    if (!paneAdded[p]) { LOGERROR("[linewarp] scene add (pane)", p); }
                }
            }

            void placeFolds() {
                placeSprite(P_FOLDS, boxWidth, boxHeight, (foldsCheck->checked() || foldsBCheck->checked()) && foldsKnown && foldTexture);
            }

            // ---------------------------------------------------------------- 획 → 선 → 노드

            /// 짝 획 → LineFill 입력(머리말 「획」), 그리고 LineWarpBlend 입력. 결과 스프라이트도 맞춤.
            void buildFill() {
                fillDirty = false;
                const float t = tSlider->value();
                // 캔버스(노드 크기)는 두 원본의 큰 너비·높이로 고정 — t 를 끌 때마다 LineFill 버퍼·섞기 패스를 다시 만들면 프레임마다 수십 ms(Debug).
                // 보이는 것은 사이 그림 상자(lerp 크기)만: 상자 밖 띠는 노이만 상수 연장이라 뜻이 없고 접힘으로 잡힘.
                const Image& ia = image[viewKey[0]];
                const Image& ib = image[viewKey[1]];
                canvasWidth = ia.width > ib.width ? ia.width : ib.width;
                canvasHeight = ia.height > ib.height ? ia.height : ib.height;
                const float bw = float(ia.width) + (float(ib.width) - float(ia.width)) * t;
                const float bh = float(ia.height) + (float(ib.height) - float(ia.height)) * t;
                boxWidth = uint32_t(std::lround(bw)) < 2 ? 2u : uint32_t(std::lround(bw));
                boxHeight = uint32_t(std::lround(bh)) < 2 ? 2u : uint32_t(std::lround(bh));
                boxWidth = boxWidth > canvasWidth ? canvasWidth : boxWidth;
                boxHeight = boxHeight > canvasHeight ? canvasHeight : boxHeight;
                // 편집 모델 → 굽힌 커널(spec-47a §1-4): 키 n 개(축 3 — 위상은 모든 키 공통), 산 영역마다(z 차례) 경계 짝(BOUNDARY) + 안쪽 짝(INNER),
                // 바깥 커널은 영역에 들지 않은 짝(INNER) + 모든 영역 경계(BOUNDARY — 구멍 경계) + 「테두리 고정」이면 BORDER. 모든 키가 찬 짝만 굽고
                // (빈 키가 있는 짝은 경고하고 뺌), 짝마다 닫힌 짝은 넓이 있는 키들의 감김을 첫 넓이 있는 키에 맞추고, 닻 사이를 호 길이로 다시 찍음.
                // 넓이 없음 키는 그 곡선의 U 키 점을 C 구간에 사영(축 7 (d)) — 선의 flat 비트.
                const uint32_t K = uint32_t(model.keyCount);
                const uint32_t PS = K * 2;   // 굽힌 점 하나의 수 개수(키마다 x, y)
                const int ka = viewKey[0], kb = viewKey[1];
                kernel = WarpKernel();
                for (uint32_t k = 0; k < K; ++k) {
                    WarpKernelKey key;
                    key.id = KEY_NAMES[k];
                    key.image = image[k].name.clone();
                    key.width = image[k].width;
                    key.height = image[k].height;
                    key.hash = image[k].hash.clone();
                    kernel.keys.pushBack(static_cast<WarpKernelKey&&>(key));
                }
                bakeWarn = String();
                nestBad.clear();
                lineColor.clear();
                linePair.clear();
                lineSegFirst.clear();
                segStart.clear();
                foldPick = -1;
                // 넓이 없음 곡선 D: U(degenerateKey 의 곡선)의 점마다 C 구간 위로 다시 사영(U·C 가 바뀌었을 수 있음). U·C 가 없어졌으면 D 도 지움.
                // 보이는 키의 U 점 가운데 도달 범위 밖은 reachBad(빨강)와 경고.
                reachBad[0].clear();
                reachBad[1].clear();
                for (int k = 0; k < int(K); ++k) {
                    for (int c = 0; c < int(model.curves[k].size()); ++c) {
                        Curve& d = model.curves[k][size_t(c)];
                        if (d.dead || d.source != CurveSource::DEGENERATE) { continue; }
                        const int uk = d.degenerateKey;
                        if (uk < 0 || uk >= int(K) || uk == k || !model.curveLive(uk, d.degenerateOf) || !model.curveLive(k, d.alongCurve)) {
                            d.dead = true;
                            continue;
                        }
                        const Curve& u = model.curves[uk][size_t(d.degenerateOf)];
                        if (!projector.build(model.curves[k][size_t(d.alongCurve)], d.alongRange)) { continue; }
                        d.closed = u.closed;
                        d.points.clear();
                        uint32_t bad = 0;
                        for (const vec2& q : u.points) {
                            d.points.pushBack(projector.project(q));
                            if (projector.outOfReach(q)) {
                                if (uk == ka) { reachBad[0].pushBack(q); }
                                else if (uk == kb) { reachBad[1].pushBack(q); }
                                ++bad;
                            }
                        }
                        if (bad > 0) {
                            bakeWarn += String("넓이 없음 ") + KEY_LETTERS[k] + String::number(uint32_t(c)).view() + " 도달 범위 밖 점 " + String::number(bad).view() + ". ";
                        }
                    }
                }
                // 짝 수 = 모든 키가 찬 산 짝. 빈 키가 있는 짝은 경고(굽기에서 뺌 — WK6 결정).
                pairCount = 0;
                for (int i = 0; i < int(model.pairs.size()); ++i) {
                    if (!model.pairLive(i)) { continue; }
                    if (model.pairComplete(i)) {
                        ++pairCount;
                        continue;
                    }
                    String missing;
                    for (uint32_t k = 0; k < K; ++k) {
                        if (!model.pairHas(i, int(k))) { missing += KEY_NAMES[k]; }
                    }
                    bakeWarn += String("짝 p") + String::number(uint32_t(i)).view() + " 키 " + missing.view() + " 비어 있음(굽지 않음). ";
                }
                // 영역 차례: z 오름차순, 같으면 번호 차례. 경계 짝이 모든 키에 차야 굽힘.
                Array<int> order;
                for (int r = 0; r < int(model.regions.size()); ++r) {
                    if (!model.regionLive(r) || !model.pairComplete(model.regions[r].boundary)) { continue; }
                    size_t at = order.size();
                    while (at > 0 && model.regions[order[at - 1]].z > model.regions[r].z) { --at; }
                    order.insert(order.data() + at, r);
                }
                regionCount = uint32_t(order.size());
                Array<uint8_t> inRegion(model.pairs.size());
                for (size_t i = 0; i < inRegion.size(); ++i) { inRegion[i] = 0; }
                for (int r : order) {
                    inRegion[size_t(model.regions[r].boundary)] = 1;
                    for (int p : model.regions[r].inner) {
                        if (p >= 0 && p < int(inRegion.size())) { inRegion[size_t(p)] = 1; }
                    }
                }
                kernel.hasOuter = outerEnabled;
                kernel.blend = model.blend;
                kernel.outerBorder = borderCheck->checked();
                // 굽는 차례: 영역들, 그다음 바깥(있으면). 단위마다 (짝, 역할) 목록을 모아 선으로 굽힘.
                ArcWalk walk[MAX_KEYS];
                Array<float> knot[MAX_KEYS];
                CurveProjector proj[MAX_KEYS];
                vec2 ptAt[MAX_KEYS];
                Array<int> unitPairs;
                Array<WarpKernelRole> unitRoles;
                for (uint32_t u = 0; u <= regionCount; ++u) {
                    const bool isOuter = u == regionCount;
                    if (isOuter && !outerEnabled) { break; }
                    unitPairs.clear();
                    unitRoles.clear();
                    WarpKernelRegion region;
                    if (isOuter) {
                        region.id = "outer";
                        region.blend = model.outerBlend;
                        for (int r : order) {
                            unitPairs.pushBack(model.regions[r].boundary);
                            unitRoles.pushBack(WarpKernelRole::BOUNDARY);
                        }
                        for (int i = 0; i < int(model.pairs.size()); ++i) {
                            if (model.pairComplete(i) && !inRegion[size_t(i)]) {
                                unitPairs.pushBack(i);
                                unitRoles.pushBack(WarpKernelRole::INNER);
                            }
                        }
                    }
                    else {
                        const Region& rg = model.regions[order[u]];
                        region.id = String("r") + String::number(uint32_t(order[u])).view();
                        region.z = rg.z;
                        region.blend = rg.blend;
                        unitPairs.pushBack(rg.boundary);
                        unitRoles.pushBack(WarpKernelRole::BOUNDARY);
                        for (int p : rg.inner) {
                            if (p != rg.boundary && model.pairComplete(p)) {
                                unitPairs.pushBack(p);
                                unitRoles.pushBack(WarpKernelRole::INNER);
                            }
                        }
                    }
                    region.firstLine = uint32_t(kernel.lines.size());
                    for (size_t up = 0; up < unitPairs.size(); ++up) {
                        const int pi = unitPairs[up];
                        if (!model.pairComplete(pi)) { continue; }
                        const CurvePair& pr = model.pairs[size_t(pi)];
                        // 넓이 있는 키(첫 것 = ref)와 넓이 없는 키(flat 비트 — U 가 같은 짝의 넓이 있는 키여야 함).
                        int ref = -1;
                        uint32_t flat = 0;
                        bool closed = true, ok = true;
                        for (uint32_t k = 0; k < K && ok; ++k) {
                            const Curve& cv = model.curves[k][size_t(pr.curve[k])];
                            if (cv.source == CurveSource::DEGENERATE) {
                                const int uk = cv.degenerateKey;
                                flat |= 1u << k;
                                ok = uk >= 0 && uk < int(K) && pr.curve[uk] == cv.degenerateOf && model.curves[uk][size_t(cv.degenerateOf)].source != CurveSource::DEGENERATE &&
                                     proj[k].build(model.curves[k][size_t(cv.alongCurve)], cv.alongRange);
                            }
                            else {
                                ref = ref < 0 ? int(k) : ref;
                                closed = closed && cv.closed && cv.points.size() >= 3;
                            }
                        }
                        if (!ok || ref < 0) {
                            bakeWarn += String("짝 p") + String::number(uint32_t(pi)).view() + " 넓이 없음 곡선의 U 가 같은 짝에 없음(굽지 않음). ";
                            continue;
                        }
                        // 넓이 있는 키마다 걷기: 닫힌 짝은 감김을 ref 에 맞춤(넓이 부호).
                        walk[ref].build(model.curves[ref][size_t(pr.curve[ref])].points, closed, false);
                        for (uint32_t k = 0; k < K; ++k) {
                            if ((flat & (1u << k)) || int(k) == ref) { continue; }
                            const Array<vec2>& pts = model.curves[k][size_t(pr.curve[k])].points;
                            walk[k].build(pts, closed, false);
                            if (closed && (walk[k].area() > 0.0f) != (walk[ref].area() > 0.0f)) { walk[k].build(pts, true, true); }
                        }
                        // 닻 → 넓이 있는 키마다 곡선 위 호 길이(투영). ref 호 길이 차례로 늘어놓고, 다른 키도 같은 (순환) 차례인지 봄.
                        size_t na = SIZE_MAX;
                        for (uint32_t k = 0; k < K; ++k) {
                            if (flat & (1u << k)) { continue; }
                            knot[k].clear();
                            na = pr.anchors[k].size() < na ? pr.anchors[k].size() : na;
                        }
                        for (size_t i = 0; i < na; ++i) {
                            const float sr = walk[ref].project(pr.anchors[ref][i], nullptr);
                            size_t pos = knot[ref].size();
                            while (pos > 0 && knot[ref][pos - 1] > sr) { --pos; }
                            for (uint32_t k = 0; k < K; ++k) {
                                if (flat & (1u << k)) { continue; }
                                knot[k].insert(knot[k].data() + pos, int(k) == ref ? sr : walk[k].project(pr.anchors[k][i], nullptr));
                            }
                        }
                        bool orderOk = true;
                        for (uint32_t k = 0; k < K; ++k) {
                            if (flat & (1u << k)) { continue; }
                            for (size_t i = 1; i < knot[k].size(); ++i) {
                                if (closed) {
                                    // 순환: 첫 닻에서 잰 거리가 늘어야 함.
                                    float d0 = knot[k][i - 1] - knot[k][0], d1 = knot[k][i] - knot[k][0];
                                    d0 = d0 < 0.0f ? d0 + walk[k].total : d0;
                                    d1 = d1 < 0.0f ? d1 + walk[k].total : d1;
                                    orderOk = orderOk && d1 > d0;
                                }
                                else { orderOk = orderOk && knot[k][i] > knot[k][i - 1]; }
                            }
                        }
                        if (!orderOk) {
                            bakeWarn += String("짝 p") + String::number(uint32_t(pi)).view() + " 닻 차례가 엇갈림(닻 무시). ";
                            for (uint32_t k = 0; k < K; ++k) { knot[k].clear(); }
                        }
                        // 구간 끝 목록: 열린 짝은 양 끝이 닻을 겸함(처음·끝), 닫힌 짝은 첫 닻에서 한 바퀴(닻 없으면 0 에서).
                        for (uint32_t k = 0; k < K; ++k) {
                            if (flat & (1u << k)) { continue; }
                            Array<float>& kn = knot[k];
                            if (closed) {
                                if (kn.empty()) { kn.pushBack(0.0f); }
                                const float k0 = kn[0];
                                for (size_t i = 1; i < kn.size(); ++i) { kn[i] = kn[i] < k0 ? kn[i] + walk[k].total : kn[i]; }
                                kn.pushBack(k0 + walk[k].total);
                            }
                            else {
                                kn.insert(kn.data(), 0.0f);
                                kn.pushBack(walk[k].total);
                            }
                        }
                        // 구간마다 점 수 = 가장 긴 키 길이 / PAIR_STEP(+1), 합이 PAIR_MAX_POINTS 를 넘으면 비례로 줄임.
                        const size_t segs = knot[ref].size() - 1;
                        float sumLen = 0.0f;
                        for (size_t g = 0; g < segs; ++g) {
                            float lm = 0.0f;
                            for (uint32_t k = 0; k < K; ++k) {
                                if (flat & (1u << k)) { continue; }
                                const float l = knot[k][g + 1] - knot[k][g];
                                lm = l > lm ? l : lm;
                            }
                            sumLen += lm / PAIR_STEP + 1.0f;
                        }
                        const float scale = sumLen + 1.0f > float(PAIR_MAX_POINTS) ? float(PAIR_MAX_POINTS - 1) / sumLen : 1.0f;
                        const size_t segMark = segStart.size();
                        WarpKernelLine line;
                        line.firstPoint = uint32_t(kernel.points.size() / PS);
                        line.closed = closed;
                        line.role = unitRoles[up];
                        line.pair = String("p") + String::number(uint32_t(pi)).view();
                        line.flatKeys = flat;
                        // 점 하나 = 키마다 (x, y): 넓이 있는 키는 호 길이 자리, 넓이 없는 키는 U 키 점의 사영.
                        for (size_t g = 0; g <= segs; ++g) {
                            const bool tail = g == segs;
                            if (tail && closed) { break; }
                            float lm = 0.0f;
                            for (uint32_t k = 0; k < K && !tail; ++k) {
                                if (flat & (1u << k)) { continue; }
                                const float l = knot[k][g + 1] - knot[k][g];
                                lm = l > lm ? l : lm;
                            }
                            uint32_t c = tail ? 1u : uint32_t((lm / PAIR_STEP + 1.0f) * scale);
                            c = c < 1 ? 1 : c;
                            if (!tail) { segStart.pushBack(uint32_t(kernel.points.size() / PS) - line.firstPoint); }
                            for (uint32_t j = 0; j < c; ++j) {
                                const float f = float(j) / float(c);
                                for (uint32_t k = 0; k < K; ++k) {
                                    if (flat & (1u << k)) { continue; }
                                    ptAt[k] = tail ? walk[k].at(walk[k].total) : walk[k].at(knot[k][g] + (knot[k][g + 1] - knot[k][g]) * f);
                                }
                                for (uint32_t k = 0; k < K; ++k) {
                                    if (!(flat & (1u << k))) { continue; }
                                    ptAt[k] = proj[k].project(ptAt[model.curves[k][size_t(pr.curve[k])].degenerateKey]);
                                }
                                for (uint32_t k = 0; k < K; ++k) {
                                    kernel.points.pushBack(ptAt[k].x);
                                    kernel.points.pushBack(ptAt[k].y);
                                }
                            }
                        }
                        line.count = uint32_t(kernel.points.size() / PS) - line.firstPoint;
                        if (line.count < (closed ? 3u : 2u)) {
                            kernel.points.resize(size_t(line.firstPoint) * PS);
                            segStart.resize(segMark);
                            continue;
                        }
                        kernel.lines.pushBack(static_cast<WarpKernelLine&&>(line));
                        lineColor.pushBack(PALETTE[uint32_t(pi) % 8]);
                        linePair.pushBack(pi);
                        lineSegFirst.pushBack(uint32_t(segMark));
                    }
                    if (isOuter && kernel.outerBorder) {
                        // 원본 테두리(1 픽셀 안) 귀퉁이끼리 짝(키마다 그 원본 크기).
                        WarpKernelLine line;
                        line.firstPoint = uint32_t(kernel.points.size() / PS);
                        line.count = 4;
                        line.closed = true;
                        line.role = WarpKernelRole::BORDER;
                        for (int j = 0; j < 4; ++j) {
                            for (uint32_t k = 0; k < K; ++k) {
                                kernel.points.pushBack(j == 1 || j == 2 ? float(image[k].width) - 1.0f : 1.0f);
                                kernel.points.pushBack(j >= 2 ? float(image[k].height) - 1.0f : 1.0f);
                            }
                        }
                        kernel.lines.pushBack(static_cast<WarpKernelLine&&>(line));
                        lineColor.pushBack(COLOR_UNPAIRED);
                        linePair.pushBack(-1);
                        lineSegFirst.pushBack(uint32_t(segStart.size()));
                        segStart.pushBack(0);
                    }
                    region.lineCount = uint32_t(kernel.lines.size()) - region.firstLine;
                    // 둥지 검사(spec-47a §2-4): 영역 경계(첫 선)의 키 0 다각형에 대한 평균값 좌표(MVC)로 안쪽 선의 키 0 중심을 키 k 경계로 옮겨
                    // 실제 키 k 중심과 견줌(k = 1 … n − 1). 차가 키 k 경계 상자 대각의 NEST_LIMIT 넘으면 경고하고 nestBad 에 둠(짝마다 한 번).
                    if (!isOuter && region.lineCount > 1 && kernel.lines[region.firstLine].role == WarpKernelRole::BOUNDARY) {
                        const WarpKernelLine& bl = kernel.lines[region.firstLine];
                        const float* bp = &kernel.points[size_t(bl.firstPoint) * PS];
                        for (uint32_t l = region.firstLine + 1; l < region.firstLine + region.lineCount; ++l) {
                            const WarpKernelLine& il = kernel.lines[l];
                            const float* ip = &kernel.points[size_t(il.firstPoint) * PS];
                            float ax = 0.0f, ay = 0.0f;
                            for (uint32_t i = 0; i < il.count; ++i) {
                                ax += ip[PS * i];
                                ay += ip[PS * i + 1];
                            }
                            ax /= float(il.count);
                            ay /= float(il.count);
                            for (uint32_t k = 1; k < K; ++k) {
                                float bx0 = 3e38f, by0 = 3e38f, bx1 = -3e38f, by1 = -3e38f;
                                for (uint32_t i = 0; i < bl.count; ++i) {
                                    const float x = bp[PS * i + 2 * k], y = bp[PS * i + 2 * k + 1];
                                    bx0 = x < bx0 ? x : bx0;
                                    by0 = y < by0 ? y : by0;
                                    bx1 = x > bx1 ? x : bx1;
                                    by1 = y > by1 ? y : by1;
                                }
                                const float diag = std::sqrt((bx1 - bx0) * (bx1 - bx0) + (by1 - by0) * (by1 - by0));
                                float cbx = 0.0f, cby = 0.0f;
                                for (uint32_t i = 0; i < il.count; ++i) {
                                    cbx += ip[PS * i + 2 * k];
                                    cby += ip[PS * i + 2 * k + 1];
                                }
                                cbx /= float(il.count);
                                cby /= float(il.count);
                                // MVC: w_i = (tan(α_{i−1}/2) + tan(α_i/2)) / r_i, tan(α/2) = cross / (r_i r_{i+1} + dot).
                                double sw = 0.0, mx = 0.0, my = 0.0;
                                for (uint32_t i = 0; i < bl.count; ++i) {
                                    const uint32_t ip0 = (i + bl.count - 1) % bl.count, ip1 = (i + 1) % bl.count;
                                    const double dx = double(bp[PS * i]) - ax, dy = double(bp[PS * i + 1]) - ay;
                                    const double r = std::sqrt(dx * dx + dy * dy);
                                    if (r < 1e-6) {
                                        mx = bp[PS * i + 2 * k];
                                        my = bp[PS * i + 2 * k + 1];
                                        sw = 1.0;
                                        break;
                                    }
                                    const double px = double(bp[PS * ip0]) - ax, py = double(bp[PS * ip0 + 1]) - ay;
                                    const double nx = double(bp[PS * ip1]) - ax, ny = double(bp[PS * ip1 + 1]) - ay;
                                    const double rp = std::sqrt(px * px + py * py), rn = std::sqrt(nx * nx + ny * ny);
                                    const double dp = rp * r + px * dx + py * dy, dn = r * rn + dx * nx + dy * ny;
                                    const double tp = dp > 1e-12 ? (px * dy - py * dx) / dp : 0.0;
                                    const double tn = dn > 1e-12 ? (dx * ny - dy * nx) / dn : 0.0;
                                    const double wgt = (tp + tn) / r;
                                    sw += wgt;
                                    mx += wgt * bp[PS * i + 2 * k];
                                    my += wgt * bp[PS * i + 2 * k + 1];
                                }
                                if (std::fabs(sw) < 1e-12 || diag <= 0.0f) { continue; }
                                const float ex = float(mx / sw) - cbx, ey = float(my / sw) - cby;
                                const float off = std::sqrt(ex * ex + ey * ey) / diag;
                                if (off > NEST_LIMIT) {
                                    int pairIndex = -1;
                                    for (int i = 0; i < int(model.pairs.size()); ++i) {
                                        if (il.pair.view() == (String("p") + String::number(uint32_t(i)).view()).view()) { pairIndex = i; break; }
                                    }
                                    char w[112];
                                    std::snprintf(w, sizeof(w), "영역 %s 안쪽 %s 둥지 어긋남(키 %s) %.0f%%. ", region.id.cStr(), il.pair.cStr(), KEY_NAMES[k], double(off) * 100.0);
                                    bakeWarn += w;
                                    if (pairIndex >= 0) {
                                        nestBad.pushBack(order[u]);
                                        nestBad.pushBack(pairIndex);
                                    }
                                    break;
                                }
                            }
                        }
                    }
                    if (isOuter) { kernel.outer = static_cast<WarpKernelRegion&&>(region); }
                    else { kernel.regions.pushBack(static_cast<WarpKernelRegion&&>(region)); }
                }
                lineSegFirst.pushBack(uint32_t(segStart.size()));
                // 덮개 그리기용 사이 그림 선: kernel.lines 차례 그대로(lineColor 와 맞춤), 선 = lerp(왼쪽 키 점, 오른쪽 키 점, t).
                vertices.clear();
                lines.clear();
                for (uint32_t l = 0; l < kernel.lines.size(); ++l) {
                    const WarpKernelLine& kl = kernel.lines[l];
                    LineFillLine line;
                    line.first = uint32_t(vertices.size());
                    line.count = kl.count;
                    line.closed = kl.closed;
                    for (uint32_t i = 0; i < kl.count; ++i) {
                        const float* p = &kernel.points[size_t(kl.firstPoint + i) * PS];
                        const float* pa = p + 2 * ka;
                        const float* pb = p + 2 * kb;
                        LineFillVertex v;
                        v.x = pa[0] + (pb[0] - pa[0]) * t;
                        v.y = pa[1] + (pb[1] - pa[1]) * t;
                        v.value[0] = pa[0];
                        v.value[1] = pa[1];
                        v.value[2] = pb[0];
                        v.value[3] = pb[1];
                        vertices.pushBack(v);
                    }
                    lines.pushBack(line);
                }
                // 굽힌 커널 → 엔진 입력(spec-47b MK1): 영역(z 차례)·바깥 단위, 덮개 영역 = 영역마다 BOUNDARY 선, 바탕 칸 = 바깥 단위.
                if (!lineWarpBuild(kernel, uint32_t(ka), uint32_t(kb), t, &built)) {
                    note = "엔진 펴기 실패(영역이 32 개 넘음?)";
                    return;
                }
                LineFillInput in;
                in.width = canvasWidth;
                in.height = canvasHeight;
                in.channels = 4;
                in.vertices = built.vertices.data();
                in.vertexCount = uint32_t(built.vertices.size());
                in.lines = built.lines.data();
                in.lineCount = uint32_t(built.lines.size());
                LineFillParams params;
                params.cycles = uint32_t(std::lround(cyclesSlider->value()));
                // 선이 없으면 장 = 기본값(그림 가운데를 가리킴).
                params.defaultValue[0] = 0.5f * float(ia.width);
                params.defaultValue[1] = 0.5f * float(ia.height);
                params.defaultValue[2] = 0.5f * float(ib.width);
                params.defaultValue[3] = 0.5f * float(ib.height);
                if (!fill.setInput(in, params, built.units.empty() ? nullptr : built.units.data(), uint32_t(built.units.size()))) {
                    LOGERROR("[linewarp] LineFill setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    note = "채우기 입력 실패";
                    return;
                }
                LineWarpCoverInput ci;
                ci.width = canvasWidth;
                ci.height = canvasHeight;
                ci.vertices = built.vertices.data();
                ci.vertexCount = uint32_t(built.vertices.size());
                ci.lines = built.lines.data();
                ci.lineCount = uint32_t(built.lines.size());
                ci.regions = built.coverRegions.empty() ? nullptr : built.coverRegions.data();
                ci.regionCount = uint32_t(built.coverRegions.size());
                // MK2: 넓이 없음 짝 폐선(납작)·장(믿음)·칸마다 문턱·흐림(단위 blend → 전역 → 기본값은 lineWarpBuild 가 폄).
                ci.flats = built.flats.empty() ? nullptr : built.flats.data();
                ci.flatCount = uint32_t(built.flats.size());
                ci.field = fill.output();
                ci.slots = fill.slotCount();
                ci.baseSlot = built.units.empty() ? 0 : built.baseSlot;
                ci.threshold = built.threshold.size() >= fill.slotCount() ? built.threshold.data() : nullptr;
                ci.blur = built.blur.size() >= fill.slotCount() ? built.blur.data() : nullptr;
                if (!cover.setInput(ci)) {
                    LOGERROR("[linewarp] LineWarpCover setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    note = "덮개 입력 실패";
                    return;
                }
                LineWarpBlendInput wi;
                wi.field = fill.output();
                wi.slots = fill.slotCount();
                wi.cover = cover.output();
                // 단위가 없으면(영역도 바깥 커널도 없음) 칸 0 = 기본값 장(앞과 같음), 있으면 바깥 단위 — 바깥 커널이 꺼져 있으면 −1(항등).
                wi.baseSlot = built.units.empty() ? 0 : built.baseSlot;
                wi.width = canvasWidth;
                wi.height = canvasHeight;
                wi.a = ia.texture;
                wi.b = ib.texture;
                wi.format = TextureFormat::RGBA8_UNORM;   // 원본을 UNORM 으로 올려 그대로 보임(선형·sRGB 를 가리지 않음)
                const LineWarpBlendInput& old = warp.getInput();
                if (old.field.get() != wi.field.get() || old.cover.get() != wi.cover.get() || old.slots != wi.slots || old.baseSlot != wi.baseSlot ||
                    old.a.get() != wi.a.get() || old.b.get() != wi.b.get() || old.width != wi.width || old.height != wi.height) {
                    if (!warp.setInput(wi)) {
                        LOGERROR("[linewarp] LineWarpBlend setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        note = "섞기 입력 실패";
                        return;
                    }
                }
                warp.setBlend(t);
                if (warp.output().get() != shownOutput) {
                    shownOutput = warp.output().get();
                    if (!paneMat[P_RESULT].setTexture(&warp.output(), &nearest)) { LOGERROR("[linewarp] result texture"); }
                }
                placeSprite(P_A, ia.width, ia.height, true);
                placeSprite(P_B, ib.width, ib.height, true);
                placeSprite(P_RESULT, boxWidth, boxHeight, true);
                ++generation;
                foldDue = true;
                recordAtBuild = recordCount;
                runFrames = 1;
                foldsKnown = false;
                placeFolds();
                overlayDirty = true;
            }

            // ---------------------------------------------------------------- 접힘

            void requestFolds() {
                if (readPending || !fill.output() || !cover.output() || fill.slotCount() == 0) { return; }
                readPending = true;
                readFailed = false;
                readGeneration = generation;
                readSlots = fill.slotCount();
                readBase = warp.getInput().baseSlot;
                readParts = 2;
                const uint64_t n = uint64_t(canvasWidth) * canvasHeight;
                Graphics::readback(fill.output(), 0, n * 16 * readSlots, onField, nullptr);
                Graphics::readback(cover.output(), 0, n * 4 * COVER_READ_PLANES, onCover, nullptr);
            }

            static void onCover(const ReadbackResult& rr, void*) {
                LwApp* self = gApp;
                if (!self) { return; }
                const size_t n = size_t(self->canvasWidth) * self->canvasHeight;
                if (rr.result != GfxResult::OK || rr.size < n * 4 * COVER_READ_PLANES) {
                    LOGERROR("[linewarp] cover readback", unsigned(rr.result), uint64_t(rr.size));
                    self->readFailed = true;
                }
                else {
                    self->readCover.resize(n * COVER_READ_PLANES);
                    std::memcpy(self->readCover.data(), rr.data, n * 4 * COVER_READ_PLANES);
                }
                if (--self->readParts == 0) { self->countFolds(); }
            }

            static void onField(const ReadbackResult& rr, void*) {
                LwApp* self = gApp;
                if (!self) { return; }
                const size_t n = size_t(self->canvasWidth) * self->canvasHeight * self->readSlots * 4;
                if (rr.result != GfxResult::OK || rr.size < n * 4) {
                    LOGERROR("[linewarp] field readback", unsigned(rr.result), uint64_t(rr.size));
                    self->readFailed = true;
                }
                else {
                    self->readField.resize(n);
                    std::memcpy(self->readField.data(), rr.data, n * 4);
                }
                if (--self->readParts == 0) { self->countFolds(); }
            }

            /// 장·덮개를 다 읽은 뒤: 픽셀마다 섞기가 고르는 칸(켜진 가장 높은 덮개 비트, 없으면 바탕 칸 — 음수면 항등이라 접힘 없음)에서 셈.
            void countFolds() {
                LwApp* self = this;
                self->readPending = false;
                const uint32_t w = self->canvasWidth, h = self->canvasHeight;
                const size_t n = size_t(w) * h;
                if (self->readGeneration != self->generation) { return; }   // 그새 바뀜: buildFill 이 다시 걸어 둠
                if (self->readFailed || self->readField.size() < n * 4 * self->readSlots || self->readCover.size() < n * COVER_READ_PLANES) { return; }
                const float* field = self->readField.data();
                const uint32_t* coverBits = self->readCover.data();
                const TimePoint tFold = TimePoint::now();
                // 사이 그림 상자 안만: lineWarpCountFolds 와 같은 식(앞 차분 det ≤ 0)으로 세고, 덮개는 키별(spec-47a §2-5) — A 빨강·B 초록·둘 다 노랑,
                // 「A 접힘」·「B 접힘」 체크로 보일 키를 고름(비트는 foldBits 에 남겨 체크만 바꾸면 다시 칠함).
                const uint32_t bw = self->boxWidth, bh = self->boxHeight;
                const bool showA = self->foldsCheck->checked(), showB = self->foldsBCheck->checked();
                self->foldsA = self->foldsB = 0;
                self->foldPixels.resize(n * 4);
                std::memset(self->foldPixels.data(), 0, n * 4);
                self->foldBits.resize(n);
                std::memset(self->foldBits.data(), 0, n);
                for (uint32_t y = 0; y + 1 < bh; ++y) for (uint32_t x = 0; x + 1 < bw; ++x) {
                    const uint32_t bits = coverBits[size_t(y) * w + x];
                    int32_t slot = self->readBase;
                    for (int32_t r = 31; r >= 0; --r) {
                        if (bits & (1u << uint32_t(r))) { slot = r; break; }
                    }
                    if (slot < 0 || uint32_t(slot) >= self->readSlots) { continue; }   // 항등(바깥 커널 꺼짐): 접힘 없음
                    const float* c = field + (size_t(slot) * n + size_t(y) * w + x) * 4;
                    const float* r = c + 4;
                    const float* d = c + size_t(w) * 4;
                    bool fold[2];
                    for (int k = 0; k < 2; ++k) {
                        const float ux = r[2 * k] - c[2 * k], vx = r[2 * k + 1] - c[2 * k + 1];
                        const float uy = d[2 * k] - c[2 * k], vy = d[2 * k + 1] - c[2 * k + 1];
                        fold[k] = ux * vy - uy * vx <= 0.0f;
                    }
                    self->foldsA += fold[0] ? 1u : 0u;
                    self->foldsB += fold[1] ? 1u : 0u;
                    self->foldBits[size_t(y) * w + x] = uint8_t((fold[0] ? 1u : 0u) | (fold[1] ? 2u : 0u));
                }
                // 덩이(spec-47a §2-5): 접힘 픽셀의 4-이웃 연결 성분. 덩이마다 고르게 뽑은 픽셀 몇 개에서 가장 가까운 굽힌 선 점(사이 그림 자리 —
                // 덮개 그리기용 vertices)을 격자(GRID 픽셀 칸)로 찾아 짝·닻 구간에 귀속. expect occlusion 짝이면 비트 4(회색)·오류 수에서 뺌.
                self->blobs.clear();
                self->blobOf.resize(n);
                for (size_t i = 0; i < n; ++i) { self->blobOf[i] = -1; }
                self->foldsExpA = self->foldsExpB = 0;
                self->pairFoldA.resize(self->model.pairs.size());
                self->pairFoldB.resize(self->model.pairs.size());
                for (size_t q = 0; q < self->pairFoldA.size(); ++q) { self->pairFoldA[q] = self->pairFoldB[q] = 0; }
                self->foldPick = -1;
                self->overlayDirty = true;
                constexpr uint32_t GRID = 16;
                const uint32_t gw = (w + GRID - 1) / GRID, gh = (h + GRID - 1) / GRID;
                Array<uint32_t> cellFirst, cellItems;   // 칸마다 (선, 점) — 점 번호는 vertices 번호
                Array<uint32_t> vertexLine;
                cellFirst.resize(size_t(gw) * gh + 1);
                for (size_t q = 0; q < cellFirst.size(); ++q) { cellFirst[q] = 0; }
                vertexLine.resize(self->vertices.size());
                for (uint32_t l = 0; l < self->lines.size(); ++l) {
                    for (uint32_t i = 0; i < self->lines[l].count; ++i) { vertexLine[self->lines[l].first + i] = l; }
                }
                for (const LineFillVertex& v : self->vertices) {
                    const int cx = int(v.x) / int(GRID), cy = int(v.y) / int(GRID);
                    if (cx < 0 || cy < 0 || cx >= int(gw) || cy >= int(gh)) { continue; }
                    ++cellFirst[size_t(cy) * gw + cx + 1];
                }
                for (size_t q = 1; q < cellFirst.size(); ++q) { cellFirst[q] += cellFirst[q - 1]; }
                cellItems.resize(cellFirst[cellFirst.size() - 1]);
                {
                    Array<uint32_t> fillAt;
                    fillAt.resize(cellFirst.size());
                    for (size_t q = 0; q < cellFirst.size(); ++q) { fillAt[q] = cellFirst[q]; }
                    for (uint32_t vi = 0; vi < self->vertices.size(); ++vi) {
                        const int cx = int(self->vertices[vi].x) / int(GRID), cy = int(self->vertices[vi].y) / int(GRID);
                        if (cx < 0 || cy < 0 || cx >= int(gw) || cy >= int(gh)) { continue; }
                        cellItems[fillAt[size_t(cy) * gw + cx]++] = vi;
                    }
                }
                Array<uint32_t> stack, pix;
                for (uint32_t y0 = 0; y0 + 1 < bh; ++y0) for (uint32_t x0 = 0; x0 + 1 < bw; ++x0) {
                    const size_t i0 = size_t(y0) * w + x0;
                    if (!(self->foldBits[i0] & 3u) || self->blobOf[i0] >= 0) { continue; }
                    const int32_t id = int32_t(self->blobs.size());
                    FoldBlob blob;
                    pix.clear();
                    stack.assign(1, uint32_t(i0));
                    self->blobOf[i0] = id;
                    while (!stack.empty()) {
                        const uint32_t i = stack.back();
                        stack.popBack();
                        pix.pushBack(i);
                        blob.countA += (self->foldBits[i] & 1u) ? 1u : 0u;
                        blob.countB += (self->foldBits[i] & 2u) ? 1u : 0u;
                        const uint32_t x = i % w, y = i / w;
                        const uint32_t nb[4] = { x > 0 ? i - 1 : i, x + 2 < bw ? i + 1 : i, y > 0 ? i - w : i, y + 2 < bh ? i + w : i };
                        for (uint32_t j : nb) {
                            if (j != i && (self->foldBits[j] & 3u) && self->blobOf[j] < 0) {
                                self->blobOf[j] = id;
                                stack.pushBack(j);
                            }
                        }
                    }
                    // 가장 가까운 선 점: 덩이 픽셀 최대 8 개(고르게)에서, 격자 고리를 넓혀 가며(고리 안쪽 거리가 최선보다 멀면 멈춤).
                    float best = 3e38f;
                    uint32_t bestVertex = UINT32_MAX;
                    const size_t step = pix.size() > 8 ? pix.size() / 8 : 1;
                    for (size_t k = 0; k < pix.size(); k += step) {
                        const float px = float(pix[k] % w) + 0.5f, py = float(pix[k] / w) + 0.5f;
                        const int cx = int(px) / int(GRID), cy = int(py) / int(GRID);
                        const int maxRing = int(gw > gh ? gw : gh);
                        for (int ring = 0; ring <= maxRing; ++ring) {
                            const float inner = float(ring > 0 ? ring - 1 : 0) * float(GRID);
                            if (inner * inner > best) { break; }
                            for (int gy = cy - ring; gy <= cy + ring; ++gy) for (int gx = cx - ring; gx <= cx + ring; ++gx) {
                                if (gx < 0 || gy < 0 || gx >= int(gw) || gy >= int(gh)) { continue; }
                                if (gx != cx - ring && gx != cx + ring && gy != cy - ring && gy != cy + ring) { continue; }
                                const size_t cell = size_t(gy) * gw + gx;
                                for (uint32_t it = cellFirst[cell]; it < cellFirst[cell + 1]; ++it) {
                                    const LineFillVertex& v = self->vertices[cellItems[it]];
                                    const float d = (v.x - px) * (v.x - px) + (v.y - py) * (v.y - py);
                                    if (d < best) {
                                        best = d;
                                        bestVertex = cellItems[it];
                                    }
                                }
                            }
                        }
                    }
                    if (bestVertex != UINT32_MAX) {
                        blob.line = int(vertexLine[bestVertex]);
                        blob.point = bestVertex - self->lines[size_t(blob.line)].first;
                        const int pi = size_t(blob.line) < self->linePair.size() ? self->linePair[size_t(blob.line)] : -1;
                        if (pi >= 0 && size_t(pi) < self->model.pairs.size()) {
                            blob.expected = self->model.pairs[size_t(pi)].expectOcclusion;
                            if (!blob.expected) {
                                self->pairFoldA[size_t(pi)] += blob.countA;
                                self->pairFoldB[size_t(pi)] += blob.countB;
                            }
                        }
                    }
                    if (blob.expected) {
                        for (uint32_t i : pix) { self->foldBits[i] |= 4u; }
                        self->foldsA -= blob.countA;
                        self->foldsB -= blob.countB;
                        self->foldsExpA += blob.countA;
                        self->foldsExpB += blob.countB;
                    }
                    self->blobs.pushBack(blob);
                }
                // 칠하기: A 빨강·B 초록·둘 다 노랑, 의도된 것(비트 4)은 회색.
                for (size_t i = 0; i < n; ++i) {
                    const uint8_t fb = self->foldBits[i];
                    const bool a = showA && (fb & 1u), b = showB && (fb & 2u);
                    if (!a && !b) {
                        // 축 9: 엔진 덮개의 믿음(면 3 cA·4 cB) — 1 보다 작으면 키 색으로 옅게(알파 ∝ 1 − c).
                        float c[2];
                        std::memcpy(&c[0], &coverBits[n * 3 + i], 4);
                        std::memcpy(&c[1], &coverBits[n * 4 + i], 4);
                        const float la = showA ? 1.0f - c[0] : 0.0f, lb = showB ? 1.0f - c[1] : 0.0f;
                        const float l = la > lb ? la : lb;
                        if (!(l > 0.02f)) { continue; }
                        uint8_t* pl = &self->foldPixels[i * 4];
                        pl[0] = la > lb ? 255 : 30;
                        pl[1] = la > lb ? 30 : 220;
                        pl[2] = 30;
                        pl[3] = uint8_t(120.0f * (l > 1.0f ? 1.0f : l));
                        continue;
                    }
                    uint8_t* px = &self->foldPixels[i * 4];
                    const bool gray = (fb & 4u) != 0;
                    px[0] = gray ? 150 : (a ? 255 : 30);
                    px[1] = gray ? 150 : (b ? 220 : 30);
                    px[2] = gray ? 150 : 30;
                    px[3] = 170;
                }
                TextureCreationOptions to;
                to.width = w;
                to.height = h;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = self->foldPixels.data();
                to.defaultSampler = self->nearest;
                self->foldTexture = Graphics::createTexture(to);
                if (!self->foldTexture || !self->paneMat[P_FOLDS].setTexture(&self->foldTexture, &self->nearest)) {
                    LOGERROR("[linewarp] fold texture", w, h);
                    return;
                }
                self->foldsKnown = true;
                self->placeFolds();
                self->addStat(S_FOLDS, msSince(tFold));
            }

            // ---------------------------------------------------------------- 획 그리기(덮개)

            void buildOverlay() {
                overlayDirty = false;
                overlayZoom = zoom;
                Array<vec2> pts;
                struct Range { uint32_t first, count; uint32_t color; bool closed; float width; };
                Array<Range> ranges;
                // 곡선: 짝 색(짝 없으면 회색), 영역 경계는 굵게, 고른 영역의 경계·안쪽·첫 두드림 곡선은 흰색. 조각은 현(닫는 선분)까지.
                const bool regionSel = mode == Mode::REGION && model.regionLive(selRegion);
                for (int s = 0; s < 2; ++s) {
                    const vec2 o = paneOrigin(uint32_t(s));
                    const int ks = viewKey[s];   // 칸 s 가 보이는 키
                    for (int c = 0; c < int(model.curves[ks].size()); ++c) {
                        if (!model.curveLive(ks, c)) { continue; }
                        const Curve& cv = model.curves[ks][size_t(c)];
                        const int p = model.pairOf(ks, c);
                        uint32_t color = p >= 0 ? PALETTE[uint32_t(p) % 8] : COLOR_UNPAIRED;
                        float width = 2.0f;
                        if (p >= 0 && model.regionOfBoundary(p) >= 0) { width = 4.0f; }
                        if (regionSel) {
                            const Region& rg = model.regions[size_t(selRegion)];
                            bool member = p >= 0 && p == rg.boundary;
                            for (int q : rg.inner) { member = member || (p >= 0 && q == p); }
                            if (member) { color = COLOR_SELECT; }
                        }
                        if (pendSide == s && pendCurve == c) { color = COLOR_SELECT; }
                        if (mode == Mode::TRACE && selCurveSide == s && selCurve == c) { color = COLOR_SELECT; }
                        if (!cv.raw.empty() && !cv.ops.empty()) {
                            const uint32_t rf = uint32_t(pts.size());
                            for (const vec2& q : cv.raw) { pts.pushBack(vec2(q.x + o.x, q.y + o.y)); }
                            ranges.pushBack({ rf, uint32_t(cv.raw.size()), COLOR_RAW, cv.closed, 1.0f });
                        }
                        const uint32_t first = uint32_t(pts.size());
                        for (const vec2& q : cv.points) { pts.pushBack(vec2(q.x + o.x, q.y + o.y)); }
                        ranges.pushBack({ first, uint32_t(cv.points.size()), color, cv.closed, width });
                    }
                    if (mode == Mode::TRACE && trace[ks].valid) {
                        // VT 윤곽(흐리게, 1 픽셀).
                        const TraceKey& tk = trace[ks];
                        for (uint32_t i = 0; i < tk.ends.size(); ++i) {
                            const uint32_t from = i == 0 ? 0 : tk.ends[i - 1];
                            const uint32_t first = uint32_t(pts.size());
                            for (uint32_t k = from; k < tk.ends[i]; ++k) { pts.pushBack(vec2(tk.pts[k].x + o.x, tk.pts[k].y + o.y)); }
                            ranges.pushBack({ first, tk.ends[i] - from, COLOR_TRACE, true, 1.0f });
                        }
                    }
                    // 닻: 네모(화면 ANCHOR_PX), 짝 색, 고른 닻은 흰색. 첫 두드림 자리(닻·현 모드)도 흰 네모.
                    const float h = ANCHOR_PX / (zoom > 0.0f ? zoom : 1.0f);
                    for (int p = 0; p < int(model.pairs.size()); ++p) {
                        if (!model.pairLive(p) || !model.pairHas(p, ks)) { continue; }
                        const Array<vec2>& an = model.pairs[size_t(p)].anchors[ks];
                        for (int i = 0; i < int(an.size()); ++i) {
                            const uint32_t first = uint32_t(pts.size());
                            pts.pushBack(vec2(an[size_t(i)].x + o.x - h, an[size_t(i)].y + o.y - h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x + h, an[size_t(i)].y + o.y - h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x + h, an[size_t(i)].y + o.y + h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x - h, an[size_t(i)].y + o.y + h));
                            ranges.pushBack({ first, 4, (p == selPair && i == selAnchor) ? COLOR_SELECT : PALETTE[uint32_t(p) % 8], true, 2.0f });
                        }
                    }
                    if (mode == Mode::DEGENERATE && model.pairLive(degPair) && model.pairHas(degPair, ks)) {
                        const Curve& d = model.curves[ks][size_t(model.pairs[size_t(degPair)].curve[ks])];
                        if (d.source == CurveSource::DEGENERATE && projector.build(model.curves[ks][size_t(d.alongCurve)], d.alongRange)) {
                            const uint32_t first = uint32_t(pts.size());
                            for (const vec2& q : projector.sub) { pts.pushBack(vec2(q.x + o.x, q.y + o.y)); }
                            ranges.pushBack({ first, uint32_t(projector.sub.size()), COLOR_SELECT, false, 4.0f });
                            for (int e = 0; e < 2; ++e) {
                                const uint32_t f2 = uint32_t(pts.size());
                                pts.pushBack(vec2(d.alongRange[e].x + o.x - 1.5f * h, d.alongRange[e].y + o.y - 1.5f * h));
                                pts.pushBack(vec2(d.alongRange[e].x + o.x + 1.5f * h, d.alongRange[e].y + o.y - 1.5f * h));
                                pts.pushBack(vec2(d.alongRange[e].x + o.x + 1.5f * h, d.alongRange[e].y + o.y + 1.5f * h));
                                pts.pushBack(vec2(d.alongRange[e].x + o.x - 1.5f * h, d.alongRange[e].y + o.y + 1.5f * h));
                                ranges.pushBack({ f2, 4, COLOR_SELECT, true, 2.0f });
                            }
                        }
                    }
                    for (const vec2& q : reachBad[s]) {
                        const uint32_t first = uint32_t(pts.size());
                        pts.pushBack(vec2(q.x + o.x - h, q.y + o.y - h));
                        pts.pushBack(vec2(q.x + o.x + h, q.y + o.y - h));
                        pts.pushBack(vec2(q.x + o.x + h, q.y + o.y + h));
                        pts.pushBack(vec2(q.x + o.x - h, q.y + o.y + h));
                        ranges.pushBack({ first, 4, COLOR_REACH, true, 2.0f });
                    }
                    if (pendSide == s && (mode == Mode::ANCHOR || mode == Mode::CHORD)) {
                        const uint32_t first = uint32_t(pts.size());
                        pts.pushBack(vec2(pendPoint.x + o.x - h, pendPoint.y + o.y - h));
                        pts.pushBack(vec2(pendPoint.x + o.x + h, pendPoint.y + o.y - h));
                        pts.pushBack(vec2(pendPoint.x + o.x + h, pendPoint.y + o.y + h));
                        pts.pushBack(vec2(pendPoint.x + o.x - h, pendPoint.y + o.y + h));
                        ranges.pushBack({ first, 4, COLOR_SELECT, true, 2.0f });
                    }
                }
                if (liveSide >= 0 && mode == Mode::DRAW && live.points.size() >= 2) {
                    const vec2 o = paneOrigin(uint32_t(liveSide));
                    const uint32_t first = uint32_t(pts.size());
                    for (const vec2& p : live.points) { pts.pushBack(vec2(p.x + o.x, p.y + o.y)); }
                    ranges.pushBack({ first, uint32_t(live.points.size()), COLOR_LIVE, false, 2.0f });
                }
                if (strokesCheck->checked()) {
                    // 결과 칸: 사이 그림의 선(LineFill 에 넣은 그대로 — 굽힌 선 차례).
                    const vec2 o = paneOrigin(P_RESULT);
                    for (uint32_t k = 0; k < lines.size() && k < lineColor.size(); ++k) {
                        const LineFillLine& l = lines[k];
                        const uint32_t first = uint32_t(pts.size());
                        for (uint32_t i = 0; i < l.count; ++i) { pts.pushBack(vec2(vertices[l.first + i].x + o.x, vertices[l.first + i].y + o.y)); }
                        ranges.pushBack({ first, l.count, lineColor[k], l.closed, 2.0f });
                    }
                }
                if (foldPick >= 0 && size_t(foldPick) < blobs.size() && blobs[size_t(foldPick)].line >= 0 && size_t(blobs[size_t(foldPick)].line) < lines.size() &&
                    size_t(blobs[size_t(foldPick)].line) + 1 < lineSegFirst.size()) {
                    // 고른 접힘 덩이: 가까운 선의 닻 구간을 A·B·결과 칸에 흰색 굵게(닫힌 선의 마지막 구간은 처음 점까지).
                    const FoldBlob& fb = blobs[size_t(foldPick)];
                    const uint32_t l = uint32_t(fb.line);
                    const LineFillLine& ln = lines[l];
                    uint32_t s0 = 0, s1 = ln.count;
                    for (uint32_t q = lineSegFirst[l]; q < lineSegFirst[l + 1]; ++q) {
                        if (segStart[q] <= fb.point) {
                            s0 = segStart[q];
                            s1 = q + 1 < lineSegFirst[l + 1] ? segStart[q + 1] + 1 : ln.count;
                        }
                    }
                    const bool wrap = ln.closed && s1 >= ln.count;
                    s1 = s1 > ln.count ? ln.count : s1;
                    const WarpKernelLine& kl = kernel.lines[l];
                    for (uint32_t pane = 0; pane < 3; ++pane) {
                        const vec2 o = paneOrigin(pane);
                        const uint32_t first = uint32_t(pts.size());
                        for (uint32_t i = s0; i < s1 + (wrap ? 1u : 0u); ++i) {
                            const uint32_t ii = i % ln.count;
                            if (pane == P_RESULT) { pts.pushBack(vec2(vertices[ln.first + ii].x + o.x, vertices[ln.first + ii].y + o.y)); }
                            else {
                                const float* kp = &kernel.points[size_t(kl.firstPoint + ii) * kernel.keys.size() * 2 + size_t(viewKey[pane]) * 2];
                                pts.pushBack(vec2(kp[0] + o.x, kp[1] + o.y));
                            }
                        }
                        ranges.pushBack({ first, uint32_t(pts.size()) - first, COLOR_SELECT, false, 4.0f });
                    }
                }
                Array<Polyline> polys;
                for (const Range& r : ranges) {
                    if (r.count < 2) { continue; }
                    Polyline pl;
                    pl.points = pts.data() + r.first;
                    pl.count = r.count;
                    pl.width = r.width;
                    pl.pixelWidth = true;
                    pl.color = r.color;
                    pl.join = LineJoin::ROUND;
                    pl.cap = LineCap::ROUND;
                    pl.closed = r.closed;
                    polys.pushBack(pl);
                }
                if (!lineBatch.update(polys.data(), uint32_t(polys.size()))) { LOGERROR("[linewarp] polylines", uint32_t(polys.size())); return; }
                lineBatch.apply(&lineItem);
                if (!polys.empty() && !lineAdded) {
                    lineAdded = scene.add(&lineItem);
                    if (!lineAdded) { LOGERROR("[linewarp] scene add (lines)"); }
                }
            }

            /// 보기 짝 둘(만든 무늬용): A 의 빨간 원 둘레 ↔ B 의 초록 사각 둘레(닫힘), A 위 가로 선 ↔ B 위 비스듬한 선.
            void addDemoStrokes() {
                Curve a, b, c, d;
                a.closed = b.closed = true;
                for (uint32_t i = 0; i < 48; ++i) {
                    const float ang = 6.2831853f * float(i) / 48.0f;
                    a.points.pushBack(vec2(128.0f + 60.0f * std::cos(ang), 120.0f + 60.0f * std::sin(ang)));
                }
                const vec2 box[4] = { vec2(170, 150), vec2(170, 200), vec2(50, 200), vec2(50, 100) };
                b.points.pushBack(vec2(170, 100));
                for (int j = 0; j < 4; ++j) { b.points.pushBack(box[j]); }
                c.points.pushBack(vec2(30, 230));
                c.points.pushBack(vec2(226, 230));
                d.points.pushBack(vec2(20, 270));
                d.points.pushBack(vec2(200, 240));
                model.curves[0].pushBack(static_cast<Curve&&>(a));
                model.curves[1].pushBack(static_cast<Curve&&>(b));
                model.curves[0].pushBack(static_cast<Curve&&>(c));
                model.curves[1].pushBack(static_cast<Curve&&>(d));
                for (int k = 0; k < 2; ++k) {
                    CurvePair p;
                    p.curve[0] = p.curve[1] = k;
                    model.pairs.pushBack(static_cast<CurvePair&&>(p));
                }
            }

            // ---------------------------------------------------------------- 커널 파일(.yrwarp)

            /// 커널 파일(또는 kernels.json 프로토)을 읽어 편집 모델을 바꿉니다. 틀리면 모델을 그대로 두고 note 에 까닭.
            void openKernel(const uint8_t* data, size_t size, const char* name) {
                const char* text = reinterpret_cast<const char*>(data);
                size_t at = 0;
                const Json f = Json::parse(text, size, false, &at);
                if (f.isDiscarded()) {
                    note = String("커널을 읽지 못함(JSON, 바이트 ") + String::number(uint64_t(at)).view() + "): " + name;
                    return;
                }
                EditModel got;
                int32_t vtThreshold[MAX_KEYS];
                for (int k = 0; k < MAX_KEYS; ++k) { vtThreshold[k] = trace[k].threshold; }
                int gotKeys = 2;   // 프로토는 키 둘
                bool border = borderCheck->checked();
                bool outerOn = true;
                String warn;
                if (f.isArray()) {
                    // kernels.json 프로토: [{ "a": [[x, y]…], "b": [[x, y]…], "closed": bool }] — 원소마다 곡선 둘과 짝 하나(닻 없음).
                    for (size_t e = 0; e < f.size(); ++e) {
                        const Json& ej = f.at(e);
                        const bool closed = ej.value("closed", false);
                        const char* const sides[2] = { "a", "b" };
                        for (int s = 0; s < 2; ++s) {
                            const Json* pts = ej.find(sides[s]);
                            if (!pts || !pts->isArray()) {
                                note = String("프로토 꼴이 틀림(원소 ") + String::number(uint64_t(e)).view() + "): " + name;
                                return;
                            }
                            Curve cv;
                            cv.closed = closed;
                            for (size_t p = 0; p < pts->size(); ++p) {
                                const Json& pj = pts->at(p);
                                if (!pj.isArray() || pj.size() != 2 || !pj.at(0).isNumber() || !pj.at(1).isNumber()) {
                                    note = String("프로토 점 꼴이 틀림(원소 ") + String::number(uint64_t(e)).view() + "): " + name;
                                    return;
                                }
                                cv.points.pushBack(vec2(pj.at(0).asFloat(), pj.at(1).asFloat()));
                            }
                            got.curves[s].pushBack(static_cast<Curve&&>(cv));
                        }
                        CurvePair p;
                        p.curve[0] = p.curve[1] = int(e);
                        got.pairs.pushBack(static_cast<CurvePair&&>(p));
                    }
                }
                else {
                    // 엔진 읽기로 꼴·굽힌 몫을 먼저 확인(stale 도 여기서 앎), 그다음 편집 몫(곡선·짝·영역·바깥 커널)으로 모델을 되돌림.
                    WarpKernel check;
                    const WarpKernelResult r = parseWarpKernel(text, size, &check);
                    if (r != WarpKernelResult::OK) {
                        note = String("커널 꼴이 틀림(WarpKernelResult ") + String::number(unsigned(r)).view() + "): " + name;
                        return;
                    }
                    if (check.keys.size() < 2 || check.keys.size() > size_t(MAX_KEYS)) {
                        note = String("키 수가 2 ~ ") + String::number(uint32_t(MAX_KEYS)).view() + " 밖: " + name;
                        return;
                    }
                    gotKeys = int(check.keys.size());
                    const Json* curves = f.find("curves");
                    const Json* pairs = f.find("pairs");
                    const Json* regions = f.find("regions");
                    if (!curves || !curves->isArray() || !pairs || !pairs->isArray() || (regions && !regions->isArray())) {
                        note = String("커널 편집 몫이 없음(curves·pairs·regions): ") + name;
                        return;
                    }
                    // 곡선: 파일 차례대로 그 키에(조각은 원래 곡선 뒤에 있어야 함). curveSide·curveIndex = 파일 번호 → (키, 모델 번호).
                    Array<int> curveSide, curveIndex;
                    Array<int> degenerateFile;   // 넓이 없음 곡선의 파일 번호(이름은 곡선을 다 읽은 뒤 풂)
                    for (size_t c = 0; c < curves->size(); ++c) {
                        const Json& cj = curves->at(c);
                        const Json* pts = cj.find("points");
                        const char* key = cj.value("key", "");
                        int s = -1;
                        for (int k = 0; k < gotKeys && s < 0; ++k) { s = std::strcmp(key, check.keys[size_t(k)].id.cStr()) == 0 ? k : -1; }
                        if (!pts || !pts->isArray() || s < 0) {
                            note = String("곡선 꼴이 틀림(") + String::number(uint64_t(c)).view() + "): " + name;
                            return;
                        }
                        Curve cv;
                        cv.closed = cj.value("closed", false);
                        for (size_t p = 0; p < pts->size(); ++p) {
                            const Json& pj = pts->at(p);
                            if (!pj.isArray() || pj.size() != 2 || !pj.at(0).isNumber() || !pj.at(1).isNumber()) {
                                note = String("곡선 점 꼴이 틀림(") + String::number(uint64_t(c)).view() + "): " + name;
                                return;
                            }
                            cv.points.pushBack(vec2(pj.at(0).asFloat(), pj.at(1).asFloat()));
                        }
                        const Json* source = cj.find("source");
                        const Json* split = source && source->isObject() ? source->find("split") : nullptr;
                        if (source && source->isObject() && source->find("degenerate")) {
                            cv.source = CurveSource::DEGENERATE;
                            degenerateFile.pushBack(int(c));
                        }
                        // 연산 사슬·연산 전 점.
                        const Json* ops = cj.find("ops");
                        for (size_t k = 0; ops && ops->isArray() && k < ops->size(); ++k) {
                            const Json& oj = ops->at(k);
                            CurveOp op;
                            if (oj.find("hull")) { op.kind = CurveOp::Kind::HULL; }
                            else if (oj.find("smooth")) {
                                op.kind = CurveOp::Kind::SMOOTH;
                                op.value = oj.value("smooth", 0.0f);
                            }
                            else if (oj.find("simplify")) {
                                op.kind = CurveOp::Kind::SIMPLIFY;
                                op.value = oj.value("simplify", 0.0f);
                            }
                            else {
                                note = String("곡선 연산 꼴이 틀림(") + String::number(uint64_t(c)).view() + "): " + name;
                                return;
                            }
                            cv.ops.pushBack(op);
                        }
                        const Json* raw = cj.find("raw");
                        for (size_t k = 0; raw && raw->isArray() && k < raw->size(); ++k) {
                            const Json& pj = raw->at(k);
                            if (pj.isArray() && pj.size() == 2 && pj.at(0).isNumber() && pj.at(1).isNumber()) { cv.raw.pushBack(vec2(pj.at(0).asFloat(), pj.at(1).asFloat())); }
                        }
                        // VT 출처: picks(+ close) 또는 subpath, 지문.
                        if (source && source->isObject() && source->find("vt")) {
                            const Json* picks = source->find("picks");
                            cv.source = picks ? CurveSource::VT_PICKS : CurveSource::VT_SUBPATH;
                            for (size_t k = 0; picks && picks->isArray() && k < picks->size(); ++k) {
                                const Json& pj = picks->at(k);
                                if (pj.isArray() && pj.size() == 2 && pj.at(0).isNumber() && pj.at(1).isNumber()) { cv.picks.pushBack(vec2(pj.at(0).asFloat(), pj.at(1).asFloat())); }
                            }
                            cv.close = source->value("close", 9.0f);
                            cv.subpath = int(source->value("subpath", int64_t(-1)));
                            const Json* fpj = source->find("fingerprint");
                            if (fpj && fpj->isObject()) {
                                cv.fpArea = fpj->value("area", 0.0f);
                                const Json* bb = fpj->find("bbox");
                                for (size_t k = 0; bb && bb->isArray() && bb->size() == 4 && k < 4; ++k) { cv.fpBox[k] = bb->at(k).isNumber() ? bb->at(k).asFloat() : 0.0f; }
                            }
                        }
                        if (split) {
                            // 현 조각: { "of": 원래 곡선 id, "chord": [[x, y], [x, y]], "piece": 0|1 }.
                            const char* of = split->isObject() ? split->value("of", "") : "";
                            const Json* chord = split->isObject() ? split->find("chord") : nullptr;
                            size_t parent = c;
                            for (size_t q = 0; q < c; ++q) {
                                if (std::strcmp(curves->at(q).value("id", ""), of) == 0) { parent = q; break; }
                            }
                            bool ok = parent < c && curveSide[parent] == s && chord && chord->isArray() && chord->size() == 2;
                            for (size_t e = 0; ok && e < 2; ++e) {
                                const Json& ej = chord->at(e);
                                ok = ej.isArray() && ej.size() == 2 && ej.at(0).isNumber() && ej.at(1).isNumber();
                                if (ok) { cv.chord[e] = vec2(ej.at(0).asFloat(), ej.at(1).asFloat()); }
                            }
                            if (!ok) {
                                note = String("현 조각 꼴이 틀림(") + String::number(uint64_t(c)).view() + "): " + name;
                                return;
                            }
                            cv.splitOf = curveIndex[parent];
                            cv.piece = split->value("piece", 0) != 0 ? 1 : 0;
                            got.curves[s][size_t(cv.splitOf)].hidden = true;
                        }
                        curveSide.pushBack(s);
                        curveIndex.pushBack(int(got.curves[s].size()));
                        got.curves[s].pushBack(static_cast<Curve&&>(cv));
                    }
                    // 넓이 없음 곡선: of(다른 키 — 그 키가 U 의 키)·along.curve(같은 키) 이름 → 모델 번호, range 양끝.
                    for (int c : degenerateFile) {
                        const Json* dj = curves->at(size_t(c)).find("source")->find("degenerate");
                        const Json* along = dj->isObject() ? dj->find("along") : nullptr;
                        const Json* range = along && along->isObject() ? along->find("range") : nullptr;
                        const char* of = dj->isObject() ? dj->value("of", "") : "";
                        const char* alongName = along && along->isObject() ? along->value("curve", "") : "";
                        const int s = curveSide[size_t(c)];
                        int ofIndex = -1, ofKey = -1, alongIndex = -1;
                        for (size_t q = 0; q < curves->size(); ++q) {
                            const char* id = curves->at(q).value("id", "");
                            if (curveSide[q] != s && std::strcmp(id, of) == 0) {
                                ofIndex = curveIndex[q];
                                ofKey = curveSide[q];
                            }
                            if (curveSide[q] == s && std::strcmp(id, alongName) == 0) { alongIndex = curveIndex[q]; }
                        }
                        bool ok = ofIndex >= 0 && alongIndex >= 0 && range && range->isArray() && range->size() == 2;
                        Curve& cv = got.curves[s][size_t(curveIndex[size_t(c)])];
                        for (size_t e = 0; ok && e < 2; ++e) {
                            const Json& ej = range->at(e);
                            ok = ej.isArray() && ej.size() == 2 && ej.at(0).isNumber() && ej.at(1).isNumber();
                            if (ok) { cv.alongRange[e] = vec2(ej.at(0).asFloat(), ej.at(1).asFloat()); }
                        }
                        if (!ok) {
                            note = String("넓이 없음 곡선 꼴이 틀림(") + String::number(uint64_t(c)).view() + "): " + name;
                            return;
                        }
                        cv.degenerateKey = ofKey;
                        cv.degenerateOf = ofIndex;
                        cv.alongCurve = alongIndex;
                    }
                    // 짝(n-튜플): curves = [키마다 곡선 id 또는 null(빈 키)], anchors = [[키마다 [x, y] 또는 null]…].
                    for (size_t p = 0; p < pairs->size(); ++p) {
                        const Json& pj = pairs->at(p);
                        const Json* names = pj.find("curves");
                        if (!names || !names->isArray() || names->size() != size_t(gotKeys)) {
                            note = String("짝 꼴이 틀림(") + String::number(uint64_t(p)).view() + "): " + name;
                            return;
                        }
                        CurvePair cp;
                        for (int s = 0; s < gotKeys; ++s) {
                            if (names->at(size_t(s)).isNull()) { continue; }   // 빈 키
                            const char* want = names->at(size_t(s)).isString() ? names->at(size_t(s)).asString() : "";
                            size_t found = curves->size();
                            for (size_t c = 0; c < curves->size(); ++c) {
                                if (std::strcmp(curves->at(c).value("id", ""), want) == 0) { found = c; break; }
                            }
                            if (found == curves->size() || curveSide[found] != s) {
                                note = String("짝이 가리키는 곡선이 틀림(") + want + "): " + name;
                                return;
                            }
                            cp.curve[s] = curveIndex[found];
                        }
                        const Json* anchors = pj.find("anchors");
                        for (size_t i = 0; anchors && anchors->isArray() && i < anchors->size(); ++i) {
                            const Json& aj = anchors->at(i);
                            bool ok = aj.isArray() && aj.size() == size_t(gotKeys);
                            for (size_t s = 0; ok && s < size_t(gotKeys); ++s) {
                                const Json& xy = aj.at(s);
                                ok = xy.isNull() || (xy.isArray() && xy.size() == 2 && xy.at(0).isNumber() && xy.at(1).isNumber());
                            }
                            if (!ok) {
                                note = String("닻 꼴이 틀림(짝 ") + String::number(uint64_t(p)).view() + "): " + name;
                                return;
                            }
                            for (size_t s = 0; s < size_t(gotKeys); ++s) {
                                if (!aj.at(s).isNull()) { cp.anchors[s].pushBack(vec2(aj.at(s).at(0).asFloat(), aj.at(s).at(1).asFloat())); }
                            }
                        }
                        cp.expectOcclusion = std::strcmp(pj.value("expect", ""), "occlusion") == 0;
                        got.pairs.pushBack(static_cast<CurvePair&&>(cp));
                    }
                    // 영역: boundary = 짝 id, inner = [짝 id…], z. 짝 id → 파일 번호(= 모델 번호).
                    for (size_t g = 0; regions && g < regions->size(); ++g) {
                        const Json& rj = regions->at(g);
                        const Json* inner = rj.find("inner");
                        Region rg;
                        rg.z = int(rj.value("z", int64_t(0)));
                        const Json* rb = rj.find("blend");
                        if (rb && rb->isObject()) {
                            rg.blend.threshold = rb->value("threshold", -1.0f);
                            rg.blend.blur = rb->value("blur", -1.0f);
                        }
                        bool ok = rj.isObject() && (!inner || inner->isArray());
                        for (size_t i = 0; ok && i < (inner ? inner->size() : 0) + 1; ++i) {
                            const char* want = i == 0 ? rj.value("boundary", "") : (inner->at(i - 1).isString() ? inner->at(i - 1).asString() : "");
                            int found = -1;
                            for (size_t p = 0; p < pairs->size(); ++p) {
                                if (std::strcmp(pairs->at(p).value("id", ""), want) == 0) { found = int(p); break; }
                            }
                            ok = found >= 0;
                            if (i == 0) { rg.boundary = found; }
                            else if (ok) { rg.inner.pushBack(found); }
                        }
                        if (!ok) {
                            note = String("영역 꼴이 틀림(") + String::number(uint64_t(g)).view() + "): " + name;
                            return;
                        }
                        got.regions.pushBack(static_cast<Region&&>(rg));
                    }
                    const Json* outer = f.find("outer");
                    if (outer && outer->isObject()) {
                        border = outer->value("border", true);
                        outerOn = outer->value("enabled", true);
                        const Json* ob = outer->find("blend");
                        if (ob && ob->isObject()) {
                            got.outerBlend.threshold = ob->value("threshold", -1.0f);
                            got.outerBlend.blur = ob->value("blur", -1.0f);
                        }
                    }
                    got.blend = check.blend;
                    // vt[]: 키마다 문턱(다음 따기에 씀). 같은 그림·문턱이면 다시 따도 같은 윤곽이라 VT 곡선이 그대로 이어짐.
                    const Json* vts = f.find("vt");
                    for (size_t v = 0; vts && vts->isArray() && v < vts->size(); ++v) {
                        const Json& vj = vts->at(v);
                        const char* key = vj.value("key", "");
                        int s = -1;
                        for (int k = 0; k < gotKeys && s < 0; ++k) { s = std::strcmp(key, check.keys[size_t(k)].id.cStr()) == 0 ? k : -1; }
                        const Json* params = vj.find("params");
                        if (s < 0 || !params || !params->isObject()) { continue; }
                        vtThreshold[s] = int32_t(params->value("threshold", int64_t(-1)));
                    }
                    if (check.stale) { warn += "굽힌 몫이 편집 몫과 다름(다시 저장하면 맞춤). "; }
                    for (int s = 0; s < gotKeys; ++s) {
                        const WarpKernelKey& key = check.keys[size_t(s)];
                        if (image[s].width == 0) {
                            // 그림이 없는 키(앱에 키가 모자람): 만든 무늬로 채우고 알림 — 칸에 보이게 한 뒤 「열기」로 그림을 넣음.
                            makeDefault(s);
                            warn += String(KEY_NAMES[s]) + " 그림 없음(만든 무늬 — 커널: " + key.image.view() + "). ";
                            continue;
                        }
                        const bool sizeDiffers = key.width != image[s].width || key.height != image[s].height;
                        const bool hashDiffers = !key.hash.empty() && key.hash.view() != image[s].hash.view();
                        if (sizeDiffers || hashDiffers) {
                            warn += String(KEY_NAMES[s]) + " 그림이 커널과 다름(커널: " + key.image.view() + " " + String::number(key.width).view() + "x" +
                                    String::number(key.height).view() + "). ";
                        }
                    }
                }
                for (int k = 0; k < MAX_KEYS; ++k) { model.curves[k] = static_cast<Array<Curve>&&>(got.curves[k]); }
                model.keyCount = gotKeys;
                for (int s = 0; s < 2; ++s) {
                    if (viewKey[s] >= gotKeys) { viewKey[s] = -1; }
                }
                if (viewKey[0] < 0) { viewKey[0] = viewKey[1] == 0 ? 1 : 0; }
                if (viewKey[1] < 0) { viewKey[1] = viewKey[0] == 1 ? 0 : 1; }
                model.pairs = static_cast<Array<CurvePair>&&>(got.pairs);
                model.regions = static_cast<Array<Region>&&>(got.regions);
                model.blend = got.blend;
                model.outerBlend = got.outerBlend;
                blendSyncedRegion = -2;
                pendSide = pendCurve = pendPair = -1;
                selPair = selAnchor = selRegion = -1;
                outerEnabled = outerOn;
                pickSide = pickCurve = selCurveSide = selCurve = -1;
                degPair = degDrag = -1;
                for (int s = 0; s < model.keyCount; ++s) {
                    // 문턱이 바뀌었거나 VT 곡선이 있는데 따 둔 것이 없으면 다시 땀(끝나면 VT 곡선을 다시 이음).
                    bool hasVt = false;
                    for (const Curve& cv : model.curves[s]) { hasVt = hasVt || (!cv.dead && cv.source != CurveSource::HAND && cv.source != CurveSource::DEGENERATE); }
                    if ((vtThreshold[s] != trace[s].threshold || (hasVt && !trace[s].valid)) && image[s].width > 0) {
                        trace[s].threshold = vtThreshold[s];
                        trace[s].start(image[s].rgba.data(), image[s].width, image[s].height);
                    }
                }
                showKeys();
                borderCheck->setChecked(border);
                fillDirty = true;
                note = String("커널 열림: ") + name;
                if (!warn.empty()) { note += String("\n") + warn.view(); }
                LOGWITH("[linewarp] kernel opened", name, "keys", model.keyCount, "curves A", uint32_t(model.curves[0].size()), "B", uint32_t(model.curves[1].size()), "pairs",
                        uint32_t(model.pairs.size()), "regions", uint32_t(model.regions.size()), "warn", warn);
            }

            /// 편집 몫 + 굽힌 몫을 JSON 한 줄로 저장합니다. 저장 전에 곡선·현 끝·닻 좌표를 1/1000 px 로 반올림하고 다시 구워, 연 뒤 다시 구워도
            /// 같은 바이트가 나오게 합니다. 지운 곡선·짝·영역은 쓰지 않고, 나뉜 원래 곡선과 그 짝은 씁니다(합치면 되살아나게).
            void saveKernel() {
                const int K = model.keyCount;
                for (int s = 0; s < K; ++s) {
                    for (Curve& cv : model.curves[s]) {
                        for (vec2& p : cv.points) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                        for (vec2& p : cv.raw) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                        for (vec2& p : cv.picks) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                        cv.fpArea = float(double(std::llround(double(cv.fpArea) * 1000.0)) / 1000.0);
                        for (vec2& p : cv.alongRange) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                        for (float& b : cv.fpBox) { b = float(double(std::llround(double(b) * 1000.0)) / 1000.0); }
                        for (vec2& p : cv.chord) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                    }
                }
                for (CurvePair& cp : model.pairs) {
                    for (int s = 0; s < K; ++s) {
                        for (vec2& p : cp.anchors[s]) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                    }
                }
                buildFill();
                Json f = Json::object();
                f["format"] = "yr.warpkernel";
                f["version"] = 1;
                Json keys = Json::array();
                for (int s = 0; s < K; ++s) {
                    Json kj = Json::object();
                    kj["id"] = KEY_NAMES[s];
                    kj["image"] = image[s].name.cStr();
                    kj["size"] = Json::array({ Json(image[s].width), Json(image[s].height) });
                    kj["hash"] = image[s].hash.cStr();
                    kj["offset"] = Json::array({ Json(0), Json(0) });
                    keys.pushBack(static_cast<Json&&>(kj));
                }
                f["keys"] = static_cast<Json&&>(keys);
                // vt[]: 키마다 따낸 정보(지금 문턱·매끄러움·SVG 해시). 따지 않았으면 연 파일에서 받은 것 — 둘 다 없으면 뺌.
                Json vts = Json::array();
                for (int s = 0; s < K; ++s) {
                    if (trace[s].svgHash.empty()) { continue; }
                    Json vj = Json::object();
                    vj["id"] = (String("vt_") + KEY_NAMES[s]).cStr();
                    vj["key"] = KEY_NAMES[s];
                    Json params = Json::object();
                    params["threshold"] = trace[s].threshold;
                    params["smooth"] = double(TraceKey::SMOOTH);
                    vj["params"] = static_cast<Json&&>(params);
                    vj["svgHash"] = trace[s].svgHash.cStr();
                    vts.pushBack(static_cast<Json&&>(vj));
                }
                f["vt"] = static_cast<Json&&>(vts);
                // 곡선 id: 키 A 는 a<번호>, B 는 b<번호>…, 현 조각은 <원래 id>#<조각>(조각은 원래 곡선보다 뒤 번호라 차례대로 셈).
                Array<String> cid[MAX_KEYS];
                for (int s = 0; s < K; ++s) {
                    for (int c = 0; c < int(model.curves[s].size()); ++c) {
                        const Curve& cv = model.curves[s][size_t(c)];
                        cid[s].pushBack(cv.splitOf >= 0 ? cid[s][size_t(cv.splitOf)] + "#" + String::number(uint32_t(cv.piece)).view()
                                                        : String(KEY_LETTERS[s]) + String::number(uint32_t(c)).view());
                    }
                }
                Json curves = Json::array();
                for (int s = 0; s < K; ++s) {
                    for (int c = 0; c < int(model.curves[s].size()); ++c) {
                        const Curve& cv = model.curves[s][size_t(c)];
                        if (cv.dead) { continue; }
                        Json cj = Json::object();
                        cj["id"] = cid[s][size_t(c)].cStr();
                        cj["key"] = KEY_NAMES[s];
                        if (cv.splitOf >= 0) {
                            Json split = Json::object();
                            split["of"] = cid[s][size_t(cv.splitOf)].cStr();
                            split["chord"] = Json::array({ Json::array({ Json(double(cv.chord[0].x)), Json(double(cv.chord[0].y)) }),
                                                           Json::array({ Json(double(cv.chord[1].x)), Json(double(cv.chord[1].y)) }) });
                            split["piece"] = cv.piece;
                            Json source = Json::object();
                            source["split"] = static_cast<Json&&>(split);
                            cj["source"] = static_cast<Json&&>(source);
                        }
                        else if (cv.source == CurveSource::DEGENERATE) {
                            // 곡선 사영(축 7 (d)): of = 다른 키(degenerateKey)의 곡선 U, along = { curve: 가림 윤곽 C, range: C 위 구간 양끝 }.
                            Json along = Json::object();
                            along["curve"] = cid[s][size_t(cv.alongCurve)].cStr();
                            along["range"] = Json::array({ Json::array({ Json(double(cv.alongRange[0].x)), Json(double(cv.alongRange[0].y)) }),
                                                           Json::array({ Json(double(cv.alongRange[1].x)), Json(double(cv.alongRange[1].y)) }) });
                            Json degenerate = Json::object();
                            degenerate["of"] = cid[cv.degenerateKey][size_t(cv.degenerateOf)].cStr();
                            degenerate["along"] = static_cast<Json&&>(along);
                            Json source = Json::object();
                            source["degenerate"] = static_cast<Json&&>(degenerate);
                            cj["source"] = static_cast<Json&&>(source);
                        }
                        else if (cv.source == CurveSource::HAND) {
                            Json source = Json::object();
                            source["hand"] = true;
                            cj["source"] = static_cast<Json&&>(source);
                        }
                        else {
                            Json source = Json::object();
                            source["vt"] = (String("vt_") + KEY_NAMES[s]).cStr();
                            if (cv.source == CurveSource::VT_PICKS) {
                                Json picks = Json::array();
                                for (const vec2& q : cv.picks) { picks.pushBack(Json::array({ Json(double(q.x)), Json(double(q.y)) })); }
                                source["picks"] = static_cast<Json&&>(picks);
                                source["close"] = double(cv.close);
                            }
                            else { source["subpath"] = cv.subpath; }
                            Json fpj = Json::object();
                            fpj["area"] = double(cv.fpArea);
                            fpj["bbox"] = Json::array({ Json(double(cv.fpBox[0])), Json(double(cv.fpBox[1])), Json(double(cv.fpBox[2])), Json(double(cv.fpBox[3])) });
                            source["fingerprint"] = static_cast<Json&&>(fpj);
                            cj["source"] = static_cast<Json&&>(source);
                        }
                        // 연산 사슬(축 8)과, 연산이 있으면 연산 전 점(raw — VT 없이도 연산을 바꿀 수 있게).
                        Json ops = Json::array();
                        for (const CurveOp& op : cv.ops) {
                            Json oj = Json::object();
                            if (op.kind == CurveOp::Kind::HULL) { oj["hull"] = true; }
                            else if (op.kind == CurveOp::Kind::SMOOTH) { oj["smooth"] = double(op.value); }
                            else { oj["simplify"] = double(op.value); }
                            ops.pushBack(static_cast<Json&&>(oj));
                        }
                        cj["ops"] = static_cast<Json&&>(ops);
                        if (!cv.ops.empty() && !cv.raw.empty()) {
                            Json raw = Json::array();
                            for (const vec2& q : cv.raw) { raw.pushBack(Json::array({ Json(double(q.x)), Json(double(q.y)) })); }
                            cj["raw"] = static_cast<Json&&>(raw);
                        }
                        cj["closed"] = cv.closed;
                        Json pts = Json::array();
                        for (const vec2& p : cv.points) { pts.pushBack(Json::array({ Json(double(p.x)), Json(double(p.y)) })); }
                        cj["points"] = static_cast<Json&&>(pts);
                        curves.pushBack(static_cast<Json&&>(cj));
                    }
                }
                f["curves"] = static_cast<Json&&>(curves);
                // 짝(n-튜플): 지우지 않았고 곡선이 둘 이상 남은 것(나뉜 원래 곡선 포함, 빈 키는 null). id = p<번호>.
                Array<uint8_t> written(model.pairs.size());
                Json pairs = Json::array();
                for (int i = 0; i < int(model.pairs.size()); ++i) {
                    const CurvePair& cp = model.pairs[size_t(i)];
                    int alive = 0;
                    for (int k = 0; k < K; ++k) { alive += (cp.curve[k] >= 0 && !model.curves[k][size_t(cp.curve[k])].dead) ? 1 : 0; }
                    written[size_t(i)] = !cp.dead && alive >= 2;
                    if (!written[size_t(i)]) { continue; }
                    Json pj = Json::object();
                    pj["id"] = (String("p") + String::number(uint32_t(i)).view()).cStr();
                    Json names = Json::array();
                    bool closed = true;
                    size_t anchorCount = SIZE_MAX;
                    for (int k = 0; k < K; ++k) {
                        const bool has = cp.curve[k] >= 0 && !model.curves[k][size_t(cp.curve[k])].dead;
                        names.pushBack(has ? Json(cid[k][size_t(cp.curve[k])].cStr()) : Json());
                        if (!has) { continue; }
                        const Curve& cv = model.curves[k][size_t(cp.curve[k])];
                        closed = closed && (cv.closed || cv.source == CurveSource::DEGENERATE);
                        if (cv.source != CurveSource::DEGENERATE && cp.anchors[k].size() < anchorCount) { anchorCount = cp.anchors[k].size(); }
                    }
                    pj["curves"] = static_cast<Json&&>(names);
                    pj["closed"] = closed;
                    // 닻: 넓이 있는 키마다 같은 수 — 키마다 [x, y], 빈 키·넓이 없음 키는 null.
                    Json anchors = Json::array();
                    for (size_t a = 0; anchorCount != SIZE_MAX && a < anchorCount; ++a) {
                        Json row = Json::array();
                        for (int k = 0; k < K; ++k) {
                            if (a < cp.anchors[k].size() && cp.curve[k] >= 0 && !model.curves[k][size_t(cp.curve[k])].dead) {
                                row.pushBack(Json::array({ Json(double(cp.anchors[k][a].x)), Json(double(cp.anchors[k][a].y)) }));
                            }
                            else { row.pushBack(Json()); }
                        }
                        anchors.pushBack(static_cast<Json&&>(row));
                    }
                    pj["anchors"] = static_cast<Json&&>(anchors);
                    if (cp.expectOcclusion) { pj["expect"] = "occlusion"; }
                    pairs.pushBack(static_cast<Json&&>(pj));
                }
                f["pairs"] = static_cast<Json&&>(pairs);
                // 영역: 지우지 않았고 경계 짝을 쓴 것. 안쪽 짝은 쓴 것만. 바깥 inner = 산 영역에 들지 않은 산 짝(굽기와 같음).
                Array<uint8_t> inRegion(model.pairs.size());
                for (size_t i = 0; i < inRegion.size(); ++i) { inRegion[i] = 0; }
                Json regions = Json::array();
                for (int r = 0; r < int(model.regions.size()); ++r) {
                    const Region& rg = model.regions[size_t(r)];
                    if (rg.dead || rg.boundary < 0 || !written[size_t(rg.boundary)]) { continue; }
                    const bool live = model.regionLive(r);
                    if (live) { inRegion[size_t(rg.boundary)] = 1; }
                    Json rj = Json::object();
                    rj["id"] = (String("r") + String::number(uint32_t(r)).view()).cStr();
                    rj["z"] = rg.z;
                    rj["boundary"] = (String("p") + String::number(uint32_t(rg.boundary)).view()).cStr();
                    Json inner = Json::array();
                    for (int p : rg.inner) {
                        if (p < 0 || p >= int(written.size()) || !written[size_t(p)]) { continue; }
                        if (live) { inRegion[size_t(p)] = 1; }
                        inner.pushBack(Json((String("p") + String::number(uint32_t(p)).view()).cStr()));
                    }
                    rj["inner"] = static_cast<Json&&>(inner);
                    Json rb = Json::object();
                    if (rg.blend.threshold >= 0.0f) { rb["threshold"] = double(rg.blend.threshold); }
                    if (rg.blend.blur >= 0.0f) { rb["blur"] = double(rg.blend.blur); }
                    rj["blend"] = static_cast<Json&&>(rb);
                    regions.pushBack(static_cast<Json&&>(rj));
                }
                f["regions"] = static_cast<Json&&>(regions);
                Json outerInner = Json::array();
                for (int i = 0; i < int(model.pairs.size()); ++i) {
                    if (model.pairLive(i) && !inRegion[size_t(i)]) { outerInner.pushBack(Json((String("p") + String::number(uint32_t(i)).view()).cStr())); }
                }
                Json outer = Json::object();
                outer["enabled"] = outerEnabled;
                outer["border"] = kernel.outerBorder;
                outer["inner"] = static_cast<Json&&>(outerInner);
                {
                    Json ob = Json::object();
                    if (model.outerBlend.threshold >= 0.0f) { ob["threshold"] = double(model.outerBlend.threshold); }
                    if (model.outerBlend.blur >= 0.0f) { ob["blur"] = double(model.outerBlend.blur); }
                    outer["blend"] = static_cast<Json&&>(ob);
                }
                f["outer"] = static_cast<Json&&>(outer);
                {
                    Json gb = Json::object();
                    if (model.blend.threshold >= 0.0f) { gb["threshold"] = double(model.blend.threshold); }
                    if (model.blend.blur >= 0.0f) { gb["blur"] = double(model.blend.blur); }
                    f["blend"] = static_cast<Json&&>(gb);
                }
                // 굽힌 몫: kernel 그대로(점은 1/1000 px). 단위마다(영역들, 그다음 바깥) 선 목록.
                char stamp[32];
                std::snprintf(stamp, sizeof(stamp), "fnv1a64:%016llx", static_cast<unsigned long long>(warpKernelStamp(f)));
                Json baked = Json::object();
                baked["stamp"] = stamp;
                Json bakedRegions = Json::array();
                for (size_t u = 0; u <= kernel.regions.size(); ++u) {
                    const bool isOuter = u == kernel.regions.size();
                    if (isOuter && !kernel.hasOuter) { break; }
                    const WarpKernelRegion& kr = isOuter ? kernel.outer : kernel.regions[u];
                    Json lineArr = Json::array();
                    for (uint32_t l = kr.firstLine; l < kr.firstLine + kr.lineCount; ++l) {
                        const WarpKernelLine& kl = kernel.lines[l];
                        Json lj = Json::object();
                        if (!kl.pair.empty()) { lj["pair"] = kl.pair.cStr(); }
                        if (kl.flatKeys != 0) {
                            Json flat = Json::array();
                            for (uint32_t k = 0; k < 32; ++k) {
                                if (kl.flatKeys & (1u << k)) { flat.pushBack(Json(k)); }
                            }
                            lj["flat"] = static_cast<Json&&>(flat);
                        }
                        lj["role"] = kl.role == WarpKernelRole::BORDER ? "border" : (kl.role == WarpKernelRole::BOUNDARY ? "boundary" : "inner");
                        lj["closed"] = kl.closed;
                        Json pts = Json::array();
                        for (uint32_t i = 0; i < kl.count; ++i) {
                            const float* p = &kernel.points[size_t(kl.firstPoint + i) * size_t(K) * 2];
                            Json pt = Json::array();
                            for (int c = 0; c < K * 2; ++c) { pt.pushBack(Json(double(std::llround(double(p[c]) * 1000.0)) / 1000.0)); }
                            pts.pushBack(static_cast<Json&&>(pt));
                        }
                        lj["points"] = static_cast<Json&&>(pts);
                        lineArr.pushBack(static_cast<Json&&>(lj));
                    }
                    Json rj = Json::object();
                    if (isOuter) { rj["border"] = kernel.outerBorder; }
                    else {
                        rj["id"] = kr.id.cStr();
                        rj["z"] = kr.z;
                    }
                    {
                        Json kb = Json::object();
                        if (kr.blend.threshold >= 0.0f) { kb["threshold"] = double(kr.blend.threshold); }
                        if (kr.blend.blur >= 0.0f) { kb["blur"] = double(kr.blend.blur); }
                        rj["blend"] = static_cast<Json&&>(kb);
                    }
                    rj["lines"] = static_cast<Json&&>(lineArr);
                    if (isOuter) { baked["outer"] = static_cast<Json&&>(rj); }
                    else { bakedRegions.pushBack(static_cast<Json&&>(rj)); }
                }
                baked["regions"] = static_cast<Json&&>(bakedRegions);
                f["baked"] = static_cast<Json&&>(baked);
                const String text = f.dump();
                Window::getMainWindow().requestSaveFile("kernel.yrwarp", "application/json", reinterpret_cast<const uint8_t*>(text.data()), text.size(), [this](bool saved) {
                    note = saved ? "커널 저장함" : "커널 저장 안 함(취소·실패)";
                });
                LOGWITH("[linewarp] kernel save requested bytes", uint64_t(text.size()), "pairs", pairCount, "regions", regionCount, "stamp", stamp);
            }

            // ---------------------------------------------------------------- 보기·입력

            void placeCamera() {
                const ui::Rect r = viewBox->rect();
                if (r.width <= 1 || r.height <= 1 || canvasWidth == 0) { return; }
                lastViewRect = r;
                if (fitMode) {
                    const vec2 o = paneOrigin(P_RESULT);
                    const float worldW = o.x + float(canvasWidth);
                    const float worldH = float(canvasHeight > image[viewKey[0]].height ? (canvasHeight > image[viewKey[1]].height ? canvasHeight : image[viewKey[1]].height) : image[viewKey[0]].height);
                    const float zx = r.width / worldW, zy = r.height / worldH;
                    zoom = 0.95f * (zx < zy ? zx : zy);
                    offset = vec2(r.x + 0.5f * (r.width - zoom * worldW), r.y + 0.5f * (r.height - zoom * worldH));
                }
                cameraT.setLocalScale(vec2(1.0f / zoom, 1.0f / zoom));
                cameraT.setLocalPosition(vec2(-offset.x / zoom, -offset.y / zoom));
            }

            bool inView(const vec2& p) const {
                const ui::Rect& r = lastViewRect;
                return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
            }

            vec2 toWorld(const vec2& screen) const { return vec2((screen.x - offset.x) / zoom, (screen.y - offset.y) / zoom); }

            /// 월드 점이 든 원본 칸(0 = A, 1 = B, 아니면 −1)과 그 칸의 픽셀 좌표.
            int paneAt(const vec2& world, vec2* local) const {
                for (int s = 0; s < 2; ++s) {
                    const vec2 o = paneOrigin(uint32_t(s));
                    const vec2 l(world.x - o.x, world.y - o.y);
                    if (l.x >= 0 && l.y >= 0 && l.x <= float(image[viewKey[s]].width) && l.y <= float(image[viewKey[s]].height)) {
                        *local = l;
                        return s;
                    }
                }
                return -1;
            }

            void zoomAt(const vec2& at, float factor) {
                float z = zoom * factor;
                z = z < 0.02f ? 0.02f : (z > 64.0f ? 64.0f : z);
                const float k = z / zoom;
                offset = vec2(at.x - (at.x - offset.x) * k, at.y - (at.y - offset.y) * k);
                zoom = z;
                fitMode = false;
            }

            /// 화면 점 cur 에서 누름을 시작합니다(원본 칸 안일 때만 — 아니면 false). 그리기 모드는 곡선을 시작, 닻 모드는 가까운 닻을 잡음.
            bool beginStroke(const vec2& cur) {
                vec2 local;
                const int s = paneAt(toWorld(cur), &local);
                if (s < 0) {
                    // 결과 칸: 그 픽셀의 접힘 덩이를 고름(없으면 고름 풂) — 짝·닻 구간 강조(spec-47a §2-5). 누름은 옮기기로 그대로 감.
                    const vec2 o = paneOrigin(P_RESULT);
                    const vec2 wp = toWorld(cur);
                    const int x = int(std::floor(wp.x - o.x)), y = int(std::floor(wp.y - o.y));
                    if (x >= 0 && y >= 0 && uint32_t(x) < boxWidth && uint32_t(y) < boxHeight && foldsKnown && blobOf.size() == size_t(canvasWidth) * canvasHeight) {
                        const int b = blobOf[size_t(y) * canvasWidth + uint32_t(x)];
                        if (b != foldPick) {
                            foldPick = b;
                            overlayDirty = true;
                        }
                    }
                    return false;
                }
                liveSide = s;
                pressLocal = local;
                pressMoved = false;
                dragging = false;
                {
                    Window& w = Window::getMainWindow();
                    altDown = w.isKeyDown(Key::LEFT_ALT) || w.isKeyDown(Key::RIGHT_ALT);
                }
                if (mode == Mode::DRAW) {
                    live.points.clear();
                    live.closed = false;
                    live.points.pushBack(local);
                }
                else if (mode == Mode::DEGENERATE && model.pairLive(degPair) && model.pairHas(degPair, viewKey[s])) {
                    // 고른 넓이 없음 짝의 D 쪽 칸이면 구간 끝(PICK_PX 안) 잡기.
                    const CurvePair& dp = model.pairs[size_t(degPair)];
                    const Curve& d = model.curves[viewKey[s]][size_t(dp.curve[viewKey[s]])];
                    if (d.source == CurveSource::DEGENERATE) {
                        for (int e = 0; e < 2; ++e) {
                            const float dx = d.alongRange[e].x - local.x, dy = d.alongRange[e].y - local.y;
                            if (std::sqrt(dx * dx + dy * dy) * zoom <= PICK_PX) {
                                degDrag = e;
                                dragging = true;
                                break;
                            }
                        }
                    }
                }
                else if (mode == Mode::ANCHOR) {
                    // 이 칸의 닻 가운데 PICK_PX 안에서 가장 가까운 것.
                    float best = PICK_PX / zoom;
                    int bp = -1, ba = -1;
                    for (int p = 0; p < int(model.pairs.size()); ++p) {
                        if (!model.pairLive(p)) { continue; }
                        const Array<vec2>& an = model.pairs[size_t(p)].anchors[viewKey[s]];
                        for (int i = 0; i < int(an.size()); ++i) {
                            const float d = std::sqrt((an[size_t(i)].x - local.x) * (an[size_t(i)].x - local.x) + (an[size_t(i)].y - local.y) * (an[size_t(i)].y - local.y));
                            if (d <= best) {
                                best = d;
                                bp = p;
                                ba = i;
                            }
                        }
                    }
                    if (bp >= 0) {
                        selPair = bp;
                        selAnchor = ba;
                        dragging = true;
                        pendSide = pendPair = -1;
                        overlayDirty = true;
                    }
                }
                return true;
            }

            /// 누른 채 화면 점 cur 로 옮깁니다(칸 밖은 칸 가장자리로 붙임). 그리기는 화면 STROKE_SAMPLE_PX 간격으로 점을 더하고, 닻 끌기는 곡선 위로 투영.
            void extendStroke(const vec2& cur) {
                const vec2 o = paneOrigin(uint32_t(liveSide));
                const vec2 wp = toWorld(cur);
                vec2 local(wp.x - o.x, wp.y - o.y);
                local.x = local.x < 0 ? 0 : (local.x > float(image[viewKey[liveSide]].width) ? float(image[viewKey[liveSide]].width) : local.x);
                local.y = local.y < 0 ? 0 : (local.y > float(image[viewKey[liveSide]].height) ? float(image[viewKey[liveSide]].height) : local.y);
                const float moved = std::sqrt((local.x - pressLocal.x) * (local.x - pressLocal.x) + (local.y - pressLocal.y) * (local.y - pressLocal.y)) * zoom;
                pressMoved = pressMoved || moved > TAP_PX;
                if (mode == Mode::DRAW) {
                    const vec2 last = live.points[live.points.size() - 1];
                    const float d = std::sqrt((local.x - last.x) * (local.x - last.x) + (local.y - last.y) * (local.y - last.y));
                    if (d * zoom >= STROKE_SAMPLE_PX) {
                        live.points.pushBack(local);
                        overlayDirty = true;
                    }
                }
                else if (mode == Mode::DEGENERATE && dragging && pressMoved && model.pairLive(degPair) && model.pairHas(degPair, viewKey[liveSide]) && degDrag >= 0) {
                    Curve& d = model.curves[viewKey[liveSide]][size_t(model.pairs[size_t(degPair)].curve[viewKey[liveSide]])];
                    const Curve& cc = model.curves[viewKey[liveSide]][size_t(d.alongCurve)];
                    ArcWalk w;
                    w.build(cc.points, cc.closed, false);
                    d.alongRange[degDrag] = w.at(w.project(local, nullptr));
                    fillDirty = true;   // 다시 사영·굽기(점이 적어 끄는 동안도 가벼움)
                }
                else if (mode == Mode::ANCHOR && dragging && pressMoved && model.pairLive(selPair) && model.pairHas(selPair, viewKey[liveSide])) {
                    const Curve& cv = model.curves[viewKey[liveSide]][size_t(model.pairs[size_t(selPair)].curve[viewKey[liveSide]])];
                    ArcWalk w;
                    w.build(cv.points, cv.closed, false);
                    const vec2 q = w.at(w.project(local, nullptr));
                    Array<vec2>& an = model.pairs[size_t(selPair)].anchors[viewKey[liveSide]];
                    if (selAnchor >= 0 && selAnchor < int(an.size()) && (an[size_t(selAnchor)].x != q.x || an[size_t(selAnchor)].y != q.y)) {
                        an[size_t(selAnchor)] = q;
                        overlayDirty = true;
                    }
                }
            }

            /// 누름을 끝냅니다. keep 이 아니면(두 손가락 등) 버림. 그리기: 점이 둘 이상이면 곡선으로 넣고(끝이 처음과 CLOSE_PX 안이면 닫힘)
            /// 반대쪽의 짝 없는 첫 곡선과 짝. 다른 모드: 움직이지 않고 뗐으면 두드림(모드 머리말 「Mode」).
            /// 새 곡선(키 k, 번호 c)을 키 ko 의 곡선과 짝 지움: 짝이 이 키를 비워 둔 곡선이면 그 짝에 넣고(n-튜플 채우기), 아니면 짝 없는 첫
            /// 곡선과 새 짝. 이미 닻이 있는 짝에 들어가면 그 짝의 닻은 지움(키마다 같은 수여야 해서 — 알림).
            void autoPair(int k, int c, int ko) {
                for (int o = 0; o < int(model.curves[ko].size()); ++o) {
                    if (!model.curveLive(ko, o)) { continue; }
                    const int q = model.pairOf(ko, o);
                    if (q >= 0 && !model.pairHas(q, k)) {
                        joinPair(q, k, c);
                        return;
                    }
                }
                for (int o = 0; o < int(model.curves[ko].size()); ++o) {
                    if (!model.curveLive(ko, o) || model.pairOf(ko, o) >= 0) { continue; }
                    CurvePair np;
                    np.curve[k] = c;
                    np.curve[ko] = o;
                    model.pairs.pushBack(static_cast<CurvePair&&>(np));
                    return;
                }
            }

            /// 짝 q 의 키 k 칸에 곡선 c 를 넣음. 닻이 있으면 키 k 의 닻은 다른 넓이 있는 키의 첫 곡선 위 같은 호 비율 자리로 채움(그 키를 칸에 띄워 옮김).
            void joinPair(int q, int k, int c) {
                CurvePair& cp = model.pairs[size_t(q)];
                cp.curve[k] = c;
                cp.anchors[k].clear();
                int ref = -1;
                for (int j = 0; j < model.keyCount && ref < 0; ++j) {
                    if (j != k && model.pairHas(q, j) && model.curves[j][size_t(cp.curve[j])].source != CurveSource::DEGENERATE) { ref = j; }
                }
                if (ref < 0 || cp.anchors[ref].empty()) { return; }
                const Curve& rc = model.curves[ref][size_t(cp.curve[ref])];
                const Curve& kc = model.curves[k][size_t(c)];
                ArcWalk wr, wk;
                wr.build(rc.points, rc.closed, false);
                wk.build(kc.points, kc.closed, false);
                for (const vec2& a : cp.anchors[ref]) {
                    const float f = wr.total > 0.0f ? wr.project(a, nullptr) / wr.total : 0.0f;
                    cp.anchors[k].pushBack(wk.at(f * wk.total));
                }
                note = String("짝 p") + String::number(uint32_t(q)).view() + " 에 키 " + KEY_NAMES[k] + " 넣음 — 닻은 같은 호 비율 자리(옮겨 맞춤)";
            }

            /// 짝 q 에서 키 k 를 뺌(곡선이 둘 미만이 되면 짝을 지움).
            void leavePair(int q, int k) {
                CurvePair& cp = model.pairs[size_t(q)];
                cp.curve[k] = -1;
                cp.anchors[k].clear();
                int n = 0;
                for (int j = 0; j < model.keyCount; ++j) { n += model.pairHas(q, j) ? 1 : 0; }
                if (n < 2) { cp.dead = true; }
            }

            void endStroke(bool keep) {
                const int s = liveSide;
                liveSide = -1;
                overlayDirty = true;
                if (s < 0) { return; }
                if (mode == Mode::DRAW) {
                    if (keep && live.points.size() >= 2) {
                        const vec2 a = live.points[0], b = live.points[live.points.size() - 1];
                        const float gap = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)) * zoom;
                        if (live.points.size() >= 4 && gap < CLOSE_PX) {
                            live.points.popBack();
                            live.closed = true;
                        }
                        model.curves[viewKey[s]].pushBack(static_cast<Curve&&>(live));
                        live = Curve();
                        const int c = int(model.curves[viewKey[s]].size()) - 1;
                        autoPair(viewKey[s], c, viewKey[1 - s]);
                        fillDirty = true;
                    }
                    live.points.clear();
                    return;
                }
                if ((mode == Mode::ANCHOR || mode == Mode::DEGENERATE) && dragging) {
                    dragging = false;
                    degDrag = -1;
                    if (pressMoved) { fillDirty = true; }
                    return;
                }
                if (!keep || pressMoved) { return; }
                // 두드림.
                const vec2 q = pressLocal;
                float at = 0.0f;
                const int c = model.pick(viewKey[s], q, PICK_PX / zoom, &at);
                if (mode == Mode::PAIR) {
                    if (c < 0) { pendSide = pendCurve = -1; return; }
                    if (pendSide < 0 || pendSide == s) {
                        pendSide = s;
                        pendCurve = c;
                        return;
                    }
                    // 한쪽 짝이 다른 쪽 키를 비워 두었으면 그 짝에 넣음(n-튜플 채우기, 넣는 곡선은 쓰던 짝에서 뺌). 아니면 두 곡선을 쓰던 짝에서
                    // 빼고 새 짝. 둘 다 현 조각이면 현 끝을 닻으로(첫 두드림 끝 ↔ 첫 두드림 끝).
                    const int a = pendSide == 0 ? pendCurve : c, b = pendSide == 0 ? c : pendCurve;
                    const int ka = viewKey[0], kb = viewKey[1];
                    const int pa = model.pairOf(ka, a), pb = model.pairOf(kb, b);
                    pendSide = pendCurve = -1;
                    if (pa >= 0 && pa == pb) { return; }
                    if (pb >= 0 && !model.pairHas(pb, ka)) {
                        if (pa >= 0) { leavePair(pa, ka); }
                        joinPair(pb, ka, a);
                        fillDirty = true;
                        return;
                    }
                    if (pa >= 0 && !model.pairHas(pa, kb)) {
                        if (pb >= 0) { leavePair(pb, kb); }
                        joinPair(pa, kb, b);
                        fillDirty = true;
                        return;
                    }
                    if (pa >= 0) { leavePair(pa, ka); }
                    if (pb >= 0) { leavePair(pb, kb); }
                    CurvePair p;
                    p.curve[viewKey[0]] = a;
                    p.curve[viewKey[1]] = b;
                    const Curve& ca = model.curves[viewKey[0]][size_t(a)];
                    const Curve& cb = model.curves[viewKey[1]][size_t(b)];
                    if (ca.splitOf >= 0 && cb.splitOf >= 0) {
                        for (int e = 0; e < 2; ++e) {
                            p.anchors[viewKey[0]].pushBack(ca.chord[e]);
                            p.anchors[viewKey[1]].pushBack(cb.chord[e]);
                        }
                    }
                    model.pairs.pushBack(static_cast<CurvePair&&>(p));
                    pendSide = pendCurve = -1;
                    fillDirty = true;
                }
                else if (mode == Mode::ANCHOR) {
                    selPair = selAnchor = -1;
                    const int p = c >= 0 ? model.pairOf(viewKey[s], c) : -1;
                    if (p < 0 || !model.pairHas(p, viewKey[1 - s])) {
                        pendSide = pendPair = -1;
                        if (c >= 0) { note = "두 칸에 짝이 없는 곡선에는 닻을 못 둠"; }
                        return;
                    }
                    const Curve& cv = model.curves[viewKey[s]][size_t(c)];
                    ArcWalk w;
                    w.build(cv.points, cv.closed, false);
                    const vec2 point = w.at(at);
                    if (pendPair == p && pendSide == 1 - s) {
                        CurvePair& ap = model.pairs[size_t(p)];
                        ap.anchors[viewKey[pendSide]].pushBack(pendPoint);
                        ap.anchors[viewKey[s]].pushBack(point);
                        // 보이지 않는 키(셋 이상): 이 키 곡선 위 호 비율과 같은 자리(그 키를 칸에 띄워 옮김).
                        const float frac = w.total > 0.0f ? at / w.total : 0.0f;
                        for (int k = 0; k < model.keyCount; ++k) {
                            if (k == viewKey[0] || k == viewKey[1] || !model.pairHas(p, k)) { continue; }
                            const Curve& kc = model.curves[k][size_t(ap.curve[k])];
                            if (kc.source == CurveSource::DEGENERATE) { continue; }
                            ArcWalk wk;
                            wk.build(kc.points, kc.closed, false);
                            ap.anchors[k].pushBack(wk.at(frac * wk.total));
                        }
                        selPair = p;
                        selAnchor = int(model.pairs[size_t(p)].anchors[viewKey[s]].size()) - 1;
                        pendSide = pendPair = -1;
                        fillDirty = true;
                        return;
                    }
                    pendSide = s;
                    pendPair = p;
                    pendPoint = point;
                }
                else if (mode == Mode::CHORD) {
                    if (c < 0 || !model.curves[viewKey[s]][size_t(c)].closed) { pendSide = pendCurve = -1; return; }
                    const Curve& cv = model.curves[viewKey[s]][size_t(c)];
                    if (pendSide < 0 && cv.splitOf >= 0) {
                        // 현 선분 가까이 두드림 = 합치기.
                        const vec2 e0 = cv.chord[0], e1 = cv.chord[1];
                        const float dx = e1.x - e0.x, dy = e1.y - e0.y, ll = dx * dx + dy * dy;
                        float f = ll > 0.0f ? ((q.x - e0.x) * dx + (q.y - e0.y) * dy) / ll : 0.0f;
                        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
                        const float px = e0.x + dx * f - q.x, py = e0.y + dy * f - q.y;
                        if (f > 0.05f && f < 0.95f && std::sqrt(px * px + py * py) <= PICK_PX / zoom) {
                            // 조각 짝의 닻은 원래 곡선 짝으로 옮김(spec-47a §2-2).
                            const int parent = cv.splitOf;
                            const int ks = viewKey[s];
                            for (int i = 0; i < int(model.pairs.size()); ++i) {
                                CurvePair& pp = model.pairs[size_t(i)];
                                if (pp.dead || !model.pairHas(i, ks) || model.curves[ks][size_t(pp.curve[ks])].splitOf != parent) { continue; }
                                for (int j = 0; j < int(model.pairs.size()); ++j) {
                                    CurvePair& pq = model.pairs[size_t(j)];
                                    if (j == i || pq.dead || pq.curve[ks] != parent) { continue; }
                                    // 다른 키마다 pq 곡선 = pp 곡선 또는 그 원래 곡선.
                                    bool same = true;
                                    for (int k = 0; k < model.keyCount && same; ++k) {
                                        if (k == ks || pp.curve[k] < 0) { continue; }
                                        const int other = model.curves[k][size_t(pp.curve[k])].splitOf;
                                        same = pq.curve[k] == pp.curve[k] || pq.curve[k] == other;
                                    }
                                    if (!same) { continue; }
                                    size_t m = SIZE_MAX;
                                    for (int k = 0; k < model.keyCount; ++k) {
                                        if (pp.curve[k] >= 0 && pp.anchors[k].size() < m) { m = pp.anchors[k].size(); }
                                    }
                                    for (int k = 0; k < model.keyCount; ++k) {
                                        for (size_t e = 0; pp.curve[k] >= 0 && m != SIZE_MAX && e < m; ++e) { pq.anchors[k].pushBack(pp.anchors[k][e]); }
                                    }
                                    break;
                                }
                                pp.dead = true;
                            }
                            model.merge(viewKey[s], c);
                            fillDirty = true;
                            return;
                        }
                    }
                    if (pendSide == s && pendCurve == c) {
                        if (!model.split(viewKey[s], c, pendS, at)) {
                            note = "현이 너무 짧음";
                            pendSide = pendCurve = -1;
                            return;
                        }
                        pendSide = pendCurve = -1;
                        // 원래 곡선의 짝 상대도 이미 나뉘었으면 조각끼리 짝(조각 k ↔ 조각 k, 현 끝이 닻).
                        const int ks = viewKey[s];
                        const int n = int(model.curves[ks].size());
                        for (int i = 0; i < int(model.pairs.size()); ++i) {
                            if (model.pairs[size_t(i)].dead || model.pairs[size_t(i)].curve[ks] != c) { continue; }
                            int piece[MAX_KEYS][2];
                            bool all = true;
                            for (int k = 0; k < model.keyCount; ++k) {
                                piece[k][0] = piece[k][1] = -1;
                                if (k == ks || !model.pairHas(i, k)) { continue; }
                                const int o = model.pairs[size_t(i)].curve[k];
                                for (int j = 0; j < int(model.curves[k].size()); ++j) {
                                    const Curve& cj = model.curves[k][size_t(j)];
                                    if (!cj.dead && cj.splitOf == o) { piece[k][cj.piece] = j; }
                                }
                                all = all && piece[k][0] >= 0 && piece[k][1] >= 0;
                            }
                            if (!all) { continue; }
                            for (int g = 0; g < 2; ++g) {
                                CurvePair np;
                                np.curve[ks] = n - 2 + g;
                                for (int e = 0; e < 2; ++e) { np.anchors[ks].pushBack(model.curves[ks][size_t(n - 2 + g)].chord[e]); }
                                for (int k = 0; k < model.keyCount; ++k) {
                                    if (k == ks || piece[k][g] < 0) { continue; }
                                    np.curve[k] = piece[k][g];
                                    for (int e = 0; e < 2; ++e) { np.anchors[k].pushBack(model.curves[k][size_t(piece[k][g])].chord[e]); }
                                }
                                model.pairs.pushBack(static_cast<CurvePair&&>(np));
                            }
                            break;
                        }
                        fillDirty = true;
                        return;
                    }
                    ArcWalk w;
                    w.build(cv.points, true, false);
                    pendSide = s;
                    pendCurve = c;
                    pendS = at;
                    pendPoint = w.at(at);
                }
                else if (mode == Mode::TRACE) {
                    // 곡선 가까이 = 고름(누르는 중이던 VT 곡선은 끝냄).
                    if (c >= 0) {
                        selCurveSide = s;
                        selCurve = c;
                        pickSide = pickCurve = -1;
                        return;
                    }
                    if (!trace[viewKey[s]].valid) {
                        note = trace[viewKey[s]].running ? "윤곽 따는 중" : "윤곽 없음(윤곽 모드를 다시 누르면 땀)";
                        return;
                    }
                    if (trace[viewKey[s]].contourAt(q) < 0) {
                        selCurveSide = selCurve = -1;
                        pickSide = pickCurve = -1;
                        return;
                    }
                    if (!altDown && pickSide == s && model.curveLive(viewKey[s], pickCurve)) {
                        // 같은 칸을 잇따라: 누른 점을 더해 합집합으로 다시 만듦.
                        Curve& cv = model.curves[viewKey[s]][size_t(pickCurve)];
                        cv.picks.pushBack(q);
                        if (!picker.rebuild(trace[viewKey[s]], image[viewKey[s]].width, image[viewKey[s]].height, &cv, &shaper)) {
                            cv.picks.popBack();
                            note = "윤곽을 만들지 못함";
                        }
                        fillDirty = true;
                        return;
                    }
                    Curve cv;
                    cv.closed = true;
                    if (altDown) {
                        // 윤곽 하나: 지문을 그 윤곽으로 두고 다시 잇기로 만듦.
                        const int k = trace[viewKey[s]].contourAt(q);
                        cv.source = CurveSource::VT_SUBPATH;
                        for (int j = 0; j < 4; ++j) { cv.fpBox[j] = trace[viewKey[s]].box[4 * uint32_t(k) + uint32_t(j)]; }
                        cv.fpArea = trace[viewKey[s]].area[uint32_t(k)];
                    }
                    else {
                        cv.source = CurveSource::VT_PICKS;
                        cv.picks.pushBack(q);
                    }
                    if (!picker.rebuild(trace[viewKey[s]], image[viewKey[s]].width, image[viewKey[s]].height, &cv, &shaper)) {
                        note = "윤곽을 만들지 못함";
                        return;
                    }
                    model.curves[viewKey[s]].pushBack(static_cast<Curve&&>(cv));
                    const int nc = int(model.curves[viewKey[s]].size()) - 1;
                    autoPair(viewKey[s], nc, viewKey[1 - s]);
                    selCurveSide = s;
                    selCurve = nc;
                    pickSide = altDown ? -1 : s;
                    pickCurve = altDown ? -1 : nc;
                    fillDirty = true;
                }
                else if (mode == Mode::DEGENERATE) {
                    if (c < 0) {
                        degPair = -1;
                        return;
                    }
                    const Curve& tapped = model.curves[viewKey[s]][size_t(c)];
                    const int p = model.pairOf(viewKey[s], c);
                    // 고른 넓이 없음 짝이 있고 D 쪽 칸의 다른 곡선이면 C 를 바꿈(구간은 U 를 그 곡선에 사영한 범위로 다시).
                    const bool retarget = model.pairLive(degPair) && model.pairHas(degPair, viewKey[s]) &&
                                          model.curves[viewKey[s]][size_t(model.pairs[size_t(degPair)].curve[viewKey[s]])].source == CurveSource::DEGENERATE &&
                                          model.pairs[size_t(degPair)].curve[viewKey[s]] != c && tapped.source != CurveSource::DEGENERATE;
                    if (!retarget && p >= 0 && model.pairHas(p, viewKey[1 - s])) {
                        // 넓이 없음 짝의 U·D 를 두드리면 고름, 다른 짝이면 알림.
                        bool isDeg = false;
                        for (int k = 0; k < model.keyCount; ++k) {
                            isDeg = isDeg || (model.pairHas(p, k) && model.curves[k][size_t(model.pairs[size_t(p)].curve[k])].source == CurveSource::DEGENERATE);
                        }
                        if (isDeg) { degPair = p; }
                        else { note = "짝 있는 곡선 — 짝 없는 곡선을 두드림"; }
                        return;
                    }
                    // U(반대 칸 키에 짝이 없는 곡선, 키 us)와 C(반대 칸 키 cs 의 곡선) 정하기 — us·cs 는 키 번호.
                    int us = viewKey[s], uc = c, cs = viewKey[1 - s], cc = -1, dIndex = -1;
                    if (retarget) {
                        dIndex = model.pairs[size_t(degPair)].curve[viewKey[s]];
                        us = model.curves[viewKey[s]][size_t(dIndex)].degenerateKey;
                        uc = model.curves[viewKey[s]][size_t(dIndex)].degenerateOf;
                        cs = viewKey[s];
                        cc = c;
                    }
                    else {
                        // C 제안: U 중심을 굽힌 영역 경계(BOUNDARY 선, A·B 대응 점)의 MVC 로 반대 키에 옮긴 자리(없으면 그대로)에 가장 가까운 곡선.
                        vec2 ctr(0, 0);
                        for (const vec2& q : tapped.points) { ctr = vec2(ctr.x + q.x, ctr.y + q.y); }
                        ctr = vec2(ctr.x / float(tapped.points.size()), ctr.y / float(tapped.points.size()));
                        vec2 mapped = ctr;
                        for (const WarpKernelLine& bl : kernel.lines) {
                            if (bl.role != WarpKernelRole::BOUNDARY || !bl.closed || kernel.keys.size() != size_t(model.keyCount)) { continue; }
                            const size_t PS = kernel.keys.size() * 2;
                            const float* bp = &kernel.points[size_t(bl.firstPoint) * PS];
                            bool in = false;
                            for (uint32_t i = 0; i < bl.count; ++i) {
                                const uint32_t j = (i + 1) % bl.count;
                                const float uy = bp[PS * i + 2 * us + 1], vy = bp[PS * j + 2 * us + 1], ux = bp[PS * i + 2 * us], vx = bp[PS * j + 2 * us];
                                if ((uy > ctr.y) != (vy > ctr.y) && ctr.x < ux + (vx - ux) * (ctr.y - uy) / (vy - uy)) { in = !in; }
                            }
                            if (!in) { continue; }
                            double sw = 0.0, mx = 0.0, my = 0.0;
                            for (uint32_t i = 0; i < bl.count; ++i) {
                                const uint32_t i0 = (i + bl.count - 1) % bl.count, i1 = (i + 1) % bl.count;
                                const double dx = double(bp[PS * i + 2 * us]) - ctr.x, dy = double(bp[PS * i + 2 * us + 1]) - ctr.y;
                                const double r = std::sqrt(dx * dx + dy * dy);
                                if (r < 1e-6) { continue; }
                                const double px = double(bp[PS * i0 + 2 * us]) - ctr.x, py = double(bp[PS * i0 + 2 * us + 1]) - ctr.y;
                                const double nx = double(bp[PS * i1 + 2 * us]) - ctr.x, ny = double(bp[PS * i1 + 2 * us + 1]) - ctr.y;
                                const double dp = std::sqrt(px * px + py * py) * r + px * dx + py * dy, dn = r * std::sqrt(nx * nx + ny * ny) + dx * nx + dy * ny;
                                const double wgt = ((dp > 1e-12 ? (px * dy - py * dx) / dp : 0.0) + (dn > 1e-12 ? (dx * ny - dy * nx) / dn : 0.0)) / r;
                                sw += wgt;
                                mx += wgt * bp[PS * i + 2 * cs];
                                my += wgt * bp[PS * i + 2 * cs + 1];
                            }
                            if (std::fabs(sw) > 1e-12) { mapped = vec2(float(mx / sw), float(my / sw)); }
                            break;
                        }
                        float best = 3e38f;
                        ArcWalk w;
                        for (int k = 0; k < int(model.curves[cs].size()); ++k) {
                            if (!model.curveLive(cs, k) || model.curves[cs][size_t(k)].source == CurveSource::DEGENERATE) { continue; }
                            w.build(model.curves[cs][size_t(k)].points, model.curves[cs][size_t(k)].closed, false);
                            float dd = 0.0f;
                            w.project(mapped, &dd);
                            if (dd < best) {
                                best = dd;
                                cc = k;
                            }
                        }
                        if (cc < 0) {
                            note = "반대 키에 가림 윤곽 후보 곡선이 없음(먼저 그리거나 윤곽으로 고름)";
                            return;
                        }
                    }
                    // 구간: U 점마다 C 위 발의 호 길이 — 열린 C 는 [최소, 최대], 닫힌 C 는 가장 큰 빈틈의 나머지(가장 짧게 덮는 호).
                    const Curve& cCurve = model.curves[cs][size_t(cc)];
                    const Curve& uCurve = model.curves[us][size_t(uc)];
                    ArcWalk wc;
                    wc.build(cCurve.points, cCurve.closed, false);
                    Array<float> feet;
                    for (const vec2& q : uCurve.points) {
                        const float f = wc.project(q, nullptr);
                        size_t at = feet.size();
                        feet.pushBack(f);
                        while (at > 0 && feet[at - 1] > f) { feet[at] = feet[at - 1]; --at; }
                        feet[at] = f;
                    }
                    if (feet.empty()) { return; }
                    float r0 = feet[0], r1 = feet[feet.size() - 1];
                    if (wc.closed && feet.size() > 1) {
                        float gap = feet[0] + wc.total - feet[feet.size() - 1];
                        for (size_t i = 1; i < feet.size(); ++i) {
                            if (feet[i] - feet[i - 1] > gap) {
                                gap = feet[i] - feet[i - 1];
                                r0 = feet[i];
                                r1 = feet[i - 1];
                            }
                        }
                    }
                    if (dIndex < 0) {
                        // 새 D: U 의 짝이 있으면(키 cs 가 빈 짝) 거기 넣고, 없으면 새 짝(둘 다 expect occlusion 켬).
                        Curve d;
                        d.source = CurveSource::DEGENERATE;
                        d.degenerateKey = us;
                        d.degenerateOf = uc;
                        d.closed = uCurve.closed;
                        model.curves[cs].pushBack(static_cast<Curve&&>(d));
                        dIndex = int(model.curves[cs].size()) - 1;
                        const int up = model.pairOf(us, uc);
                        if (up >= 0) {
                            model.pairs[size_t(up)].curve[cs] = dIndex;
                            model.pairs[size_t(up)].anchors[cs].clear();
                            model.pairs[size_t(up)].expectOcclusion = true;
                            degPair = up;
                        }
                        else {
                            CurvePair np;
                            np.curve[us] = uc;
                            np.curve[cs] = dIndex;
                            np.expectOcclusion = true;
                            model.pairs.pushBack(static_cast<CurvePair&&>(np));
                            degPair = int(model.pairs.size()) - 1;
                        }
                    }
                    Curve& d = model.curves[cs][size_t(dIndex)];
                    d.alongCurve = cc;
                    d.alongRange[0] = wc.at(r0);
                    d.alongRange[1] = wc.at(r1);
                    fillDirty = true;
                }
                else if (mode == Mode::REGION) {
                    const int p = c >= 0 ? model.pairOf(viewKey[s], c) : -1;
                    if (p < 0) { selRegion = -1; return; }
                    if (model.regionLive(selRegion)) {
                        Region& rg = model.regions[size_t(selRegion)];
                        if (p == rg.boundary) { selRegion = -1; return; }
                        for (size_t i = 0; i < rg.inner.size(); ++i) {
                            if (rg.inner[i] == p) {
                                rg.inner.erase(rg.inner.data() + i);
                                fillDirty = true;
                                return;
                            }
                        }
                        rg.inner.pushBack(p);
                        fillDirty = true;
                        return;
                    }
                    const int r = model.regionOfBoundary(p);
                    if (r >= 0) { selRegion = r; return; }
                    if (!model.pairClosed(p)) {
                        note = "영역 경계는 닫힌 짝만";
                        return;
                    }
                    Region rg;
                    rg.boundary = p;
                    for (int i = 0; i < int(model.regions.size()); ++i) {
                        if (model.regionLive(i) && model.regions[size_t(i)].z >= rg.z) { rg.z = model.regions[size_t(i)].z + 1; }
                    }
                    model.regions.pushBack(static_cast<Region&&>(rg));
                    selRegion = int(model.regions.size()) - 1;
                    fillDirty = true;
                }
            }

            /// 터치. 손가락이 하나라도 눌려 있으면 true(그 프레임은 마우스를 보지 않음).
            /// 한 손가락: 원본 칸에서 시작하면 획, 아니면 옮기기. 두 손가락: 그리던 획을 버리고 벌리기 확대(가운데 따라 옮김).
            /// 원본 칸 밖을 두 번 두드림 = 맞춤.
            bool touchInput(Window& w, float k) {
                const Touch* ta = nullptr;
                const Touch* tb = nullptr;
                int pressed = 0;
                for (const Touch& t : w.touches()) {
                    if (!t.isPressed()) { continue; }
                    ++pressed;
                    if (t.id == touchA) { ta = &t; }
                    else if (t.id == touchB) { tb = &t; }
                }
                if (pressed == 0) {
                    if (touchDrawing) {
                        endStroke(true);
                        touchDrawing = false;
                    }
                    touchA = touchB = -1;
                    return false;
                }
                for (const Touch& t : w.touches()) {
                    if (!t.isPressedNow()) { continue; }
                    const vec2 p(t.pos.x * k, t.pos.y * k);
                    if (!ta) {
                        if (!inView(p)) { continue; }
                        ta = &t;
                        touchA = t.id;
                        touchLastA = p;
                        touchDrawing = beginStroke(p);
                        if (!touchDrawing) {
                            const TimePoint now = TimePoint::now();
                            if (tappedBefore && now - lastTap < Duration::ms(350)) { fitMode = true; }
                            tappedBefore = true;
                            lastTap = now;
                        }
                    }
                    else if (!tb && t.id != touchA) {
                        tb = &t;
                        touchB = t.id;
                        touchLastB = p;
                        if (touchDrawing) {
                            endStroke(false);
                            touchDrawing = false;
                        }
                    }
                }
                if (ta && tb) {
                    const vec2 a(ta->pos.x * k, ta->pos.y * k), b(tb->pos.x * k, tb->pos.y * k);
                    const float d0 = std::sqrt((touchLastA.x - touchLastB.x) * (touchLastA.x - touchLastB.x) + (touchLastA.y - touchLastB.y) * (touchLastA.y - touchLastB.y));
                    const float d1 = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
                    const vec2 m0((touchLastA.x + touchLastB.x) * 0.5f, (touchLastA.y + touchLastB.y) * 0.5f);
                    const vec2 m1((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
                    offset = vec2(offset.x + m1.x - m0.x, offset.y + m1.y - m0.y);
                    if (d0 > 1.0f && d1 > 1.0f) { zoomAt(m1, d1 / d0); }
                    fitMode = false;
                    touchLastA = a;
                    touchLastB = b;
                }
                else if (ta) {
                    const vec2 a(ta->pos.x * k, ta->pos.y * k);
                    if (touchDrawing) { extendStroke(a); }
                    else if (a.x != touchLastA.x || a.y != touchLastA.y) {
                        offset = vec2(offset.x + a.x - touchLastA.x, offset.y + a.y - touchLastA.y);
                        fitMode = false;
                    }
                    touchLastA = a;
                }
                if (!ta) {
                    touchA = -1;
                    if (touchDrawing) {   // 첫 손가락만 뗌(둘째는 남음) — 획은 둘째가 오면서 이미 버렸으니 여기 오는 건 A 가 혼자 뗀 경우뿐
                        endStroke(true);
                        touchDrawing = false;
                    }
                }
                if (!tb) { touchB = -1; }
                return true;
            }

            void viewInput(Window& w, float k) {
                if (touchInput(w, k)) { return; }
                const vec2 cur(w.cursorPos().x * k, w.cursorPos().y * k);
                // 왼쪽: 획 그리기(A·B 칸 안에서 시작).
                if (w.isKeyDownNow(MouseButton::LEFT) && inView(cur)) { beginStroke(cur); }
                if (liveSide >= 0 && !touchDrawing) {
                    extendStroke(cur);
                    if (!w.isKeyDown(MouseButton::LEFT)) { endStroke(true); }
                }
                // 오른쪽·가운데: 옮기기, 오른쪽 두 번 누름 = 맞춤.
                const bool panDown = w.isKeyDownNow(MouseButton::RIGHT) || w.isKeyDownNow(MouseButton::MIDDLE);
                if (panDown && inView(cur)) {
                    panning = true;
                    panLast = cur;
                    if (w.isKeyDownNow(MouseButton::RIGHT)) {
                        const TimePoint now = TimePoint::now();
                        if (rightPressedBefore && now - lastRightPress < Duration::ms(350)) { fitMode = true; }
                        rightPressedBefore = true;
                        lastRightPress = now;
                    }
                }
                if (panning && (w.isKeyDown(MouseButton::RIGHT) || w.isKeyDown(MouseButton::MIDDLE))) {
                    if (cur.x != panLast.x || cur.y != panLast.y) {
                        offset = vec2(offset.x + cur.x - panLast.x, offset.y + cur.y - panLast.y);
                        fitMode = false;
                    }
                    panLast = cur;
                }
                if (!w.isKeyDown(MouseButton::RIGHT) && !w.isKeyDown(MouseButton::MIDDLE)) { panning = false; }
                const vec2 wheel = w.scroll();
                if (wheel.y != 0 && inView(cur)) { zoomAt(cur, std::pow(1.15f, wheel.y)); }
            }

            void updateStatus() {
                char line[320];
                const size_t pixels = size_t(boxWidth) * boxHeight;
                uint32_t curveCount[2] = { 0, 0 };
                for (int s = 0; s < 2; ++s) {
                    for (int c = 0; c < int(model.curves[s].size()); ++c) { curveCount[s] += model.curveLive(s, c) ? 1u : 0u; }
                }
                static const char* const modeNames[7] = { "그리기", "짝(A 곡선·B 곡선 두드림)", "닻(끌기·한쪽 두드리고 반대쪽 두드림)", "현(닫힌 곡선 위 두 점·현 두드리면 합침)",
                                                          "영역(닫힌 짝 두드림·고른 뒤 짝 두드려 안쪽 넣고 빼기)", "윤곽(윤곽 안 두드림·잇따라 두드리면 합침·Alt 는 하나·곡선 가까이는 고름)",
                                                          "넓이 없음(짝 없는 곡선 두드림·반대 키 곡선 두드려 가림 윤곽 바꿈·구간 끝 끌기)" };
                char head[192];
                if (model.regionLive(selRegion)) {
                    std::snprintf(head, sizeof(head), "모드: %s · 영역 r%d z %d\n", modeNames[uint32_t(mode)], selRegion, model.regions[size_t(selRegion)].z);
                }
                else { std::snprintf(head, sizeof(head), "모드: %s\n", modeNames[uint32_t(mode)]); }
                if (foldsKnown && pixels > 0) {
                    std::snprintf(line, sizeof(line), "%sA 곡선 %u · B 곡선 %u · 짝 %u · 영역 %u · 꼭짓점 %u\n상자 %ux%u · 사이클 %u\n접힘 A %u (%.2f%%) · B %u (%.2f%%)",
                                  head, curveCount[0], curveCount[1], pairCount, regionCount, unsigned(vertices.size()), boxWidth, boxHeight,
                                  unsigned(std::lround(cyclesSlider->value())), foldsA, 100.0 * double(foldsA) / double(pixels), foldsB, 100.0 * double(foldsB) / double(pixels));
                }
                else {
                    std::snprintf(line, sizeof(line), "%sA 곡선 %u · B 곡선 %u · 짝 %u · 영역 %u · 꼭짓점 %u\n상자 %ux%u · 사이클 %u\n접힘 세는 중",
                                  head, curveCount[0], curveCount[1], pairCount, regionCount, unsigned(vertices.size()), boxWidth, boxHeight,
                                  unsigned(std::lround(cyclesSlider->value())));
                }
                String s = line;
                if (foldsKnown && (foldsExpA > 0 || foldsExpB > 0)) {
                    char ex[96];
                    std::snprintf(ex, sizeof(ex), " · 의도된(가림) A %u · B %u", foldsExpA, foldsExpB);
                    s += ex;
                }
                if (foldsKnown) {
                    // 짝별 오류 접힘 수: 많은 차례로 6 개까지.
                    int top[6] = { -1, -1, -1, -1, -1, -1 };
                    for (int q = 0; q < int(pairFoldA.size()); ++q) {
                        const uint32_t v = pairFoldA[size_t(q)] + pairFoldB[size_t(q)];
                        if (v == 0) { continue; }
                        for (int k = 0; k < 6; ++k) {
                            if (top[k] < 0 || v > pairFoldA[size_t(top[k])] + pairFoldB[size_t(top[k])]) {
                                for (int m = 5; m > k; --m) { top[m] = top[m - 1]; }
                                top[k] = q;
                                break;
                            }
                        }
                    }
                    if (top[0] >= 0) {
                        s += "\n짝별 접힘:";
                        for (int k = 0; k < 6 && top[k] >= 0; ++k) {
                            char one[64];
                            std::snprintf(one, sizeof(one), " p%d A %u·B %u", top[k], pairFoldA[size_t(top[k])], pairFoldB[size_t(top[k])]);
                            s += one;
                        }
                    }
                    if (foldPick >= 0 && size_t(foldPick) < blobs.size()) {
                        const FoldBlob& fb = blobs[size_t(foldPick)];
                        const int pi = fb.line >= 0 && size_t(fb.line) < linePair.size() ? linePair[size_t(fb.line)] : -1;
                        uint32_t seg = 0;
                        if (fb.line >= 0 && size_t(fb.line) + 1 < lineSegFirst.size()) {
                            for (uint32_t q = lineSegFirst[size_t(fb.line)]; q < lineSegFirst[size_t(fb.line) + 1]; ++q) {
                                if (segStart[q] <= fb.point) { seg = q - lineSegFirst[size_t(fb.line)]; }
                            }
                        }
                        char pick[128];
                        if (pi >= 0) {
                            std::snprintf(pick, sizeof(pick), "\n고른 덩이: 짝 p%d 닻 구간 %u · A %u · B %u%s", pi, seg, fb.countA, fb.countB, fb.expected ? " (의도된 가림)" : "");
                        }
                        else { std::snprintf(pick, sizeof(pick), "\n고른 덩이: 테두리 · A %u · B %u", fb.countA, fb.countB); }
                        s += pick;
                    }
                }
                {
                    char perf[96];
                    std::snprintf(perf, sizeof(perf), "\n프레임 %.1f ms · update %.1f ms", intervalEma, updateEma);
                    s += perf;
                }
                if (!bakeWarn.empty()) {
                    s += "\n";
                    s += bakeWarn.view();
                }
                if (!note.empty()) {
                    s += "\n";
                    s += note.view();
                }
                statusText->setText(s.view());
            }

            static bool readFile(const char* path, Array<uint8_t>* bytes) {
                FILE* f = std::fopen(path, "rb");
                if (!f) { return false; }
                for (;;) {
                    const size_t at = bytes->size();
                    bytes->resize(at + 65536);
                    const size_t got = std::fread(bytes->data() + at, 1, 65536, f);
                    bytes->resize(at + got);
                    if (got == 0) { break; }
                }
                std::fclose(f);
                return !bytes->empty();
            }

            static const char* baseName(const char* path) {
                const char* name = path;
                for (const char* c = path; *c; ++c) {
                    if (*c == '/' || *c == '\\') { name = c + 1; }
                }
                return name;
            }

            // ---------------------------------------------------------------- 매 프레임

            void update(Duration) override {
                if (failed) { return; }
                const TimePoint updateStart = TimePoint::now();
                if (hadUpdate && ready && frame > 2) {
                    const double iv = double((updateStart - lastUpdate).nanoseconds()) / 1e6;
                    addStat(S_INTERVAL, iv);
                    intervalEma = intervalEma == 0.0 ? iv : intervalEma * 0.9 + iv * 0.1;
                }
                lastUpdate = updateStart;
                hadUpdate = true;
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[linewarp]", gArgs.error);
                        gExit = 1;
                        failed = true;
                        w.close();
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }
                    if (!setup()) { return; }
                    ready = true;
                    const String* paths[2] = { &gArgs.a, &gArgs.b };
                    bool anyFile = false;
                    for (int s = 0; s < 2; ++s) {
                        if (paths[s]->empty()) { makeDefault(s); continue; }
                        anyFile = true;
                        Array<uint8_t> bytes;
                        if (!readFile(paths[s]->cStr(), &bytes)) {
                            LOGERROR("[linewarp] cannot read", paths[s]->cStr());
                            gExit = 1;
                            makeDefault(s);
                            continue;
                        }
                        loadImage(s, bytes.data(), bytes.size(), baseName(paths[s]->cStr()));
                        if (!image[s].texture) { makeDefault(s); }
                    }
                    if (!gArgs.kernel.empty()) {
                        Array<uint8_t> bytes;
                        if (readFile(gArgs.kernel.cStr(), &bytes)) { openKernel(bytes.data(), bytes.size(), baseName(gArgs.kernel.cStr())); }
                        else {
                            LOGERROR("[linewarp] cannot read kernel", gArgs.kernel.cStr());
                            gExit = 1;
                        }
                    }
                    else if (!anyFile) { addDemoStrokes(); }
                }
                uint32_t pw = recordWidth, ph = recordHeight;
                int ww = 0, wh = 0;
                w.getSize(&ww, &wh);
                if (pw == 0 || ph == 0) {
                    pw = uint32_t(ww > 0 ? ww : 0);
                    ph = uint32_t(wh > 0 ? wh : 0);
                }
                if (pw == 0 || ph == 0 || ww <= 0 || wh <= 0) { return; }
                const float k = float(pw) / float(ww);
                // PC: 끌어다 놓은 파일은 놓은 자리(B 칸 위면 B, 아니면 A)에.
                {
                    Array<String> dropped;
                    w.takeDroppedFiles(&dropped);
                    if (!dropped.empty()) {
                        const String& path = dropped[dropped.size() - 1];
                        vec2 local;
                        const vec2 cur(w.cursorPos().x * k, w.cursorPos().y * k);
                        const int s = paneAt(toWorld(cur), &local) == 1 ? 1 : 0;
                        Array<uint8_t> bytes;
                        if (readFile(path.cStr(), &bytes)) { loadImage(viewKey[s], bytes.data(), bytes.size(), baseName(path.cStr())); }
                        else { LOGERROR("[linewarp] cannot read dropped", path); }
                    }
                }
                // 배치: 세로가 길면 조절 판을 위로(벡터 트레이스 앱과 같은 꼴) — 판은 스크롤 목록이고 높이는 화면의 SIDE_PORTRAIT 만(나머지가 보기 자리),
                // 가로면 왼쪽 300 에 높이 전체. UI 배율은 짧은 변 UI_SHORT_SIDE 픽셀마다 1(1 ~ 4, 0.25 단위로 내림) —
                // android 는 손가락·눈 거리라 400(벡터 트레이스 앱과 같은 값), PC·웹은 600.
                {
                    const bool tall = ph > pw;
                    if (!portraitKnown || tall != portrait) {
                        portrait = tall;
                        portraitKnown = true;
                        mainPanel->setProperty("layout", tall ? "column" : "row");
                        side->setProperty("width", tall ? "fill" : "300");
                        if (!tall) {
                            side->setProperty("height", "fill");
                            sideHeight = -1;
                        }
                    }
                    const float shortSide = float(pw < ph ? pw : ph);
#if defined(YR_PLATFORM_ANDROID)
                    constexpr float UI_SHORT_SIDE = 400.0f;
#else
                    constexpr float UI_SHORT_SIDE = 600.0f;
#endif
                    float scale = std::floor(shortSide / UI_SHORT_SIDE * 4.0f) / 4.0f;
                    scale = scale < 1.0f ? 1.0f : (scale > 4.0f ? 4.0f : scale);
                    if (scale != root.scale()) { root.setScale(scale); }
                    if (portrait) {
                        constexpr float SIDE_PORTRAIT = 0.42f;
                        const int hgt = int(std::floor(float(ph) / scale * SIDE_PORTRAIT));
                        if (hgt != sideHeight) {
                            sideHeight = hgt;
                            side->setProperty("height", String::number(uint32_t(hgt)).view());
                        }
                    }
                    int sx = 0, sy = 0, sw = 0, sh = 0;
                    w.getSafeArea(&sx, &sy, &sw, &sh);
                    if (sw > 0 && sh > 0) {
                        const float ky = float(ph) / float(wh);
                        root.setTarget(ui::Rect{ float(sx) * k, float(sy) * ky, float(sw) * k, float(sh) * ky });
                    }
                    else { root.setTarget(ui::Rect{ 0, 0, float(pw), float(ph) }); }
                }
                root.update();
                input.feed(w);
                // F2 = 「키 더하기」 단추(spec-66 견본): 목록이 스크롤돼 단추가 안 보여도 되고, 모달 아래면 안 됨.
                if (w.isKeyDownNow(Key::F2)) { input.drive("key-add", ui::DriveCommand::press()); }
                root.update();
                viewInput(w, k);
                if (gArgs.sweep && ready) {
                    const uint32_t i = frame % 200;
                    tSlider->setValue(0.01f * float(i < 100 ? i : 200 - i));
                    fillDirty = true;
                }
                if (fillDirty) {
                    const TimePoint tf = TimePoint::now();
                    buildFill();
                    addStat(S_FILL, msSince(tf));
                }
                // VT 따기(윤곽 모드·문턱 바뀜): 키마다 한 프레임 6 ms 까지. 끝나면 슬라이더를 쓴 문턱으로 맞추고 그 칸의 VT 곡선을 다시 이음.
                for (int s = 0; s < 2; ++s) {
                    if (!trace[s].step(6000)) { continue; }
                    if (!trace[s].valid) {
                        note = String(s == 0 ? "A" : "B") + " 윤곽 따기 실패";
                        continue;
                    }
                    thresholdSlider[s]->setValue(float(trace[s].threshold));
                    uint32_t lost = 0;
                    for (int c = 0; c < int(model.curves[s].size()); ++c) {
                        Curve& cv = model.curves[s][size_t(c)];
                        if (cv.dead || cv.source == CurveSource::HAND) { continue; }
                        lost += picker.rebuild(trace[s], image[s].width, image[s].height, &cv, &shaper) ? 0u : 1u;
                    }
                    if (lost > 0) { note = String(s == 0 ? "A" : "B") + " VT 곡선 " + String::number(lost).view() + " 개를 다시 잇지 못함(그대로 둠)"; }
                    fillDirty = true;
                    overlayDirty = true;
                }
                if (overlayZoom != zoom) { overlayDirty = true; }
                {
                    // 섞기 칸: 고른 영역(영역 모드)이 바뀌면 그 영역 값(덮어쓰기 없으면 전역 → 기본값)으로 맞춤.
                    const int r = mode == Mode::REGION && model.regionLive(selRegion) ? selRegion : -1;
                    if (r != blendSyncedRegion) {
                        blendSyncedRegion = r;
                        const WarpKernelBlend* own = r >= 0 ? &model.regions[size_t(r)].blend : nullptr;
                        const bool overridden = own && (own->threshold >= 0.0f || own->blur >= 0.0f);
                        regionBlendCheck->setChecked(overridden);
                        const float th = overridden && own->threshold >= 0.0f ? own->threshold : (model.blend.threshold >= 0.0f ? model.blend.threshold : BLEND_THRESHOLD_DEFAULT);
                        const float bl = overridden && own->blur >= 0.0f ? own->blur : (model.blend.blur >= 0.0f ? model.blend.blur : BLEND_BLUR_DEFAULT);
                        blendThreshold->setValue(th);
                        blendBlur->setValue(bl);
                    }
                }
                if (overlayDirty) {
                    const TimePoint to = TimePoint::now();
                    buildOverlay();
                    addStat(S_OVERLAY, msSince(to));
                }
                // 입력이 바뀐 프레임에만 채우기·섞기를 돌림(가만히 있으면 GPU 를 쓰지 않음 — 결과 버퍼·텍스처는 남음). 화면이 아직 준비되지
                // 않아 기록하지 못한 프레임은 세지 않음(recordCount 가 늘 때까지 걸어 둠).
                if (runFrames > 0 && recordCount > recordAtBuild) { runFrames = 0; }
                present->setPredecessor(PRE_KEY, runFrames > 0 ? static_cast<ExecGraph*>(&warp) : nullptr);
                // 바꾼 입력으로 그래프가 한 번 돈 뒤에 장을 읽음(처음 몇 프레임은 화면이 준비되지 않아 그래프가 돌지 않음).
                if (foldDue && !readPending && recordCount > recordAtBuild) {
                    foldDue = false;
                    requestFolds();
                }
                updateStatus();
                placeCamera();
                root.buildDrawList(&list);
                ++frame;
                {
                    const double u = msSince(updateStart);
                    addStat(S_UPDATE, u);
                    updateEma = updateEma == 0.0 ? u : updateEma * 0.9 + u * 0.1;
                }
                if (gArgs.frames > 0 && frame >= gArgs.frames) {
                    const char* const names[S_COUNT] = { "interval", "update", "buildFill", "buildOverlay", "folds" };
                    for (uint32_t k = 0; k < S_COUNT; ++k) {
                        LOGWITH("[linewarp] stat", names[k], "n", statCount[k], "avg ms", statCount[k] ? statSum[k] / double(statCount[k]) : 0.0, "max ms", statMax[k]);
                    }
                    LOGWITH("[linewarp] frames", frame, "backend", backendName(), "box", boxWidth, boxHeight, "pairs", pairCount,
                            "vertices", uint32_t(vertices.size()), "folds known", foldsKnown, "A", foldsA, "B", foldsB, "alerts", debugAlertCount());
                    w.close();
                }
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                ++recordCount;
                view.record(pass);
                renderer.record(pass, list);
            }
        };

        LwApp* LwApp::gApp = nullptr;
    }

    WindowCreationOptions LineWarpApp::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; }
            else if (s == "--size" && i + 1 < argc) {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(argv[++i], "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + argv[i]; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--frames" && i + 1 < argc) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(argv[++i], &end, 10);
                if (end == argv[i] || *end || n == 0 || n > 1000000) { a.error = String("bad --frames ") + argv[i]; }
                else { a.frames = uint32_t(n); }
            }
            else if (s == "--a" && i + 1 < argc) { a.a = argv[++i]; }
            else if (s == "--b" && i + 1 < argc) { a.b = argv[++i]; }
            else if (s == "--kernel" && i + 1 < argc) { a.kernel = argv[++i]; }
            else if (s == "--sweep") { a.sweep = true; }
            else if (s == "--t" && i + 1 < argc) {
                char* end = nullptr;
                const double v = std::strtod(argv[++i], &end);
                if (end == argv[i] || *end || !(v >= 0.0 && v <= 1.0)) { a.error = String("bad --t ") + argv[i]; }
                else { a.t = float(v); }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "linewarp (%s)", backendName());
        return o;
    }

    void LineWarpApp::start(int, char**) {
        new LwApp();   // 끝낼 때 스스로 지움
    }

    int LineWarpApp::exitCode() {
        LOGWITH("[linewarp] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
