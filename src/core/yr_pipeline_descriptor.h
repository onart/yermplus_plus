#ifndef YR_PIPELINE_DESCRIPTOR_H_
#define YR_PIPELINE_DESCRIPTOR_H_

// 파이프라인 기술(.yrpipe, PIPELINE_DESC 애셋)의 런타임 판(spec-07b Q7). 문법은 src/scene/lit.yrpipe 머리 주석이고, 가져오기 도구
// (tools/yr_gltf)가 같은 원본을 읽습니다. 텍스트이고 굽지 않습니다. 불변 데이터라 만든 뒤에는 아무 스레드에서나 읽습니다.
//
//   정점    vertex 줄의 칸을 차례대로 붙인 꼴(MeshVertexLayout). 칸마다 오프셋을 4 바이트에 맞추고 보폭은 끝을 4 바이트에 맞춘 값입니다
//           (도구가 굽는 꼴과 같음). 파이프라인 조리법의 정점 꼴과는 MeshVertexLayout::matches 로 대조합니다.
//   값      value 줄: 머티리얼 키(glTF 이름)·타입·기본값. 변환기가 속성 표에 키가 없을 때 이 기본값을 씁니다.
//   텍스처  texture 줄: 키·색 공간·쓰는 채널. 변환기 로더는 이 키의 텍스처만 의존으로 냅니다(spec-07b Q7 (나)).
//   알파    alpha 줄: 받는 glTF 알파 꼴. doubleSided 줄: 양면을 받는가(없으면 no).
//   패스    pass 줄(spec-07b Q7-2 K6d): 종류 이름 → 셰이더 애셋 경로(정점·조각, sRGB·클러스터 판)와 상태. 데이터 주도 파이프라인
//           (scene/yr_data_pipeline.h)이 읽습니다. 종류 이름이 문맥의 빌트인 이름표에 있으면 그 종류, 없으면 새로 등록합니다.
//   세트 2  block 줄: 정적 UBO 블록 하나의 멤버(키 → 타입, 차례대로). 오프셋은 여기서 std140 으로 셉니다(블롭과의 크기 대조는 변환기).
//           slot 줄: 텍스처 배열의 칸(차례대로, 키 + 대체 텍스처). samplers 줄: 샘플러 배열 크기.
//   컴퓨트  compute 줄은 자리만 있습니다(읽어 세기만 하고, 데이터 주도 파이프라인이 "아직 안 함"으로 거절).
// 모르는 키는 거절합니다(UNKNOWN_KEY).
//
//   assets.addLoader<PipelineDescriptor>();
//   assets.load<PipelineDescriptor>("scene/lit", ...);   // 실패의 detail 은 (줄 번호 << 8) | Result

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "yr_asset_manager.h"
#include "yr_gfx_resource.h"
#include "yr_material_format.h"
#include "yr_mesh_asset.h"

namespace yr {

    class PipelineDescriptor {
    public:
        enum class Result : uint32_t {
            OK,
            /// '키 = 값' 이 아닌 줄, 칸 꼴이 틀림(정점 칸 <의미>:<형식>x<성분 수>, 기본값 개수 등).
            SYNTAX,
            /// 모르는 줄 키·의미·형식·값 타입·색 공간·알파 꼴.
            UNKNOWN_KEY,
            /// 값이 맞지 않음(성분 수 1~4 밖, 정규화를 못 하는 형식, 기본값이 수가 아님·유한하지 않음, 채널 글자, yes·no 밖).
            BAD_VALUE,
            /// 같은 줄 키(name·vertex·doubleSided)·정점 의미·값 키·텍스처 키가 둘.
            DUPLICATE,
            /// vertex 줄이 없거나 POSITION 이 없음. block 키에 같은 타입의 value 줄이 없거나 slot 키에 texture 줄이 없음(줄 번호는 그
            /// block·slot 줄).
            MISSING,
        };

        /// value 줄 하나.
        struct Value {
            std::string key;
            /// FLOAT·VEC2~4·INT·BOOL·STRING(TEXTURE 는 없음 — texture 줄).
            MaterialValueType type = MaterialValueType::FLOAT;
            /// FLOAT·VEC 의 성분(나머지 0).
            float number[4] = { 0, 0, 0, 0 };
            /// INT 의 값, BOOL 이면 0·1.
            int32_t integer = 0;
            /// STRING 의 값.
            std::string text;
        };

        /// 쓰는 채널(TextureUse::channels).
        enum Channel : uint8_t { CHANNEL_R = 1, CHANNEL_G = 2, CHANNEL_B = 4, CHANNEL_A = 8 };
        /// texture 줄 하나.
        struct TextureUse {
            std::string key;
            bool srgb = false;
            /// Channel 의 합.
            uint8_t channels = 0;
        };

        /// 받는 알파 꼴(alphaModes()).
        enum Alpha : uint8_t { ALPHA_OPAQUE = 1, ALPHA_MASK = 2, ALPHA_BLEND = 4 };

        /// 정렬(pass 줄 sort=, 새 종류만). ViewSortOrder(scene/yr_scene.h)와 같은 차례입니다.
        enum Sort : uint8_t { SORT_NONE, SORT_FRONT_TO_BACK, SORT_BACK_TO_FRONT };

