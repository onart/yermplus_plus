#ifndef YR_SHADER_FORMAT_H_
#define YR_SHADER_FORMAT_H_

// 구운 셰이더 컨테이너(.yrsh)의 형식 정의. 굽는 도구(tools/yr_shaderc)와 엔진(yr_shader_blob.h)이 함께 씁니다.
// 의존이 없어야 하므로 <cstdint> 말고는 아무것도 끌어오지 않습니다.
//
// 한 파일 = 셰이더 한 단계. 임베드(C 배열 헤더)와 asset 파일은 같은 바이트이고 읽는 코드도 하나입니다.
// 리틀 엔디언 고정, 모든 필드는 4바이트 정렬, 블롭 시작도 4바이트 정렬입니다.
//
//   [ShaderFileHeader] [ShaderVertexInput × n] [ShaderCombinedPair × n] [블롭들]
//
// 바인딩 모델(타이트 팩): 세트 안에서 ShaderResourceType 순서대로 훑으며 개수가 0 이 아닌 타입에만
// 0, 1, 2, … 바인딩을 줍니다. 타입당 바인딩 하나이고 개수는 디스크립터 배열 크기입니다.
// 예외로 SAMPLED_TEXTURE·SAMPLER 는 세트 안에 변수를 여럿 둘 수 있습니다(spec-09b RT3a — 2D·3D·큐브를 한 세트에). 그 타입의 변수들은
// 바인딩이 이어지고(바인딩 순서 = 원소 순서), 타입의 원소는 변수들을 바인딩 순서로 이어 붙인 것입니다(개수 = 원소 합, 세트 만들기의
// 목록도 이 순서). 변수가 새로 시작하는 원소는 ShaderSetLayout::textureSplits·samplerSplits 의 비트이고, 그 타입의 바인딩 수는
// 비트 수 + 1 이라 뒤 타입의 바인딩 번호가 그만큼 밀립니다. D3D 레지스터·GL 유닛은 원소마다 이어지므로 배열 하나와 같은 꼴입니다.
// 이 나열 순서가 구운 셰이더와 엔진 사이의 ABI 라, 새 타입은 언제나 맨 뒤에 붙이고
// SHADER_RESOURCE_TYPE_ORDER 에도 같이 적습니다. 낡은 산출물은 resourceOrderHash 대조로 걸립니다.
//
// 세트가 없는 백엔드의 자리:
//   GL·GLES·WebGL  UBO 블록 이름 yr_s<세트>_b<바인딩>, push 블록 이름 yr_push, 결합 샘플러 이름은 쌍의 내용으로(ShaderCombinedPair).
//                  push UBO 바인딩 포인트는 SHADER_GL_PUSH_BINDING 이고 세트들은 그 다음부터 씁니다.
//   GL(GLSL 460)   UBO·텍스처 바인딩을 셰이더에 굽습니다(layout(binding=)). 단계와 무관한 규칙이라 정점·조각 셰이더를 따로 구워도 맞물립니다.
//                  UBO 지점: 세트 s 는 1 + s × SHADER_GL_UBO_SET_STRIDE 부터 정적 UBO 칸, 이어서 동적 UBO 칸.
//                  텍스처 유닛: 세트 s 는 s × SHADER_GL_TEXTURE_SET_STRIDE 부터 결합 샘플러 칸, 이어서 텍스처 칸(그 텍스처와 짝지은
//                  샘플러를 같은 유닛에 묶음). 세트 하나가 폭을 넘거나 한 텍스처를 샘플러 둘과 짝지으면 GLSL 블롭이 없습니다.
//                  저장 버퍼(블록 이름 yr_s<세트>_b<바인딩>)와 저장 텍스처(변수 이름 yr_s<세트>_b<바인딩>)는 굽지 않고, 엔진이 링크 뒤
//                  파이프라인마다 0 부터 차례로 저장 버퍼 지점·이미지 유닛을 매깁니다(최소 보장이 작아 세트마다 고정 폭을 줄 수 없음).
//   GLES·WebGL     ES 300 은 binding 한정자가 없어 엔진이 링크 뒤 이름으로 바인딩 포인트·텍스처 유닛을 정합니다.
//   D3D11          레지스터를 단계마다 평탄화(d3d11Register). push 는 b<SHADER_D3D11_PUSH_REGISTER>.
//                  저장 버퍼·저장 텍스처는 읽기만 하면 t(SRV), 쓰면 u(UAV)입니다(D3D12 도 같음).
//   D3D12          space = 세트, 레지스터는 space 안에서 평탄화(d3d12Register). push 는 루트 상수
//                  b<SHADER_D3D12_PUSH_REGISTER>, space<SHADER_D3D12_PUSH_SPACE>.
//   WebGPU         @group = 세트, @binding = 바인딩 그대로. push 는 @group(SHADER_WGSL_PUSH_GROUP) @binding(0) 의
//                  uniform 이라, push 를 쓰는 셰이더는 그 세트를 쓰지 못합니다.

