#ifndef YR_PROBE_GI_H_
#define YR_PROBE_GI_H_

// 프로브 GI(spec-09b RT3, spec-09 §7·§8): 보기 둘레 이산 프로브의 irradiance 를 시분할·히스테리시스로 유지하고, 화면은 프로브를 보간해
// 간접 확산광으로 씁니다(직접광·그림자는 기존 경로). 표면 프로브(화면 타일마다 하나) + 부피 프로브(월드 고정 계단 클립맵)를 섞습니다.
// RT3a 는 바탕(자원·읽는 계약·배치 입력 계약·테두리), RT3b 는 표면 프로브의 배치·재투영·추적·셰이딩·시분할, RT3c 는 부피 클립맵 갱신입니다.
//
//   노드    ProbeGI 는 컴퓨트 노드입니다(ComputeGraph). 보기 하나(View3D::setProbeGI)의 주 패스 노드 앞에 윗단이 선행으로 겁니다.
//           그래프: 깊이 선행 노드(깊이 sampledAfter + 얇은 법선 타깃) → ProbeGI → 주 forward 노드(깊이는 타깃 공유 shareFrom + LOAD,
//           spec-04q G9b) — deferred 는 G 버퍼 사슬 → ProbeGI → 사슬 안 가산 패스(ProbeIndirectLighting). 연결은 윗단이 합니다.
//   입력    배치 입력 계약 ProbeGIInput: 깊이 텍스처(역 Z, 저장 깊이) + 법선 텍스처 + 부호화(ProbeNormalEncoding). 크기가 같아야 하고
//           타일 격자는 이 크기와 타일 크기(ProbeGIBudget::tileSize)로 정해집니다(열 = 올림(너비 / 타일)). 텍셀 좌표는 그 타깃의 텍셀
//           (= 그 패스 조각 셰이더의 gl_FragCoord.xy)입니다. 어느 길(forward 의 얇은 법선 / deferred 의 G 버퍼 법선)로 줄지는 윗단이 고릅니다.
//   자원    표면  타일마다 프로브 기록(probeRecords, 저장 버퍼, YrProbeRecord = 월드 위치·무효면 w < 0 + 법선 — probe_layout.glsl).
//                 irradiance 아틀라스(surfaceIrradiance, RGBA16F 저장 2D): 프로브 i 는 칸 (i mod 열, i / 열), 칸마다 (N + 2)² 텍셀에
//                 팔면체 N×N(gbuffer.glsl 꼴, 아래 반구 접음) + 테두리 1 텍셀. 테두리는 ProbeGI 의 실행이 매 프레임 안쪽에서 붙입니다
//                 (DDGI 꼴: 변은 맞은편을 뒤집어, 모서리는 대각 모서리).
//           부피  계단 클립맵(clipmapSH(i), RGBA16F 저장 3D 칸 수³, i = 계단 × 3 + 채널(R·G·B)). 칸의 값은 (a0, a1) 이고
//                 irradiance = max(0, a0 + dot(a1, n)) 입니다(SH L1 을 irradiance 로 접은 꼴). 칸 i 는 월드 (i + 0.5) × 칸 크기의 값이고
//                 텍스처 자리는 i mod 칸 수(고리 주소 — 계단이 칸 단위로 옮겨도 다시 표본하지 않음). 계단 l 의 칸 크기 = 첫 칸 × 2^l,
//                 가운데 = 카메라 위치를 칸 크기의 배수로 내린 점(clipmapCenter).
//   읽는 계약 세트 1 프로브 판(View3D::probeViewSet, probe_layout.glsl·probe_sample.glsl): 정적 UBO(ProbeParams) + 보기 UBO + 기록 +
//           그림자 아틀라스 + irradiance 아틀라스 + 클립맵[계단 4 × 3] + 비교·선형 샘플러. 섞기는 probe_sample.glsl 머리.
//   접근자  probeRecords·surfaceIrradiance·clipmapSH 는 읽기 전용 핸들입니다. 내용은 위 형식이고 엔진 실행(RT3b·c 의 배치·추적)이
//           씁니다. 윗단(사용자 추적기·디버그·합성 시험)이 자기 컴퓨트 노드로 써도 되고, 그 노드를 이 노드의 선행으로 겁니다.
//           자원은 크기·옵션이 바뀌면 새로 만들므로(핸들이 바뀜) 쓸 때마다 다시 읽습니다. probeRecords·surfaceIrradiance 는 생산자 쪽이고
//           이 노드의 실행 끝(게시)이 읽는 쪽(세트 1 프로브 판의 기록·테두리 붙인 아틀라스)으로 옮깁니다. 기록의 normal.w 는 엔진 상태
//           (0 = 아직 추적하지 않음, 1 = 추적함 — 윗단이 쓸 때는 1)이고 읽는 쪽은 보지 않습니다.
//   실행    (RT3b·c) 추적이 켜진 실행(setAccel 의 빌더가 TLAS 를 가짐, RAY_QUERY)은 한 노드 안에서 차례로:
//             무효화  probe_volume_select.comp 모드 0: 클립맵 가운데가 옮긴 계단의 새로 든 칸에 첫 값(머리말 "부피")
//             배치    probe_place.comp: 월드 고정 — 지난 프로브 점이 이번 화면에서 이 타일 안에 보이고(깊이·법선 문턱) 있으면 그 점·기록을
//                     그대로 잇고, 없으면 타일의 새 표면 점(부피 값으로 시작·상태 0). 끊긴 프레임(View3D::cutHistory·표면 자원을 새로 만든
//                     프레임)은 모두 새로
//             고르기  probe_select.comp: 시분할. 기본 슬롯 = 올림(격자 × updateFraction)을 새로 드러남 > 집중 요청 영역 안 > 나머지(번호 순
//                     돌아가며, 커서는 다음 프레임으로) 순으로 채우고, 덧슬롯(집중 요청의 덧예산)은 요청 영역 안만 받음. 이어서 슬롯마다
//                     광선 R 개(프로브 점을 법선 쪽으로 민 원점, 방향 = 구면 피보나치 R 점 × 프레임 번호로 씨앗을 정한 무작위 회전 — CPU 가 셈)
//             부피 고르기  probe_volume_select.comp 모드 1·2: 칸 시분할과 칸마다 광선 Rv 개(머리말 "부피")
//             추적    ProbeTracer::RAY_QUERY 면 probe_trace.comp, EXTERNAL 이면 윗단 기록 콜백(setTracerRecorder) — 표면·부피 광선을 한 번에
//             셰이딩  probe_shade.comp: 맞은 점 = 인스턴스 대표 알베도·방출 + 삼각형 기하 법선(빌더의 기하 풀) + 빛 블록(방향광만 그림자
//                     광선, 손잡이로 끔) + 지난 클립맵, 빗나감 = 반구 환경광 → 텍셀마다 코사인 모음 → 히스테리시스(맞은 점 셰이딩은
//                     probe_hit.glsl — 부피와 같이 씀)
//             부피 셰이딩  probe_volume_shade.comp: 같은 맞은 점 셰이딩 → 칸마다 SH L1 투영 → staging, probe_volume_select.comp 모드 3 이
//                     히스테리시스로 섞어 클립맵에 씀(같은 디스패치에서 클립맵을 샘플로 읽고 쓰지 않음)
//             게시    probe_border.comp: 작업 기록 → 읽는 쪽 기록, 안쪽 → 테두리 붙인 읽는 쪽 아틀라스
//           추적이 꺼진 실행(빌더 없음·TLAS 없음·RAY_QUERY 없음)은 게시만 합니다(RT3a 합성 길 — 윗단이 접근자를 씀). 프레임 번호·손잡이·입력이
//           같으면 결과가 백엔드 사이 같도록 정수 세기·번호 순 합만 씁니다(원자 합산 없음, spec-09b Q8).
//   부피    (RT3c) 칸마다 프로브 하나가 칸 가운데((k + 0.5) × 칸 크기)에 있고, 모든 계단의 칸을 한 줄로 시분할합니다.
//             무효화  가운데는 카메라를 칸 크기의 배수로 내린 점이라 카메라가 칸 하나를 넘어가면 그 계단이 칸 단위로 옮깁니다. 고리 주소에서
//                     옛 칸 자리에 새로 든 칸만 "새로"(상태 0)가 되고 첫 값은 그 자리를 덮는 바로 굵은 계단의 칸 값(가장 가까운 칸), 굵은 계단
//                     밖이면 반구 환경광의 SH 입니다. 남은 칸은 값 그대로(재표본 없음). 만든 뒤 첫 부피 실행, 부피를 쉰 뒤(손잡이 0·추적 꺼짐)
//                     첫 실행은 모든 칸을 새로 시작합니다.
//             고르기  기본 슬롯 = 올림(모든 칸 × volumeUpdateFraction)을 새로 > 집중 요청 영역 안 > 나머지 순으로 채우고, 나머지는 넓힌 절두체
//                     (사방 frustumMargin, 옆 평면 넷 — 칸을 감싼 구로 판정) 안과 바깥 띠가 칸 하나의 빈도 비 1 : outerBandRate 가 되도록
//                     나눕니다(한쪽이 모자라면 남는 몫은 다른 쪽). 새로·요청은 번호 순, 안·바깥은 각자 돌아가며. 덧슬롯(요청의 덧예산 / Rv)은
//                     요청 영역 안 칸만 받습니다.
//             광선    칸 가운데에서 구면 피보나치 Rv 점 × 표면과 같은 프레임 회전(CPU 가 셈).
//             투영    a0 = π × 평균 L, a1 = 2π × 평균 Lω(probe_volume_shade.comp) → 새 = 이번 + h × (지난 − 이번), h = volumeHysteresis
//                     (집중 요청의 히스테리시스, 적응 히스테리시스는 표면과 같은 규칙 — a0 의 상대 변화).
//             칸 안에 기하가 있어도 옮기지 않습니다(새는 빛은 그대로 — 프로브 옮기기는 범위 밖).
//   추적    추적기 계약(probe_tracer.glsl): 광선 묶음(probeRays, YrProbeRay — tMax < 0 은 쓰지 않는 칸) → 맞음(probeHits, YrProbeHit:
//           거리·인스턴스 저장 버퍼 칸 번호·BLAS 삼각형 번호·무게중심, 빗나감은 instance = 0xFFFFFFFF). 광선 칸은 표면(슬롯 × R) 뒤에
//           부피(슬롯 × Rv)가 이어지고 모두 rayCount 칸입니다. EXTERNAL 이면 엔진이 광선을 쓴 뒤
//           memoryBarrier 를 치고 윗단 콜백을 부르고, 돌아오면 다시 memoryBarrier 를 칩니다(콜백은 자기 파이프라인·세트를 묶음).
//   장면    setAccel 의 SceneAccelBuilder: TLAS·씬의 인스턴스 저장 버퍼·기하 풀(SceneGeometryAccess::POOL 이어야 함 — 윗단이 정함).
//           빛·환경광·카메라는 이 노드가 붙은 보기의 세트 1 칸(빌더의 씬, 첫 조합)입니다. 빌더 노드를 이 노드의 선행으로 거는 것은 윗단이고,
//           빌더가 먼저 사라지면 그 전에 setAccel(nullptr) 을 부릅니다.
//   손잡이  ProbeGIOptions 는 자원을 만들 때(방향 N·클립맵 칸 수·계단 수·첫 칸 크기), ProbeGIBudget 은 프레임마다입니다(규칙 15 —
//           예산은 윗단). 엔진은 변화를 스스로 감지해 예산을 바꾸지 않습니다.
//   백엔드  컴퓨트·저장 3D(GfxFeature::STORAGE_TEXTURE_3D)가 있어야 합니다. 없으면 create 가 실패합니다. 추적 실행(RT3b)은 RAY_QUERY
//           (Vulkan·D3D12)만이고 EXTERNAL 도 지금은 그렇습니다(셰이딩의 그림자 광선·기하 풀 — 후반 RT3e~g 가 넓힘).
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../math/yr_math.h"

