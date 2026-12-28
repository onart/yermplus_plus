#ifndef YR_GLTF_IMPORT_H_
#define YR_GLTF_IMPORT_H_

// glTF 가져오기(spec-54 GL, spec-07b K6b): glTF 2.0 하나(.gltf JSON 또는 .glb) → 구운 꼴 바이트(.yrmesh·.yrmat·.yrmodel)를 메모리로 +
// 텍스처 목록. 굽기 도구(tools/yr_gltf)와 런타임 가져오기가 같은 변환을 씁니다(같은 입력·같은 옵션이면 같은 바이트).
// 형식은 core/yr_mesh_format.h·yr_material_format.h·yr_model_format.h 입니다. 빌드 옵션 YERM_GLTF_IMPORT(기본 ON)를 끄면
// 이 모듈과 cgltf·meshoptimizer·mikktspace 를 짓지도 링크하지도 않습니다.
//
// 이름: 산출 이름은 <glTF 번호>_<이름> 을 ASCII 소문자로 접은 것(이름이 없으면 번호만), 모델은 options.name.
//   가상 경로: 모델 <path>, 메시 <path>/meshes/<메시>, 머티리얼 <path>/materials/<머티리얼>, 텍스처 <path>/textures/<이미지>_<srgb|linear>.
//   애니메이션 클립 <path>/anims/<애니메이션>(모델을 낼 때만).
//   파일(GltfBakeFile::file): <name>.yrmodel, meshes/<메시>.yrmesh(·.slots), materials/<머티리얼>.yrmat, anims/<애니메이션>.yranim.
//
// 골격·애니메이션(spec-58 AN1): 모델은 glTF skins 를 골격(ModelFileSkin·ModelFileJoint, 관절이 모두 장면 안인 것만)으로, 스킨 메시 노드는
// 그 번호를 가집니다. glTF 애니메이션마다 .yranim 하나(이동·회전·크기 채널, 모프 가중치는 2단이라 빼고 알림). 키 시각은 초 → ns 반올림,
// 기본 반복 REPEAT, 키 하나뿐이면 길이 1 ns. 사건은 엔진 확장 animation.extras.events = [{ "time": 초, "name": "…" }] 에서 읽습니다.
// 정점의 JOINTS0·WEIGHTS0 는 기술(profile)의 정점 꼴에 있을 때만 담깁니다.
//
// 좌표: glTF(오른손, 반시계 앞면) → 엔진(왼손, 시계 앞면)은 Z 뒤집기입니다(spec-07b Q5). 위치·법선·접선 z → −z, 접선 w → −w, 이동 z → −z,
// 쿼터니언 (x, y, z, w) → (−x, −y, z, w). 거울 변환은 화면에서 본 감김을 바꾸지 않으므로(glTF 앞면 = 반시계) 삼각형마다 두 꼭짓점을
// 맞바꿔 엔진 앞면(시계)으로 만듭니다. 구운 메시에서는 cross(p1 − p0, p2 − p0) 가 바깥 법선 쪽입니다(엔진 손으로 지은 메시와 같음).
// 모델의 노드에 음수 배율(행렬식 < 0)이 있으면 그 노드의 메시는 런타임에서 뒤집혀 보입니다(Lit 은 앞면을 바꾸지 않음) — 평탄화(flatten)는
// glTF 규약대로 그 부분의 감김을 한 번 더 바꿔 맞춥니다.
// 정점 꼴은 profile.vertex 입니다. 원본에 없는 법선은 면 법선, 없는 접선은 MikkTSpace(법선 텍스처의 uv, uv 가 없으면 0), 없는 색은 흰색,
// 그 밖은 0 으로 채웁니다. 정규화 정수 칸은 meshoptimizer 양자화로 채우고, 부호 없는 정규화 칸에 [0, 1] 밖 값이 있으면 그 메시의 그 칸만
// F32 로 남기고 알립니다. 삼각형 목록만 받습니다(strip·fan 은 목록으로 풀고, 점·선은 실패).
// 머티리얼은 glTF JSON 을 그대로 걸어 속성 표로 옮깁니다(키 규칙은 yr_material_format.h). profile 에 없는 키의 텍스처는 목록에 넣지 않습니다.
//
// 텍스처는 구운 꼴을 만들지 않고 GltfBakeTexture 로 넘깁니다(원본 이미지 바이트 또는 바깥 URI). 도구는 KTX2 로 굽습니다.
// 같은 입력이면 같은 출력입니다(시각·절대 경로가 산출에 들어가지 않음). 스레드: 공유 상태가 없어 아무 스레드에서나 부릅니다.

#include <cstddef>
#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_map.h"
#include "../core/yr_string.h"

namespace yr {

    /// 정점 칸 하나(파이프라인 기술 vertex 줄의 칸). semantic 은 VertexSemantic, type 은 VertexType 값(yr_mesh_format.h 와 같음).
    struct GltfVertexElement {
        uint32_t semantic = 0;
        uint32_t type = 0;
        uint32_t components = 0;
        bool normalized = false;
        bool operator==(const GltfVertexElement& o) const { return semantic == o.semantic && type == o.type && components == o.components && normalized == o.normalized; }
    };

    /// 굽기에 쓰는 기술 내용(기술이 여럿이면 합친 것 — 정점 꼴은 하나).
    struct GltfBakeProfile {
        /// POSITION(F32x3)이 있어야 합니다.
        Array<GltfVertexElement> vertex;
        /// 텍스처 키 → sRGB 인가.
        Map<String, bool> textures;
        Set<String> values;
        /// 받는 glTF 알파 꼴(OPAQUE·MASK·BLEND).
        Set<String> alpha;
        bool doubleSided = false;
    };

