#ifndef YR_LIGHT2D_H_
#define YR_LIGHT2D_H_

// 2D 높이 라이팅(spec-32 HL)의 광원·조명 패스입니다. 2D 빌트인(yr_sprite.h)의 LIT 머티리얼이 G 버퍼에 쓴 것을 Lighting2D 가 읽어
// 빛을 셉니다. 그림자는 다음 단계(HLb~)이고 지금은 확산(Lambert)·정반사(GGX)·환경광만입니다.
//
//   좌표    2D 씬과 같습니다(x 오른쪽, y 아래, 1 단위 = 패스의 논리 픽셀). 높이 z 는 화면 쪽(보는 사람 쪽)이 + 이고 같은 월드 단위입니다.
//           정사영 탑다운이라(축 3) 화면 픽셀 = 월드 xy 한 점이고, 시선은 (0, 0, 1) 로 고정합니다.
//   광원    SceneLight2D<Source>(yr_scene.h — 씬 등록과 같은 자리)를 Scene2D::addLight 로 등록합니다. 자리는 출처 전역 행렬의 이동, 2D 방향(스폿·방향광)은 +X 축입니다.
//           - 점광: 자리(x, y)·높이(setHeight)에서 범위(setRange, xy 거리)까지. 감쇠 (1 − (d/범위)⁴)², 역제곱은 없습니다(픽셀 좌표라
//             세기가 곧 광원 자리의 밝기).
//           - 스폿: 점광에 xy 평면의 각도 가림을 곱합니다(안쪽·바깥 반각, setSpotAngles).
//           - 방향광: 위치·범위를 보지 않고 늘 보입니다. 빛은 2D 방향 쪽으로 나아가며 고도각(setElevation, 바닥에서 잰 각)으로 내려옵니다.
//           보기(View2D)가 컬링합니다: 점·스폿은 원(자리, 범위)이 컬링 사각형(G 버퍼 여유 띠 포함)에 닿으면 보입니다.
//   G 버퍼  LIT 머티리얼이 SpritePipeline::gbuffer() 종류에 씁니다(칸 셋, 결정 기록 spec-32 HLa 갈래 4):
//             0  알베도 RGBA8(sRGB 포맷 권장 — 선형 값이 담김). a = 1 이 빛 받는 픽셀, 0 이면 지운 값(배경)을 그대로 냅니다.
//             1  법선·높이 RGBA16_FLOAT: x·y = 월드 법선 x·y(z 는 복원), z = 높이, w = 1 이면 법선 텍스처 값, 0 이면 높이 기울기로 유도.
//             2  스페큘러 RG8: r = 거칠기, g = 세기(수직 반사율 F0, 3D 비금속의 0.04 와 같은 뜻).
//           G 버퍼 노드는 화면보다 사방 margin(View2D::setHeightMargin) 넓게 만듭니다: 한 변 = 화면 + 2 × round(화면 × margin).
//           View2D 는 그 노드의 크기 s 에서 화면 원점을 round(s × margin / (1 + 2 × margin)) 픽셀 안쪽에 두고, Lighting2D 는 G 버퍼
//           텍스처 크기로 같은 값을 셉니다(그래서 둘이 늘 맞음). 지우기 값은 알베도 a = 0, 법선·높이 0.
//   조명    Lighting2D 가 화면 크기 누적(HDR) 노드에 전체 화면 삼각형 하나로 씁니다(덮어씀). 픽셀 값 = 알베도 × 환경광 +
//           Σ 빛 (알베도 × (1 − F) + π × GGX 정반사) × 들어온 값 × N·L. 세기 1 의 빛이 법선 쪽에서 오면 알베도 그대로입니다.
//           빛 목록: 저장 버퍼가 있는 백엔드(vulkan·d3d12·d3d11·gl·webgpu)는 화면 16×16 타일마다 닿는 점·스폿 번호 목록(CPU 가 만듦,
//           detail::LightTiles2D)을 돕니다. GLES3·WebGL2 는 목록 없이 보이는 빛 LIGHT2D_UNIFORM_MAX 개까지를(넘치면 중요도
//           세기 × 색 최댓값 × 범위² 순으로 자름, 방향광 먼저) 픽셀마다 모두 돌며 원 밖은 건너뜁니다(spec-32 HLa 갈래 5).
//   그림자  setShadowMode(Shadow2DMode::REFERENCE)(HLb): 그림자를 드리우는 빛(setCastShadow)마다 광원 원판(setSourceRadius — 점·스폿 반지름,
//           방향광 각반지름)의 Vogel 표본 N 개로 픽셀에서 표본점까지 높이장을 걸음 s 텍셀로 더듬어 가리지 않은 비율을 그 빛의 확산·정반사에
//           곱합니다(셰이더 shadow2d_reference.glsl, 같은 식의 CPU 판 tests/gpu/hl_shadow_cpu.h). G 버퍼 띠 밖은 안 가림으로 봅니다.
//           setShadowMode(Shadow2DMode::HORIZON)(HLc, spec-32 축 4·5·7·8): 그림자를 드리우는 점·스폿마다 광원 중심 극좌표 아틀라스(줄 = 각도
//           2π·화면 반경 — 스폿은 바깥 각 범위만, 칸 = 거리 반 화면 픽셀 — 줄당 8192 상한, 짝수. 줄·칸은 G 버퍼(띠 포함)가 보이는 각·거리 구간에만 둠 — 앱 요청 E41)를 저장 버퍼(칸 setShadowBudget 개, 칸마다 반정밀도
//           둘 = 4 B)에 빛 차례로 이어 붙여 배정하고(예산을 넘으면 공통 배율로 해상도를 낮추고 최소로도 넘치면 중요도 낮은 빛부터 그림자만 끔 — detail::ShadowAtlas2D::allocate·shadowScale·shadowDroppedCount, HLe), 누적 compute 노드(shadow2d_scan.comp, 작업
//           그룹 = 줄)가 줄마다 가림체 후보(표본이 든 텍셀의 높이와 그 텍셀을 빠져나가는 거리)의 기울기 누적 최솟값을 낸 가림체 높이 H_b 와
//           거리 r_b 를 씁니다.
//           방향광(HLf, 축 4 "회전 격자"): 빛이 나아가는 2D 방향 d 를 따라 G 버퍼 사각을 감싸는 격자(줄 = d 에 수직 간격 1 G 버퍼 픽셀,
//           칸 = d 를 따라 반 픽셀 — 배율 1)를 아틀라스 뒤쪽 방향광 예산(setDirectionalShadowBudget, 그림자 방향광끼리 같게 나눔)에 두고, 넘치면
//           두 간격을 같은 배율로 넓힙니다(directionalShadowScale, 기본 2M 칸이면 1080p 에서 약 2.6). 같은 누적 노드가 줄마다 (H + k·s)(k = 고도각 tan, s = 줄 시작에서 잰 거리)의
//           누적 최댓값을 낸 가림체 (H_b, s_b) 를 쓰고 — 칸에는 s_b 를 그 칸의 거리에서 뺀 값으로 둬 반정밀도 오차가 가림체까지 거리에 비례 —
//           화면은 픽셀에서 본 지평선 각과 고도각을 각반지름으로 smoothstep 합니다. 줄이 1024 칸보다 길면 작업 그룹이 1024 칸씩 이어 받습니다.
//           화면은 2 줄 × 2 칸을 읽어 각각 픽셀에서 본 지평선 각과 광원 각의 차를 겉보기 반지름으로 smoothstep 한 뒤 쌍선형으로 섞습니다
//           (shadow2d_horizon.glsl).
//           누적 노드는 setGBufferNode 의 노드와 이것 뒤, 타깃 노드 앞에서 돕니다.
//           fragment 길(HLd, Horizon2DPath::FRAGMENT — GLES·WebGL 은 늘, 데스크톱은 강제할 때): 아틀라스는 RGBA16F 2048 폭 텍스처 두 장(칸 c 의
//           텍셀 (c & 2047, c >> 11), 값 (v, r_b 상위, H_b, r_b 나머지) — 방향광은 (없음 표시, s_b 상위, H_b, s_b 나머지), 칸 배치는 compute 길과 같음)이고, 누적 노드 뒤에 표본 노드 하나 + 걸음 노드 열이
//           사슬로 이어져(걸음 k 는 2^k 앞 칸과 비교, 가장 긴 줄의 log₂ 걸음만 그리고 나머지는 빈 패스) 타깃 노드 앞에서 돕니다. v 도 반정밀도라
//           compute 길과 고르기가 아주 가끔 다를 수 있습니다(축 7 — 둘 다 기준 판 대비 허용 차 안). 빛 번호 LIGHT2D_UNIFORM_MAX 이상은 안 가림.
//   잇기    pipe.create();                                  // SpritePipeline
//           view.addTarget(&gbufferNode, 0, &pipe.gbuffer(), 1);       // 화면 + 띠 크기, 첨부 셋
//           lighting.create();  lighting.setView(&view);
//           lighting.setSources(albedo, normalHeight, specular);       // G 버퍼 노드의 첨부 텍스처
//           lighting.setTarget(&hdrNode, 0);                           // 화면 크기, gbufferNode 를 선행으로
//           view.addTarget(&overlayNode, 0, &pipe.pass(), 1);          // 반투명·빛 안 받는 것은 그 위에(누적 LOAD)
//   스레드  전부 tick 스레드(record 는 기록 콜백).
//   빌드    옵션 YERM_LIGHT2D(코드 정의 YR_LIGHT2D, 기본 ON)를 끄면 Lighting2D 를 짓지 않아 부르는 코드는 링크되지 않고, LIT 머티리얼은
//           만들 수 없습니다(코드는 false + 경고, .yrmat2d 는 NOT_BUILT). 광원 등록(SceneLight2D)과 장 부품 값은 그대로 받습니다.