#include <cstdint>
#include <vector>

namespace yr {
    class View3D;
    class SceneAccelBuilder;

    /// 배치 입력의 법선 부호화(머리말 "입력").
    enum class ProbeNormalEncoding : uint8_t {
        /// 얇은 법선 타깃: RG 에 팔면체 [-1, 1]²(gbuffer.glsl 꼴, 아래 반구 접음) — LitPipeline::depthNormalPrepass 가 RG16_FLOAT 에 씀.
        OCTAHEDRAL,
        /// deferred G 버퍼 첨부 2(RGBA8_UNORM, 팔면체 12 + 12 비트 — gbuffer.glsl yrGBufferEncodeNormal).
        GBUFFER,
    };

    /// 배치 입력 계약(머리말 "입력").
    struct ProbeGIInput {
        /// 깊이(역 Z, 저장 깊이 0~1, 먼 면 0). 패스 깊이 타깃의 sampledAfter 텍스처(MSAA 면 resolve 결과).
        Texture depth;
        /// 법선. depth 와 같은 크기.
        Texture normal;
        ProbeNormalEncoding encoding = ProbeNormalEncoding::OCTAHEDRAL;
    };

    /// 추적기(머리말 "추적", spec-09b Q3). 후반(RT3e~g)에 컴퓨트 BVH 를 더합니다.
    enum class ProbeTracer : uint8_t {
        /// HW ray query 컴퓨트(probe_trace.comp, RAY_QUERY).
        RAY_QUERY,
        /// 윗단의 기록 콜백(ProbeGI::setTracerRecorder)이 probeRays 를 읽어 probeHits 를 씀.
        EXTERNAL,
    };

