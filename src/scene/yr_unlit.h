#ifndef YR_UNLIT_H_
#define YR_UNLIT_H_

// 빌트인 unlit: 빛 없이 머티리얼 색 × 텍스처 하나로 칠하는 3D 패스 구성입니다. 세트 규약(1 보기 / 2 머티리얼 / 3 물체)을 따르고
// 세트 0 은 쓰지 않습니다. 사용자 정의 패스와 같은 길(ScenePass·Material)을 탑니다.
//
//   종류    UnlitPipeline 이 종류 셋을 등록합니다: 깊이 선행(앞→뒤), 불투명(앞→뒤), 반투명(뒤→앞). 노드에 이 순서로
//           addTarget(node, key, pipeline.passes(), UnlitPipeline::PASS_COUNT) 처럼 주고, 노드의 패스에는 깊이 타깃이 있어야 합니다.
//           깊이는 역 Z 입니다(지울 값 0, 가까울수록 큼).
//   모드    UnlitMaterial 의 SOLID 는 깊이 선행(깊이만 씀, 조각 셰이더 없음, 색 쓰기 마스크 0)과 불투명(깊이 EQUAL, 쓰지 않음)에 그리고,
//           BLENDED 는 반투명(깊이 GREATER, 쓰지 않음, AlphaBlend::normal)에만 그립니다. 불투명은 깊이 선행이 쓴 깊이와 같은
//           곳만 칠하므로, SOLID 를 그리는 노드에는 깊이 선행 종류가 불투명보다 앞에 있어야 합니다.
//   정점    위치 float×3(location 0, 바이트 0) + uv float×2(location 1, 바이트 12), 간격 20. 인스턴스 흐름은 없습니다(물체는 세트 3).
//           감김은 엔진 규약(CLOCKWISE 앞면)이고 뒷면을 버립니다. 다르게 하려면 Material::setPass 로 조리법을 바꿉니다.
//   셰이더  src/shaders/scene/unlit.vert·unlit.frag(굽기는 src/CMakeLists.txt 의 yr_scene_shaders).
//   수명    UnlitPipeline 은 머티리얼을 만드는 동안만 있으면 됩니다(머티리얼이 셰이더·텍스처 핸들을 쥠). 종류 번호는 전역이고 풀리지
//           않으므로(ScenePass), UnlitPipeline 을 여럿 만들면 종류도 그만큼 등록됩니다.
//   스레드  전부 tick 스레드에서.

#include "yr_material.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {
    class UnlitMaterial;

    /// 빌트인 unlit 의 종류 셋과 셰이더 모듈, 텍스처 없는 머티리얼이 쓰는 흰 1×1 텍스처.
    class UnlitPipeline {
    public:
        static constexpr uint32_t PASS_COUNT = 3;

        UnlitPipeline() = default;
        ~UnlitPipeline() = default;
        UnlitPipeline(const UnlitPipeline&) = delete;
        UnlitPipeline& operator=(const UnlitPipeline&) = delete;

        /// 종류 셋을 등록하고(처음 한 번) 셰이더 모듈·흰 텍스처를 만듭니다. 이미 만들었으면 아무것도 하지 않고 true.
        /// 실패하면 만든 것을 버리고 false 이고 다시 부를 수 있습니다(종류는 다시 등록하지 않음). 디바이스가 없거나 잃었으면(DEVICE_LOST)
        /// 조용히, 그 밖에는 디버그에서 알립니다.
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(white); }

        ScenePass depthPrepass() const noexcept { return kinds[0]; }
        ScenePass opaque() const noexcept { return kinds[1]; }
        ScenePass transparent() const noexcept { return kinds[2]; }
        /// 깊이 선행·불투명·반투명 순서의 PASS_COUNT 개(addTarget 에 그대로).
        const ScenePass* passes() const noexcept { return kinds; }

    private:
        friend class UnlitMaterial;

        ScenePass kinds[PASS_COUNT];
        ShaderModule vertexShader;
        ShaderModule fragmentShader;
        Texture white;
    };

    /// UnlitMaterial 이 그리는 종류(머리말의 "모드").
    enum class UnlitMode : uint8_t {
        /// 깊이 선행 + 불투명.
        SOLID,
        /// 반투명.
        BLENDED,
    };

    /// unlit 머티리얼: 색(세트 2 의 정적 UBO) × 텍스처. 항목에 Material 로 그대로 줍니다(item.setMaterial(&m)).
    class UnlitMaterial : public Material {
    public:
        UnlitMaterial() = default;
        ~UnlitMaterial() = default;

        /// pipeline(만든 것이어야 함)으로 mode 의 조리법을 주고(다른 종류는 뺌) 색 UBO·세트 2 를 만듭니다. 다시 부르면 모드를 바꾸고
        /// 색·텍스처는 그대로입니다. 실패하면 이전 상태 그대로 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        bool create(const UnlitPipeline& pipeline, UnlitMode mode);
        bool isCreated() const noexcept { return static_cast<bool>(colorBuffer); }
        UnlitMode getMode() const noexcept { return mode; }

        /// 색(선형, 텍스처에 곱함). 기본 (1, 1, 1, 1). 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜).
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return color; }
        /// 텍스처와 샘플러. texture 가 nullptr 이면 흰 텍스처, sampler 가 nullptr 이면 텍스처의 기본 샘플러(defaultSampler).
        /// 세트 2 를 새로 만듭니다(세트는 불변). 만들기 전이면 기억만 합니다. 세트 생성 실패면 이전 세트 그대로 false(기억은 바뀜).
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr);

    private:
        Texture white;          // 텍스처가 없을 때 쓰는 것(pipeline 에서 받음)
        ShaderModule shader;    // 세트 2 레이아웃(D3D 레지스터 포함)의 출처(pipeline 의 조각 셰이더)
        Texture texture;
        Sampler sampler;
        UniformBuffer colorBuffer;
        vec4 color{ 1, 1, 1, 1 };
        UnlitMode mode = UnlitMode::SOLID;
    };
}

#endif // YR_UNLIT_H_