#include "yr_scene.h"
#include "../core/yr_array.h"
#include "../core/yr_device_lost.h"
#include "../core/yr_unique_ptr.h"

#include <cstdint>

namespace yr {
    /// Lighting2D 의 그림자(spec-32 HLb~, 머리말 "그림자").
    enum class Shadow2DMode : uint8_t {
        /// 그림자 없음(빛은 가리지 않음).
        NONE,
        /// 기준 판: 픽셀마다 광원 원판 표본까지 높이장을 촘촘히 더듬음(시험·디버그 전용 — 느림, setReferenceQuality).
        REFERENCE,
        /// 주 경로(HLc·HLd): 점·스폿마다 극좌표 누적 최솟값(지평선), 방향광마다 회전 격자 누적 최댓값(HLf)을 만들고 화면은 읽기 넷으로
        /// 비교(머리말 "그림자"). 누적 길은 setHorizonPath.
        HORIZON,
    };

    /// HORIZON 의 누적 길(spec-32 HLd, 머리말 "그림자").
    enum class Horizon2DPath : uint8_t {
        /// compute 가 있으면 COMPUTE, 없으면(GLES·WebGL) FRAGMENT.
        AUTO,
        /// 저장 버퍼 아틀라스 + compute 디스패치 한 번(shadow2d_scan.comp).
        COMPUTE,
        /// RGBA16F 텍스처 아틀라스 ping-pong(표본 패스 + log₂(가장 긴 줄) 걸음 — shadow2d_seed.frag·shadow2d_step.frag). 데스크톱에서도 고를 수 있음(시험).
        FRAGMENT,
    };