    /// 집중 갱신 요청의 영역 모양(ProbeFocusRequest).
    enum class ProbeFocusShape : uint8_t {
        /// a = 최소, b = 최대.
        AABB,
        /// a = 가운데, radius.
        SPHERE,
        /// 선분 a → b(빛줄기·손전등). 두께는 첫 클립맵 칸 크기(ProbeGIOptions::clipmapFirstCell)입니다.
        RAY,
        /// 선분 a → b + radius(캡슐).
        CAPSULE,
    };

    /// 집중 갱신 요청(ProbeGI::requestFocus, spec-09b Q6 — 빛이 몰려 켜지는 것 같은 큰 변화를 윗단이 알림). 영역 안의 표면 프로브(표면 점)와
    /// 부피 칸(칸 가운데)은 기본 슬롯 안에서 새로 드러남 다음으로 앞서고, extraRays 만큼 시분할 밖 덧슬롯을 받습니다(표면·부피 각각).
    struct ProbeFocusRequest {
        ProbeFocusShape shape = ProbeFocusShape::SPHERE;
        vec3 a = vec3(0.0f);
        vec3 b = vec3(0.0f);
        /// SPHERE·CAPSULE 의 반지름(> 0).
        float radius = 1.0f;
        /// 지속 프레임 수(1 이상). 보기 갱신마다 하나씩 줄고 0 이면 빠집니다.
        uint32_t frames = 30;
        /// 프레임마다 시분할 밖 덧예산(광선 수). 0 이면 기본 슬롯 안에서 앞세우기만. 슬롯으로는 내림(합 / raysPerProbe)이고, 요청을
        /// 모두 합한 것은 ProbeGIBudget::focusRayLimit 로 자릅니다.
        uint32_t extraRays = 0;
        /// 그동안 영역 안 프로브의 히스테리시스(0 이상 1 미만). 음수면 손잡이 값 그대로. 영역이 겹치면 먼저 들어온 요청.
        float hysteresis = -1.0f;
    };