#include <cstdint>

namespace yr {

    /// 블롭 종류. GLES 와 WebGL 은 ESSL 하나를 같이 씁니다.
    enum class ShaderTarget : uint32_t {
        /// Vulkan. SPIR-V 1.0 단어열(#pragma yr_ray_query 셰이더는 1.4, SHADER_FLAG_RAY_QUERY).
        SPIRV,
        /// GL 4.6 core. GLSL 460 텍스트(끝에 NUL, size 에는 들지 않음).
        GLSL,
        /// GLES 3.0·WebGL 2. GLSL ES 300 텍스트(끝에 NUL, size 에는 들지 않음).
        ESSL,
        /// D3D11. FXC SM 5.0 바이트코드.
        DXBC,
        /// D3D12. DXC SM 6.0 DXIL(서명됨, #pragma yr_ray_query 셰이더는 SM 6.5).
        DXIL,
        /// WebGPU. WGSL 텍스트(끝에 NUL, size 에는 들지 않음).
        WGSL,
        /// GLES 3.0 의 framebuffer fetch 판(EXT_shader_framebuffer_fetch). 입력 첨부를 쓰는 조각 셰이더에만 있습니다(ESSL 은 텍스처 판).
        /// 입력 첨부 a 는 `layout(location = a) inout` 변수이고 세트에 자리가 없습니다. 결합 쌍 표는 ESSL 과 같이 쓰되 입력 첨부의 쌍은 이 판에 없습니다.
        ESSL_FETCH,
    };
    constexpr uint32_t SHADER_TARGET_COUNT = 7;

    /// 단계는 원본 확장자로 정합니다(.vert .frag .geom .tesc .tese .comp).
    enum class ShaderStage : uint32_t {
        VERTEX,
        FRAGMENT,
        GEOMETRY,
        TESS_CONTROL,
        TESS_EVALUATION,
        COMPUTE,
    };
    constexpr uint32_t SHADER_STAGE_COUNT = 6;

