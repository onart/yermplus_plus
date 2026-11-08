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
// 패스·세트 2 꼴(spec-07b Q7-2)은 K6d 가 더합니다. 모르는 키는 거절합니다(UNKNOWN_KEY).
//
//   assets.addLoader<PipelineDescriptor>();
//   assets.load<PipelineDescriptor>("scene/lit", ...);   // 실패의 detail 은 (줄 번호 << 8) | Result

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "yr_asset_manager.h"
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
            /// vertex 줄이 없거나 POSITION 이 없음.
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

    private:
        std::string name_;
        MeshVertexLayout layout_;
        std::vector<Value> values_;
        std::vector<TextureUse> textures_;
        uint8_t alpha_ = 0;
        bool doubleSided_ = false;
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