    /// 자원을 만들 때 정하는 것(머리말 "손잡이", spec-09b Q6).
    struct ProbeGIOptions {
        /// 팔면체 방향 변 N(6 → 36 방향, 8 → 64 방향). 2 이상 16 이하.
        uint32_t directions = 8;
        /// 클립맵 계단 한 변의 칸 수(4 이상 64 이하, 짝수).
        uint32_t clipmapCells = 32;
        /// 클립맵 계단 수(1~4).
        uint32_t clipmapLevels = 4;
        /// 첫 계단의 칸 크기(월드 단위, > 0). 계단마다 2 배.
        float clipmapFirstCell = 0.5f;
        /// 추적기(머리말 "추적").
        ProbeTracer tracer = ProbeTracer::RAY_QUERY;
    };

    /// 프레임마다의 손잡이(머리말 "손잡이"·"부피", spec-09b Q5·Q6·Q8). 바뀐 값은 다음 보기 갱신부터 씁니다.
    struct ProbeGIBudget {
        /// 표면 타일 픽셀 크기(1 이상). 바꾸면 표면 자원을 새로 만듭니다.
        uint32_t tileSize = 16;
        /// 표면 섞기: 가중치 합 문턱(> 0). 아래면 모자란 만큼 부피 값(probe_sample.glsl).
        float blendThreshold = 0.5f;
        /// 표면 섞기: 깊이 문턱(평면 거리 / 카메라 거리, > 0).
        float depthThreshold = 0.05f;
        /// 표면 섞기: 법선 가중 지수(≥ 0).
        float normalPower = 4.0f;
        /// 시분할: 프레임마다 다시 추적하는 표면 프로브의 비율(0 초과 1 이하). 기본 슬롯 = 올림(격자 × 이것).
        float updateFraction = 0.25f;
        /// 프로브당 광선 수(1~256).
        uint32_t raysPerProbe = 64;
        /// 히스테리시스(0 이상 1 미만): 새 값 = 이번 + h × (지난 − 이번).
        float hysteresis = 0.9f;
        /// 재투영: 깊이 문턱(지난 프로브 평면까지 거리 / 카메라 거리, > 0)과 법선 문턱(cos, −1~1).
        float reprojectDepth = 0.05f;
        float reprojectNormal = 0.9f;
        /// 맞은 점의 방향광 그림자 광선(끄면 그림자 없이 셈).
        bool directionalShadow = true;
        /// 맞은 점의 점·스폿 그림자 광선(spec-09d RTD-b 축 4, 빛의 표시와 무관하게 블록의 점·스폿 모두 — 끄면 그림자 없이 세어 벽 너머 빛이
        /// GI 로 샘). 그림자 맵 판·마스크 판 공통입니다. 비용 = 맞은 점 × 닿는 점·스폿 수(범위·원뿔 밖은 쏘지 않음).
        bool localShadow = true;
        /// 큰 차이면 그 텍셀만 히스테리시스를 min(h, 0.5) 로 낮춤(기본 끔 — 엔진은 변화를 스스로 감지해 예산을 바꾸지 않음). 문턱은
        /// max 채널의 |이번 − 지난| / max(지난, 1e-3)(> 0).
        bool adaptiveHysteresis = false;
        float adaptiveThreshold = 1.0f;
        /// 집중 요청 덧예산 합의 상한(광선 수, 프레임마다). 덧슬롯 자원도 이것으로 잡습니다. 표면과 부피 칸이 따로 이만큼씩 받습니다.
        uint32_t focusRayLimit = 16384;
        /// 부피 클립맵(머리말 "부피", RT3c): 프레임마다 다시 추적하는 칸의 비율(0 이상 1 이하). 기본 슬롯 = 올림(모든 계단의 칸 × 이것).
        /// 0 이면 부피 갱신을 끕니다(클립맵은 그대로 — 처음은 0, 다시 켜면 모든 칸을 새로 시작).
        float volumeUpdateFraction = 1.0f / 16.0f;
        /// 칸당 광선 수(1~256).
        uint32_t volumeRaysPerCell = 32;
        /// 칸의 히스테리시스(0 이상 1 미만, 새 값 = 이번 + h × (지난 − 이번)).
        float volumeHysteresis = 0.9f;
        /// 절두체 안 판정의 넓힘(≥ 0): 보기의 사방으로 화면의 이 비율만큼(NDC ±(1 + 2 × 이것)).
        float frustumMargin = 0.1f;
        /// 바깥 띠(넓힌 절두체 밖 칸)의 갱신 빈도 — 안쪽 칸 하나에 견준 배수(0 이상 1 이하, 1/256 단위로 내림).
        float outerBandRate = 0.25f;
        /// 광선·그림자 광선 원점을 법선 쪽으로 미는 거리(월드, ≥ 0)와 광선 길이(> 0, 빗나감).
        float rayOffset = 0.01f;
        float rayLength = 1.0e4f;
    };

