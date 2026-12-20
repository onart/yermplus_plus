#ifndef YR_MATERIAL_H_
#define YR_MATERIAL_H_

// 머티리얼: 패스 종류(ScenePass)마다의 파이프라인 조리법과, 모든 종류가 함께 쓰는 세트 2 를 듭니다. 2D·3D 공통입니다.
//
//   조리법  종류마다 PipelineCreationOptions 하나(setPass). 정점·인스턴스 속성 배열과 셰이더 모듈 핸들은 사본으로 쥐고,
//           targets 는 무시합니다(배치는 그릴 패스가 정함). 조리법이 없는 종류에서는 이 머티리얼을 그리지 않습니다.
//   sRGB    종류마다 sRGB 타깃용 조각 셰이더를 따로 둘 수 있습니다(setSrgbFragmentShader). 색 타깃 0 의 포맷이 *_SRGB 인 배치에서는
//           조리법의 조각 셰이더 대신 그것으로 만듭니다(하드웨어가 인코딩하므로 셰이더 끝의 sRGB 인코딩을 빼는 데 씀). 고르는 것은 배치이고
//           엔진의 정책이 아닙니다(포맷에 따른 정확성).
//   클러스터 종류마다 forward+ 판 셰이더를 따로 둘 수 있습니다(setLightClusterShaders). 그 셰이더는 세트 1 을 클러스터 판
//           (보기의 lightClusterViewSet: 보통 판 + 동적 저장 버퍼, yr_scene.h 머리말 "forward+")으로 선언합니다. 빛 클러스터를 켠 보기는
//           prepare·pipeline 을 clustered = true 로 부르고, 변형이 있는 종류는 그것으로 만든 파이프라인과 클러스터 판 세트 1 을, 없는
//           종류는 보통 파이프라인과 보통 세트 1 을 씁니다(판정은 이 머티리얼이 듦 — gfx 에 파이프라인 레이아웃 조회가 없음).
//   광선    종류마다 세트 1 을 광선 판으로 선언했는지 표시합니다(setRayQueryViewSet). 보기가 그 표시로 세트 1 을 고릅니다(spec-09a RT2).
//           마스크 판(setRayShadowMaskViewSet, spec-09d RTD)·프로브 판(setProbeViewSet)·화면 공간 판(setScreenSpaceViewSet, spec-09c RT4d·RT4e)도 같은 꼴입니다. 반투명 표시(setTranslucent)는 종류와
//           무관하게 머티리얼 하나에 하나이고 가속 구조 빌더가 읽습니다(yr_scene.h 머리말 "광선").
//   캐시    종류마다 (타깃 배치, 클러스터 변형 → 파이프라인)을 둡니다. 파이프라인은 배치를 굳혀 담으므로 배치가 다르면 따로 만듭니다.
//           prepare(tick)가 없으면 만들고, pipeline(record)은 찾기만 합니다. 조리법을 다시 주거나 빼면 그 종류의 캐시를 버립니다
//           (놓은 파이프라인은 그것을 쓴 제출이 끝난 뒤 백엔드가 풂). 캐시는 줄이지 않습니다(배치는 몇 개뿐).
//   실패    생성이 실패한 (종류, 배치)는 기억하고 다시 시도하지 않습니다(디버그에서 한 번 알림). 조리법을 다시 주면 다시 시도합니다.
//           디바이스가 없거나 잃었으면(DEVICE_LOST) 기억하지도 알리지도 않고, 다음 prepare 에서 다시 시도합니다.
//   세트 2  setSet 의 세트를 모든 종류가 함께 씁니다. 동적 UBO·동적 저장 버퍼가 없어야 합니다(칸 번호를 넘기지 않음, 검사 안 함).
//   수명    항목들이 가리키는 동안 살아 있어야 합니다. 감지하지 않습니다. 복사·이동하지 않습니다.
//   스레드  pipeline·getSet·hasPass 는 기록 콜백(병렬 노드 포함)에서 읽어도 됩니다. 나머지는 tick 스레드 전용이고, 기록 중에는
//           부르지 않습니다.

#include "yr_scene.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_array.h"

namespace yr {
    class Material {
    public:
        Material() = default;
        virtual ~Material() = default;
        Material(const Material&) = delete;
        Material& operator=(const Material&) = delete;

        /// 정점 셰이더 스키닝(spec-58 AN4, Animator3D 가 컴퓨트 Skinning 없이 스킨할 때): 이 머티리얼과 같은 값·텍스처·조리법에 정점만 스킨 판으로
        /// 바꾸고 관절 행렬 텍스처 joints 를 묶은 새 머티리얼을 만듭니다(부른 쪽이 delete). 스킨 판이 없는 머티리얼이면 nullptr(기본). 빌트인 lit 은
        /// LitMaterial::setSkinJoints 를 보세요(텍스처 꼴도 거기).
        virtual Material* createSkinnedCopy(const Texture& joints) const { (void)joints; return nullptr; }

