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
//   잇기    pipe.create();                                  // SpritePipeline
//           view.addTarget(&gbufferNode, 0, &pipe.gbuffer(), 1);       // 화면 + 띠 크기, 첨부 셋
//           lighting.create();  lighting.setView(&view);
//           lighting.setSources(albedo, normalHeight, specular);       // G 버퍼 노드의 첨부 텍스처
//           lighting.setTarget(&hdrNode, 0);                           // 화면 크기, gbufferNode 를 선행으로
//           view.addTarget(&overlayNode, 0, &pipe.pass(), 1);          // 반투명·빛 안 받는 것은 그 위에(누적 LOAD)
//   스레드  전부 tick 스레드(record 는 기록 콜백).

#include "yr_scene.h"
#include "../core/yr_array.h"

#include <cstdint>

namespace yr {
    /// Lighting2D 의 그림자(spec-32 HLb~, 머리말 "그림자").
    enum class Shadow2DMode : uint8_t {
        /// 그림자 없음(빛은 가리지 않음).
        NONE,
        /// 기준 판: 픽셀마다 광원 원판 표본까지 높이장을 촘촘히 더듬음(시험·디버그 전용 — 느림, setReferenceQuality).
        REFERENCE,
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
    }

    /// 2D 조명 패스(머리말 "조명"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다. 보기(setView)를 선행으로 걸어 보기 갱신 뒤에 빛 목록을 올립니다.
    class Lighting2D final : ExecGraph, public PassRecorder {
    public:
        Lighting2D() = default;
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

        /// 마지막 갱신에서 빛 목록에 넣은 빛 수와, GLES 판 상한으로 잘라 버린 빛 수(디버그 통계).
        uint32_t lightCount() const noexcept { return listed; }
        uint32_t droppedLightCount() const noexcept { return dropped; }

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;   // 비었으면 실패 기록
        };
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
        ShaderModule fragmentShaders[2];    // NONE, REFERENCE
        UniformBuffer params;
        UniformBuffer lightBuffer;          // GLES 판
        StorageBuffer storage;              // 타일 판
        uint32_t storageCapacity = 0;       // 단어
        ShaderResourceSet sourceSet;        // 세트 0
        ShaderResourceSet lightSet;         // 세트 1
        Sampler nearest;
        Texture sources[3];
        View2D* view = nullptr;
        PassGraph* node = nullptr;
        int key = 0;
        vec3 ambient{ 0.0f, 0.0f, 0.0f };
        float referenceStep = 1.0f;
        uint32_t referenceSamples = 32;
        Shadow2DMode shadowMode = Shadow2DMode::NONE;
        uint32_t listed = 0;
        uint32_t dropped = 0;
        bool tiled = false;
        bool ready = false;                 // 이번 갱신의 버퍼가 그릴 수 있음
    };
}

#endif // YR_LIGHT2D_H_
