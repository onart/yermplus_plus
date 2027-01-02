#ifndef YR_DATA_PIPELINE_H_
#define YR_DATA_PIPELINE_H_

// 데이터 주도 파이프라인(spec-07b Q7-2 K6d): 코드 없이 파이프라인 기술 파일(.yrpipe, PIPELINE_DESC) 하나로 패스·세트 2 꼴을 정하고,
// 범용 변환기 하나가 기술 + 머티리얼 속성 표(.yrmat) → Material 을 만듭니다. 빌트인(Lit 등)은 성능 때문에 코드 그대로입니다(규칙 17).
//
//   lit.registerNames();                                             // 빌트인 종류의 이름("lit.opaque" 등) — 또는 아래 이름표로
//   DataPipelineLoading names;                                       // 종류 이름표(윗단이 정함, 비워도 됨. 예 "lit.opaque" → lit.opaque())
//   assets.addLoader<ShaderAsset>();  assets.addLoader<Texture>();   // 의존의 로더
//   assets.addLoader<DataPipeline>(names);
//   assets.load<DataPipeline>("my/toon", ...);                       // 기술 → 셰이더 애셋(의존) → 모듈·종류·대체 텍스처
//   assets.addLoader<DataMaterial>(DataMaterialLoading{ pipeline.get() });
//   assets.load<DataMaterial>("model/materials/0_body", ...);        // 속성 표 → Material
//   view.addTarget(node, 0, pipeline->kinds(), pipeline->passCount());
//
//   패스    기술의 pass 줄마다 종류 하나. 종류 이름을 이름표 → 등록된 이름(ScenePass::find) 차례로 찾아 있으면 그 종류(빌트인과 같은 패스에
//           섞여 그려짐), 없으면 만들 때 ScenePass::create(이름, sort=) 로 새로 등록합니다(전역 상한 SCENE_PASS_MAX). 그래서 같은 이름은 기술이
//           달라도, 다시 불러도 같은 종류입니다. 등록된 이름의 정렬 순서가 sort=(안 적으면 front)와 다르면 KIND_SORT 로 거절합니다(이름표의
//           종류는 지금처럼 sort= 를 보지 않음).
//           정점 꼴은 기술의 vertex 줄(location = 칸 차례). forward+ 판(clusterFragment=)은 GfxFeature::STORAGE_BUFFER 일 때만 만듭니다
//           (빌트인 Lit 과 같은 조건 — 클러스터 셰이더의 블롭이 저장 버퍼를 쓰므로).
//   세트 2  block 줄 = 정적 UBO 하나(바인딩 0), slot 줄 = 텍스처 배열, samplers = 샘플러 배열(모두 이 파이프라인의 기본 샘플러:
//           감싸기 REPEAT, 그 밖은 SamplerCreationOptions 기본값). 패스의 셰이더 가운데 세트 2 를 선언한 것은 모두 기술과 같아야 합니다
//           (타입별 개수, 블록 크기 = ShaderSetLayout::staticUboSize, 그 밖의 타입 없음). 어긋나면 만들기가 실패하고 이유를 남깁니다.
//   대체    slot 의 텍스처가 표에 없으면 white(1,1,1,1)·black(0,0,0,1)·normal(0.5,0.5,1,1 — 8비트 128,128,255) 1×1 RGBA8_UNORM.
//           이 파이프라인이 쓰는 것만 만듭니다.
//   컴퓨트  compute 줄은 자리만 있습니다(DataPipelineResult::COMPUTE 로 거절).
//   수명    DataPipeline 은 그것으로 만든 DataMaterial 보다 오래 살아야 합니다(감지 안 함). 불러온 뒤에는 바뀌지 않습니다.
//
// 변환기(DataMaterial): 값은 표 → 없으면 기술의 기본값(value 줄 — block 키마다 있어야 함, 파서가 봄). 타입이 다른 표 값은 없는 것으로
// 봅니다. 블록은 std140 오프셋(PipelineDescriptor::BlockMember::offset)에 그대로 씁니다(vec3 은 넷째 칸을 쓰지 않음, bool 은 uint 0·1).
// 식은 없습니다: 빌트인 Lit 이 하는 곱(방출 × 세기)은 셰이더가 하거나 표에 곱한 값을 두어야 합니다.
//   알파    표의 alphaMode(→ 기술의 기본값 → OPAQUE)가 pass 의 alpha= 목록에 드는 패스만 둡니다.
//   양면    기술이 doubleSided = yes 이고 표의 doubleSided(→ 기본값 → 0)가 1 이면 모든 패스의 컬링을 NONE 으로 둡니다.
//   대표색  Material::getRepresentativeColor 는 값을 내지 않습니다(씬 인스턴스 버퍼에는 0, 키 이름으로 짐작하지 않음).
// 텍스처 의존은 slot 키 가운데 표에 구운 텍스처가 있는 것만입니다(spec-07b Q7 (나)).

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"