    /// 프로브 GI 노드(머리말). 복사·이동하지 않습니다.
    class ProbeGI final : public ComputeGraph, ComputeRecorder {
    public:
        ProbeGI();
        /// 보기에서 떼어냅니다(View3D::setProbeGI(nullptr) 와 같음).
        ~ProbeGI() override;
        ProbeGI(const ProbeGI&) = delete;
        ProbeGI& operator=(const ProbeGI&) = delete;

        /// 클립맵 자원과 셰이더를 만듭니다. 다시 부르면 옵션이 다를 때만 새로 만듭니다(핸들이 바뀜). 옵션이 범위 밖이면 알린 뒤 false,
        /// 컴퓨트·저장 3D 가 없으면(UNSUPPORTED, Graphics::lastReason) false(조용히 — 지원 질의가 거짓인 것은 잘못이 아님).
        bool create(const ProbeGIOptions& options = ProbeGIOptions{});
        bool isCreated() const noexcept { return static_cast<bool>(borderPipeline); }
        const ProbeGIOptions& getOptions() const noexcept { return options; }

        /// 배치 입력(머리말 "입력"). 표면 자원을 바로 맞춥니다(create 뒤라면 — 접근자 핸들이 이때 생기거나 바뀜). 빈 깊이·법선이면
        /// 표면 자원을 놓습니다. 크기가 다르면 알린 뒤 false(그대로 둠).
        bool setInput(const ProbeGIInput& input);
        const ProbeGIInput& getInput() const noexcept { return input; }
        /// 손잡이. 범위 밖이면 알린 뒤 false(그대로 둠). 타일 크기가 바뀌면 표면 자원을 바로 새로 만듭니다(핸들이 바뀜).
        bool setBudget(const ProbeGIBudget& budget);
        const ProbeGIBudget& getBudget() const noexcept { return budget; }