    /// GLES3·WebGL2 판에서 빛 UBO 에 담는 빛 수의 상한(64B × 256 = 16 KB, 보장 최소 크기). 머리말 "조명".
    constexpr uint32_t LIGHT2D_UNIFORM_MAX = 256;

    namespace detail {
        /// 화면 타일 광원 목록(CPU). 원(타일 격자 픽셀 좌표의 중심·반지름)들을 받아 타일마다 닿는 원 번호 목록을 만듭니다.
        /// 출력은 단어 배열 하나: [타일 표: 타일마다 (목록 안 시작, 개수)] [번호 목록]. 타일 번호 = 행 × 열 수 + 열, 목록은 원 번호 오름차순.
        /// 보수적입니다(원의 감싸는 사각과 겹치는 타일 중 원과 타일 사각의 최단 거리 ≤ 반지름인 것). 한 객체를 동시에 쓰지 않으면 어느 스레드에서나.
        class LightTiles2D {
        public:
            /// 원 하나: 중심 (x, y)·반지름 r(픽셀). r 이 유한하지 않거나 음수면 어느 타일에도 넣지 않습니다.
            struct Circle { float x, y, r; };
            /// 격자: 타일 한 변 tile 픽셀, 열·행 수. out 에 타일 표 + 목록을 덮어쓰고 단어 수를 돌려줍니다. 열·행이 0 이면 빈 표.
            uint32_t build(const Circle* circles, uint32_t count, uint32_t tile, uint32_t columns, uint32_t rows, Array<uint32_t>* out);