#include "yr_material.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_material_asset.h"
#include "../core/yr_pipeline_descriptor.h"
#include "../shaders/yr_shader_asset.h"

namespace yr {

    /// 빌트인 종류 이름표의 한 줄. name 은 표를 건넨 동안 살아 있어야 합니다.
    struct DataPassName {
        const char* name = nullptr;
        ScenePass kind;
    };

    /// AssetLoader<DataPipeline> 의 문맥. 표는 등록한 동안(그 로더로 주문한 것이 다 끝날 때까지) 살아 있고 바뀌지 않아야 합니다.
    struct DataPipelineLoading {
        const DataPassName* builtins = nullptr;
        uint32_t builtinCount = 0;
    };

    /// 데이터 주도 파이프라인의 실패 이유. 로더 실패의 세부 값은 (패스 번호 << 8) | 이 값입니다(패스와 무관하면 패스 번호 0).
    /// 기술 읽기 실패(decode)는 (줄 번호 << 8) | PipelineDescriptor::Result(1~5)라 이 값들(32~)과 겹치지 않습니다.
    enum class DataPipelineResult : uint32_t {
        OK = 0,
        /// pass 줄이 없음.
        NO_PASS = 32,
        /// compute 줄이 있음(자리만, 아직 안 함).
        COMPUTE,
        /// 셰이더 의존이 ShaderAsset 이 아니거나(다른 T 로 만듦) 단계가 다름(vertex 에 조각 셰이더 등).
        SHADER_STAGE,
        /// 세트 2 를 선언한 셰이더에 블록·텍스처·샘플러 밖의 타입이 있거나, 정적 UBO 수가 기술과 다름(block 줄이 있으면 1, 없으면 0).
        SET_TYPES,
        /// 정적 UBO 블록 크기가 기술의 block 줄로 센 크기(PipelineDescriptor::blockSize)와 다름.
        BLOCK_SIZE,
        /// 텍스처 배열 크기가 slot 줄 수와 다름.
        TEXTURE_COUNT,
        /// 샘플러 배열 크기가 samplers 줄과 다름.
        SAMPLER_COUNT,
        /// 기술에 세트 2(block·slot·samplers)가 있는데 세트 2 를 선언한 셰이더가 없음.
        NO_SET,
        /// 새 종류를 등록하지 못함(SCENE_PASS_MAX).
        KIND_LIMIT,
        /// 셰이더 모듈·대체 텍스처·샘플러를 만들지 못함(Graphics::lastResult()·lastReason()).
        GRAPHICS,
        /// 그 이름으로 등록된 종류의 정렬 순서가 pass 줄의 sort= 와 다름.
        KIND_SORT,
    };

    class DataPipeline;
    class DataMaterial;
    template<> struct AssetLoader<DataPipeline>;
    template<> struct AssetLoader<DataMaterial>;

    class DataPipeline {
    public:
        DataPipeline() = default;
        ~DataPipeline();
        DataPipeline(const DataPipeline&) = delete;
        DataPipeline& operator=(const DataPipeline&) = delete;

        bool isCreated() const noexcept { return created; }
        const PipelineDescriptor& descriptor() const noexcept { return desc; }
        /// 기술의 pass 줄 수와 그 차례의 종류들(보기의 addTarget 에 그대로 줌).
        uint32_t passCount() const noexcept { return uint32_t(kinds_.size()); }
        const ScenePass* kinds() const noexcept { return kinds_.data(); }
        /// 종류 이름(기술의 pass 줄 첫 칸)의 종류. 없으면 빈 값.
        ScenePass findKind(const char* name) const noexcept;

        /// 패스 구성(RenderPlan)이 부릅니다: 선 구성들이 그리는 종류(비트 = 종류 번호)와 일부러 안 그리는 이름을 둡니다. active 면 그 뒤에 만들어지는
        /// 파이프라인마다, check 면 지금 있는 것도, 어느 쪽에도 없는 pass 줄을 경고 로그로 알립니다(파이프라인·종류마다 한 번). 관리자 스레드에서.
        static void setPlannedPasses(bool active, uint32_t kinds, Array<String>&& unused, bool check);

    private:
        friend struct AssetLoader<DataPipeline>;
        friend struct AssetLoader<DataMaterial>;
        struct Modules {
            ShaderModule vertex, fragment, srgbFragment;
            /// forward+ 판(clusterFragment 가 비면 변형 없음).
            ShaderModule clusterVertex, clusterFragment, clusterSrgbFragment;
        };
        PipelineDescriptor desc;
        Array<ScenePass> kinds_;
        Array<Modules> modules;
        /// 기술의 vertex 줄(location = 칸 차례).
        Array<VertexAttribute> attributes;
        /// 세트 2 를 만들 때 줄 셰이더(세트 2 를 선언한 첫 셰이더, 없으면 빈 핸들).
        ShaderModule setShader;
        /// PipelineDescriptor::Fallback 차례(쓰지 않는 것은 빈 핸들).
        Texture fallbacks[3];
        Sampler sampler;
        bool created = false;