        /// 타일 격자의 열·행(입력이 없으면 0).
        uint32_t tileColumns() const noexcept { return columns; }
        uint32_t tileRows() const noexcept { return rows; }
        /// 계단 level 의 가운데(마지막 실행 때). 계단 밖이면 (0, 0, 0).
        vec3 clipmapCenter(uint32_t level) const;

        /// 읽기 전용 접근자(머리말 "접근자"). 없으면 빈 핸들.
        const StorageBuffer& probeRecords() const noexcept { return work; }
        const Texture& surfaceIrradiance() const noexcept { return irradiance; }
        /// i = 계단 × 3 + 채널(0 R, 1 G, 2 B). 범위 밖은 알린 뒤 빈 핸들.
        const Texture& clipmapSH(uint32_t i) const;

        /// 세트 1 프로브 판의 ProbeParams(정적 UBO, 프레임마다 다시 씀)와 테두리를 붙인 읽는 쪽 아틀라스. View3D 가 묶습니다.
        const UniformBuffer& paramsBuffer() const noexcept { return params; }
        const Texture& readAtlas() const noexcept { return atlas; }

        /// 장면(머리말 "장면"). 빌더의 기하 접근이 POOL 이 아니거나 RAY_QUERY 가 없으면 알린 뒤 false(그대로 둠). nullptr 이면 추적을 끕니다.
        bool setAccel(SceneAccelBuilder* builder);
        SceneAccelBuilder* getAccel() const noexcept { return accel; }
        /// EXTERNAL 추적기의 기록 콜백(머리말 "추적"). 가리키기만 합니다. nullptr 이면 그 실행은 맞음을 쓰지 않습니다(지난 내용 그대로).
        void setTracerRecorder(ComputeRecorder* recorder) noexcept { tracerRecorder = recorder; }
        /// 추적기 계약의 광선·맞음(머리말 "추적", 슬롯 상한 × raysPerProbe 칸). 손잡이·입력이 바뀌면 다시 만듭니다(핸들이 바뀜). 없으면 빈 핸들.
        const StorageBuffer& probeRays() const noexcept { return rays; }
        const StorageBuffer& probeHits() const noexcept { return hits; }
        /// 이번 실행의 광선 칸 수(표면 슬롯 상한 × raysPerProbe + 부피 슬롯 상한 × volumeRaysPerCell, 마지막 보기 갱신 때). EXTERNAL 콜백의
        /// 디스패치 크기.
        uint32_t rayCount() const noexcept {
            return tracing ? frameSlots * budget.raysPerProbe + volumeSlots * budget.volumeRaysPerCell : 0;
        }

