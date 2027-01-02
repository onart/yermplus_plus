#ifndef YR_PACK_FORMAT_H_
#define YR_PACK_FORMAT_H_

// 애셋 팩(.yrpack)의 형식 정의. 굽는 도구(tools/yr_pack)와 엔진(platform/yr_file.h 의 팩 읽기)이 함께 씁니다.
// 의존이 없어야 하므로 <cstdint> 말고는 아무것도 끌어오지 않습니다.
//
// 팩 = 애셋 여럿을 묶은 파일 하나. 아말가메이티드(실행 파일에 넣은 C 배열)와 파일은 같은 바이트이고 읽는 코드도 하나입니다.
// 리틀 엔디언 고정. 표는 아래 순서로 틈 없이 이어지고, 표의 자리는 머리의 개수로 셉니다(따로 적지 않음).
// 영역 데이터는 표 뒤 아무 곳에나 둘 수 있고 자리는 PackRegion 이 적습니다(도구는 8 바이트 정렬로 늘어놓음).
//
//   [PackFileHeader] [PackBundle × bundleCount] [PackRegion × regionCount] [PackEntry × entryCount] [경로 글자 × pathBytes] [영역 데이터…]
//
// 묶음(PackBundle) = 함께 읽히는 단위. 영역의 열입니다(firstRegion 부터 regionCount 개, 영역은 묶음 순서로 이어짐).
// 영역(PackRegion) = 코덱 하나로 통째로 압축한 바이트 덩어리. 안의 애셋 하나를 꺼내려면 영역을 통째로 풉니다.
// 항목(PackEntry)  = 탐색 표. (타입, 가상 경로) → (영역, 푼 뒤의 오프셋, 크기). 타입 오름차순, 같은 타입 안에서는 경로 바이트의
//                    사전순(짧은 쪽이 앞)으로 정렬되어 있고 (타입, 경로)는 겹치지 않습니다. 경로는 ASCII 소문자로 접은 것입니다.
// 경로 글자는 항목마다 경로 바이트 뒤에 NUL 하나를 둡니다(pathLength 에는 들지 않음).

#include <cstdint>

namespace yr {

    /// 'YRPK'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t PACK_FILE_MAGIC = 0x4B505259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다. 2: PackEntry 에 내용 해시(spec-17 T4), 3: 머리의 shaderTargets(spec-26 곁 팩 표지).
    constexpr uint32_t PACK_FILE_VERSION = 3;

    /// 식별자의 첫 층(빌트인 리소스 타입). 값이 팩에 그대로 들어가므로 새 타입은 맨 뒤에 붙입니다.
    /// 도구의 목록 파일에서는 열거자 이름 그대로 씁니다(SHADER, FONT …).
    enum class AssetType : uint32_t {
        /// 구운 셰이더(.yrsh).
        SHADER,
        /// 구운 글꼴(.yrfont).
        FONT,
        /// 문자열 표.
        STRING_TABLE,
        /// 소리(ogg 등).
        AUDIO,
        /// 텍스처(KTX2).
        TEXTURE,
        /// 게임이 정의한 형식. 엔진은 바이트만 넘깁니다.
        BLOB,
        /// UI 마크업 문서(XML 부분집합 텍스트, ui::Document).
        UI_DOCUMENT,
        /// UI 스타일(XML 부분집합 텍스트, ui::StyleSheet).
        UI_STYLE,
        /// UI 아틀라스 구획(XML 부분집합 텍스트, ui::Atlas). 텍스처는 TEXTURE 로 따로 둡니다.
        UI_ATLAS,
        /// 구운 메시(.yrmesh, yr_mesh_format.h).
        MESH,
        /// 머티리얼 속성 표(.yrmat, yr_material_format.h).
        MATERIAL,
        /// 모델(.yrmodel, yr_model_format.h): 노드 트리 + 메시별 머티리얼 경로.
        MODEL,
        /// 파이프라인 기술(.yrpipe 텍스트, 굽지 않음).
        PIPELINE_DESC,
        /// 초기화의 장(.yrstage, JSON 텍스트, StageRecord). spec-12.
        STAGE,
        /// 2D 스프라이트 시트(JSON 텍스트, SpriteSheet — 텍스처 하나 + 이름 붙은 스프라이트). spec-31 OS1c.
        SPRITE_SHEET,
        /// 2D 컷 애니메이션(JSON 텍스트, SpriteAnimation — 시트의 스프라이트를 참조하는 클립). spec-31 OS1c.
        SPRITE_ANIM,
        /// 2D 타일셋(JSON 텍스트, TileSet — 텍스처 하나 위의 균일 격자·애니 타일·충돌 종류). spec-31 OS2b.
        TILE_SET,
        /// 2D 타일맵(JSON 텍스트, TileMap — 격자·층, 칸 배열은 base64, 층마다 타일셋 참조). spec-31 OS2b.
        TILE_MAP,
        /// 타임라인(JSON 텍스트, TimelineAsset — 사건·클립·값 트랙, 클립은 다른 타임라인을 하위로 참조). spec-41 TL4.
        TIMELINE,
        /// 2D 머티리얼(.yrmat2d, JSON 텍스트, Material2DAsset — 종류·모드·공용 매개변수, 텍스처 없음). spec-53 J2D-1.
        MATERIAL_2D,
        /// 해석 단위 하나의 원본 묶음(.yrscript, ScriptBundle — script/yr_script_bundle.h: (경로, 글) 여럿 + 서명 칸). spec-51 JR5c.
        SCRIPT,
        /// 3D 애니메이션 클립(.yranim, yr_anim_format.h — 노드 TRS 채널·사건, AnimClipAsset). spec-58 AN1.
        ANIM_CLIP,
        /// 이펙트(.yreffect, JSON 텍스트, EffectAsset — 이미터·모듈·그리기·신호, 시트를 참조). spec-68 FX1c.
        EFFECT,
        /// 머리 스타일(.yrhair, JSON 텍스트, HairStyleAsset — 기르는 값·움직임 성질·색). spec-33 H3g.
        HAIR_STYLE,
        /// 패스 구성(.yrplan, JSON 텍스트, RenderPlanAsset — 그릴 종류 이름·화면 타깃). spec-70 RP1.
        RENDER_PLAN,
    };
    constexpr uint32_t ASSET_TYPE_COUNT = 25;