        private:
            Array<uint32_t> counts;
            Array<uint32_t> pairs;   // (타일, 원) 쌍
        };

        /// 그림자 아틀라스 배분(spec-32 HLe, 축 5 — 머리말 "그림자"). 그래픽스 없는 순수 함수입니다.
        ///   1. 원 해상도(계수 1)의 칸 합이 예산 이하면 그대로(배율 1).
        ///   2. 빛마다 최소(각도 줄 min(minAngles, 원 줄)·거리 칸 min(minDists, 원 칸))로도 넘치면 중요도 낮은 빛부터(같으면 뒤 차례부터) 끕니다.
        ///   3. 남은 빛에 같은 배율 s(줄·칸 각각 ceil(원 × s), 최소 아래로는 안 내림, 칸은 짝수로 올림)를 주되 합이 예산 이하인 가장 큰 s
        ///      (이분 탐색 32 번)를 고릅니다.
        /// out[i] 은 빛 i 의 (줄, 칸), 끈 빛은 (0, 0). 돌려주는 값은 s(끈 빛뿐이거나 빛이 없으면 1). 결정적입니다(같은 입력이면 같은 출력).
        class ShadowAtlas2D {
        public:
            struct Request { uint32_t angles, dists; float importance; };
            struct Result { uint32_t angles, dists; };
            static float allocate(const Request* in, uint32_t count, uint32_t budget, uint32_t minAngles, uint32_t minDists, Result* out);
        };
    }

    /// 2D 조명 패스(머리말 "조명"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다. 보기(setView)를 선행으로 걸어 보기 갱신 뒤에 빛 목록을 올립니다.
    class Lighting2D final : ExecGraph, public PassRecorder, DeviceListener {
    public:
        Lighting2D();
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~Lighting2D() override;
        Lighting2D(const Lighting2D&) = delete;
        Lighting2D& operator=(const Lighting2D&) = delete;

        /// 셰이더·샘플러·버퍼를 만듭니다(저장 버퍼가 있으면 타일 판). 이미 만들었으면 true. 실패하면 그대로 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(vertexShader); }