        /// 들고 있는 GPU 자원의 바이트 합(측정용, spec-09b Q8): 클립맵·표면 기록 둘·아틀라스 둘·고르기·광선·맞음·부피 단어·staging·UBO 둘.
        /// 만들 때 준 크기로 셈한 것이라 장치의 정렬·여분은 들지 않습니다.
        uint64_t memorySize() const;

        /// 집중 갱신 요청(spec-09b Q6, ProbeFocusRequest). 8 개까지 쌓이고, 넘거나 값이 잘못되면 알린 뒤 false.
        bool requestFocus(const ProbeFocusRequest& request);
        /// 쌓인 요청 수.
        uint32_t focusCount() const noexcept { return static_cast<uint32_t>(focus.size()); }
        /// 지금까지의 보기 갱신 수(광선 회전의 씨앗).
        uint64_t frameNumber() const noexcept { return frame; }

    private:
        friend class View3D;
        /// 표면 자원(격자 크기)을 입력·타일에 맞춥니다.
        bool fitSurface();
        void record(ComputePass& pass) override;
        /// 보기 갱신(View3D, tick)이 부름: 표면 자원을 맞추고 ProbeParams 를 씁니다(카메라 camera 로 클립맵 가운데). 추적 자원·프레임 칸도
        /// 맞춥니다(viewProj = 첫 조합의 viewProj(부피 칸의 절두체 안 판정), ambientSky·ambientGround = 추적 씬의 반구 환경광(새 칸의 첫 값),
        /// viewBuffer = 보기의 세트 1 버퍼, index = 그 칸, cut = 끊긴 프레임).
        void update(const vec3& camera, const cmat4& viewProj, const vec4& ambientSky, const vec4& ambientGround, const UniformBuffer& viewBuffer,
                    uint32_t index, bool cut);
        /// 추적 자원(슬롯·광선·세트)을 맞춥니다. 추적할 수 없으면 false.
        bool fitTrace(const UniformBuffer& viewBuffer);
        /// 게시 세트(테두리 패스)를 맞춥니다.
        bool fitBorder();