        /// 종류 kind 의 조리법을 줍니다(opts 를 복사, targets 는 무시). 그 종류의 캐시와 실패 기록을 버립니다.
        /// 빈 종류, 정점 셰이더 없음, 개수가 있는데 속성 배열이 nullptr 이면 알린 뒤 false(그대로 둠).
        bool setPass(ScenePass kind, const PipelineCreationOptions& opts);
        /// 조리법을 뺍니다(캐시도). 빈 종류는 알린 뒤 아무것도 하지 않습니다.
        void clearPass(ScenePass kind);
        bool hasPass(ScenePass kind) const noexcept { return kind.isValid() && recipes[kind.index()].present; }
        /// 종류 kind 의 조리법(targets 는 마지막 prepare 의 배치일 수 있음). 없거나 빈 종류면 nullptr. 포인터는 다음 setPass·clearPass·
        /// setCullMode 까지 유효합니다. 씬의 디버그 정점 꼴 대조(SceneGeometry::vertexLayout)가 읽습니다.
        const PipelineCreationOptions* passOptions(ScenePass kind) const noexcept {
            return kind.isValid() && recipes[kind.index()].present ? &recipes[kind.index()].opts : nullptr;
        }
        /// 종류 kind 조리법의 컬링만 바꿉니다(양면 등). 그 종류의 캐시와 실패 기록을 버립니다. 같은 값이면 아무것도 하지 않습니다.
        /// 빈 종류·조리법 없음·열거형 밖은 알린 뒤 false(그대로 둠).
        bool setCullMode(ScenePass kind, Culling mode);
        /// 종류 kind 를 색 타깃 0 이 sRGB 포맷(RGBA8_SRGB·BGRA8_SRGB)인 배치에 그릴 때 쓸 조각 셰이더. nullptr 이면 뺍니다(조리법의 것을 씀).
        /// 그 종류의 캐시와 실패 기록을 버립니다. setPass·clearPass 가 이것도 뺍니다. 빈 종류·조리법 없음은 알린 뒤 false(그대로 둠).
        bool setSrgbFragmentShader(ScenePass kind, const ShaderModule* fragment);
        /// 종류 kind 의 클러스터 변형(머리말 "클러스터"): 조각 셰이더 fragment(nullptr 이면 변형을 뺌), 정점 셰이더 vertex(nullptr 이면
        /// 조리법의 것), sRGB 배치용 조각 셰이더 srgbFragment(nullptr 이면 sRGB 배치도 fragment). 나머지 조리법은 같습니다.
        /// 그 종류의 캐시와 실패 기록을 버립니다. setPass·clearPass 가 이것도 뺍니다. 빈 종류·조리법 없음은 알린 뒤 false(그대로 둠).
        bool setLightClusterShaders(ScenePass kind, const ShaderModule* vertex, const ShaderModule* fragment, const ShaderModule* srgbFragment);
        bool hasLightClusterShaders(ScenePass kind) const noexcept { return kind.isValid() && recipes[kind.index()].present && recipes[kind.index()].clusterFragmentShader; }
        /// 종류 kind 의 셰이더가 세트 1 을 광선 판(보기의 rayQueryViewSet: 보통 판 + TLAS, yr_scene.h 머리말 "광선")으로 선언하는가(spec-09a Q8).
        /// 켜진 종류는 보기가 그 씬의 광선 판 세트 1 로 그리고, 씬에 광선 판이 없으면(SceneAccelBuilder 없음·RAY_QUERY 없음) 그리지 않습니다.
        /// 판정은 이 머티리얼이 듭니다(클러스터 변형과 같은 까닭). setPass·clearPass 가 끕니다. 빈 종류·조리법 없음은 알린 뒤 false(그대로 둠).
        bool setRayQueryViewSet(ScenePass kind, bool on);
        bool usesRayQueryViewSet(ScenePass kind) const noexcept { return kind.isValid() && recipes[kind.index()].present && recipes[kind.index()].rayQuery; }
        /// 종류 kind 의 셰이더가 세트 1 을 프로브 판(보기의 probeViewSet, probe_layout.glsl — spec-09b RT3a)으로 선언하는가. 켜진 종류는 보기가
        /// 프로브 판으로 그리고, 판이 없으면(View3D::setProbeGI 없음·자원 없음) 그리지 않습니다. 규칙은 setRayQueryViewSet 과 같습니다.
        bool setProbeViewSet(ScenePass kind, bool on);
        bool usesProbeViewSet(ScenePass kind) const noexcept { return kind.isValid() && recipes[kind.index()].present && recipes[kind.index()].probe; }
        /// 종류 kind 의 셰이더가 세트 1 을 마스크 판(보기의 rayShadowMaskViewSet, light_layout.glsl YR_RAY_MASK — spec-09d RTD)으로 선언하는가.
        /// 켜진 종류는 보기가 마스크 판으로 그리고, 판이 없으면(View3D::setRayShadowMask 없음·노드가 돌지 않음·노드의 씬이 아님) 그리지
        /// 않습니다. 규칙은 setRayQueryViewSet 과 같습니다.
        bool setRayShadowMaskViewSet(ScenePass kind, bool on);
        bool usesRayShadowMaskViewSet(ScenePass kind) const noexcept { return kind.isValid() && recipes[kind.index()].present && recipes[kind.index()].rayMask; }
        /// 종류 kind 의 셰이더가 세트 1 을 화면 공간 판(보기의 screenSpaceViewSet(effects, 프로브 판도 쓰는가), light_layout.glsl YR_SCREEN_AO·
        /// YR_SCREEN_SSR·YR_SCREEN_CONTACT — spec-09c RT4d·RT4e·RT4f)으로 선언하는가. effects 는 그 판의 효과 조합(일곱)이고 비우면 끕니다. 켜진 종류는
        /// 보기가 그 판으로 그리고, 판이 없으면(View3D::setAmbientOcclusion·setScreenSpaceReflection·setContactShadow 없음·노드가 돌지 않음) 그리지 않습니다. 규칙은 setRayQueryViewSet 과 같습니다.
        bool setScreenSpaceViewSet(ScenePass kind, BitFlags<LitScreenSpace> effects);
        BitFlags<LitScreenSpace> usesScreenSpaceViewSet(ScenePass kind) const noexcept {
            return kind.isValid() && recipes[kind.index()].present ? recipes[kind.index()].screenSpace : BitFlags<LitScreenSpace>();
        }
        /// 반투명(spec-09d 축 6): 이 머티리얼을 기본으로 둔 항목은 TLAS 인스턴스 마스크가 SCENE_RAY_MASK_TRANSLUCENT 라 그림자 광선에 가리지
        /// 않습니다(그림자 맵 판이 반투명을 아틀라스에 그리지 않는 것과 같은 뜻). 다음 씬 갱신부터. 기본 끔(LitMaterial 은 BLENDED 가 켬).
        void setTranslucent(bool on) noexcept { translucent = on; }
        bool isTranslucent() const noexcept { return translucent; }