    /// 리소스 타입. 나열 순서가 ABI 입니다(위 머리 주석). 새 타입은 맨 뒤에.
    enum class ShaderResourceType : uint32_t {
        STATIC_UBO,
        /// 원본에서 YR_DYNAMIC_UBO 로 선언한 것(블록 이름 접두사 yr_dyn_).
        DYNAMIC_UBO,
        /// 준고급. D3D·WebGPU 에는 블롭이 없습니다.
        COMBINED_SAMPLER,
        /// 서브패스 입력(원본의 YR_INPUT_ATTACHMENTS(set, mask)). 배열 칸 j = mask 의 j 번째 비트(사슬 색 첨부 번호). 조각 셰이더만.
        /// Vulkan 은 subpassInput, 그 밖의 블롭은 같은 자리의 텍스처 배열(texelFetch(gl_FragCoord))이고, D3D 레지스터는 t, GL 텍스처 유닛은
        /// 그 세트의 결합 샘플러·텍스처 칸 뒤, ESSL_FETCH 는 자리 없음입니다.
        INPUT_ATTACHMENT,
        STATIC_STORAGE,
        /// 원본에서 YR_DYNAMIC_SSBO 로 선언한 것(블록 이름 접두사 yr_dyn_).
        DYNAMIC_STORAGE,
        SAMPLED_TEXTURE,
        SAMPLER,
        /// 저장 이미지(image2D). 원본에 포맷 한정자가 있어야 하고, 세트 안에서 포맷·접근은 하나입니다(ShaderSetLayout).
        STORAGE_TEXTURE,
        /// 가속 구조(TLAS, accelerationStructureEXT, spec-09a RT2). Vulkan ACCELERATION_STRUCTURE_KHR, D3D12 t 레지스터(SRV). 그 밖의
        /// 대상에는 블롭이 없습니다(#pragma yr_ray_query 셰이더만 씀).
        ACCELERATION_STRUCTURE,
        /// 자원 표(spec-34 IBc, 원본의 YR_TEXTURE_TABLE(set, 0, name) + #pragma yr_texture_table): 크기 없는 texture2D 배열 하나가 세트를
        /// 통째로 차지합니다(그 세트에 다른 자원이면 도구가 거절, 바인딩 0). 개수는 늘 1 이고 칸 수는 묶는 TextureTable 이 정합니다.
        /// Vulkan 은 가변 개수 SAMPLED_IMAGE 배열, D3D12 는 크기 없는 t 범위(space = 세트)입니다. 그 밖의 대상에는 블롭이 없습니다.
        TEXTURE_TABLE,
    };
    constexpr uint32_t SHADER_RESOURCE_TYPE_COUNT = 11;

    /// ShaderResourceType 의 나열 순서. 열거형을 고치면 이것도 같이 고칩니다(아래 static_assert 가 개수를 봅니다).
    constexpr char SHADER_RESOURCE_TYPE_ORDER[] =
        "STATIC_UBO,DYNAMIC_UBO,COMBINED_SAMPLER,INPUT_ATTACHMENT,STATIC_STORAGE,DYNAMIC_STORAGE,SAMPLED_TEXTURE,SAMPLER,STORAGE_TEXTURE,"
        "ACCELERATION_STRUCTURE,TEXTURE_TABLE";

    /// 세트 상한.
    constexpr uint32_t SHADER_SET_COUNT = 4;
    /// 입력 첨부 마스크의 비트 수(사슬 색 첨부 수 = TargetLayout::MAX_COLOR_TARGETS).
    constexpr uint32_t SHADER_INPUT_ATTACHMENT_MAX = 4;
    /// 입력 첨부 마스크에서 깊이 입력(YR_INPUT_DEPTH, SubpassDepth::INPUT)의 비트. 색 비트들 뒤라 배열의 마지막 칸입니다.
    constexpr uint32_t SHADER_INPUT_DEPTH_BIT = 1u << SHADER_INPUT_ATTACHMENT_MAX;
    /// push 상수 상한(Vulkan 최소 보장).
    constexpr uint32_t SHADER_PUSH_CONSTANT_MAX = 128;

    constexpr uint32_t SHADER_GL_PUSH_BINDING = 0;
    /// GL(GLSL 460) 세트 하나가 쓰는 UBO 바인딩 지점 수와 텍스처 유닛 수(머리 주석의 굽기 규칙). 4 세트 전부가 GL 4.6 최소 보장
    /// (GL_MAX_UNIFORM_BUFFER_BINDINGS 84, GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS 80) 안에 듭니다.
    constexpr uint32_t SHADER_GL_UBO_SET_STRIDE = 16;
    constexpr uint32_t SHADER_GL_TEXTURE_SET_STRIDE = 16;
    constexpr uint32_t SHADER_D3D11_PUSH_REGISTER = 0;
    constexpr uint32_t SHADER_D3D12_PUSH_REGISTER = 0;
    constexpr uint32_t SHADER_D3D12_PUSH_SPACE = SHADER_SET_COUNT;
    constexpr uint32_t SHADER_WGSL_PUSH_GROUP = SHADER_SET_COUNT - 1;