        ProbeGIOptions options;
        ProbeGIBudget budget;
        ProbeGIInput input;
        uint32_t columns = 0, rows = 0, fittedTile = 0, fittedWidth = 0, fittedHeight = 0;
        StorageBuffer records;
        Texture irradiance;      // 생산자가 쓰는 안쪽(접근자)
        Texture atlas;           // 테두리를 붙인 읽는 쪽(세트 1 프로브 판)
        Texture clipmap[12];
        UniformBuffer params;
        uint32_t paramsCopy[32]{};   // params 의 CPU 사본(ProbeParams 128B — 보기의 프로브 마스크 판이 이어 씀, spec-09d RTD-b)
        Sampler pointSampler;    // 테두리 패스의 texelFetch 짝
        Sampler linearSampler;   // 세트 1 프로브 판의 프로브 선형(REPEAT)
        ShaderModule borderShader;
        ComputePipeline borderPipeline;
        ShaderResourceSet borderSets[2];   // 세트 0(씀)·2(읽음)
        vec3 centers[4];
        View3D* view = nullptr;
        // ---- RT3b 추적 ----
        enum Stage : uint32_t { PLACE, SELECT, TRACE, SHADE, VOLUME_SELECT, VOLUME_SHADE, STAGE_COUNT };
        StorageBuffer work;          // 작업 기록(생산자 쪽, probeRecords)
        StorageBuffer selection;     // 고르기 버퍼(probe_tracer.glsl YR_PROBE_SELECT_*)
        StorageBuffer rays, hits;
        UniformBuffer frameBuffer;   // ProbeFrame(갱신 가능)
        ShaderModule shaders[STAGE_COUNT];
        ComputePipeline pipelines[STAGE_COUNT];
        ShaderResourceSet stageSets[STAGE_COUNT][2];   // 단계마다 세트 0·2
        ShaderResourceSet computeView;                  // 세트 1 프로브 컴퓨트 판
        const detail::GfxObject* traceHandles[18]{};    // 추적 세트에 든 핸들(바뀌면 다시 만듦)
        // ---- RT3c 부피 ----
        StorageBuffer volumeWords;   // 칸 상태 + 부피 고르기(probe_tracer.glsl YR_PROBE_VOLUME_*)
        StorageBuffer volumeStaging; // 슬롯마다 이번 SH(12 단어, probe_volume_shade → 적용)
        uint32_t volumeCapacity = 0; // 부피 슬롯 자원 수(0 = 부피 자원 없음)
        uint32_t volumeRayFit = 0;   // 광선·맞음 버퍼를 잡을 때의 volumeRaysPerCell
        uint32_t volumeCapLimit = ~0u;   // 장치가 광선·맞음 버퍼 크기를 거절해 배운 부피 슬롯 상한(~0 = 없음, fitTrace)
        uint32_t volumeSlots = 0;    // 이번 실행 부피 슬롯 상한(0 = 부피 갱신 안 함)
        int32_t centerCells[4][3]{};       // 계단마다 가운데(칸 단위, 마지막 실행 때)
        int32_t previousCells[4][3]{};     // 그 앞 실행의 가운데(무효화 — 고리 주소에서 새로 든 칸)
        uint32_t movedLevels = 0;    // 이번 실행에서 무효화할 계단 비트
        bool volumeFresh = true;     // 다음 부피 실행은 모든 칸을 새로(만듦·부피를 쉼)
        SceneAccelBuilder* accel = nullptr;
        ComputeRecorder* tracerRecorder = nullptr;
        struct Focus {
            ProbeFocusRequest request;
            uint32_t left;
        };
        std::vector<Focus> focus;
        uint64_t frame = 0;
        uint32_t viewIndex = 0;
        uint32_t slotCapacity = 0, rayCapacity = 0;   // 고르기·광선·맞음 버퍼의 슬롯 수와 그때의 R
        uint32_t frameSlots = 0;     // 이번 실행 슬롯 상한(기본 + 덧)
        bool tracing = false;        // 이번 실행이 추적함(update 가 정함)
        bool resurfaced = false;     // 표면 자원을 새로 만듦 → 다음 실행은 끊긴 것으로
    };
}

#endif // YR_PROBE_GI_H_
