#ifndef YR_MATERIAL_FORMAT_H_
#define YR_MATERIAL_FORMAT_H_

// 머티리얼 속성 표(.yrmat)의 파일 꼴(spec-07b Q7). 가져오기 도구(tools/yr_gltf)가 쓰고 런타임 로더(K6c)가 읽습니다. 불변 데이터이고
// GPU 객체가 아닙니다. 엔진의 다른 헤더에 기대지 않습니다.
//
// 모든 값은 리틀 엔디언이고 칸은 4 바이트 단위로 붙어 있습니다. 차례:
//   MaterialFileHeader
//   MaterialFileProperty × propertyCount    키(UTF-8 바이트) 사전순. 같은 키는 없습니다.
//   MaterialFileTexture  × textureCount     TEXTURE 속성이 번호로 가리킴.
//   글자 칸 stringBytes(키·문자열 값·경로. 끝 0 없음, 길이로 셈) + 4 바이트 맞춤 0 채움
// 파일 크기는 이 합과 같아야 합니다.
//
// 키는 glTF 이름 그대로입니다. pbrMetallicRoughness 아래 값은 그 이름만 씁니다(baseColorFactor·metallicRoughnessTexture).
// 확장 값은 <확장 이름>.<값 이름>(KHR_materials_clearcoat.clearcoatFactor), 텍스처 정보의 값은 <텍스처 키>.<값 이름>(normalTexture.scale)
// 처럼 점으로 잇습니다. 도구가 모르는 확장도 숫자·불·문자열·텍스처 값은 그대로 담고, extras 는 JSON 문자열 하나(키 extras)로 담습니다.
// 알파 꼴은 문자열(alphaMode = OPAQUE·MASK·BLEND), 양면은 불(doubleSided)입니다. 이름은 문자열 name 입니다.

#include <cstdint>

namespace yr {

    /// 'YRMA'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t MATERIAL_FILE_MAGIC = 0x414D5259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t MATERIAL_FILE_VERSION = 1;

    /// 속성 값의 타입. 값이 파일에 그대로 들어가므로 새 타입은 맨 뒤에 붙입니다.
    enum class MaterialValueType : uint32_t {
        /// value[0] 이 float.
        FLOAT,
        VEC2,
        VEC3,
        VEC4,
        /// value[0] 이 int32.
        INT,
        /// value[0] 이 0 또는 1.
        BOOL,
        /// value[0] = 글자 칸 오프셋, value[1] = 길이.
        STRING,
        /// value[0] = 텍스처 표 번호.
        TEXTURE,
    };
    constexpr uint32_t MATERIAL_VALUE_TYPE_COUNT = 8;

    struct MaterialFileHeader {
        uint32_t magic;
        uint32_t version;
        uint32_t propertyCount;
        uint32_t textureCount;
        uint32_t stringBytes;
        uint32_t reserved;
    };

    struct MaterialFileProperty {
        /// 글자 칸 안 키.
        uint32_t keyOffset;
        uint32_t keyLength;
        /// MaterialValueType
        uint32_t type;
        uint32_t reserved;
        /// 타입에 따라 float 또는 uint32·int32 넷(MaterialValueType 의 설명). 쓰지 않는 칸은 0.
        uint32_t value[4];
    };

    /// glTF 샘플러 값(0 은 지정 없음 — 런타임이 고름).
    enum MaterialFileFilter : uint32_t {
        MATERIAL_FILTER_UNSET = 0,
        MATERIAL_FILTER_NEAREST = 9728,
        MATERIAL_FILTER_LINEAR = 9729,
        MATERIAL_FILTER_NEAREST_MIPMAP_NEAREST = 9984,
        MATERIAL_FILTER_LINEAR_MIPMAP_NEAREST = 9985,
        MATERIAL_FILTER_NEAREST_MIPMAP_LINEAR = 9986,
        MATERIAL_FILTER_LINEAR_MIPMAP_LINEAR = 9987,
    };
    enum MaterialFileWrap : uint32_t {
        MATERIAL_WRAP_REPEAT = 10497,
        MATERIAL_WRAP_CLAMP_TO_EDGE = 33071,
        MATERIAL_WRAP_MIRRORED_REPEAT = 33648,
    };

    /// MaterialFileTexture::flags
    enum MaterialFileTextureFlags : uint32_t {
        /// 구운 KTX2 가 있음(path 가 TEXTURE 애셋의 가상 경로). 없으면 쓰는 파이프라인 기술에 없는 키라 굽지 않은 것이고, path 는 비어 있음.
        MATERIAL_TEXTURE_BAKED = 1u << 0,
        /// sRGB 로 구움(기본색·방출 등). 없으면 선형. BAKED 일 때만 뜻이 있음.
        MATERIAL_TEXTURE_SRGB = 1u << 1,
        /// KHR_texture_transform 이 있음(offset·rotation·scale·transformTexCoord).
        MATERIAL_TEXTURE_TRANSFORM = 1u << 2,
    };

    struct MaterialFileTexture {
        /// 구운 텍스처의 가상 경로(TEXTURE 애셋). 굽지 않았으면 길이 0.
        uint32_t pathOffset;
        uint32_t pathLength;
        /// 원본 이미지 이름(glTF image 의 uri 또는 name, 없으면 image 번호). 알림·도구용.
        uint32_t sourceOffset;
        uint32_t sourceLength;
        /// MaterialFileTextureFlags 의 합.
        uint32_t flags;
        /// uv 칸(glTF texCoord).
        uint32_t texCoord;
        /// MaterialFileFilter·MaterialFileWrap 값. wrap 은 지정 없으면 REPEAT(glTF 기본).
        uint32_t magFilter;
        uint32_t minFilter;
        uint32_t wrapS;
        uint32_t wrapT;
        /// KHR_texture_transform. 없으면 offset 0·rotation 0·scale 1·transformTexCoord = texCoord.
        float offset[2];
        float rotation;
        float scale[2];
        uint32_t transformTexCoord;
    };

    static_assert(sizeof(MaterialFileHeader) == 24, "material file layout");
    static_assert(sizeof(MaterialFileProperty) == 32, "material file layout");
    static_assert(sizeof(MaterialFileTexture) == 64, "material file layout");
}

#endif // YR_MATERIAL_FORMAT_H_