        /// pass 줄 하나: `pass = <종류> <키>=<값> ...`. 빈 문자열은 없음.
        struct Pass {
            std::string kind;
            /// 셰이더 애셋 경로(SHADER). vertex 는 반드시 있음, fragment 가 비면 조각 셰이더 없음(깊이만, fragment=none).
            std::string vertex, fragment;
            /// sRGB 색 타깃용 조각 셰이더(Material::setSrgbFragmentShader). fragment 가 있어야 함.
            std::string srgbFragment;
            /// forward+ 판(Material::setLightClusterShaders): clusterFragment 가 있으면 변형이 있음. clusterVertex 가 비면 vertex.
            std::string clusterVertex, clusterFragment, clusterSrgbFragment;
            /// depth=off 면 시험 안 함. 기본 GREATER·씀.
            bool depthTest = true;
            CompareOp depthCompare = CompareOp::GREATER;
            bool depthWrite = true;
            /// blend=overwrite(기본)·normal·pma·add. 색 타깃 0 에만.
            AlphaBlend blend;
            Culling cull = Culling::BACK;
            FrontFace frontFace = FrontFace::CLOCKWISE;
            Topology topology = Topology::TRIANGLE_LIST;
            /// bias=<상수>,<기울기>,<한계>. 기본 0.
            float depthBias[3] = { 0, 0, 0 };
            /// colorWrite=<r·g·b·a 조합 | 0>. 모든 색 타깃에 같은 값.
            uint8_t colorWriteMask = COLOR_WRITE_ALL;
            /// 새 종류로 등록할 때의 정렬(빌트인 종류에는 쓰지 않음).
            Sort sort = SORT_FRONT_TO_BACK;
            /// alpha=<OPAQUE,MASK,BLEND 의 쉼표 목록>: 머티리얼의 alphaMode 가 이 안이면 이 패스를 둡니다. 기본은 셋 다.
            uint8_t alphaModes = 7;
        };
        /// block 줄 하나. key 가 비면 빈칸(`-`, 0 으로 채움).
        struct BlockMember {
            std::string key;
            /// FLOAT·VEC2~4·INT·BOOL.
            MaterialValueType type = MaterialValueType::FLOAT;
            /// std140 오프셋(바이트).
            uint32_t offset = 0;
        };
        /// slot 줄의 대체 텍스처(표에 그 키의 텍스처가 없을 때). 1×1 RGBA8_UNORM.
        enum Fallback : uint8_t { FALLBACK_WHITE, FALLBACK_BLACK, FALLBACK_NORMAL };
        /// slot 줄 하나(텍스처 배열의 칸 = 줄 차례).
        struct Slot {
            std::string key;
            Fallback fallback = FALLBACK_WHITE;
        };

        PipelineDescriptor() = default;

        /// 텍스트(UTF-8, 줄 끝 LF·CRLF, 앞 BOM 허용)를 읽습니다. 실패하면 out 은 그대로이고, line 이 있으면 틀린 줄 번호(1부터, 줄과
        /// 무관한 MISSING 은 0)를 씁니다.
        static Result parse(const char* text, size_t size, PipelineDescriptor* out, uint32_t* line = nullptr);

        const std::string& name() const noexcept { return name_; }
        const MeshVertexLayout& vertexLayout() const noexcept { return layout_; }
        const std::vector<Value>& values() const noexcept { return values_; }
        const std::vector<TextureUse>& textures() const noexcept { return textures_; }
        /// 그 키의 값 줄·텍스처 줄. 없으면 nullptr.
        const Value* findValue(const char* key) const noexcept;
        const TextureUse* findTexture(const char* key) const noexcept;
        /// Alpha 의 합.
        uint8_t alphaModes() const noexcept { return alpha_; }
        bool doubleSided() const noexcept { return doubleSided_; }
        const std::vector<Pass>& passes() const noexcept { return passes_; }
        const std::vector<BlockMember>& block() const noexcept { return block_; }
        /// 블록의 std140 크기(마지막 멤버 끝, 16 으로 올리지 않음 — 셰이더 블롭의 ShaderSetLayout::staticUboSize 와 같은 셈). 블록 없으면 0.
        uint32_t blockSize() const noexcept { return blockSize_; }
        const std::vector<Slot>& slots() const noexcept { return slots_; }
        uint32_t samplerCount() const noexcept { return samplers_; }
        /// compute 줄 수(자리만).
        uint32_t computeCount() const noexcept { return compute_; }

    private:
        std::string name_;
        MeshVertexLayout layout_;
        std::vector<Value> values_;
        std::vector<TextureUse> textures_;
        uint8_t alpha_ = 0;
        bool doubleSided_ = false;
        std::vector<Pass> passes_;
        std::vector<BlockMember> block_;
        uint32_t blockSize_ = 0;
        std::vector<Slot> slots_;
        uint32_t samplers_ = 0;
        uint32_t compute_ = 0;
    };

    /// 실패의 세부 값은 (줄 번호 << 8) | PipelineDescriptor::Result.
    template<> struct AssetLoader<PipelineDescriptor> {
        static constexpr AssetType TYPE = AssetType::PIPELINE_DESC;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = PipelineDescriptor;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const PipelineDescriptor::Result r = PipelineDescriptor::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = (line << 8) | uint32_t(r);
            return r == PipelineDescriptor::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, PipelineDescriptor* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_PIPELINE_DESCRIPTOR_H_