    /// 굽는 중의 정점(모든 의미를 float 로). 메시 걸이가 이 배열을 고칩니다.
    struct GltfBakeVertex {
        float pos[3], nrm[3], tan[4], uv0[2], uv1[2], col[4], jnt[4], wgt[4];
    };
    /// 메시의 부분(인덱스 구간 + 머티리얼 칸).
    struct GltfBakePart {
        uint32_t first, count, slot;
    };

    enum class GltfBakeKind : uint32_t {
        MATERIAL,
        MESH,
        MODEL,
        /// 칸 → 머티리얼 경로 글(noModel). 애셋이 아닙니다.
        SLOTS,
        /// 애니메이션 클립(.yranim, spec-58 AN1). 모델을 낼 때만(대상이 모델 노드).
        ANIM_CLIP,
    };
    struct GltfBakeFile {
        GltfBakeKind kind = GltfBakeKind::MESH;
        /// 가상 경로(SLOTS 는 비어 있음).
        String path;
        /// 산출 폴더 기준 파일 이름.
        String file;
        Array<uint8_t> bytes;
        /// ANIM_CLIP: glTF 에 적힌 이름 그대로(이스케이프 풀림, UTF-8). 없으면 비어 있습니다. 다른 종류는 늘 비어 있습니다.
        String sourceName;
    };
    /// 머티리얼이 쓰는 (이미지, 색 공간) 하나. 원본은 bytes(glb 안·data URI) 또는 uri(바깥 파일, 퍼센트 풀림, glTF 파일 기준 상대) 둘 중 하나.
    struct GltfBakeTexture {
        int32_t image = -1;
        bool srgb = false;
        /// 가상 경로.
        String path;
        /// 산출 이름(<이미지>_<srgb|linear>, 확장자 없음).
        String name;
        String uri;
        /// 원본 꼴의 확장자(mime·data URI 에서: ".png"(기본)·".jpg"·".ktx2"·".webp"). 바깥 URI 는 mime 이 없으면 ".png" 그대로라 꼴은 바이트로 가립니다.
        String extension;
        Array<uint8_t> bytes;
    };
    struct GltfBakeResult {
        /// 가상 경로 차례(이미지 번호, sRGB).
        Array<GltfBakeTexture> textures;
        /// 머티리얼(번호 차례, 기본 머티리얼 끝), 메시(·칸 글), 모델 차례.
        Array<GltfBakeFile> files;
        /// 실패가 아닌 알림(받지 못해 빼거나 바꾼 것).
        Array<String> warnings;
        /// 실패한 까닭(bakeGltf 가 false 일 때).
        String error;
    };

    /// 바깥 파일 읽기: glTF 파일 기준 상대 경로(퍼센트 풀림) → 바이트. 없거나 읽지 못하면 false.
    using GltfReadFile = bool (*)(void* user, StringView path, Array<uint8_t>* out);
    /// 메시 걸이: 정점·인덱스를 다 모은 뒤, 정점 꼴로 쓰기 전에 부릅니다(도구의 순서 최적화·LOD). lodParts 는 parts 사본(단계 0),
    /// lodErrors 는 { 0 } 으로 들어오고 단계를 더하면 단계마다 부분 수만큼 lodParts 에, 오차 하나를 lodErrors 에 붙입니다.
    /// false 면 굽기가 실패합니다(까닭은 error).
    using GltfBakeMeshHook = bool (*)(void* user, StringView mesh, Array<GltfBakeVertex>* vertices, Array<uint32_t>* indices,
                                      const Array<GltfBakePart>& parts, Array<GltfBakePart>* lodParts, Array<float>* lodErrors, String* error);

    struct GltfBakeOptions {
        const GltfBakeProfile* profile = nullptr;
        /// 가상 경로 머리(앞뒤 '/' 없음).
        StringView path;
        /// 모델 파일·평탄화 메시의 이름.
        StringView name;
        /// 바깥 버퍼 읽기. 없으면 바깥 버퍼가 있는 glTF 는 실패합니다.
        GltfReadFile read = nullptr;
        void* readUser = nullptr;
        GltfBakeMeshHook meshHook = nullptr;
        void* hookUser = nullptr;
        /// 위치·이동에 곱함(glTF 1 단위 = 1 m).
        float scale = 1.0f;
        /// 모델을 내지 않고 메시마다 칸 글을 냄.
        bool noModel = false;
        /// (noModel 과 함께) 장면의 노드 변환을 정점에 구워 메시 하나(name)로 합침. 부분 = (노드, primitive).
        bool flatten = false;
        /// CPU 사본(위치 f32×3 + u32 인덱스)을 담음.
        bool cpuCopy = false;
        /// CPU 사본만 담음(GPU 판 없음).
        bool cpuOnly = false;
        /// 인덱스를 늘 4 바이트로(기본은 정점 65536 개 미만이면 2 바이트).
        bool index32 = false;
        /// 런타임 가져오기(GltfImporter): KHR_texture_basisu 이미지가 있으면 그것을 먼저 고르고, KHR_texture_basisu·EXT_texture_webp 를
        /// 필수 확장으로도 받습니다. 끄면(도구) 기본 이미지를 먼저 고르고 둘은 필수 확장이면 실패입니다(원본을 KTX2 로 굽는 길이라).
        bool textureExtensions = false;
    };

    /// bytes 는 .gltf JSON 또는 .glb 전체. 실패하면 false 와 out->error(그때 나머지 칸은 쓰다 만 것).
    bool bakeGltf(const uint8_t* bytes, size_t size, const GltfBakeOptions& options, GltfBakeResult* out);
}

#endif