    /// 'Y' 'R' 'S' 'H'.
    constexpr uint32_t SHADER_FILE_MAGIC = 0x48535259u;
    /// 형식이 바뀌면 올립니다.
    constexpr uint32_t SHADER_FILE_VERSION = 10;  // 5: ShaderSetLayout::staticUboSize(spec-07b K6d), 6: textureSplits·samplerSplits(spec-09b RT3a),
                                                  // 7: storageArray(spec-04r G10), 8: sampleType·정수 이미지 포맷(spec-04r G10c),
                                                  // 9: depthLoadTextures(spec-09c RT4b), 10: TEXTURE_TABLE(spec-34 IBc — ShaderSetLayout 68 바이트)
    /// ShaderFileHeader::flags 의 비트. ray query 셰이더(원본의 #pragma yr_ray_query): SPIR-V 1.4·DXIL SM 6.5 블롭만 있고, 장치가
    /// GfxFeature::RAY_QUERY 여야 모듈을 만듭니다.
    constexpr uint32_t SHADER_FLAG_RAY_QUERY = 1u;
    /// 다중 표본 입력 판(#pragma yr_input_multisample, spec-04q G9c): 입력 첨부를 표본마다 읽음 — 표본 수 > 1 사슬의 서브패스 전용.
    constexpr uint32_t SHADER_FLAG_INPUT_MULTISAMPLE = 4u;
    /// 벗긴 컨테이너(spec-26 — Release·내보내기 판, ShaderStrip): 남긴 대상 집합(1 << ShaderTarget 의 합)이 SHADER_FLAG_KEPT_SHIFT 부터의
    /// 비트에 들고, 그 밖 대상의 블롭은 벗겨 없습니다. 벗기지 않은 컨테이너는 이 비트와 남긴 집합 비트가 모두 0 입니다.
    constexpr uint32_t SHADER_FLAG_STRIPPED = 2u;
    constexpr uint32_t SHADER_FLAG_KEPT_SHIFT = 8;
    constexpr uint32_t SHADER_FLAG_KEPT_MASK = ((1u << SHADER_TARGET_COUNT) - 1u) << SHADER_FLAG_KEPT_SHIFT;
    /// ShaderSetLayout::d3d11Register·d3d12Register 에서 "그 타입 없음".
    constexpr uint8_t SHADER_NO_REGISTER = 0xFF;

    /// FNV-1a 32비트. 순서 해시용입니다.
    constexpr uint32_t shaderFormatHash32(const char* s) {
        uint32_t h = 2166136261u;
        for(; *s; ++s) { h = (h ^ static_cast<uint8_t>(*s)) * 16777619u; }
        return h;
    }

    constexpr uint32_t shaderFormatCountItems(const char* s) {
        uint32_t n = 1;
        for(; *s; ++s) { n += (*s == ','); }
        return n;
    }
    static_assert(shaderFormatCountItems(SHADER_RESOURCE_TYPE_ORDER) == SHADER_RESOURCE_TYPE_COUNT,
                  "SHADER_RESOURCE_TYPE_ORDER 와 ShaderResourceType 의 개수가 다릅니다.");

    /// 타입 나열 순서의 해시. 구운 파일의 resourceOrderHash 와 다르면 읽지 않습니다.
    constexpr uint32_t SHADER_RESOURCE_ORDER_HASH = shaderFormatHash32(SHADER_RESOURCE_TYPE_ORDER);

    /// 저장 텍스처의 포맷 한정자. 이름은 TextureFormat 과 같은 표기입니다(GLSL rgba8·r8·rg8·rgba16f·r32f·r32ui·r32i·rg32ui). 새 값은 맨 뒤에.
    enum class ShaderImageFormat : uint8_t {
        NONE,
        RGBA8_UNORM,
        R8_UNORM,
        RG8_UNORM,
        RGBA16_FLOAT,
        R32_FLOAT,
        /// 정수(spec-04r G10c, uimage2D·iimage2D). 원자 연산은 아직 없습니다.
        R32_UINT,
        R32_SINT,
        RG32_UINT,
    };

