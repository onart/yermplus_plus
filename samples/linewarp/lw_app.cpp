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
//   현(닫힌 곡선을 두 점 사이 선분으로 둘로 나눈 조각 — 원래 곡선은 숨김). 모드(그리기·짝·닻·현·영역)마다 누르고 떼는 뜻이 다름(LwApp::Mode).
// 굽기(buildFill): 편집 모델 → 굽힌 커널(WarpKernel). 짝마다 닫힌 짝은 B 의 감김을 A 에 맞추고, 닻을 두 곡선에 투영해 닻 사이를 호 길이로
//   같은 수 점으로 다시 찍음(PAIR_STEP 픽셀 안팎, 열린 짝은 양 끝이 닻을 겸함, 닻 차례가 엇갈리면 그 짝 닻은 무시하고 경고). 영역마다 경계(BOUNDARY)·
//   안쪽(INNER) 선, 바깥 커널은 영역에 들지 않은 짝 + 모든 영역 경계(구멍) + 「테두리 고정」이면 BORDER. 미리 보기는 WK4(영역마다 따로 풀고 z 로 덮기)
//   전까지 모든 선을 LineFill 한 번에 넣음 — 사이 그림의 선 = lerp(A 점, B 점, t), 값 = (A 점, B 점).
// 커널 파일(.yrwarp, spec-47a): 「커널 저장」은 편집 몫(키·곡선(현 조각은 source.split)·짝(닻)·영역·바깥 커널)과 굽힌 몫을 한 JSON 으로 쓰고
//   (좌표는 1/1000 px 로 반올림), 「커널 열기」는 그 파일이나 kernels.json 프로토([{ a, b, closed }])를 읽어 편집 모델로 되돌립니다.
//   그림은 파일에 넣지 않고 이름·크기·해시만 견줍니다.
// 노드: 화면 노드 ← (키 PRE_KEY) LineWarpBlend ← LineFill. 결과 칸 스프라이트가 LineWarpBlend::output 을 읽음.
// 접힘: 입력이 바뀐 다음 프레임에 장을 읽어 와 lineWarpCountFolds 와 같은 식으로 픽셀마다 가려(A 빨강·B 파랑·둘 다 자주) 결과 칸 위에 덮음.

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
        constexpr int PRE_KEY = -16;                 // 화면 노드의 선행 키(보기 키 0 보다 앞)
        constexpr uint32_t PALETTE[8] = { 0xFF3070FFu, 0xFF40D040u, 0xFFFF9030u, 0xFF20E0F0u, 0xFFF050E0u, 0xFFFFE060u, 0xFF8080FFu, 0xFF60FFC0u };
        constexpr uint32_t COLOR_UNPAIRED = 0xFF909090u;
        constexpr uint32_t COLOR_LIVE = 0xFFFFFFFFu;

        /// 곡선(한 키 위 폴리라인, 그 원본의 픽셀 좌표). 지우면 dead, 현으로 나뉘면 hidden(조각 둘이 대신함 — 합치면 다시 보임).
        struct Curve {
            Array<vec2> points;
            bool closed = false;
            bool dead = false;
            bool hidden = false;
            int splitOf = -1;      ///< 현으로 나눈 조각이면 원래 곡선 번호(같은 칸)
            int piece = 0;         ///< 조각 0 = 현 첫 점 → 둘째 점 호 + 현, 1 = 나머지 호 + 현
            vec2 chord[2];         ///< 조각이면 현의 두 끝(첫 고름·둘째 고름)
        };

        /// 짝: 키마다 곡선 하나 + 닻(키마다 같은 수, 좌표 — 굽힐 때 곡선 위 가장 가까운 점으로 투영, spec-47a 축 6).
        struct CurvePair {
            int curve[2] = { -1, -1 };
            Array<vec2> anchors[2];
            bool dead = false;
        };

        /// 영역: 경계 짝(둘 다 닫힘) 하나 + 안쪽 짝 + 그리는 순서 z(작으면 뒤).
        struct Region {
            Array<int> inner;
            int boundary = -1;
            int z = 0;
            bool dead = false;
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

        /// 편집 모델(spec-47a): 키 둘의 곡선·짝·영역. 지운 것은 표시만 하고(번호가 그대로라 짝·영역이 가리키는 번호가 안 바뀜), 쓰는 쪽은
        /// curveLive·pairLive 로 거릅니다. 현으로 나눈 원래 곡선은 hidden 이라 그 곡선의 짝은 죽은 셈이고, 합치면 되살아남.
        struct EditModel {
            Array<Curve> curves[2];
            Array<CurvePair> pairs;
            Array<Region> regions;

            void clear() {
                curves[0].clear();
                curves[1].clear();
                pairs.clear();
                regions.clear();
            }

            bool curveLive(int s, int c) const {
                return c >= 0 && c < int(curves[s].size()) && !curves[s][c].dead && !curves[s][c].hidden;
            }

            bool pairLive(int i) const {
                return i >= 0 && i < int(pairs.size()) && !pairs[i].dead && curveLive(0, pairs[i].curve[0]) && curveLive(1, pairs[i].curve[1]);
            }

            bool pairClosed(int i) const { return curves[0][pairs[i].curve[0]].closed && curves[1][pairs[i].curve[1]].closed; }

            /// 칸 s 의 곡선 c 를 쓰는 산 짝(없으면 −1).
            int pairOf(int s, int c) const {
                for (int i = 0; i < int(pairs.size()); ++i) {
                    if (pairLive(i) && pairs[i].curve[s] == c) { return i; }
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

            /// 칸 s 에서 q 에 가장 가까운 산 곡선(tol 안, 없으면 −1). sOut 에 그 곡선 위 호 길이.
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
            ui::Check* foldsCheck = nullptr;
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
            Image image[2];
            EditModel model;
            Curve live;          // 그리는 중인 곡선(그리기 모드)
            int liveSide = -1;   // 누르고 있는 칸(0 = A, 1 = B — 모든 모드), 아니면 −1
            /// 편집 모드(spec-47a §2): 그리기 = 곡선 긋기(놓으면 반대쪽의 짝 없는 첫 곡선과 짝), 짝 = A 곡선·B 곡선을 차례로 두드려 짝,
            /// 닻 = 닻 끌기(곡선 따라 미끄러짐) 또는 한쪽·반대쪽 두드려 새 닻, 현 = 닫힌 곡선 위 두 점 두드려 둘로 나눔(현 가까이 두드리면 합침),
            /// 영역 = 닫힌 짝 두드려 영역 만들기·고르기, 고른 영역이 있으면 짝 두드려 안쪽 짝 넣고 빼기.
            enum class Mode : uint32_t { DRAW, PAIR, ANCHOR, CHORD, REGION };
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
            WarpKernel kernel;   // 짝 획을 구운 것(buildFill) — LineFill 입력과 저장 파일의 굽힌 몫이 이것에서 나옴
            // ---- 노드 ----
            LineFill fill;
            LineWarpBlend warp;
            Array<LineFillVertex> vertices;
            Array<LineFillLine> lines;
            uint32_t canvasWidth = 0, canvasHeight = 0;   // 노드 크기 = 두 원본의 큰 너비·높이(t 로 바뀌지 않음 — 버퍼를 다시 만들지 않게)
            uint32_t boxWidth = 0, boxHeight = 0;         // 사이 그림 상자 = 두 원본 크기의 lerp(t) — 결과 칸·접힘은 이 안만
            uint32_t pairCount = 0, regionCount = 0;   // 산 짝·영역 수(굽기 때)
            Array<uint32_t> lineColor;                  // kernel.lines 마다 덮개 색
            String bakeWarn;                            // 굽기 경고(닻 차례 엇갈림 등)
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
            uint32_t foldsA = 0, foldsB = 0;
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
                if (!(mainPanel && side && viewBox && nameText && statusText && tSlider && cyclesSlider && borderCheck && strokesCheck && foldsCheck)) {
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
                foldsCheck->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type == ui::EventType::CHANGE) { placeFolds(); }
                    return false;
                });
                const char* const openIds[2] = { "open-a", "open-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(openIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        Window::getMainWindow().requestOpenFile("png;jpg;jpeg;bmp;gif;tga;psd", [this, s](const uint8_t* data, size_t size, const char* name) {
                            if (!data) { return; }
                            loadImage(s, data, size, name);
                        });
                        return true;
                    });
                }
                const char* const undoIds[2] = { "undo-a", "undo-b" };
                for (int s = 0; s < 2; ++s) {
                    root.find(undoIds[s])->setEventHandler([this, s](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        // 칸 s 의 마지막 산 곡선을 뺌(조각이면 현을 지워 합침).
                        for (int c = int(model.curves[s].size()) - 1; c >= 0; --c) {
                            if (!model.curveLive(s, c)) { continue; }
                            if (model.curves[s][size_t(c)].splitOf >= 0) { model.merge(s, c); }
                            else { model.curves[s][size_t(c)].dead = true; }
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
                    pendSide = pendCurve = pendPair = -1;
                    selPair = selAnchor = selRegion = -1;
                    fillDirty = true;
                    return true;
                });
                const char* const modeIds[5] = { "mode-draw", "mode-pair", "mode-anchor", "mode-chord", "mode-region" };
                for (uint32_t m = 0; m < 5; ++m) {
                    root.find(modeIds[m])->setEventHandler([this, m](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CLICK) { return false; }
                        mode = Mode(m);
                        pendSide = pendCurve = pendPair = -1;
                        selPair = selAnchor = -1;
                        if (mode != Mode::REGION) { selRegion = -1; }
                        overlayDirty = true;
                        return true;
                    });
                }
                root.find("remove-sel")->setEventHandler([this](ui::Element&, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK) { return false; }
                    // 고른 닻 → 고른 영역 → 짝·닻·현 모드의 첫 두드림 차례로 뺌.
                    if (selPair >= 0 && selAnchor >= 0 && selAnchor < int(model.pairs[size_t(selPair)].anchors[0].size())) {
                        for (int s = 0; s < 2; ++s) {
                            Array<vec2>& an = model.pairs[size_t(selPair)].anchors[s];
                            an.erase(an.data() + selAnchor);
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
                if (!warp.create()) { fail("LineWarpBlend"); return false; }
                warp.setPredecessor(0, &fill);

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

            /// 만든 무늬(파일 없이 시작): A = 바둑판 + 빨간 원, B = 다른 크기 바둑판 + 초록 사각.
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
                im.name = s == 0 ? "무늬 A" : "무늬 B";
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
                im.name = name && *name ? name : (s == 0 ? "A" : "B");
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
                LOGWITH("[linewarp] opened", s == 0 ? "A" : "B", im.name, im.width, im.height);
            }

            void uploadImage(int s) {
                Image& im = image[s];
                TextureCreationOptions to;
                to.width = im.width;
                to.height = im.height;
                to.format = TextureFormat::RGBA8_UNORM;
                to.data = im.rgba.data();
                to.defaultSampler = nearest;
                im.texture = Graphics::createTexture(to);
                if (!im.texture || !paneMat[s].setTexture(&im.texture, &nearest)) {
                    LOGERROR("[linewarp] source texture", im.width, im.height, "reason", unsigned(Graphics::lastReason()));
                }
                fillDirty = true;
                fitMode = true;
                nameText->setText(String("A: ") + image[0].name.view() + "  " + String::number(image[0].width) + "x" + String::number(image[0].height) +
                                  "\nB: " + image[1].name.view() + "  " + String::number(image[1].width) + "x" + String::number(image[1].height));
            }

            /// 칸의 월드 원점(A·B·결과).
            vec2 paneOrigin(uint32_t p) const {
                const float gap = gapWorld();
                if (p == P_A) { return vec2(0, 0); }
                if (p == P_B) { return vec2(float(image[0].width) + gap, 0); }
                return vec2(float(image[0].width) + gap + float(image[1].width) + gap, 0);
            }

            float gapWorld() const {
                const uint32_t m = image[0].width > image[1].width ? image[0].width : image[1].width;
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
                placeSprite(P_FOLDS, boxWidth, boxHeight, foldsCheck->checked() && foldsKnown && foldTexture);
            }

            // ---------------------------------------------------------------- 획 → 선 → 노드

            /// 짝 획 → LineFill 입력(머리말 「획」), 그리고 LineWarpBlend 입력. 결과 스프라이트도 맞춤.
            void buildFill() {
                fillDirty = false;
                const float t = tSlider->value();
                // 캔버스(노드 크기)는 두 원본의 큰 너비·높이로 고정 — t 를 끌 때마다 LineFill 버퍼·섞기 패스를 다시 만들면 프레임마다 수십 ms(Debug).
                // 보이는 것은 사이 그림 상자(lerp 크기)만: 상자 밖 띠는 노이만 상수 연장이라 뜻이 없고 접힘으로 잡힘.
                canvasWidth = image[0].width > image[1].width ? image[0].width : image[1].width;
                canvasHeight = image[0].height > image[1].height ? image[0].height : image[1].height;
                const float bw = float(image[0].width) + (float(image[1].width) - float(image[0].width)) * t;
                const float bh = float(image[0].height) + (float(image[1].height) - float(image[0].height)) * t;
                boxWidth = uint32_t(std::lround(bw)) < 2 ? 2u : uint32_t(std::lround(bw));
                boxHeight = uint32_t(std::lround(bh)) < 2 ? 2u : uint32_t(std::lround(bh));
                boxWidth = boxWidth > canvasWidth ? canvasWidth : boxWidth;
                boxHeight = boxHeight > canvasHeight ? canvasHeight : boxHeight;
                // 편집 모델 → 굽힌 커널(spec-47a §1-4): 산 영역마다(z 차례) 경계 짝(BOUNDARY) + 안쪽 짝(INNER), 바깥 커널은 영역에 들지 않은 짝(INNER) +
                // 모든 영역 경계(BOUNDARY — 구멍 경계) + 「테두리 고정」이면 BORDER. 짝마다 닫힌 짝은 B 의 감김을 A 에 맞추고, 닻 사이를 호 길이로 다시 찍음.
                kernel = WarpKernel();
                for (int s = 0; s < 2; ++s) {
                    WarpKernelKey key;
                    key.id = s == 0 ? "A" : "B";
                    key.image = image[s].name.clone();
                    key.width = image[s].width;
                    key.height = image[s].height;
                    key.hash = image[s].hash.clone();
                    kernel.keys.pushBack(static_cast<WarpKernelKey&&>(key));
                }
                bakeWarn = String();
                lineColor.clear();
                pairCount = 0;
                for (int i = 0; i < int(model.pairs.size()); ++i) { pairCount += model.pairLive(i) ? 1u : 0u; }
                // 영역 차례: z 오름차순, 같으면 번호 차례.
                Array<int> order;
                for (int r = 0; r < int(model.regions.size()); ++r) {
                    if (!model.regionLive(r)) { continue; }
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
                kernel.outerBorder = borderCheck->checked();
                // 굽는 차례: 영역들, 그다음 바깥(있으면). 단위마다 (짝, 역할) 목록을 모아 선으로 굽힘.
                ArcWalk wa, wb;
                Array<float> knotA, knotB;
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
                        for (int r : order) {
                            unitPairs.pushBack(model.regions[r].boundary);
                            unitRoles.pushBack(WarpKernelRole::BOUNDARY);
                        }
                        for (int i = 0; i < int(model.pairs.size()); ++i) {
                            if (model.pairLive(i) && !inRegion[size_t(i)]) {
                                unitPairs.pushBack(i);
                                unitRoles.pushBack(WarpKernelRole::INNER);
                            }
                        }
                    }
                    else {
                        const Region& rg = model.regions[order[u]];
                        region.id = String("r") + String::number(uint32_t(order[u])).view();
                        region.z = rg.z;
                        unitPairs.pushBack(rg.boundary);
                        unitRoles.pushBack(WarpKernelRole::BOUNDARY);
                        for (int p : rg.inner) {
                            if (p != rg.boundary && model.pairLive(p)) {
                                unitPairs.pushBack(p);
                                unitRoles.pushBack(WarpKernelRole::INNER);
                            }
                        }
                    }
                    region.firstLine = uint32_t(kernel.lines.size());
                    for (size_t up = 0; up < unitPairs.size(); ++up) {
                        const int pi = unitPairs[up];
                        const CurvePair& pr = model.pairs[size_t(pi)];
                        const Curve& ca = model.curves[0][size_t(pr.curve[0])];
                        const Curve& cb = model.curves[1][size_t(pr.curve[1])];
                        const bool closed = ca.closed && cb.closed && ca.points.size() >= 3 && cb.points.size() >= 3;
                        wa.build(ca.points, closed, false);
                        wb.build(cb.points, false, false);
                        bool reverseB = false;
                        if (closed) {
                            wb.build(cb.points, true, false);
                            reverseB = (wa.area() > 0.0f) != (wb.area() > 0.0f);
                        }
                        wb.build(cb.points, closed, reverseB);
                        // 닻 → 두 곡선 위 호 길이(투영). A 호 길이 차례로 늘어놓고, B 도 같은 (순환) 차례인지 봄.
                        knotA.clear();
                        knotB.clear();
                        const size_t na = pr.anchors[0].size() < pr.anchors[1].size() ? pr.anchors[0].size() : pr.anchors[1].size();
                        for (size_t i = 0; i < na; ++i) {
                            const float sa = wa.project(pr.anchors[0][i], nullptr);
                            const float sb = wb.project(pr.anchors[1][i], nullptr);
                            size_t at = knotA.size();
                            while (at > 0 && knotA[at - 1] > sa) { --at; }
                            knotA.insert(knotA.data() + at, sa);
                            knotB.insert(knotB.data() + at, sb);
                        }
                        bool orderOk = true;
                        for (size_t i = 1; i < knotA.size(); ++i) {
                            if (closed) {
                                // 순환: 첫 닻에서 잰 B 거리가 늘어야 함.
                                float d0 = knotB[i - 1] - knotB[0], d1 = knotB[i] - knotB[0];
                                d0 = d0 < 0.0f ? d0 + wb.total : d0;
                                d1 = d1 < 0.0f ? d1 + wb.total : d1;
                                orderOk = orderOk && d1 > d0 && knotA[i] > knotA[i - 1];
                            }
                            else { orderOk = orderOk && knotB[i] > knotB[i - 1] && knotA[i] > knotA[i - 1]; }
                        }
                        if (!orderOk) {
                            bakeWarn += String("짝 p") + String::number(uint32_t(pi)).view() + " 닻 차례가 엇갈림(닻 무시). ";
                            knotA.clear();
                            knotB.clear();
                        }
                        // 구간 끝 목록: 열린 짝은 양 끝이 닻을 겸함(처음·끝), 닫힌 짝은 첫 닻에서 한 바퀴(닻 없으면 0 에서).
                        if (closed) {
                            if (knotA.empty()) {
                                knotA.pushBack(0.0f);
                                knotB.pushBack(0.0f);
                            }
                            const float a0 = knotA[0], b0 = knotB[0];
                            for (size_t i = 1; i < knotB.size(); ++i) { knotB[i] = knotB[i] < b0 ? knotB[i] + wb.total : knotB[i]; }
                            knotA.pushBack(a0 + wa.total);
                            knotB.pushBack(b0 + wb.total);
                        }
                        else {
                            knotA.insert(knotA.data(), 0.0f);
                            knotB.insert(knotB.data(), 0.0f);
                            knotA.pushBack(wa.total);
                            knotB.pushBack(wb.total);
                        }
                        // 구간마다 점 수 = 긴 쪽 길이 / PAIR_STEP(+1), 합이 PAIR_MAX_POINTS 를 넘으면 비례로 줄임.
                        const size_t segs = knotA.size() - 1;
                        float sumLen = 0.0f;
                        for (size_t g = 0; g < segs; ++g) {
                            const float la = knotA[g + 1] - knotA[g], lb = knotB[g + 1] - knotB[g];
                            sumLen += (la > lb ? la : lb) / PAIR_STEP + 1.0f;
                        }
                        const float scale = sumLen + 1.0f > float(PAIR_MAX_POINTS) ? float(PAIR_MAX_POINTS - 1) / sumLen : 1.0f;
                        WarpKernelLine line;
                        line.firstPoint = uint32_t(kernel.points.size() / 4);
                        line.closed = closed;
                        line.role = unitRoles[up];
                        line.pair = String("p") + String::number(uint32_t(pi)).view();
                        for (size_t g = 0; g < segs; ++g) {
                            const float la = knotA[g + 1] - knotA[g], lb = knotB[g + 1] - knotB[g];
                            uint32_t c = uint32_t(((la > lb ? la : lb) / PAIR_STEP + 1.0f) * scale);
                            c = c < 1 ? 1 : c;
                            for (uint32_t j = 0; j < c; ++j) {
                                const float f = float(j) / float(c);
                                const vec2 pa = wa.at(knotA[g] + la * f), pb = wb.at(knotB[g] + lb * f);
                                kernel.points.pushBack(pa.x);
                                kernel.points.pushBack(pa.y);
                                kernel.points.pushBack(pb.x);
                                kernel.points.pushBack(pb.y);
                            }
                        }
                        if (!closed) {
                            const vec2 pa = wa.at(wa.total), pb = wb.at(wb.total);
                            kernel.points.pushBack(pa.x);
                            kernel.points.pushBack(pa.y);
                            kernel.points.pushBack(pb.x);
                            kernel.points.pushBack(pb.y);
                        }
                        line.count = uint32_t(kernel.points.size() / 4) - line.firstPoint;
                        if (line.count < (closed ? 3u : 2u)) {
                            kernel.points.resize(size_t(line.firstPoint) * 4);
                            continue;
                        }
                        kernel.lines.pushBack(static_cast<WarpKernelLine&&>(line));
                        lineColor.pushBack(PALETTE[uint32_t(pi) % 8]);
                    }
                    if (isOuter && kernel.outerBorder) {
                        // 원본 테두리(1 픽셀 안) 귀퉁이끼리 짝.
                        WarpKernelLine line;
                        line.firstPoint = uint32_t(kernel.points.size() / 4);
                        line.count = 4;
                        line.closed = true;
                        line.role = WarpKernelRole::BORDER;
                        const float ax[4] = { 1.0f, float(image[0].width) - 1.0f, float(image[0].width) - 1.0f, 1.0f };
                        const float ay[4] = { 1.0f, 1.0f, float(image[0].height) - 1.0f, float(image[0].height) - 1.0f };
                        const float bx[4] = { 1.0f, float(image[1].width) - 1.0f, float(image[1].width) - 1.0f, 1.0f };
                        const float by[4] = { 1.0f, 1.0f, float(image[1].height) - 1.0f, float(image[1].height) - 1.0f };
                        for (int j = 0; j < 4; ++j) {
                            kernel.points.pushBack(ax[j]);
                            kernel.points.pushBack(ay[j]);
                            kernel.points.pushBack(bx[j]);
                            kernel.points.pushBack(by[j]);
                        }
                        kernel.lines.pushBack(static_cast<WarpKernelLine&&>(line));
                        lineColor.pushBack(COLOR_UNPAIRED);
                    }
                    region.lineCount = uint32_t(kernel.lines.size()) - region.firstLine;
                    if (isOuter) { kernel.outer = static_cast<WarpKernelRegion&&>(region); }
                    else { kernel.regions.pushBack(static_cast<WarpKernelRegion&&>(region)); }
                }
                // 굽힌 커널 → LineFill 입력: 키 둘(활성 키 = A·B), 사이 그림의 선 = lerp(A 점, B 점, t), 값 = (A 점, B 점).
                // 미리 보기는 WK4(영역마다 따로 풀고 z 로 덮기) 전까지 모든 단위의 선을 한 번에 풂 — 영역 경계는 영역·바깥에 두 번 들어감(값이 같아 무해).
                vertices.clear();
                lines.clear();
                for (uint32_t l = 0; l < kernel.lines.size(); ++l) {
                    const WarpKernelLine& kl = kernel.lines[l];
                    LineFillLine line;
                    line.first = uint32_t(vertices.size());
                    line.count = kl.count;
                    line.closed = kl.closed;
                    for (uint32_t i = 0; i < kl.count; ++i) {
                        const float* p = &kernel.points[size_t(kl.firstPoint + i) * 4];
                        LineFillVertex v;
                        v.x = p[0] + (p[2] - p[0]) * t;
                        v.y = p[1] + (p[3] - p[1]) * t;
                        v.value[0] = p[0];
                        v.value[1] = p[1];
                        v.value[2] = p[2];
                        v.value[3] = p[3];
                        vertices.pushBack(v);
                    }
                    lines.pushBack(line);
                }
                LineFillInput in;
                in.width = canvasWidth;
                in.height = canvasHeight;
                in.channels = 4;
                in.vertices = vertices.data();
                in.vertexCount = uint32_t(vertices.size());
                in.lines = lines.data();
                in.lineCount = uint32_t(lines.size());
                LineFillParams params;
                params.cycles = uint32_t(std::lround(cyclesSlider->value()));
                // 선이 없으면 장 = 기본값(그림 가운데를 가리킴).
                params.defaultValue[0] = 0.5f * float(image[0].width);
                params.defaultValue[1] = 0.5f * float(image[0].height);
                params.defaultValue[2] = 0.5f * float(image[1].width);
                params.defaultValue[3] = 0.5f * float(image[1].height);
                if (!fill.setInput(in, params)) {
                    LOGERROR("[linewarp] LineFill setInput", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    note = "채우기 입력 실패";
                    return;
                }
                LineWarpBlendInput wi;
                wi.field = fill.output();
                wi.width = canvasWidth;
                wi.height = canvasHeight;
                wi.a = image[0].texture;
                wi.b = image[1].texture;
                wi.format = TextureFormat::RGBA8_UNORM;   // 원본을 UNORM 으로 올려 그대로 보임(선형·sRGB 를 가리지 않음)
                const LineWarpBlendInput& old = warp.getInput();
                if (old.field.get() != wi.field.get() || old.a.get() != wi.a.get() || old.b.get() != wi.b.get() || old.width != wi.width || old.height != wi.height) {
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
                placeSprite(P_A, image[0].width, image[0].height, true);
                placeSprite(P_B, image[1].width, image[1].height, true);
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
                if (readPending || !fill.output()) { return; }
                readPending = true;
                readGeneration = generation;
                Graphics::readback(fill.output(), 0, uint64_t(canvasWidth) * canvasHeight * 16, onField, nullptr);
            }

            static void onField(const ReadbackResult& rr, void*) {
                LwApp* self = gApp;
                if (!self) { return; }
                self->readPending = false;
                const uint32_t w = self->canvasWidth, h = self->canvasHeight;
                const size_t n = size_t(w) * h;
                if (self->readGeneration != self->generation) { return; }   // 그새 바뀜: buildFill 이 다시 걸어 둠
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    LOGERROR("[linewarp] field readback", unsigned(rr.result), uint64_t(rr.size));
                    return;
                }
                const float* f = static_cast<const float*>(rr.data);
                const TimePoint tFold = TimePoint::now();
                // 사이 그림 상자 안만: lineWarpCountFolds 와 같은 식(앞 차분 det ≤ 0)으로 세고, 덮개는 A 빨강·B 파랑·둘 다 자주, 나머지 투명.
                const uint32_t bw = self->boxWidth, bh = self->boxHeight;
                self->foldsA = self->foldsB = 0;
                self->foldPixels.resize(n * 4);
                std::memset(self->foldPixels.data(), 0, n * 4);
                for (uint32_t y = 0; y + 1 < bh; ++y) for (uint32_t x = 0; x + 1 < bw; ++x) {
                    const float* c = f + (size_t(y) * w + x) * 4;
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
                    if (!fold[0] && !fold[1]) { continue; }
                    uint8_t* p = &self->foldPixels[(size_t(y) * w + x) * 4];
                    p[0] = fold[0] ? 255 : 40;
                    p[1] = 30;
                    p[2] = fold[1] ? 255 : 40;
                    p[3] = 170;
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
                    for (int c = 0; c < int(model.curves[s].size()); ++c) {
                        if (!model.curveLive(s, c)) { continue; }
                        const Curve& cv = model.curves[s][size_t(c)];
                        const int p = model.pairOf(s, c);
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
                        const uint32_t first = uint32_t(pts.size());
                        for (const vec2& q : cv.points) { pts.pushBack(vec2(q.x + o.x, q.y + o.y)); }
                        ranges.pushBack({ first, uint32_t(cv.points.size()), color, cv.closed, width });
                    }
                    // 닻: 네모(화면 ANCHOR_PX), 짝 색, 고른 닻은 흰색. 첫 두드림 자리(닻·현 모드)도 흰 네모.
                    const float h = ANCHOR_PX / (zoom > 0.0f ? zoom : 1.0f);
                    for (int p = 0; p < int(model.pairs.size()); ++p) {
                        if (!model.pairLive(p)) { continue; }
                        const Array<vec2>& an = model.pairs[size_t(p)].anchors[s];
                        for (int i = 0; i < int(an.size()); ++i) {
                            const uint32_t first = uint32_t(pts.size());
                            pts.pushBack(vec2(an[size_t(i)].x + o.x - h, an[size_t(i)].y + o.y - h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x + h, an[size_t(i)].y + o.y - h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x + h, an[size_t(i)].y + o.y + h));
                            pts.pushBack(vec2(an[size_t(i)].x + o.x - h, an[size_t(i)].y + o.y + h));
                            ranges.pushBack({ first, 4, (p == selPair && i == selAnchor) ? COLOR_SELECT : PALETTE[uint32_t(p) % 8], true, 2.0f });
                        }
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
                    if (check.keys.size() != 2) {
                        note = String("키가 셋 이상인 커널은 아직 못 엶(WK6): ") + name;
                        return;
                    }
                    const Json* curves = f.find("curves");
                    const Json* pairs = f.find("pairs");
                    const Json* regions = f.find("regions");
                    if (!curves || !curves->isArray() || !pairs || !pairs->isArray() || (regions && !regions->isArray())) {
                        note = String("커널 편집 몫이 없음(curves·pairs·regions): ") + name;
                        return;
                    }
                    // 곡선: 파일 차례대로 그 키의 칸에(조각은 원래 곡선 뒤에 있어야 함). curveSide·curveIndex = 파일 번호 → (칸, 모델 번호).
                    Array<int> curveSide, curveIndex;
                    for (size_t c = 0; c < curves->size(); ++c) {
                        const Json& cj = curves->at(c);
                        const Json* pts = cj.find("points");
                        const char* key = cj.value("key", "");
                        const int s = std::strcmp(key, check.keys[0].id.cStr()) == 0 ? 0 : (std::strcmp(key, check.keys[1].id.cStr()) == 0 ? 1 : -1);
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
                    // 짝: curves = [A 곡선 id, B 곡선 id], anchors = [[[ax, ay], [bx, by]]…].
                    for (size_t p = 0; p < pairs->size(); ++p) {
                        const Json& pj = pairs->at(p);
                        const Json* names = pj.find("curves");
                        if (!names || !names->isArray() || names->size() != 2) {
                            note = String("짝 꼴이 틀림(") + String::number(uint64_t(p)).view() + "): " + name;
                            return;
                        }
                        CurvePair cp;
                        for (int s = 0; s < 2; ++s) {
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
                            bool ok = aj.isArray() && aj.size() == 2;
                            for (size_t s = 0; ok && s < 2; ++s) {
                                const Json& xy = aj.at(s);
                                ok = xy.isArray() && xy.size() == 2 && xy.at(0).isNumber() && xy.at(1).isNumber();
                            }
                            if (!ok) {
                                note = String("닻 꼴이 틀림(짝 ") + String::number(uint64_t(p)).view() + "): " + name;
                                return;
                            }
                            for (size_t s = 0; s < 2; ++s) { cp.anchors[s].pushBack(vec2(aj.at(s).at(0).asFloat(), aj.at(s).at(1).asFloat())); }
                        }
                        got.pairs.pushBack(static_cast<CurvePair&&>(cp));
                    }
                    // 영역: boundary = 짝 id, inner = [짝 id…], z. 짝 id → 파일 번호(= 모델 번호).
                    for (size_t g = 0; regions && g < regions->size(); ++g) {
                        const Json& rj = regions->at(g);
                        const Json* inner = rj.find("inner");
                        Region rg;
                        rg.z = int(rj.value("z", int64_t(0)));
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
                    }
                    if (check.stale) { warn += "굽힌 몫이 편집 몫과 다름(다시 저장하면 맞춤). "; }
                    for (int s = 0; s < 2; ++s) {
                        const WarpKernelKey& key = check.keys[size_t(s)];
                        const bool sizeDiffers = key.width != image[s].width || key.height != image[s].height;
                        const bool hashDiffers = !key.hash.empty() && key.hash.view() != image[s].hash.view();
                        if (sizeDiffers || hashDiffers) {
                            warn += String(s == 0 ? "A" : "B") + " 그림이 커널과 다름(커널: " + key.image.view() + " " + String::number(key.width).view() + "x" +
                                    String::number(key.height).view() + "). ";
                        }
                    }
                }
                model.curves[0] = static_cast<Array<Curve>&&>(got.curves[0]);
                model.curves[1] = static_cast<Array<Curve>&&>(got.curves[1]);
                model.pairs = static_cast<Array<CurvePair>&&>(got.pairs);
                model.regions = static_cast<Array<Region>&&>(got.regions);
                pendSide = pendCurve = pendPair = -1;
                selPair = selAnchor = selRegion = -1;
                outerEnabled = outerOn;
                borderCheck->setChecked(border);
                fillDirty = true;
                note = String("커널 열림: ") + name;
                if (!warn.empty()) { note += String("\n") + warn.view(); }
                LOGWITH("[linewarp] kernel opened", name, "curves A", uint32_t(model.curves[0].size()), "B", uint32_t(model.curves[1].size()), "pairs",
                        uint32_t(model.pairs.size()), "regions", uint32_t(model.regions.size()), "warn", warn);
            }

            /// 편집 몫 + 굽힌 몫을 JSON 한 줄로 저장합니다. 저장 전에 곡선·현 끝·닻 좌표를 1/1000 px 로 반올림하고 다시 구워, 연 뒤 다시 구워도
            /// 같은 바이트가 나오게 합니다. 지운 곡선·짝·영역은 쓰지 않고, 나뉜 원래 곡선과 그 짝은 씁니다(합치면 되살아나게).
            void saveKernel() {
                for (int s = 0; s < 2; ++s) {
                    for (Curve& cv : model.curves[s]) {
                        for (vec2& p : cv.points) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                        for (vec2& p : cv.chord) {
                            p = vec2(float(double(std::llround(double(p.x) * 1000.0)) / 1000.0), float(double(std::llround(double(p.y) * 1000.0)) / 1000.0));
                        }
                    }
                }
                for (CurvePair& cp : model.pairs) {
                    for (int s = 0; s < 2; ++s) {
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
                for (int s = 0; s < 2; ++s) {
                    Json kj = Json::object();
                    kj["id"] = s == 0 ? "A" : "B";
                    kj["image"] = image[s].name.cStr();
                    kj["size"] = Json::array({ Json(image[s].width), Json(image[s].height) });
                    kj["hash"] = image[s].hash.cStr();
                    kj["offset"] = Json::array({ Json(0), Json(0) });
                    keys.pushBack(static_cast<Json&&>(kj));
                }
                f["keys"] = static_cast<Json&&>(keys);
                f["vt"] = Json::array();
                // 곡선 id: A 는 a<번호>, B 는 b<번호>, 현 조각은 <원래 id>#<조각>(조각은 원래 곡선보다 뒤 번호라 차례대로 셈).
                Array<String> cid[2];
                Json curves = Json::array();
                for (int s = 0; s < 2; ++s) {
                    for (int c = 0; c < int(model.curves[s].size()); ++c) {
                        const Curve& cv = model.curves[s][size_t(c)];
                        cid[s].pushBack(cv.splitOf >= 0 ? cid[s][size_t(cv.splitOf)] + "#" + String::number(uint32_t(cv.piece)).view()
                                                        : String(s == 0 ? "a" : "b") + String::number(uint32_t(c)).view());
                        if (cv.dead) { continue; }
                        Json cj = Json::object();
                        cj["id"] = cid[s][size_t(c)].cStr();
                        cj["key"] = s == 0 ? "A" : "B";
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
                        else { cj["source"] = Json{ { "hand", true } }; }
                        cj["ops"] = Json::array();
                        cj["closed"] = cv.closed;
                        Json pts = Json::array();
                        for (const vec2& p : cv.points) { pts.pushBack(Json::array({ Json(double(p.x)), Json(double(p.y)) })); }
                        cj["points"] = static_cast<Json&&>(pts);
                        curves.pushBack(static_cast<Json&&>(cj));
                    }
                }
                f["curves"] = static_cast<Json&&>(curves);
                // 짝: 지우지 않았고 두 곡선이 다 남은 것(나뉜 원래 곡선 포함). id = p<번호>.
                Array<uint8_t> written(model.pairs.size());
                Json pairs = Json::array();
                for (int i = 0; i < int(model.pairs.size()); ++i) {
                    const CurvePair& cp = model.pairs[size_t(i)];
                    written[size_t(i)] = !cp.dead && !model.curves[0][size_t(cp.curve[0])].dead && !model.curves[1][size_t(cp.curve[1])].dead;
                    if (!written[size_t(i)]) { continue; }
                    Json pj = Json::object();
                    pj["id"] = (String("p") + String::number(uint32_t(i)).view()).cStr();
                    pj["curves"] = Json::array({ Json(cid[0][size_t(cp.curve[0])].cStr()), Json(cid[1][size_t(cp.curve[1])].cStr()) });
                    pj["closed"] = model.curves[0][size_t(cp.curve[0])].closed && model.curves[1][size_t(cp.curve[1])].closed;
                    Json anchors = Json::array();
                    for (size_t k = 0; k < cp.anchors[0].size() && k < cp.anchors[1].size(); ++k) {
                        anchors.pushBack(Json::array({ Json::array({ Json(double(cp.anchors[0][k].x)), Json(double(cp.anchors[0][k].y)) }),
                                                       Json::array({ Json(double(cp.anchors[1][k].x)), Json(double(cp.anchors[1][k].y)) }) }));
                    }
                    pj["anchors"] = static_cast<Json&&>(anchors);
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
                    rj["blend"] = Json::object();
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
                f["outer"] = static_cast<Json&&>(outer);
                f["blend"] = Json::object();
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
                        lj["role"] = kl.role == WarpKernelRole::BORDER ? "border" : (kl.role == WarpKernelRole::BOUNDARY ? "boundary" : "inner");
                        lj["closed"] = kl.closed;
                        Json pts = Json::array();
                        for (uint32_t i = 0; i < kl.count; ++i) {
                            const float* p = &kernel.points[size_t(kl.firstPoint + i) * 4];
                            Json pt = Json::array();
                            for (int c = 0; c < 4; ++c) { pt.pushBack(Json(double(std::llround(double(p[c]) * 1000.0)) / 1000.0)); }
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
                    const float worldH = float(canvasHeight > image[0].height ? (canvasHeight > image[1].height ? canvasHeight : image[1].height) : image[0].height);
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
                    if (l.x >= 0 && l.y >= 0 && l.x <= float(image[s].width) && l.y <= float(image[s].height)) {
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
                if (s < 0) { return false; }
                liveSide = s;
                pressLocal = local;
                pressMoved = false;
                dragging = false;
                if (mode == Mode::DRAW) {
                    live.points.clear();
                    live.closed = false;
                    live.points.pushBack(local);
                }
                else if (mode == Mode::ANCHOR) {
                    // 이 칸의 닻 가운데 PICK_PX 안에서 가장 가까운 것.
                    float best = PICK_PX / zoom;
                    int bp = -1, ba = -1;
                    for (int p = 0; p < int(model.pairs.size()); ++p) {
                        if (!model.pairLive(p)) { continue; }
                        const Array<vec2>& an = model.pairs[size_t(p)].anchors[s];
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
                local.x = local.x < 0 ? 0 : (local.x > float(image[liveSide].width) ? float(image[liveSide].width) : local.x);
                local.y = local.y < 0 ? 0 : (local.y > float(image[liveSide].height) ? float(image[liveSide].height) : local.y);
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
                else if (mode == Mode::ANCHOR && dragging && pressMoved && model.pairLive(selPair)) {
                    const Curve& cv = model.curves[liveSide][size_t(model.pairs[size_t(selPair)].curve[liveSide])];
                    ArcWalk w;
                    w.build(cv.points, cv.closed, false);
                    const vec2 q = w.at(w.project(local, nullptr));
                    Array<vec2>& an = model.pairs[size_t(selPair)].anchors[liveSide];
                    if (selAnchor >= 0 && selAnchor < int(an.size()) && (an[size_t(selAnchor)].x != q.x || an[size_t(selAnchor)].y != q.y)) {
                        an[size_t(selAnchor)] = q;
                        overlayDirty = true;
                    }
                }
            }

            /// 누름을 끝냅니다. keep 이 아니면(두 손가락 등) 버림. 그리기: 점이 둘 이상이면 곡선으로 넣고(끝이 처음과 CLOSE_PX 안이면 닫힘)
            /// 반대쪽의 짝 없는 첫 곡선과 짝. 다른 모드: 움직이지 않고 뗐으면 두드림(모드 머리말 「Mode」).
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
                        model.curves[s].pushBack(static_cast<Curve&&>(live));
                        live = Curve();
                        const int c = int(model.curves[s].size()) - 1;
                        for (int o = 0; o < int(model.curves[1 - s].size()); ++o) {
                            if (!model.curveLive(1 - s, o) || model.pairOf(1 - s, o) >= 0) { continue; }
                            CurvePair p;
                            p.curve[s] = c;
                            p.curve[1 - s] = o;
                            model.pairs.pushBack(static_cast<CurvePair&&>(p));
                            break;
                        }
                        fillDirty = true;
                    }
                    live.points.clear();
                    return;
                }
                if (mode == Mode::ANCHOR && dragging) {
                    dragging = false;
                    if (pressMoved) { fillDirty = true; }
                    return;
                }
                if (!keep || pressMoved) { return; }
                // 두드림.
                const vec2 q = pressLocal;
                float at = 0.0f;
                const int c = model.pick(s, q, PICK_PX / zoom, &at);
                if (mode == Mode::PAIR) {
                    if (c < 0) { pendSide = pendCurve = -1; return; }
                    if (pendSide < 0 || pendSide == s) {
                        pendSide = s;
                        pendCurve = c;
                        return;
                    }
                    // 두 곡선이 쓰던 짝은 죽이고 새 짝. 둘 다 현 조각이면 현 끝을 닻으로(첫 두드림 끝 ↔ 첫 두드림 끝).
                    const int a = pendSide == 0 ? pendCurve : c, b = pendSide == 0 ? c : pendCurve;
                    for (int i = 0; i < int(model.pairs.size()); ++i) {
                        if (model.pairs[size_t(i)].curve[0] == a || model.pairs[size_t(i)].curve[1] == b) { model.pairs[size_t(i)].dead = true; }
                    }
                    CurvePair p;
                    p.curve[0] = a;
                    p.curve[1] = b;
                    const Curve& ca = model.curves[0][size_t(a)];
                    const Curve& cb = model.curves[1][size_t(b)];
                    if (ca.splitOf >= 0 && cb.splitOf >= 0) {
                        for (int e = 0; e < 2; ++e) {
                            p.anchors[0].pushBack(ca.chord[e]);
                            p.anchors[1].pushBack(cb.chord[e]);
                        }
                    }
                    model.pairs.pushBack(static_cast<CurvePair&&>(p));
                    pendSide = pendCurve = -1;
                    fillDirty = true;
                }
                else if (mode == Mode::ANCHOR) {
                    selPair = selAnchor = -1;
                    const int p = c >= 0 ? model.pairOf(s, c) : -1;
                    if (p < 0) {
                        pendSide = pendPair = -1;
                        if (c >= 0) { note = "짝 없는 곡선에는 닻을 못 둠"; }
                        return;
                    }
                    const Curve& cv = model.curves[s][size_t(c)];
                    ArcWalk w;
                    w.build(cv.points, cv.closed, false);
                    const vec2 point = w.at(at);
                    if (pendPair == p && pendSide == 1 - s) {
                        model.pairs[size_t(p)].anchors[pendSide].pushBack(pendPoint);
                        model.pairs[size_t(p)].anchors[s].pushBack(point);
                        selPair = p;
                        selAnchor = int(model.pairs[size_t(p)].anchors[s].size()) - 1;
                        pendSide = pendPair = -1;
                        fillDirty = true;
                        return;
                    }
                    pendSide = s;
                    pendPair = p;
                    pendPoint = point;
                }
                else if (mode == Mode::CHORD) {
                    if (c < 0 || !model.curves[s][size_t(c)].closed) { pendSide = pendCurve = -1; return; }
                    const Curve& cv = model.curves[s][size_t(c)];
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
                            for (int i = 0; i < int(model.pairs.size()); ++i) {
                                CurvePair& pp = model.pairs[size_t(i)];
                                if (pp.dead || model.curves[s][size_t(pp.curve[s])].splitOf != parent) { continue; }
                                const int other = model.curves[1 - s][size_t(pp.curve[1 - s])].splitOf;
                                for (int j = 0; j < int(model.pairs.size()); ++j) {
                                    CurvePair& pq = model.pairs[size_t(j)];
                                    if (pq.dead || pq.curve[s] != parent || (pq.curve[1 - s] != other && pq.curve[1 - s] != pp.curve[1 - s])) { continue; }
                                    for (size_t k = 0; k < pp.anchors[0].size() && k < pp.anchors[1].size(); ++k) {
                                        pq.anchors[0].pushBack(pp.anchors[0][k]);
                                        pq.anchors[1].pushBack(pp.anchors[1][k]);
                                    }
                                    break;
                                }
                                pp.dead = true;
                            }
                            model.merge(s, c);
                            fillDirty = true;
                            return;
                        }
                    }
                    if (pendSide == s && pendCurve == c) {
                        if (!model.split(s, c, pendS, at)) {
                            note = "현이 너무 짧음";
                            pendSide = pendCurve = -1;
                            return;
                        }
                        pendSide = pendCurve = -1;
                        // 원래 곡선의 짝 상대도 이미 나뉘었으면 조각끼리 짝(조각 k ↔ 조각 k, 현 끝이 닻).
                        const int n = int(model.curves[s].size());
                        for (int i = 0; i < int(model.pairs.size()); ++i) {
                            const CurvePair& pp = model.pairs[size_t(i)];
                            if (pp.dead || pp.curve[s] != c) { continue; }
                            const int o = pp.curve[1 - s];
                            int piece[2] = { -1, -1 };
                            for (int k = 0; k < int(model.curves[1 - s].size()); ++k) {
                                const Curve& ck = model.curves[1 - s][size_t(k)];
                                if (!ck.dead && ck.splitOf == o) { piece[ck.piece] = k; }
                            }
                            if (piece[0] < 0 || piece[1] < 0) { continue; }
                            for (int k = 0; k < 2; ++k) {
                                CurvePair np;
                                np.curve[s] = n - 2 + k;
                                np.curve[1 - s] = piece[k];
                                for (int e = 0; e < 2; ++e) {
                                    np.anchors[s].pushBack(model.curves[s][size_t(n - 2 + k)].chord[e]);
                                    np.anchors[1 - s].pushBack(model.curves[1 - s][size_t(piece[k])].chord[e]);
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
                else if (mode == Mode::REGION) {
                    const int p = c >= 0 ? model.pairOf(s, c) : -1;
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
                static const char* const modeNames[5] = { "그리기", "짝(A 곡선·B 곡선 두드림)", "닻(끌기·한쪽 두드리고 반대쪽 두드림)", "현(닫힌 곡선 위 두 점·현 두드리면 합침)",
                                                          "영역(닫힌 짝 두드림·고른 뒤 짝 두드려 안쪽 넣고 빼기)" };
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
                        if (readFile(path.cStr(), &bytes)) { loadImage(s, bytes.data(), bytes.size(), baseName(path.cStr())); }
                        else { LOGERROR("[linewarp] cannot read dropped", path); }
                    }
                }
                // 배치: 세로가 길면 조절 판을 위로(벡터 트레이스 앱과 같은 꼴). UI 배율은 짧은 변 UI_SHORT_SIDE 픽셀마다 1(1 ~ 4, 0.25 단위로 내림) —
                // android 는 손가락·눈 거리라 400(벡터 트레이스 앱과 같은 값), PC·웹은 600.
                {
                    const bool tall = ph > pw;
                    if (!portraitKnown || tall != portrait) {
                        portrait = tall;
                        portraitKnown = true;
                        mainPanel->setProperty("layout", tall ? "column" : "row");
                        side->setProperty("width", tall ? "fill" : "300");
                        side->setProperty("height", tall ? "fit" : "fill");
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
                if (overlayZoom != zoom) { overlayDirty = true; }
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