        /// 씬의 인스턴스 저장 버퍼에 넣을 대표 알베도(선형 RGB)·방출(선형 RGB)(spec-09a Q5). 항목이 값을 정하지 않았을 때 씬 갱신이
        /// 부릅니다(RenderItem3DBase::setRepresentativeColor). 값을 내면 true. 기본은 값이 없어 false(씬은 0 을 씀).
        virtual bool getRepresentativeColor(vec3* albedo, vec3* emissive) const { (void)albedo; (void)emissive; return false; }

        void setSet(const ShaderResourceSet& s) { set = s; }
        const ShaderResourceSet& getSet() const noexcept { return set; }

        /// kind 를 layout 에 그릴 파이프라인을 준비합니다(없으면 만듦). clustered 이고 그 종류에 클러스터 변형이 있으면 변형으로 만듭니다.
        /// 있으면 true, 조리법이 없거나 실패했거나 실패 기록이 있으면 false.
        bool prepare(ScenePass kind, const TargetLayout& layout, bool clustered = false);
        /// 준비된 파이프라인(clustered 의 뜻은 prepare 와 같음). 없으면(준비 안 함·실패·조리법 없음) nullptr, 빈 종류는 알린 뒤 nullptr.
        /// 포인터는 다음 prepare·setPass·clearPass 까지 유효합니다(같은 프레임의 기록 동안은 유효).
        const Pipeline* pipeline(ScenePass kind, const TargetLayout& layout, bool clustered = false) const;

    private:
        struct Cached {
            TargetLayout layout;
            bool clustered;      // 클러스터 변형으로 만들었는가
            Pipeline pipeline;   // 비었으면 실패 기록
        };
        struct Recipe {
            PipelineCreationOptions opts;   // 속성 배열·셰이더 포인터는 아래 사본을 가리킴
            Array<VertexAttribute> vertexAttributes;
            Array<VertexAttribute> instanceAttributes;
            ShaderModule vertexShader;
            ShaderModule fragmentShader;
            ShaderModule srgbFragmentShader;   // 비었으면 sRGB 배치도 fragmentShader
            ShaderModule clusterVertexShader;          // 클러스터 변형(비었으면 vertexShader)
            ShaderModule clusterFragmentShader;        // 비었으면 변형 없음
            ShaderModule clusterSrgbFragmentShader;    // 비었으면 sRGB 배치도 clusterFragmentShader
            Array<Cached> cache;
            bool present = false;
            bool rayQuery = false;                     // 세트 1 광선 판(setRayQueryViewSet)
            bool probe = false;                        // 세트 1 프로브 판(setProbeViewSet)
            bool rayMask = false;                      // 세트 1 마스크 판(setRayShadowMaskViewSet)
            BitFlags<LitScreenSpace> screenSpace;      // 세트 1 화면 공간 판의 효과(setScreenSpaceViewSet, 비면 끔)
        };

        Recipe recipes[SCENE_PASS_MAX];
        ShaderResourceSet set;
        bool translucent = false;                      // setTranslucent
    };
}

#endif // YR_MATERIAL_H_