    /// 저장 리소스의 접근. 원본의 readonly(NonWritable)·writeonly(NonReadable) 한정자에서 옵니다.
    enum class ShaderStorageAccess : uint8_t {
        READ_WRITE,
        READ_ONLY,
        WRITE_ONLY,
    };

    /// SAMPLED_TEXTURE·SAMPLER 의 변수 나눔 비트가 닿는 원소 수. 변수를 여럿 둔 타입은 원소가 이 안이어야 합니다(도구가 거절).
    constexpr uint32_t SHADER_SPLIT_ELEMENT_MAX = 32;

    /// 세트 하나의 레이아웃.
    struct ShaderSetLayout {
        /// 타입별 개수(디스크립터 배열 크기). 0 이면 그 타입 없음.
        uint16_t count[SHADER_RESOURCE_TYPE_COUNT];
        /// D3D11 레지스터 시작 번호(b·t·s·u 는 타입이 정함, 저장 버퍼는 읽기 전용이면 t). 없으면 SHADER_NO_REGISTER.
        uint8_t d3d11Register[SHADER_RESOURCE_TYPE_COUNT];
        /// D3D12 레지스터 시작 번호(space = 세트). 없으면 SHADER_NO_REGISTER.
        uint8_t d3d12Register[SHADER_RESOURCE_TYPE_COUNT];
        /// 비트 0: STATIC_STORAGE 가 읽기 전용, 비트 1: DYNAMIC_STORAGE 가 읽기 전용. D3D 에서 SRV(t)·UAV(u)를 가릅니다.
        uint32_t readonlyStorage;
        /// STORAGE_TEXTURE 의 포맷(ShaderImageFormat). 없으면 NONE.
        uint8_t storageTextureFormat;
        /// STORAGE_TEXTURE 의 접근(ShaderStorageAccess). READ_ONLY 면 D3D 에서 t, 아니면 u 입니다.
        uint8_t storageTextureAccess;
        /// STATIC_UBO 블록 하나의 선언 크기(바이트, SPIR-V 반영의 std140 크기 — 마지막 멤버 끝, 16 으로 올리지 않음). 없으면 0.
        /// 데이터 주도 머티리얼(scene/yr_data_pipeline.h)이 기술의 블록 멤버로 센 크기와 대조합니다(spec-07b Q7-2).
        uint16_t staticUboSize;
        /// SAMPLED_TEXTURE 의 변수 나눔: 비트 e(1 ≤ e < SHADER_SPLIT_ELEMENT_MAX)가 서면 원소 e 에서 새 변수(바인딩)가 시작합니다(머리 주석
        /// "바인딩 모델"). 변수가 하나면 0.
        uint32_t textureSplits;
        /// SAMPLER 의 변수 나눔(textureSplits 와 같은 꼴).
        uint32_t samplerSplits;
        /// STORAGE_TEXTURE 가 2D 배열(image2DArray)이면 1, 아니면 0(spec-04r G10). 세트 안 저장 텍스처는 변수 하나라 하나로 셉니다.
        uint8_t storageArray;
        /// SAMPLED_TEXTURE·COMBINED_SAMPLER 가 읽는 값의 기본 타입(ShaderBaseType — texture2D = FLOAT, utexture2D = UINT, itexture2D = INT,
        /// spec-04r G10c). 한 세트의 샘플 텍스처는 모두 같은 타입이어야 합니다(도구가 거절). 세트에 묶은 텍스처 포맷의 타입(formatBaseType)이
        /// 다르면 MISMATCH, SAMPLE_TYPE 입니다. 정수 텍스처는 texelFetch 로만 읽습니다(샘플러와 짝지으면 도구가 거절). 기술자를 직접 쓰면 0 = FLOAT.
        uint8_t sampleType;
        uint8_t reserved[2];
        /// 깊이를 샘플러로 거르지 않고 texelFetch 로만 읽는 SAMPLED_TEXTURE 원소 비트(원소 e → 비트 e, e < SHADER_SPLIT_ELEMENT_MAX,
        /// textureSplits 와 같은 꼴 — spec-09c RT4b). 원본의 #pragma yr_depth_load(set, binding) 가 그 변수의 원소들을 세웁니다(도구가
        /// 추측하지 않음). WebGPU 만 읽습니다: 그 자리는 unfilterable-float 로 묶여 깊이 포맷 텍스처를 받습니다(나머지 백엔드는 깊이를
        /// 늘 받으므로 보지 않음). 기술자를 직접 쓰면 0.
        uint32_t depthLoadTextures;
    };
    static_assert(sizeof(ShaderSetLayout) == 68, "ShaderSetLayout 크기");