    /// 영역의 코덱.
    enum class PackCodec : uint32_t {
        /// 압축 안 함. 이미 압축된 애셋(ogg·basis 등)과 조금씩 읽을 애셋(STREAM 소리)은 여기에 둡니다.
        NONE,
        /// LZ4 블록 형식(프레임 아님). 풀기가 빠릅니다.
        LZ4,
        /// zstd 프레임 하나. 기본입니다.
        ZSTD,
    };
    constexpr uint32_t PACK_CODEC_COUNT = 3;

    struct PackFileHeader {
        uint32_t magic;
        uint32_t version;
        /// 파일 전체 바이트 수.
        uint64_t fileSize;
        uint32_t bundleCount;
        uint32_t regionCount;
        uint32_t entryCount;
        /// 경로 글자 표의 바이트 수(NUL 포함).
        uint32_t pathBytes;
        /// 곁 팩 표지(spec-26 축 6): 든 SHADER 애셋이 남긴 블롭 대상(1 << ShaderTarget 의 합 — yr_shader_format.h, 여기서는 끌어오지 않음).
        /// 0 이면 벗기지 않은 팩(개발 판의 팩·셰이더가 없는 공용 팩)입니다. 곁 팩(<팩>.shaders.<백엔드>.yrpack)은 yr_pack --split 이 만들고,
        /// 붙일 때 attachAssetPack(path, shaderTargets)가 백엔드와 짝을 봅니다(platform/yr_file.h).
        uint32_t shaderTargets;
        uint32_t reserved;
    };
    static_assert(sizeof(PackFileHeader) == 40, "PackFileHeader");

    struct PackBundle {
        /// 묶음 이름의 자리(경로 글자 표 안, NUL 로 끝남). 이름은 도구의 목록 파일에 적은 것이고 런타임은 진단에만 씁니다.
        uint32_t nameOffset;
        uint32_t nameLength;
        uint32_t firstRegion;
        uint32_t regionCount;
    };
    static_assert(sizeof(PackBundle) == 16, "PackBundle");

    struct PackRegion {
        PackCodec codec;
        /// 이 영역이 속한 묶음.
        uint32_t bundle;
        /// 파일 처음부터의 자리.
        uint64_t offset;
        /// 파일 안의 바이트 수(압축된 크기). NONE 이면 rawSize 와 같습니다.
        uint64_t storedSize;
        /// 푼 뒤의 바이트 수.
        uint64_t rawSize;
    };
    static_assert(sizeof(PackRegion) == 32, "PackRegion");

    struct PackEntry {
        AssetType type;
        /// 가상 경로의 자리(경로 글자 표 안).
        uint32_t pathOffset;
        uint32_t pathLength;
        uint32_t region;
        /// 영역을 푼 뒤의 자리.
        uint64_t offset;
        uint64_t size;
        /// 애셋 바이트(푼 뒤)의 FNV-1a 64. 굽는 도구가 적고, 툴의 다시 붙이기(reattachAssetPack)가 바뀐 애셋을 고르는 데만 씁니다
        /// (런타임 읽기는 보지 않음). 0 이면 모름(메모리에서 만든 팩 등).
        uint64_t contentHash;
    };
    static_assert(sizeof(PackEntry) == 40, "PackEntry");
}

#endif // YR_PACK_FORMAT_H_