        /// 빛·카메라·여유 띠를 읽을 보기. 보기를 이것의 선행으로 겁니다. nullptr 이면 풉니다(그리지 않음). 보기가 이것보다 오래 살아야 합니다.
        void setView(View2D* view);
        /// 그릴 노드(화면 크기 누적, 색 0 하나). 노드의 기록 콜백을 이것으로 하고 key 자리 선행에 이것을 겁니다. 있던 타깃은 먼저 풉니다.
        /// nullptr·다른 기록 콜백은 알린 뒤 false.
        bool setTarget(PassGraph* node, int key);
        /// 읽을 G 버퍼 텍스처(머리말 "G 버퍼" 의 첨부 0·1·2, 같은 크기). 만들기 전·빈 핸들·크기가 다름은 알린 뒤 false,
        /// 세트를 만들지 못하면 false(이전 그대로). G 버퍼 노드를 다시 만들면 다시 부릅니다.
        bool setSources(const Texture& albedo, const Texture& normalHeight, const Texture& specular);
        /// G 버퍼를 그리는 노드(HLc): 안의 누적 compute 노드가 이 노드와 Lighting2D 를 선행으로 걸고, 타깃 노드는 누적 노드를 선행으로 겁니다.
        /// HORIZON 이 아니면 순서만 잇고 디스패치하지 않습니다. nullptr 이면 풉니다.
        void setGBufferNode(PassGraph* node);
        /// setTarget 이 한 것을 풉니다(노드가 살아 있고 아직 이것이 선행일 때만 노드를 만짐).
        void clearTarget();
        /// 환경광(선형 RGB, 알베도에 곱함). 성분이 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 (0, 0, 0).
        bool setAmbient(const vec3& c);
        const vec3& getAmbient() const noexcept { return ambient; }

        /// 그림자 모드(머리말 "그림자"). 열거형 밖은 알린 뒤 false(그대로). 만들기 전이면 기억했다가 create 때 반영합니다. 기본 NONE.
        bool setShadowMode(Shadow2DMode mode);
        Shadow2DMode getShadowMode() const noexcept { return shadowMode; }
        /// 기준 판 품질: 원판 표본 수(1~256)와 걸음(G 버퍼 텍셀, 0.25~8). 범위 밖은 알린 뒤 false. 기본 32·1.
        bool setReferenceQuality(uint32_t samples = 32, float stepTexels = 1.0f);
        uint32_t getReferenceSamples() const noexcept { return referenceSamples; }
        float getReferenceStep() const noexcept { return referenceStep; }
        /// HORIZON 의 누적 길(머리말 "그림자"). COMPUTE 를 못 하는 백엔드에서 COMPUTE 는 조용히 false, 열거형 밖은 알린 뒤 false(그대로).
        /// 다음 갱신부터 반영합니다. 기본 AUTO.
        bool setHorizonPath(Horizon2DPath path);
        Horizon2DPath getHorizonPath() const noexcept { return horizonPath; }
        /// 주 경로 아틀라스 칸 수(예산 B, 칸당 4 B — fragment 길은 8 B, 짝수로 올림, 1024 ~ 2^26). 범위 밖은 알린 뒤 false. 다음 갱신에 버퍼를 다시 만듭니다.
        /// 기본 2048 × 1024(8 MB).
        bool setShadowBudget(uint32_t cells = 2048u * 1024u);
        uint32_t getShadowBudget() const noexcept { return shadowBudget; }
        /// 마지막 갱신에서 아틀라스 자리가 모자라 그림자를 끈 빛 수(HORIZON).
        uint32_t shadowDroppedCount() const noexcept { return shadowDropped; }
        /// 예산 배분의 빛마다 최소 해상도(HLe, 머리말 "그림자"): 각도 줄 1 이상·거리 칸 2~8192(짝수로 올림). 범위 밖은 알린 뒤 false. 기본 64·32.
        bool setShadowMinResolution(uint32_t angles = 64, uint32_t dists = 32);
        /// 마지막 갱신의 배분 배율(1 이면 원 해상도 = 거리 칸 반 화면 픽셀, detail::ShadowAtlas2D::allocate). 줄당 칸 상한에 걸려도 1 보다 작아집니다.
        float shadowScale() const noexcept { return lastScale; }
        /// 방향광 회전 격자의 예산(HLf, 머리말 "그림자"): 아틀라스 뒤쪽 칸 수, 그림자 방향광끼리 같게 나눔(짝수로 올림, 1024 ~ 2^26).
        /// 범위 밖은 알린 뒤 false. 다음 갱신에 버퍼를 다시 만듭니다. 기본 2048 × 1024(예산 B 기본과 합 4M 칸 — fragment 길 텍스처 높이 2048,
        /// GLES 보장 최소. HLg 결정).
        bool setDirectionalShadowBudget(uint32_t cells = 2048u * 1024u);
        uint32_t getDirectionalShadowBudget() const noexcept { return directionalBudget; }
        /// 마지막 갱신의 방향광 격자 간격 배율(1 = 길 0.5·옆 1 G 버퍼 픽셀, 예산이 모자라면 더 큼 — 방향광이 여럿이면 가장 큰 값).
        float directionalShadowScale() const noexcept { return lastDirectionalScale; }