    /// 블롭 하나의 자리. size 가 0 이면 그 대상은 없음(미지원이거나 굽지 않음).
    struct ShaderBlobRange {
        uint32_t offset;
        uint32_t size;
    };

    enum class ShaderBaseType : uint8_t {
        FLOAT,
        INT,
        UINT,
    };

    /// 정점 셰이더 입력 하나. 행렬은 열마다 하나씩 들어갑니다.
    /// D3D 의 시맨틱은 TEXCOORD<location> 입니다.
    struct ShaderVertexInput {
        uint8_t location;
        /// 1~4.
        uint8_t components;
        /// ShaderBaseType.
        uint8_t baseType;
        uint8_t reserved;
    };

    /// GL·GLES·WebGL 의 결합 샘플러 하나(텍스처, 샘플러 쌍). GLSL·ESSL 에서 이름은 yr_cs_t<텍스처 세트>_<텍스처 바인딩>_s<샘플러 세트>_<샘플러 바인딩>,
    /// 샘플러 없는 짝은 yr_cs_t<세트>_<바인딩>_n 입니다(번호가 아니라 내용으로 지어, 링크 때 단계 사이 같은 이름 = 같은 쌍).
    /// 텍스처 배열이면 arraySize 칸짜리 결합 샘플러 배열이 되고, 각 칸이 텍스처 칸과 같은 샘플러를 짝짓습니다.
    /// 샘플러 없이 쓰는 텍스처(texelFetch 등)는 samplerSet·samplerBinding 이 SHADER_NO_REGISTER 이고, 엔진이 아무 샘플러나 붙입니다.
    /// 샘플러 배열은 GL 계열로 옮길 수 없어 그런 셰이더에는 GLSL·ESSL 블롭이 없습니다.
    struct ShaderCombinedPair {
        uint8_t textureSet;
        uint8_t textureBinding;
        uint8_t samplerSet;
        uint8_t samplerBinding;
        uint32_t arraySize;
    };

    /// 파일 맨 앞.
    struct ShaderFileHeader {
        uint32_t magic;
        uint32_t version;
        /// SHADER_RESOURCE_ORDER_HASH.
        uint32_t resourceOrderHash;
        /// ShaderStage.
        uint32_t stage;
        /// 파일 전체 크기.
        uint32_t fileSize;
        /// push 상수 블록 크기(바이트). 0 이면 없음.
        uint32_t pushConstantSize;
        /// 원본과 include 전부의 FNV-1a 64비트(아래·위 32비트).
        uint32_t contentHashLow;
        uint32_t contentHashHigh;
        ShaderSetLayout sets[SHADER_SET_COUNT];
        uint32_t vertexInputCount;
        uint32_t vertexInputOffset;
        uint32_t combinedPairCount;
        uint32_t combinedPairOffset;
        /// 입력 첨부(YR_INPUT_ATTACHMENTS)의 세트 번호와 마스크(비트 a = 사슬 색 첨부 a). 없으면 마스크 0.
        uint32_t inputAttachmentSet;
        uint32_t inputAttachmentMask;
        /// SHADER_FLAG_* 의 합.
        uint32_t flags;
        ShaderBlobRange blobs[SHADER_TARGET_COUNT];
    };
    static_assert(sizeof(ShaderFileHeader) == 32 + 68 * 4 + 16 + 8 + 4 + 8 * 7, "ShaderFileHeader 크기");
}

#endif