        // 패스 구성과의 짝(setPlannedPasses): 만들어진 파이프라인들의 목록(cpp 의 표가 머리를 듦)과 이미 알린 종류(비트 = 종류 번호)
        struct Planned;
        void reportUnplanned(const Planned& planned);
        DataPipeline* previous = nullptr;
        DataPipeline* next = nullptr;
        uint32_t reported = 0;
    };

    /// decode → create 사이.
    struct DataPipelineStaged {
        PipelineDescriptor desc;
        /// 의존 차례의 셰이더 경로(겹침 없음).
        Array<String> shaders;
    };

    template<> struct AssetLoader<DataPipeline> {
        static constexpr AssetType TYPE = AssetType::PIPELINE_DESC;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Context = DataPipelineLoading;
        using Staged = DataPipelineStaged;

        static bool checkContext(const Context& context);
        static bool dependencies(const Context& context, const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail);
        static bool decode(const Context& context, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail);
        template<bool MT> static bool create(const Context& context, Staged&& staged, const detail::AssetDepsOf<MT>& deps, DataPipeline* out,
                                             uint32_t* detail) {
            Array<detail::AssetRefOf<ShaderAsset, MT>> held(staged.shaders.size());
            Array<const ShaderAsset*> shaders(staged.shaders.size());
            for (size_t i = 0; i < staged.shaders.size(); ++i) {
                held[i] = deps.template get<ShaderAsset>(i);
                shaders[i] = held[i].get();   // 다른 T 로 만든 의존이면 비어 SHADER_STAGE
            }
            return build(context, std::move(staged), shaders.data(), out, detail);
        }
        /// create 의 타입과 무관한 몸통(yr_data_pipeline.cpp). shaders 는 staged.shaders 차례(nullptr 이면 없음).
        static bool build(const Context& context, Staged&& staged, const ShaderAsset* const* shaders, DataPipeline* out, uint32_t* detail);
    };

    /// 범용 변환기가 만드는 머티리얼(머리말 "변환기"). 불러온 뒤 값을 바꾸는 길은 없습니다(새 표로 다시 만듦).
    class DataMaterial : public Material {
    public:
        const DataPipeline* pipeline() const noexcept { return owner; }

    private:
        friend struct AssetLoader<DataMaterial>;
        const DataPipeline* owner = nullptr;
        UniformBuffer block;
        /// slot 차례(대체 텍스처 포함). 세트가 가리키는 동안 쥠.
        Array<Texture> textures;
    };

    /// AssetLoader<DataMaterial> 의 문맥. 파이프라인은 만든 것이어야 하고, 등록한 동안 살아 있어야 합니다.
    struct DataMaterialLoading {
        const DataPipeline* pipeline = nullptr;
    };

    /// AssetLoader<DataMaterial> 의 실패 세부 값(MaterialAsset::Result 1~4 와 겹치지 않는 번호).
    enum class DataMaterialLoadResult : uint32_t {
        /// 블록 값이 유한하지 않음.
        BAD_VALUE = 16,
        /// 값 버퍼·세트·조리법을 만들지 못함(Graphics::lastResult()·lastReason()).
        GRAPHICS = 17,
    };

    struct DataMaterialStaged {
        MaterialAsset table;
        /// slot 차례마다 의존 번호(없으면 ~0u).
        Array<uint32_t> textureDeps;
    };

    template<> struct AssetLoader<DataMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Context = DataMaterialLoading;
        using Staged = DataMaterialStaged;

        static bool checkContext(const Context& context);
        static bool dependencies(const Context& context, const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail);
        static bool decode(const Context& context, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail);
        template<bool MT> static bool create(const Context& context, Staged&& staged, const detail::AssetDepsOf<MT>& deps, DataMaterial* out,
                                             uint32_t* detail) {
            Array<detail::AssetRefOf<Texture, MT>> held(staged.textureDeps.size());
            Array<const Texture*> textures(staged.textureDeps.size(), nullptr);
            for (size_t s = 0; s < staged.textureDeps.size(); ++s) {
                if (staged.textureDeps[s] == ~0u) { continue; }
                held[s] = deps.template get<Texture>(staged.textureDeps[s]);
                textures[s] = held[s].get();   // 다른 T 로 만든 의존이면 비어 대체 텍스처
            }
            return build(context, staged, textures.data(), out, detail);
        }
        /// create 의 타입과 무관한 몸통(yr_data_pipeline.cpp). textures 는 slot 차례(nullptr 이면 대체).
        static bool build(const Context& context, const Staged& staged, const Texture* const* textures, DataMaterial* out, uint32_t* detail);
    };
}

#endif // YR_DATA_PIPELINE_H_