        /// 마지막 갱신에서 빛 목록에 넣은 빛 수와, GLES 판 상한으로 잘라 버린 빛 수(디버그 통계).
        uint32_t lightCount() const noexcept { return listed; }
        uint32_t droppedLightCount() const noexcept { return dropped; }

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        /// 디바이스를 잃으면(spec-62) 쥔 GPU 자원을 모두 놓고, 되살아나면 앱의 onDeviceRestored(우선순위 0) 앞에 create 를 다시 합니다. 빛·모드·예산은
        /// 그대로입니다. G 버퍼는 앱의 것이라, 앱이 그 노드를 다시 만든 뒤 setSources 를 다시 부를 때까지 그리지 않습니다.
        void onDeviceLost() override;
        void onDeviceRestored() override;
        bool recreate = false;              // 잃을 때 만들어져 있었음
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;   // 비었으면 실패 기록
        };
        /// 누적 compute 노드의 기록 콜백.
        struct ScanRecorder final : ComputeRecorder {
            Lighting2D* owner = nullptr;
            void record(ComputePass& pass) override;
        };
        /// fragment 길 노드 하나(0 = 표본, k ≥ 1 = 걸음 2^(k−1))의 기록 콜백.
        struct FragmentRecorder final : PassRecorder {
            Lighting2D* owner = nullptr;
            uint32_t index = 0;
            void record(RenderPass& pass) override;
        };
        static constexpr uint32_t FRAGMENT_STEPS = 13;   // log₂ 8192(방향광 줄 상한)
        void recordFragment(RenderPass& pass, uint32_t index);
        /// fragment 길 자원(타깃 두 장·노드 사슬·셰이더 세트)을 지금 예산·원본으로 맞춥니다.
        bool prepareFragment();
        /// 지금 쓸 조각 셰이더 번호(0 NONE, 1 REFERENCE, 2 HORIZON compute, 3 HORIZON 텍스처).
        uint32_t shaderIndex() const noexcept;
        /// 타깃 노드의 선행을 지금 길의 사슬 끝으로 다시 겁니다.
        void wire();
        bool fragmentPath() const noexcept;
        /// 광원 하나의 누적 디스패치(push 꼴 그대로 — shadow2d_scan.comp).
        struct ScanJob {
            vec4 cells, light, angle, view, offset;
            uint32_t rows;
        };
        void recordScan(ComputePass& pass);
        /// HORIZON 자원(아틀라스·누적 셰이더·세트)을 지금 예산·원본으로 맞춥니다.
        bool prepareHorizon();
        /// 보기 갱신 뒤: 빛을 모아 버퍼에 올리고 타깃 배치의 파이프라인을 준비합니다.
        void execute() override;
        /// 지금 모드의 조각 셰이더로 세트·파이프라인을 다시 잡습니다(모드를 바꿀 때).
        bool useShader();

        Array<Cached> cache;
        Array<SceneLightData2D> gathered;   // 이번 빛(방향광 먼저)
        Array<float> importance;
        Array<uint32_t> order;
        Array<detail::LightTiles2D::Circle> circles;
        Array<uint32_t> words;              // 타일 판 저장 버퍼 내용
        detail::LightTiles2D tiles;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;        // 지금 모드의 것
        ShaderModule fragmentShaders[4];    // NONE, REFERENCE, HORIZON(compute 아틀라스), HORIZON(텍스처 아틀라스)
        UniformBuffer params;
        UniformBuffer lightBuffer;          // GLES 판
        StorageBuffer storage;              // 타일 판
        uint32_t storageCapacity = 0;       // 단어
        ShaderResourceSet sourceSet;        // 세트 0
        ShaderResourceSet lightSet;         // 세트 1
        Sampler nearest;
        Texture sources[3];
        ScanRecorder scanRecorder;
        ComputeGraph scanNode;              // 누적(HLc)
        PassGraph* gbufferNode = nullptr;
        ShaderModule scanShader;
        ComputePipeline scanPipeline;
        StorageBuffer atlas;                // 칸마다 packHalf2x16(H_b, r_b)
        uint32_t atlasCells = 0;            // atlas 를 만든 예산
        ShaderResourceSet scanSet;          // 누적 세트 0
        ShaderResourceSet atlasSet;         // 조명 세트 2
        Texture scanSource;                 // scanSet 을 만든 높이 텍스처
        Array<ScanJob> jobs;
        // fragment 길(HLd)
        ShaderModule seedShader, stepShader;
        Pipeline seedPipeline, stepPipeline;
        RenderPass atlasPasses[2];          // ping-pong(RGBA16F 1024 × 줄)
        uint32_t atlasRows = 0;             // atlasPasses 를 만든 줄 수
        FragmentRecorder fragmentRecorders[FRAGMENT_STEPS + 1];
        UniquePtr<PassGraph> fragmentNodes[FRAGMENT_STEPS + 1];
        UniformBuffer jobBuffer;            // 작업(빛마다 3 vec4)
        UniformBuffer recordBuffer;         // 조명 세트 2 기록(빛마다 2 vec4)
        ShaderResourceSet seedSet;          // 작업 + G 버퍼 높이
        ShaderResourceSet stepSets[2];      // 작업 + atlasPasses[i] 를 읽음
        ShaderResourceSet textureSets[2];   // 조명 세트 2: 기록 + atlasPasses[i]
        Texture seedSource;
        Array<vec4> jobData, recordData;
        uint32_t fragmentSteps = 0;         // 이번 갱신의 걸음 수(가장 긴 줄의 log₂)
        uint32_t usedRows = 0;              // 이번 갱신의 아틀라스 줄 수
        int fragmentKey = 0;
        uint32_t shadowBudget = 2048u * 1024u;
        uint32_t minAngles = 64, minDists = 32;
        float lastScale = 1.0f;
        uint32_t directionalBudget = 2048u * 1024u;
        float lastDirectionalScale = 1.0f;
        Array<detail::ShadowAtlas2D::Request> requests;
        Array<detail::ShadowAtlas2D::Result> allocation;
        Array<uint32_t> requestLight;       // requests[k] 의 빛 번호
        /// 점·스폿 아틀라스가 덮는 구간: 거리 [start, end], 시작 각·각 폭, 한 바퀴(줄을 돌려 읽음).
        struct RequestSpan {
            float start, end, angle, span;
            bool wrap;
        };
        Array<RequestSpan> requestSpans;    // requests[k] 의 구간
        uint32_t shadowDropped = 0;
        View2D* view = nullptr;
        PassGraph* node = nullptr;
        int key = 0;
        vec3 ambient{ 0.0f, 0.0f, 0.0f };
        float referenceStep = 1.0f;
        uint32_t referenceSamples = 32;
        Shadow2DMode shadowMode = Shadow2DMode::NONE;
        Horizon2DPath horizonPath = Horizon2DPath::AUTO;
        bool computeOk = false;             // 이 백엔드에 compute 길이 있음
        uint32_t listed = 0;
        uint32_t dropped = 0;
        bool tiled = false;
        bool ready = false;                 // 이번 갱신의 버퍼가 그릴 수 있음
    };
}

#endif // YR_LIGHT2D_H_
